// Copyright Comfy Org. All Rights Reserved.

#include "ComfyJob.h"
#include "ComfyPrivacyFilter.h"
#include "Misc/Guid.h"
#if PLATFORM_WINDOWS
#include "Windows/WindowsHWrapper.h"
#else
#include <cstdio>
#endif
#include "ComfyJson.h"
#include "Backends/ComfyHttp.h"
#include "ComfyCoreModule.h"
#include "ComfyWorkflow.h"
#include "Backends/ComfyBackend.h"
#include "Dom/JsonObject.h"
#include "Interfaces/IPluginManager.h"
#include "Serialization/JsonSerializer.h"
#include "Serialization/JsonWriter.h"
#include "Policies/CondensedJsonPrintPolicy.h"
#include "Misc/FileHelper.h"
#include "Misc/Paths.h"
#include "HAL/FileManager.h"
#include "HAL/PlatformTime.h"

void UComfyJob::RecordGraph(const TSharedPtr<FJsonObject>& Graph)
{
	GraphSha256 = ComfyJson::Digest(Graph);
	if (const TSharedPtr<IPlugin> Plugin = IPluginManager::Get().FindPlugin(TEXT("ComfyUnreal")))
	{
		RecordedSdkVersion = TEXT("comfy-unreal/") + Plugin->GetDescriptor().VersionName;
	}
}

FString UComfyJob::GetProvenanceJson() const
{
	if (!ComfyJson::IsDigest(GraphSha256)) return {};
	auto Record = MakeShared<FJsonObject>();
	Record->SetNumberField(TEXT("provenance_version"), 1);
	Record->SetStringField(TEXT("job_id"), RemoteId.IsEmpty() ? JobId : RemoteId);
	auto Profile = MakeShared<FJsonObject>();
	Profile->SetStringField(TEXT("name"), Backend.ToString());
	Profile->SetStringField(TEXT("kind"), StaticEnum<EComfyBackendKind>()->GetNameStringByValue(int64(BackendKind)).ToLower());
	if (!ProjectId.IsEmpty()) Profile->SetStringField(TEXT("project_id"), ProjectId);
	Record->SetObjectField(TEXT("backend"), Profile);
	Record->SetStringField(TEXT("graph_sha256"), GraphSha256);
	Record->SetObjectField(TEXT("inputs"), UsedInputs ? UsedInputs.ToSharedRef() : MakeShared<FJsonObject>());
	if (!RecordedSdkVersion.IsEmpty()) Record->SetStringField(TEXT("sdk_version"), RecordedSdkVersion);
	Record->SetStringField(TEXT("created_at"), CreatedAt.ToIso8601());
	return ComfyPrivacyFilter::SanitizeJson(ComfyHttp::JsonToString(Record));
}

void UComfyJob::Cancel()
{
	if (IsFinished())
	{
		return;
	}
	if (RestorePreviousSelection(TEXT("Optional download canceled."))) return;
	if (bGenerationCompleted && CanDetach())
	{
		Interrupt(TEXT("Download stopped. Resume to collect the remaining files."));
		return;
	}
	// The cancel endpoint accepts a request, not a guarantee. Keep the request
	// identity and budget reservation until the status endpoint confirms it.
	if (CanDetach())
	{
		bCancellationPending = true;
		SaveRecord();
	}
	if (BackendImpl.IsValid())
	{
		BackendImpl->CancelJob(this);
	}
	else if (CancelHandler)
	{
		CancelHandler();
	}
	if (bCancellationPending)
		Interrupt(TEXT("Cancellation requested. Resume to verify whether the server stopped or completed this job."));
	else ConfirmCanceled(TEXT("Canceled."));
}

void UComfyJob::NoteLateCancellation()
{
	// A submission may return its request ID after a local cancellation.
	if (State != EComfyJobState::Canceled || RecoveryScope.IsEmpty() || RemoteId.IsEmpty()) return;
	bCancellationPending = true;
	State = EComfyJobState::Interrupted;
	ErrorMessage = TEXT("Cancellation requested after submission. Resume to check the final outcome.");
	SaveRecord();
	OnStateChanged.Broadcast(this);
}

void UComfyJob::ConfirmCanceled(const FString& Message)
{
	if (IsFinished()) return;
	bCancellationPending = false;
	FinishedAt = FDateTime::UtcNow();
	ErrorMessage = ComfyPrivacyFilter::SafeText(Message);
	SetState(EComfyJobState::Canceled);
	OnFailed.Broadcast(this);
	OnFinishedNative.Broadcast(this);
}

bool UComfyJob::GetOutput(const FString& Name, FComfyOutputFile& OutFile) const
{
	// A name wins even if another node happens to have that id.
	if (auto* Named = Outputs.FindByPredicate([&Name](const FComfyOutputFile& F) { return F.Name == Name; }))
	{
		OutFile = *Named;
		return true;
	}
	for (const FComfyOutputFile& File : Outputs)
	{
		if (!Name.IsEmpty() && File.NodeId == Name)
		{
			OutFile = File;
			return true;
		}
	}
	return false;
}

TArray<FComfyOutputFile> UComfyJob::GetOutputsOfKind(EComfyOutputKind Kind) const
{
	return Outputs.FilterByPredicate([Kind](const FComfyOutputFile& File) { return File.Kind == Kind; });
}

FString UComfyJob::GetOutputDirectory() const
{
	return FPaths::ConvertRelativePathToFull(FPaths::ProjectSavedDir() / TEXT("Comfy") / TEXT("Jobs") / JobId);
}

bool UComfyJob::CanDetach() const
{
	return !IsFinished() && !RemoteId.IsEmpty() && !RecoveryScope.IsEmpty();
}

bool UComfyJob::CanResume() const
{
	return (State == EComfyJobState::Interrupted || (State == EComfyJobState::Failed && bTransferFailed))
		&& !RemoteId.IsEmpty() && !RecoveryScope.IsEmpty();
}

void UComfyJob::Interrupt(const FString& Message)
{
	if (IsFinished() || RestorePreviousSelection(Message)) return;
	++RecoveryAttempt;
	ErrorMessage = ComfyPrivacyFilter::SafeText(Message);
	FinishedAt = FDateTime::UtcNow();
	SetState(EComfyJobState::Interrupted);
	OnFailed.Broadcast(this);
	OnFinishedNative.Broadcast(this);
}

void UComfyJob::FailTransfer(const FString& Message)
{
	if (IsFinished()) return;
	bCancellationPending = false;
	bGenerationCompleted = true;
	bTransferFailed = true;
	Fail(TEXT("Generation completed. Download failed. ") + Message);
}

bool UComfyJob::RestorePreviousSelection(const FString& Message)
{
	if (!bFetchingVariant) return false;
	++RecoveryAttempt;
	bFetchingVariant = false;
	Outputs = MoveTemp(PreviousOutputs);
	const FString Previous = StudioInputs.FindRef(TEXT("previous_primary"));
	StudioInputs.Remove(TEXT("previous_primary"));
	if (Previous.IsEmpty()) StudioInputs.Remove(TEXT("primary_output"));
	else StudioInputs.Add(TEXT("primary_output"), Previous);
	ErrorMessage = ComfyPrivacyFilter::SafeText(Message);
	FinishedAt = FDateTime::UtcNow();
	SetState(EComfyJobState::Succeeded);
	OnFailed.Broadcast(this);
	OnFinishedNative.Broadcast(this);
	return true;
}

bool UComfyJob::CanReuseDownloadedOutput(const FComfyOutputFile& File) const
{
	const int64* Expected = DownloadedSizes.Find(File.FileName);
	return Expected && *Expected > 0 && IFileManager::Get().FileSize(*File.LocalPath) == *Expected;
}

void UComfyJob::MarkOutputDownloaded(const FComfyOutputFile& File)
{
	if (IsFinished() || RecoveryScope.IsEmpty()) return;
	const int64 Size = IFileManager::Get().FileSize(*File.LocalPath);
	if (Size > 0) DownloadedSizes.Add(File.FileName, Size);
	SaveRecord();
}

void UComfyJob::SetState(EComfyJobState NewState)
{
	LastActivitySeconds = FPlatformTime::Seconds();
	if (State == NewState || IsFinished())
	{
		return;
	}
	State = NewState;
	if (!RecoveryScope.IsEmpty() && !IsFinished() && !RemoteId.IsEmpty()) SaveRecord();
	UE_LOG(LogComfy, Verbose, TEXT("Job %s (%s): %s"), *JobId, *Title, ComfyTypes::StateToString(State));
	OnStateChanged.Broadcast(this);
}

void UComfyJob::SetProgress(const FComfyProgress& NewProgress)
{
	LastActivitySeconds = FPlatformTime::Seconds();
	if (IsFinished())
	{
		return;
	}
	Progress = NewProgress;
	OnProgress.Broadcast(this);
}

void UComfyJob::Fail(const FString& Message)
{
	if (IsFinished())
	{
		return;
	}
	if (RestorePreviousSelection(Message)) return;
	bCancellationPending = false;
	ErrorMessage = ComfyPrivacyFilter::SafeText(Message);
	FinishedAt = FDateTime::UtcNow();
	UE_LOG(LogComfy, Warning, TEXT("Job %s (%s) failed: %s"), *JobId, *Title, *ErrorMessage);
	State = EComfyJobState::Failed;
	OnStateChanged.Broadcast(this);
	OnFailed.Broadcast(this);
	OnFinishedNative.Broadcast(this);
}

void UComfyJob::Complete()
{
	if (IsFinished())
	{
		return;
	}
	FinishedAt = FDateTime::UtcNow();
	bGenerationCompleted = true;
	bCancellationPending = false;
	bFetchingVariant = false;
	PreviousOutputs.Reset();
	StudioInputs.Remove(TEXT("previous_primary"));
	Progress.Fraction = 1.f;
	Progress.Message = FString::Printf(TEXT("%d output(s)"), Outputs.Num());
	State = EComfyJobState::Succeeded;
	UE_LOG(LogComfy, Log, TEXT("Job %s (%s) succeeded with %d output(s) in %s"), *JobId, *Title, Outputs.Num(), *GetOutputDirectory());
	OnStateChanged.Broadcast(this);
	OnCompleted.Broadcast(this);
	OnFinishedNative.Broadcast(this);
}

FString UComfyJob::ToJson() const
{
	const TSharedRef<FJsonObject> Root = MakeShared<FJsonObject>();
	Root->SetStringField(TEXT("job_id"), JobId);
	Root->SetStringField(TEXT("remote_id"), RemoteId);
	if (!ProjectId.IsEmpty()) Root->SetStringField(TEXT("project_id"), ProjectId);
	if (!IdempotencyKey.IsEmpty()) Root->SetStringField(TEXT("idempotency_key"), IdempotencyKey);
	TSharedPtr<FJsonObject> Provenance;
	if (!GraphSha256.IsEmpty() && ComfyJson::Parse(GetProvenanceJson(), Provenance)) Root->SetObjectField(TEXT("provenance"), Provenance);
	Root->SetStringField(TEXT("title"), Title);
	Root->SetStringField(TEXT("backend"), Backend.ToString());
	if (BackendKind == EComfyBackendKind::Router) Credits.Write(Root);
	Root->SetStringField(TEXT("state"), ComfyTypes::StateToString(State));
	Root->SetBoolField(TEXT("finished"), IsFinished());
	Root->SetBoolField(TEXT("can_resume"), CanResume());
	Root->SetBoolField(TEXT("can_detach"), CanDetach());
	Root->SetBoolField(TEXT("cancellation_pending"), bCancellationPending);
	Root->SetBoolField(TEXT("generation_completed"), bGenerationCompleted);
	Root->SetBoolField(TEXT("transfer_failed"), bTransferFailed);
	Root->SetNumberField(TEXT("progress"), Progress.Fraction);
	if (!Progress.Message.IsEmpty())
	{
		Root->SetStringField(TEXT("progress_message"), Progress.Message);
	}
	if (Progress.QueuePosition >= 0)
	{
		Root->SetNumberField(TEXT("queue_position"), Progress.QueuePosition);
	}
	if (!ErrorMessage.IsEmpty())
	{
		Root->SetStringField(TEXT("error"), ErrorMessage);
	}
	TArray<TSharedPtr<FJsonValue>> OutputValues;
	for (const FComfyOutputFile& File : Outputs)
	{
		const TSharedRef<FJsonObject> Item = MakeShared<FJsonObject>();
		Item->SetStringField(TEXT("name"), File.Name);
		Item->SetStringField(TEXT("node_id"), File.NodeId);
		if (!File.Role.IsEmpty()) Item->SetStringField(TEXT("role"), File.Role);
		Item->SetStringField(TEXT("file"), File.LocalPath);
		Item->SetBoolField(TEXT("downloaded"), IFileManager::Get().FileSize(*File.LocalPath) > 0);
		Item->SetStringField(TEXT("kind"), StaticEnum<EComfyOutputKind>()->GetNameStringByValue((int64)File.Kind));
		OutputValues.Add(MakeShared<FJsonValueObject>(Item));
	}
	Root->SetArrayField(TEXT("outputs"), OutputValues);

	FString Out;
	const TSharedRef<TJsonWriter<TCHAR, TCondensedJsonPrintPolicy<TCHAR>>> Writer = TJsonWriterFactory<TCHAR, TCondensedJsonPrintPolicy<TCHAR>>::Create(&Out);
	FJsonSerializer::Serialize(Root, Writer);
	return ComfyPrivacyFilter::SanitizeJson(Out);
}

namespace ComfyJobPrivate
{
	static const TCHAR* RecordFileName = TEXT("job.json");

	// IFileManager::Move deletes the destination before renaming. Replace within the same
	// directory instead, so interruption leaves either the previous or the new complete record.
	static bool WriteCheckpoint(const FString& Path, const FString& Text)
	{
		if (Text.IsEmpty()) return false;
		const FString Pending = Path + TEXT(".pending-") + FGuid::NewGuid().ToString(EGuidFormats::Digits);
		bool bSaved = FFileHelper::SaveStringToFile(Text, *Pending, FFileHelper::EEncodingOptions::ForceUTF8WithoutBOM);
		if (bSaved)
		{
#if PLATFORM_WINDOWS
			bSaved = ::MoveFileExW(*Pending, *Path, MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH) != 0;
#else
			bSaved = std::rename(TCHAR_TO_UTF8(*Pending), TCHAR_TO_UTF8(*Path)) == 0;
#endif
		}
		if (!bSaved) IFileManager::Get().Delete(*Pending, false, false, true);
		return bSaved;
	}

	template <typename TEnum>
	static FString EnumName(TEnum Value)
	{
		return StaticEnum<TEnum>()->GetNameStringByValue(int64(Value));
	}

	template <typename TEnum>
	static TEnum EnumValue(const FString& Name, TEnum Fallback)
	{
		const int64 Value = StaticEnum<TEnum>()->GetValueByNameString(Name);
		return Value == INDEX_NONE ? Fallback : TEnum(Value);
	}

	/** Files the plugin derives from an output next to it (tileable copies, normal maps): not outputs themselves. */
	static bool IsDerivedFile(const FString& FileName)
	{
		const FString Base = FPaths::GetBaseFilename(FileName);
		return Base.EndsWith(TEXT("_tile")) || Base.EndsWith(TEXT("_normal"));
	}
}

bool UComfyJob::SaveRecord() const
{
	using namespace ComfyJobPrivate;
	// A failed optional transfer must not displace a previously successful generation.
	if (bFetchingVariant) return true;
	if (!IsFinished() && RecoveryScope.IsEmpty()) return false;
	const TSharedRef<FJsonObject> Root = MakeShared<FJsonObject>();
	Root->SetNumberField(TEXT("version"), 2);
	Root->SetBoolField(TEXT("cancellation_pending"), bCancellationPending);
	if (!RecoveryScope.IsEmpty())
	{
		Root->SetStringField(TEXT("recovery_scope"), RecoveryScope);
		Root->SetBoolField(TEXT("browser_job"), bBrowserJob);
	}
	Root->SetBoolField(TEXT("generation_completed"), bGenerationCompleted);
	Root->SetBoolField(TEXT("transfer_failed"), bTransferFailed);
	Root->SetStringField(TEXT("job_id"), JobId);
	Root->SetStringField(TEXT("remote_id"), RemoteId);
	if (!ProjectId.IsEmpty()) Root->SetStringField(TEXT("project_id"), ProjectId);
	if (!IdempotencyKey.IsEmpty()) Root->SetStringField(TEXT("idempotency_key"), IdempotencyKey);
	TSharedPtr<FJsonObject> Provenance;
	if (!GraphSha256.IsEmpty() && ComfyJson::Parse(GetProvenanceJson(), Provenance)) Root->SetObjectField(TEXT("provenance"), Provenance);
	Root->SetStringField(TEXT("title"), Title);
	Root->SetStringField(TEXT("backend"), Backend.ToString());
	Root->SetStringField(TEXT("backend_kind"), EnumName(BackendKind));
	if (BackendKind == EComfyBackendKind::Router) Credits.Write(Root);
	Root->SetStringField(TEXT("model_id"), ModelId);
	Root->SetStringField(TEXT("state"), EnumName(State));
	Root->SetStringField(TEXT("error"), ErrorMessage);
	Root->SetStringField(TEXT("created_at"), CreatedAt.ToIso8601());
	Root->SetStringField(TEXT("finished_at"), FinishedAt.ToIso8601());

	const TSharedRef<FJsonObject> WorkflowJson = MakeShared<FJsonObject>();
	if (Workflow)
	{
		WorkflowJson->SetStringField(TEXT("path"), SourceWorkflow && !SourceWorkflow->HasAnyFlags(RF_Transient) ? SourceWorkflow->GetPathName() : WorkflowPath);
		WorkflowJson->SetStringField(TEXT("source"), Workflow->SourceFile);
		WorkflowJson->SetStringField(TEXT("name"), Workflow->GetDisplayNameString());
	}
	else
	{
		WorkflowJson->SetStringField(TEXT("path"), WorkflowPath);
		WorkflowJson->SetStringField(TEXT("source"), WorkflowSource);
		WorkflowJson->SetStringField(TEXT("name"), WorkflowName);
	}
	Root->SetObjectField(TEXT("workflow"), WorkflowJson);
	// Save just the output bindings needed to re-identify maps after polling, never the graph.
	if (!OutputBindings.IsEmpty())
	{
		TArray<TSharedPtr<FJsonValue>> Bindings;
		for (const FComfyWorkflowOutput& Output : OutputBindings)
		{
			auto Item = MakeShared<FJsonObject>();
			Item->SetStringField(TEXT("node_id"), Output.NodeId);
			Item->SetStringField(TEXT("name"), Output.Name);
			Item->SetStringField(TEXT("role"), Output.Role);
			Item->SetStringField(TEXT("kind"), EnumName(Output.Kind));
			Item->SetStringField(TEXT("import_rule"), EnumName(Output.ImportRule));
			Bindings.Add(MakeShared<FJsonValueObject>(Item));
		}
		Root->SetArrayField(TEXT("bindings"), Bindings);
	}

	const TSharedRef<FJsonObject> InputsJson = MakeShared<FJsonObject>();
	for (const TPair<FString, FString>& Pair : Inputs)
	{
		InputsJson->SetStringField(Pair.Key, Pair.Value);
	}
	Root->SetObjectField(TEXT("inputs"), InputsJson);
	if (!StudioInputs.IsEmpty())
	{
		const TSharedRef<FJsonObject> Form = MakeShared<FJsonObject>();
		for (const auto& Pair : StudioInputs) Form->SetStringField(Pair.Key, Pair.Value);
		Root->SetObjectField(TEXT("studio_inputs"), Form);
	}

	TArray<TSharedPtr<FJsonValue>> OutputValues;
	for (const FComfyOutputFile& File : Outputs)
	{
		const TSharedRef<FJsonObject> Item = MakeShared<FJsonObject>();
		Item->SetStringField(TEXT("name"), File.Name);
		Item->SetStringField(TEXT("node_id"), File.NodeId);
		if (!File.Role.IsEmpty()) Item->SetStringField(TEXT("role"), File.Role);
		// Relative to the job folder, so the history moves with the project.
		Item->SetStringField(TEXT("file"), File.FileName);
		if (const int64* Size = DownloadedSizes.Find(File.FileName))
			Item->SetStringField(TEXT("downloaded_bytes"), LexToString(*Size));
		Item->SetStringField(TEXT("kind"), EnumName(File.Kind));
		Item->SetStringField(TEXT("import_rule"), EnumName(File.ImportRule));
		OutputValues.Add(MakeShared<FJsonValueObject>(Item));
	}
	Root->SetArrayField(TEXT("outputs"), OutputValues);

	FString Text;
	const TSharedRef<TJsonWriter<>> Writer = TJsonWriterFactory<>::Create(&Text);
	FJsonSerializer::Serialize(Root, Writer);
	const FString Path = GetOutputDirectory() / RecordFileName;
	IFileManager::Get().MakeDirectory(*GetOutputDirectory(), true);
	if (!WriteCheckpoint(Path, ComfyPrivacyFilter::SanitizeJson(Text)))
	{
		UE_LOG(LogComfy, Warning, TEXT("Couldn't save the run record %s."), *Path);
		return false;
	}
	// The gallery loads only 200 finished jobs. A tiny marker keeps older pending
	// requests discoverable without parsing every historical workflow on startup.
	if (!RecoveryScope.IsEmpty())
	{
		const FString Marker = GetOutputDirectory() / TEXT(".comfy-recoverable");
		if (CanResume() || CanDetach())
		{
			if (!FPaths::FileExists(Marker))
				FFileHelper::SaveStringToFile(TEXT("1"), *Marker, FFileHelper::EEncodingOptions::ForceUTF8WithoutBOM);
		}
		else if (IsFinished()) IFileManager::Get().Delete(*Marker, false, false, true);
	}
	return true;
}

UComfyJob* UComfyJob::LoadRecord(UObject* Outer, const FString& Directory)
{
	using namespace ComfyJobPrivate;
	UComfyJob* Job = NewObject<UComfyJob>(Outer);
	Job->JobId = FPaths::GetCleanFilename(Directory);
	Job->bFromHistory = true;

	FString Text;
	TSharedPtr<FJsonObject> Root;
	if (FFileHelper::LoadFileToString(Text, *(Directory / RecordFileName)) && ComfyJson::Parse(Text, Root) && Root.IsValid())
	{
		ComfyBackendShared::ReadId(Root, TEXT("remote_id"), Job->RemoteId);
		FString Scope;
		if (Root->TryGetStringField(TEXT("recovery_scope"), Scope) && ComfyJson::IsDigest(Scope))
			Job->RecoveryScope = Scope;
		Root->TryGetBoolField(TEXT("browser_job"), Job->bBrowserJob);
		Root->TryGetBoolField(TEXT("cancellation_pending"), Job->bCancellationPending);
		Root->TryGetBoolField(TEXT("transfer_failed"), Job->bTransferFailed);
		Root->TryGetStringField(TEXT("project_id"), Job->ProjectId);
		Root->TryGetStringField(TEXT("idempotency_key"), Job->IdempotencyKey);
		const TSharedPtr<FJsonObject>* Record = nullptr;
		const TSharedPtr<FJsonObject>* Used = nullptr;
		FString Digest;
		if (Root->TryGetObjectField(TEXT("provenance"), Record)
			&& (*Record)->TryGetStringField(TEXT("graph_sha256"), Digest) && ComfyJson::IsDigest(Digest))
		{
			Job->GraphSha256 = Digest;
			(*Record)->TryGetStringField(TEXT("sdk_version"), Job->RecordedSdkVersion);
			if ((*Record)->TryGetObjectField(TEXT("inputs"), Used)) Job->UsedInputs = *Used;
		}
		Root->TryGetStringField(TEXT("title"), Job->Title);
		Root->TryGetStringField(TEXT("model_id"), Job->ModelId);
		Job->Credits.Read(Root);
		Root->TryGetStringField(TEXT("error"), Job->ErrorMessage);
		FString Value;
		if (Root->TryGetStringField(TEXT("backend"), Value))
		{
			Job->Backend = FName(*Value);
		}
		if (Root->TryGetStringField(TEXT("backend_kind"), Value))
		{
			Job->BackendKind = EnumValue(Value, EComfyBackendKind::Local);
		}
		const auto Unknown = Job->RecoveryScope.IsEmpty() ? EComfyJobState::Succeeded : EComfyJobState::Interrupted;
		Job->State = Root->TryGetStringField(TEXT("state"), Value) ? EnumValue(Value, Unknown) : Unknown;
		Job->bGenerationCompleted = Job->Succeeded() || Job->State == EComfyJobState::Downloading;
		Root->TryGetBoolField(TEXT("generation_completed"), Job->bGenerationCompleted);
		if (Root->TryGetStringField(TEXT("created_at"), Value))
		{
			FDateTime::ParseIso8601(*Value, Job->CreatedAt);
		}
		if (Root->TryGetStringField(TEXT("finished_at"), Value))
		{
			FDateTime::ParseIso8601(*Value, Job->FinishedAt);
		}
		const TSharedPtr<FJsonObject>* WorkflowJson = nullptr;
		if (Root->TryGetObjectField(TEXT("workflow"), WorkflowJson) && WorkflowJson)
		{
			(*WorkflowJson)->TryGetStringField(TEXT("path"), Job->WorkflowPath);
			(*WorkflowJson)->TryGetStringField(TEXT("source"), Job->WorkflowSource);
			(*WorkflowJson)->TryGetStringField(TEXT("name"), Job->WorkflowName);
		}
		const TSharedPtr<FJsonObject>* InputsJson = nullptr;
		if (Root->TryGetObjectField(TEXT("inputs"), InputsJson) && InputsJson)
		{
			for (const TPair<FString, TSharedPtr<FJsonValue>>& Pair : (*InputsJson)->Values)
			{
				Job->Inputs.Add(Pair.Key, Pair.Value.IsValid() ? Pair.Value->AsString() : FString());
			}
		}
		const TSharedPtr<FJsonObject>* Form = nullptr;
		if (Root->TryGetObjectField(TEXT("studio_inputs"), Form) && Form)
		{
			for (const auto& Pair : (*Form)->Values)
			{
				if (Pair.Value && Pair.Value->Type == EJson::String) Job->StudioInputs.Add(FString(Pair.Key), Pair.Value->AsString());
			}
		}
		const TArray<TSharedPtr<FJsonValue>>* Bindings = nullptr;
		if (Root->TryGetArrayField(TEXT("bindings"), Bindings))
		{
			for (const auto& Item : *Bindings)
			{
				if (!Item || Item->Type != EJson::Object) continue;
				const auto Object = Item->AsObject();
				auto& Output = Job->OutputBindings.AddDefaulted_GetRef();
				Object->TryGetStringField(TEXT("node_id"), Output.NodeId);
				Object->TryGetStringField(TEXT("name"), Output.Name);
				Object->TryGetStringField(TEXT("role"), Output.Role);
				if (Object->TryGetStringField(TEXT("kind"), Value)) Output.Kind = EnumValue(Value, EComfyOutputKind::File);
				if (Object->TryGetStringField(TEXT("import_rule"), Value)) Output.ImportRule = EnumValue(Value, EComfyImportRule::Auto);
			}
		}
		const TArray<TSharedPtr<FJsonValue>>* OutputValues = nullptr;
		if (Root->TryGetArrayField(TEXT("outputs"), OutputValues))
		{
			for (const TSharedPtr<FJsonValue>& Item : *OutputValues)
			{
				const TSharedPtr<FJsonObject> Object = Item.IsValid() ? Item->AsObject() : nullptr;
				if (!Object.IsValid())
				{
					continue;
				}
				FComfyOutputFile& File = Job->Outputs.AddDefaulted_GetRef();
				Object->TryGetStringField(TEXT("name"), File.Name);
				Object->TryGetStringField(TEXT("node_id"), File.NodeId);
				Object->TryGetStringField(TEXT("role"), File.Role);
				Object->TryGetStringField(TEXT("file"), File.FileName);
				if (File.FileName.IsEmpty() || File.FileName != ComfyBackendShared::SafeFileName(File.FileName))
				{
					Job->Outputs.Pop();
					continue;
				}
				File.Kind = Object->TryGetStringField(TEXT("kind"), Value) ? EnumValue(Value, EComfyOutputKind::File) : ComfyTypes::KindFromFileName(File.FileName);
				File.ImportRule = Object->TryGetStringField(TEXT("import_rule"), Value) ? EnumValue(Value, EComfyImportRule::Auto) : EComfyImportRule::Auto;
				File.LocalPath = Directory / File.FileName;
				int64 Size = 0;
				if (Object->TryGetStringField(TEXT("downloaded_bytes"), Value) && LexTryParseString(Size, *Value) && Size > 0)
					Job->DownloadedSizes.Add(File.FileName, Size);
			}
		}
	}
	else
	{
		// A run from before records were kept: its outputs are all there is.
		// A damaged modern checkpoint must not turn partial downloads into a successful run.
		if (FPaths::FileExists(Directory / RecordFileName)) return nullptr;
		TArray<FString> Files;
		IFileManager::Get().FindFiles(Files, *(Directory / TEXT("*")), true, false);
		Files.Sort();
		for (const FString& FileName : Files)
		{
			if (FileName == RecordFileName || FileName == TEXT(".comfy-recoverable") || FileName.StartsWith(TEXT("job.json.pending-"))
				|| FileName == TEXT("result.json") || IsDerivedFile(FileName))
			{
				continue;
			}
			FComfyOutputFile& File = Job->Outputs.AddDefaulted_GetRef();
			File.Name = FPaths::GetBaseFilename(FileName);
			File.FileName = FileName;
			File.Kind = ComfyTypes::KindFromFileName(FileName);
			File.LocalPath = Directory / FileName;
		}
		if (Job->Outputs.Num() == 0)
		{
			Job->MarkAsGarbage();
			return nullptr;
		}
		Job->Title = TEXT("Earlier run");
		Job->State = EComfyJobState::Succeeded;
		// Job ids start with the local start time: 20261024-224906-c28635.
		int32 Year = 0, Month = 0, Day = 0, Hour = 0, Minute = 0, Second = 0;
		if (Job->JobId.Len() >= 15 && FCString::IsNumeric(*Job->JobId.Left(8)))
		{
			Year = FCString::Atoi(*Job->JobId.Mid(0, 4));
			Month = FCString::Atoi(*Job->JobId.Mid(4, 2));
			Day = FCString::Atoi(*Job->JobId.Mid(6, 2));
			Hour = FCString::Atoi(*Job->JobId.Mid(9, 2));
			Minute = FCString::Atoi(*Job->JobId.Mid(11, 2));
			Second = FCString::Atoi(*Job->JobId.Mid(13, 2));
		}
		const FDateTime Modified = IFileManager::Get().GetTimeStamp(*Job->Outputs[0].LocalPath);
		Job->FinishedAt = Modified;
		Job->CreatedAt = FDateTime::Validate(Year, Month, Day, Hour, Minute, Second, 0)
			? FDateTime(Year, Month, Day, Hour, Minute, Second) - (FDateTime::Now() - FDateTime::UtcNow())
			: Modified;
	}
	if (Job->Title.IsEmpty())
	{
		Job->Title = Job->WorkflowName.IsEmpty() ? TEXT("Run") : Job->WorkflowName;
	}
	if (!Job->IsFinished())
	{
		Job->State = EComfyJobState::Interrupted;
		Job->ErrorMessage = Job->CanResume()
			? TEXT("Tracking interrupted. Resume to check this request and collect missing files.")
			: TEXT("No recoverable request ID. Check the original backend before submitting again.");
	}
	return Job;
}
