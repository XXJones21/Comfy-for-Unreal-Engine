// Copyright Comfy Org. All Rights Reserved.

#include "ComfyToolset.h"
#include "ComfyEditorLibrary.h"
#include "ComfyReplacement.h"
#include "ComfyJob.h"
#include "ComfySettings.h"
#include "ComfySubsystem.h"
#include "ComfyWorkflow.h"
#include "Containers/Ticker.h"
#include "Dom/JsonObject.h"
#include "Dom/JsonValue.h"
#include "Kismet/KismetSystemLibrary.h"
#include "Materials/MaterialInstanceConstant.h"
#include "Policies/CondensedJsonPrintPolicy.h"
#include "Serialization/JsonReader.h"
#include "Serialization/JsonSerializer.h"
#include "Serialization/JsonWriter.h"
#include "UObject/StrongObjectPtr.h"

namespace ComfyToolsetPrivate
{
	static FString Write(const TSharedRef<FJsonObject>& Object)
	{
		FString Out;
		const TSharedRef<TJsonWriter<TCHAR, TCondensedJsonPrintPolicy<TCHAR>>> Writer = TJsonWriterFactory<TCHAR, TCondensedJsonPrintPolicy<TCHAR>>::Create(&Out);
		FJsonSerializer::Serialize(Object, Writer);
		return Out;
	}

	static FString Write(const TArray<TSharedPtr<FJsonValue>>& Array)
	{
		FString Out;
		const TSharedRef<TJsonWriter<TCHAR, TCondensedJsonPrintPolicy<TCHAR>>> Writer = TJsonWriterFactory<TCHAR, TCondensedJsonPrintPolicy<TCHAR>>::Create(&Out);
		FJsonSerializer::Serialize(Array, Writer);
		return Out;
	}

	static TSharedPtr<FJsonValue> Parse(const FString& Json)
	{
		TSharedPtr<FJsonValue> Value;
		const TSharedRef<TJsonReader<>> Reader = TJsonReaderFactory<>::Create(Json);
		FJsonSerializer::Deserialize(Reader, Value);
		return Value.IsValid() ? Value : MakeShared<FJsonValueString>(Json);
	}

	/** Report a tool error the way the toolset registry expects, and return an empty result. */
	static FString ToolError(const FString& Message)
	{
		UKismetSystemLibrary::RaiseScriptError(Message);
		return FString();
	}

	static UAsyncFunctionResultString* NewResult()
	{
		return NewObject<UAsyncFunctionResultString>();
	}

	static UAsyncFunctionResultString* ErrorResult(const FString& Message)
	{
		UAsyncFunctionResultString* Result = NewResult();
		Result->SetError(Message);
		return Result;
	}

	static FName BackendName(const FString& Backend)
	{
		return Backend.IsEmpty() ? NAME_None : FName(*Backend);
	}

	static UComfySubsystem* Comfy()
	{
		return UComfySubsystem::Get();
	}

	static UComfyJob* FindJob(const FString& JobId, FString& OutError)
	{
		UComfyJob* Job = Comfy() ? Comfy()->FindJob(JobId) : nullptr;
		if (!Job)
		{
			OutError = FString::Printf(TEXT("No job with id \"%s\" in this editor session. ListJobs shows the current ones."), *JobId);
		}
		return Job;
	}

	static bool CreditsAllowed(FName Backend, const UComfyWorkflow* Workflow, bool bAllow, bool bAlwaysSpends, FString& OutError)
	{
		const bool bSpends = bAlwaysSpends || Comfy()->SpendsCredits(Backend, Workflow);
		if (bSpends && !bAllow && GetDefault<UComfySettings>()->bAgentsMustConfirmCreditSpend)
		{
			OutError = TEXT("This run spends Comfy credits. Ask the user first, then call again with bAllowCreditSpend set to true.");
			return false;
		}
		return true;
	}

	static TSharedRef<FJsonObject> WorkflowJson(const UComfyWorkflow* Workflow, bool bDetailed)
	{
		TSharedRef<FJsonObject> Object = MakeShared<FJsonObject>();
		Object->SetStringField(TEXT("name"), Workflow->GetName());
		Object->SetStringField(TEXT("path"), Workflow->HasAnyFlags(RF_Transient) ? FString(TEXT("(built-in)")) : Workflow->GetPathName());
		Object->SetStringField(TEXT("display_name"), Workflow->GetDisplayNameString());
		Object->SetStringField(TEXT("category"), ComfyTypes::NormalizeCategory(Workflow->Category));
		Object->SetStringField(TEXT("group"), Workflow->Group);
		Object->SetStringField(TEXT("description"), Workflow->Description.ToString());
		Object->SetBoolField(TEXT("uses_credits"), Workflow->bUsesPartnerNodes);

		TArray<TSharedPtr<FJsonValue>> Outputs;
		for (const FComfyWorkflowOutput& Output : Workflow->Outputs)
		{
			TSharedRef<FJsonObject> Entry = MakeShared<FJsonObject>();
			Entry->SetStringField(TEXT("name"), Output.Name);
			Entry->SetStringField(TEXT("kind"), StaticEnum<EComfyOutputKind>()->GetNameStringByValue(int64(Output.Kind)));
			if (!Output.Slot.IsEmpty())
			{
				Entry->SetStringField(TEXT("slot"), Output.Slot);
			}
			Outputs.Add(MakeShared<FJsonValueObject>(Entry));
		}
		Object->SetArrayField(TEXT("outputs"), Outputs);

		if (bDetailed)
		{
			const TSharedPtr<FJsonValue> Schema = Parse(Workflow->GetInputSchemaJson());
			const TSharedPtr<FJsonObject> SchemaObject = Schema->Type == EJson::Object ? Schema->AsObject() : nullptr;
			const TSharedPtr<FJsonObject>* Properties = nullptr;
			if (SchemaObject.IsValid() && SchemaObject->TryGetObjectField(TEXT("properties"), Properties) && Properties)
			{
				// Model files depend on the backend, so list what the active one has and the pick it would make.
				for (const FComfyWorkflowInput& Input : Workflow->Inputs)
				{
					const TSharedPtr<FJsonObject>* Prop = nullptr;
					if (Input.Type != EComfyInputType::Model || !(*Properties)->TryGetObjectField(Input.Name, Prop) || !Prop)
					{
						continue;
					}
					TArray<TSharedPtr<FJsonValue>> Enum;
					for (const FString& Option : Comfy()->GetInputOptions(NAME_None, Workflow, Input.Name))
					{
						Enum.Add(MakeShared<FJsonValueString>(Option));
					}
					if (Enum.Num() > 0)
					{
						(*Prop)->SetArrayField(TEXT("enum"), Enum);
					}
					(*Prop)->SetStringField(TEXT("default"), Comfy()->GetDefaultInputValue(NAME_None, Workflow, Input.Name));
				}
			}
			Object->SetField(TEXT("input_schema"), Schema);
			TArray<TSharedPtr<FJsonValue>> Missing;
			for (const FString& Node : Comfy()->GetMissingNodeClasses(NAME_None, Workflow))
			{
				Missing.Add(MakeShared<FJsonValueString>(Node));
			}
			Object->SetArrayField(TEXT("missing_nodes"), Missing);
			Object->SetBoolField(TEXT("uses_credits"), Comfy()->SpendsCredits(NAME_None, Workflow));
		}
		else
		{
			TArray<TSharedPtr<FJsonValue>> Inputs;
			for (const FString& Name : Workflow->GetInputNames())
			{
				Inputs.Add(MakeShared<FJsonValueString>(Name));
			}
			Object->SetArrayField(TEXT("inputs"), Inputs);
		}
		return Object;
	}

	static TSharedRef<FJsonObject> MaterialJson(UMaterialInstanceConstant* Material, int32 Assigned)
	{
		TSharedRef<FJsonObject> Object = MakeShared<FJsonObject>();
		Object->SetStringField(TEXT("material"), Material ? Material->GetPathName() : FString());
		UTexture* BaseColor = nullptr;
		UTexture* Normal = nullptr;
		if (Material)
		{
			Material->GetTextureParameterValue(FMaterialParameterInfo(TEXT("BaseColor")), BaseColor);
			Material->GetTextureParameterValue(FMaterialParameterInfo(TEXT("Normal")), Normal);
		}
		Object->SetStringField(TEXT("base_color"), BaseColor ? BaseColor->GetPathName() : FString());
		Object->SetStringField(TEXT("normal"), Normal ? Normal->GetPathName() : FString());
		Object->SetNumberField(TEXT("assigned_components"), Assigned);
		return Object;
	}

	/** Run Callback once when the job finishes or the timeout passes, whichever is first. */
	static void OnJobDone(UComfyJob* Job, float TimeoutSeconds, TFunction<void(UComfyJob*, bool /*bTimedOut*/)> Callback)
	{
		struct FState
		{
			bool bDone = false;
			FDelegateHandle FinishHandle;
			FTSTicker::FDelegateHandle TickerHandle;
		};
		TSharedRef<FState> State = MakeShared<FState>();
		TWeakObjectPtr<UComfyJob> WeakJob = Job;

		State->FinishHandle = Job->OnFinishedNative.AddLambda([State, Callback](UComfyJob* Finished)
		{
			if (!State->bDone)
			{
				State->bDone = true;
				FTSTicker::GetCoreTicker().RemoveTicker(State->TickerHandle);
				Callback(Finished, false);
			}
		});
		State->TickerHandle = FTSTicker::GetCoreTicker().AddTicker(FTickerDelegate::CreateLambda([State, WeakJob, Callback](float)
		{
			if (!State->bDone)
			{
				State->bDone = true;
				if (WeakJob.IsValid())
				{
					WeakJob->OnFinishedNative.Remove(State->FinishHandle);
				}
				Callback(WeakJob.Get(), true);
			}
			return false;
		}), TimeoutSeconds);
	}
}

using namespace ComfyToolsetPrivate;

FString UComfyToolset::ListBackends()
{
	UComfySubsystem* Subsystem = Comfy();
	if (!Subsystem)
	{
		return ToolError(TEXT("The Comfy subsystem isn't running."));
	}
	TArray<TSharedPtr<FJsonValue>> Backends;
	for (const FName Name : Subsystem->GetBackendNames())
	{
		FComfyBackendProfile Profile;
		TSharedRef<FJsonObject> Entry = MakeShared<FJsonObject>();
		Entry->SetStringField(TEXT("name"), Name.ToString());
		const bool bValid = !Name.IsNone() && Subsystem->GetBackendProfile(Name, Profile);
		Entry->SetBoolField(TEXT("configured"), bValid);
		if (!bValid)
		{
			Entry->SetStringField(TEXT("summary"), TEXT("Check the profile and give it a unique name in Project Settings."));
			Backends.Add(MakeShared<FJsonValueObject>(Entry));
			continue;
		}
		const FComfyBackendStatus Status = Subsystem->GetLastStatus(Name);
		Entry->SetStringField(TEXT("kind"), StaticEnum<EComfyBackendKind>()->GetNameStringByValue(int64(Profile.Kind)));
		Entry->SetStringField(TEXT("url"), Profile.BaseUrl);
		Entry->SetBoolField(TEXT("reachable"), Status.bReachable);
		Entry->SetStringField(TEXT("billing_source"), Subsystem->GetBillingIdentity(Name).ToString());
		Entry->SetStringField(TEXT("summary"), Status.Summary.IsEmpty() ? FString(TEXT("not checked yet")) : Status.Summary);
		Entry->SetBoolField(TEXT("spends_credits"), Profile.Kind != EComfyBackendKind::Local);
		Backends.Add(MakeShared<FJsonValueObject>(Entry));
	}
	TSharedRef<FJsonObject> Result = MakeShared<FJsonObject>();
	Result->SetStringField(TEXT("active"), Subsystem->GetActiveBackend().ToString());
	Result->SetArrayField(TEXT("backends"), Backends);
	return Write(Result);
}

UAsyncFunctionResultString* UComfyToolset::CheckBackend(const FString& Backend)
{
	UComfySubsystem* Subsystem = Comfy();
	if (!Subsystem)
	{
		return ErrorResult(TEXT("The Comfy subsystem isn't running."));
	}
	const FName Name = Backend.IsEmpty() ? Subsystem->GetActiveBackend() : FName(*Backend);
	FComfyBackendProfile Profile;
	if (!Subsystem->GetBackendProfile(Name, Profile))
	{
		return ErrorResult(FString::Printf(TEXT("No backend named \"%s\". ListBackends shows the configured ones."), *Backend));
	}

	TStrongObjectPtr<UAsyncFunctionResultString> Result(NewResult());
	TSharedRef<FDelegateHandle> Handle = MakeShared<FDelegateHandle>();
	*Handle = Subsystem->OnBackendStatus.AddLambda([Result, Name, Handle](const FComfyBackendStatus& Status)
	{
		if (Status.Backend != Name)
		{
			return;
		}
		TSharedRef<FJsonObject> Object = MakeShared<FJsonObject>();
		Object->SetStringField(TEXT("name"), Name.ToString());
		Object->SetBoolField(TEXT("reachable"), Status.bReachable);
		Object->SetStringField(TEXT("summary"), Status.Summary);
		Result->SetValue(Write(Object));
		if (UComfySubsystem* Current = UComfySubsystem::Get())
		{
			Current->OnBackendStatus.Remove(*Handle);
		}
	});
	Subsystem->ProbeBackend(Name, FComfyBackendStatusDelegate());
	return Result.Get();
}

FString UComfyToolset::SetActiveBackend(const FString& Backend)
{
	FComfyBackendProfile Profile;
	if (!Comfy() || !Comfy()->GetBackendProfile(FName(*Backend), Profile))
	{
		return ToolError(FString::Printf(TEXT("No backend named \"%s\"."), *Backend));
	}
	Comfy()->SetActiveBackend(FName(*Backend), true);
	return ListBackends();
}

FString UComfyToolset::ListWorkflows(const FString& CategoryFilter)
{
	TArray<TSharedPtr<FJsonValue>> Items;
	for (const UComfyWorkflow* Workflow : UComfyEditorLibrary::GetAllWorkflows())
	{
		if (CategoryFilter.IsEmpty() || ComfyTypes::NormalizeCategory(Workflow->Category).Equals(ComfyTypes::NormalizeCategory(CategoryFilter), ESearchCase::IgnoreCase))
		{
			Items.Add(MakeShared<FJsonValueObject>(WorkflowJson(Workflow, false)));
		}
	}
	return Write(Items);
}

FString UComfyToolset::DescribeWorkflow(const FString& Workflow)
{
	const UComfyWorkflow* Found = UComfyEditorLibrary::FindWorkflow(Workflow);
	if (!Found)
	{
		return ToolError(FString::Printf(TEXT("No workflow named \"%s\". ListWorkflows shows what's available."), *Workflow));
	}
	return Write(WorkflowJson(Found, true));
}

FString UComfyToolset::RunWorkflow(const FString& Workflow, const TMap<FString, FString>& Inputs, const FString& Backend, bool bAllowCreditSpend)
{
	UComfyWorkflow* Found = UComfyEditorLibrary::FindWorkflow(Workflow);
	if (!Found)
	{
		return ToolError(FString::Printf(TEXT("No workflow named \"%s\". ListWorkflows shows what's available."), *Workflow));
	}
	for (const TPair<FString, FString>& Pair : Inputs)
	{
		FComfyWorkflowInput Input;
		if (!Found->FindInput(Pair.Key, Input))
		{
			return ToolError(FString::Printf(TEXT("Workflow %s has no input \"%s\". Its inputs are: %s."), *Found->GetName(), *Pair.Key, *FString::Join(Found->GetInputNames(), TEXT(", "))));
		}
	}
	FString CreditError;
	if (!CreditsAllowed(BackendName(Backend), Found, bAllowCreditSpend, false, CreditError))
	{
		return ToolError(CreditError);
	}
	UComfyJob* Job = Comfy()->RunWorkflowChecked(Found, Inputs, BackendName(Backend), bAllowCreditSpend || !GetDefault<UComfySettings>()->bAgentsMustConfirmCreditSpend);
	return Job ? Job->ToJson() : ToolError(TEXT("The job couldn't start. See the Output Log."));
}

UAsyncFunctionResultString* UComfyToolset::WaitForJob(const FString& JobId, int32 TimeoutSeconds)
{
	FString Message;
	UComfyJob* Job = FindJob(JobId, Message);
	if (!Job)
	{
		return ErrorResult(Message);
	}
	UAsyncFunctionResultString* Result = NewResult();
	if (Job->IsFinished())
	{
		Result->SetValue(Job->ToJson());
		return Result;
	}
	TStrongObjectPtr<UAsyncFunctionResultString> Held(Result);
	OnJobDone(Job, float(FMath::Clamp(TimeoutSeconds, 1, 600)), [Held](UComfyJob* Done, bool)
	{
		Held->SetValue(Done ? Done->ToJson() : FString(TEXT("{\"error\":\"The job is gone.\"}")));
	});
	return Result;
}

FString UComfyToolset::GetJob(const FString& JobId)
{
	FString Message;
	const UComfyJob* Job = FindJob(JobId, Message);
	return Job ? Job->ToJson() : ToolError(Message);
}

FString UComfyToolset::ListJobs()
{
	TArray<TSharedPtr<FJsonValue>> Items;
	if (Comfy())
	{
		TArray<UComfyJob*> Jobs = Comfy()->GetJobs();
		for (int32 Index = Jobs.Num() - 1; Index >= 0; --Index)
		{
			Items.Add(Parse(Jobs[Index]->ToJson()));
		}
	}
	return Write(Items);
}

FString UComfyToolset::CancelJob(const FString& JobId)
{
	FString Message;
	UComfyJob* Job = FindJob(JobId, Message);
	if (!Job)
	{
		return ToolError(Message);
	}
	Job->Cancel();
	return Job->ToJson();
}

FString UComfyToolset::ImportJobOutputs(const FString& JobId, const FString& DestinationPath)
{
	FString Message;
	UComfyJob* Job = FindJob(JobId, Message);
	if (!Job)
	{
		return ToolError(Message);
	}
	if (!Job->Succeeded())
	{
		return ToolError(FString::Printf(TEXT("Job %s is %s, not succeeded."), *JobId, *Job->GetStateText()));
	}
	TArray<TSharedPtr<FJsonValue>> Assets;
	for (const UObject* Asset : UComfyEditorLibrary::ImportJobOutputs(Job, DestinationPath, true))
	{
		TSharedRef<FJsonObject> Entry = MakeShared<FJsonObject>();
		Entry->SetStringField(TEXT("path"), Asset->GetPathName());
		Entry->SetStringField(TEXT("class"), Asset->GetClass()->GetName());
		Assets.Add(MakeShared<FJsonValueObject>(Entry));
	}
	TSharedRef<FJsonObject> Result = MakeShared<FJsonObject>();
	Result->SetArrayField(TEXT("assets"), Assets);
	return Write(Result);
}

FString UComfyToolset::CreateMaterialFromJob(const FString& JobId, const FString& DestinationPath, const FString& MaterialName, bool bAssignToSelection)
{
	FString Message;
	UComfyJob* Job = FindJob(JobId, Message);
	if (!Job)
	{
		return ToolError(Message);
	}
	FComfyMaterialOptions Options;
	const FComfyReplacement Targets = bAssignToSelection ? FComfyReplacement::Capture() : FComfyReplacement();
	UMaterialInstanceConstant* Material = UComfyEditorLibrary::CreateMaterialFromJob(Job, DestinationPath, MaterialName, Options);
	if (!Material)
	{
		return ToolError(FString::Printf(TEXT("Couldn't build a material from job %s. It needs to have succeeded with an image output."), *JobId));
	}
	const auto Assignment = bAssignToSelection ? Targets.Apply(Material) : FComfyReplacement::FResult();
	const auto Object = MaterialJson(Material, Assignment.Components);
	if (bAssignToSelection) Object->SetStringField(TEXT("assignment"), Assignment.Message.ToString());
	return Write(Object);
}

UAsyncFunctionResultString* UComfyToolset::GenerateMaterial(const FString& Prompt, const FString& Workflow, bool bAssignToSelection, bool bAllowCreditSpend)
{
	UComfyWorkflow* Found = nullptr;
	if (Workflow.IsEmpty())
	{
		for (UComfyWorkflow* Candidate : UComfyEditorLibrary::GetAllWorkflows())
		{
			if (ComfyTypes::NormalizeCategory(Candidate->Category).Equals(TEXT("Texture"), ESearchCase::IgnoreCase))
			{
				Found = Candidate;
				break;
			}
		}
	}
	else
	{
		Found = UComfyEditorLibrary::FindWorkflow(Workflow);
	}
	if (!Found)
	{
		return ErrorResult(TEXT("No texture workflow found. Pass one from ListWorkflows."));
	}
	FComfyWorkflowInput PromptInput;
	if (!Found->FindInput(TEXT("prompt"), PromptInput))
	{
		return ErrorResult(FString::Printf(TEXT("Workflow %s has no \"prompt\" input."), *Found->GetName()));
	}
	FString CreditError;
	if (!CreditsAllowed(NAME_None, Found, bAllowCreditSpend, false, CreditError))
	{
		return ErrorResult(CreditError);
	}

	// The editor selection and the default folder can both change before this job completes.
	const FComfyReplacement Targets = bAssignToSelection ? FComfyReplacement::Capture() : FComfyReplacement();
	const FString Destination = GetDefault<UComfySettings>()->DefaultImportFolder;
	if (Destination.IsEmpty()) return ErrorResult(TEXT("Choose a Comfy import folder in Project Settings first."));
	UComfyJob* Job = Comfy()->RunWorkflowChecked(Found, { { TEXT("prompt"), Prompt } }, NAME_None, bAllowCreditSpend || !GetDefault<UComfySettings>()->bAgentsMustConfirmCreditSpend);
	if (!Job)
	{
		return ErrorResult(TEXT("The job couldn't start. See the Output Log."));
	}

	Job->StudioInputs.Add(TEXT("import_destination"), Destination);
	if (Job->IsFinished()) Job->SaveRecord();
	UAsyncFunctionResultString* Result = NewResult();
	TStrongObjectPtr<UAsyncFunctionResultString> Held(Result);
	const float Timeout = GetDefault<UComfySettings>()->JobTimeoutMinutes * 60.f;
	auto Finish = [Held, Prompt, bAssignToSelection, Targets, Destination, Attempt = Job->RecoveryAttempt](UComfyJob* Done, bool bTimedOut)
	{
		if (Done && Done->RecoveryAttempt != Attempt)
		{
			Held->SetError(TEXT("Job tracking changed. Use CreateMaterialFromJob after recovery to review the current selection."));
			return;
		}
		if (!Done || bTimedOut || !Done->Succeeded())
		{
			Held->SetError(Done ? FString::Printf(TEXT("The texture job %s %s: %s"), *Done->JobId, bTimedOut ? TEXT("timed out") : TEXT("failed"), *Done->ErrorMessage) : FString(TEXT("The job is gone.")));
			return;
		}
		FComfyMaterialOptions Options;
		UMaterialInstanceConstant* Material = UComfyEditorLibrary::CreateMaterialFromJob(Done, Destination, Prompt, Options);
		if (!Material)
		{
			Held->SetError(TEXT("The job finished but building the material failed. See the Output Log."));
			return;
		}
		if (Done->RecoveryAttempt != Attempt || !Done->Succeeded())
		{
			Held->SetError(TEXT("The job changed during import. Material kept without assigning it to the level."));
			return;
		}
		const auto Assignment = bAssignToSelection ? Targets.Apply(Material) : FComfyReplacement::FResult();
		TSharedRef<FJsonObject> Object = MaterialJson(Material, Assignment.Components);
		if (bAssignToSelection) Object->SetStringField(TEXT("assignment"), Assignment.Message.ToString());
		Object->SetStringField(TEXT("job"), Done->JobId);
		Held->SetValue(Write(Object));
	};
	if (Job->IsFinished())
	{
		Finish(Job, false);
	}
	else
	{
		OnJobDone(Job, Timeout, Finish);
	}
	return Result;
}

FString UComfyToolset::ImportWorkflow(const FString& FilePath, const FString& DestinationPath)
{
	FString Message;
	const UComfyWorkflow* Workflow = UComfyEditorLibrary::ImportWorkflowFromFile(FilePath, DestinationPath, Message);
	return Workflow ? Write(WorkflowJson(Workflow, true)) : ToolError(Message);
}

UAsyncFunctionResultString* UComfyToolset::ListRouterModels(const FString& Cursor, const FString& Backend)
{
	UAsyncFunctionResultString* Result = NewResult();
	TStrongObjectPtr<UAsyncFunctionResultString> Held(Result);
	Comfy()->ListRouterModelsNative(Cursor, [Held](bool bOk, const FString& Text) { bOk ? Held->SetValue(Text) : Held->SetError(Text); }, BackendName(Backend));
	return Result;
}

UAsyncFunctionResultString* UComfyToolset::DescribeRouterModel(const FString& ModelId, const FString& Backend)
{
	UAsyncFunctionResultString* Result = NewResult();
	TStrongObjectPtr<UAsyncFunctionResultString> Held(Result);
	Comfy()->GetRouterModelSchemaNative(ModelId, [Held](bool bOk, const FString& Text) { bOk ? Held->SetValue(Text) : Held->SetError(Text); }, BackendName(Backend));
	return Result;
}

FString UComfyToolset::ResumeJob(const FString& JobId)
{
	FString Error;
	auto* Job = FindJob(JobId, Error);
	return Job && Comfy()->ResumeJob(Job, Error) ? Job->ToJson() : ToolError(Error);
}

FString UComfyToolset::DetachJob(const FString& JobId)
{
	FString Error;
	auto* Job = FindJob(JobId, Error);
	return Job && Comfy()->DetachJob(Job, Error) ? Job->ToJson() : ToolError(Error);
}

FString UComfyToolset::GetCreditReport()
{
	return Comfy() ? Comfy()->GetCreditReport(false) : ToolError(TEXT("Comfy is unavailable."));
}

UAsyncFunctionResultString* UComfyToolset::EstimateRouterModel(const FString& ModelId, const FString& RequestJson,
	const FString& Backend, int32 Count)
{
	auto* Result = NewResult();
	FComfyBackendProfile Profile;
	if (!Comfy() || Count < 1 || Count > 10000 || !Comfy()->FindRouterProfile(BackendName(Backend), Profile))
	{
		Result->SetError(TEXT("Choose a Router profile and a count of 1 to 10000."));
		return Result;
	}
	TStrongObjectPtr<UAsyncFunctionResultString> Held(Result);
	Comfy()->QuoteRouterModelNative(ModelId, RequestJson, [Held, Name = Profile.Name, Count](bool bOk, const FComfyCreditQuote& Quote, const FString& Error)
	{
		if (!bOk || !Comfy()) { Held->SetError(Error); return; }
		FString Reason;
		auto Entry = MakeShared<FJsonObject>();
		Entry->SetField(TEXT("estimate"), Parse(Quote.ToJson(Count)));
		Entry->SetStringField(TEXT("backend"), Name.ToString());
		Entry->SetStringField(TEXT("billing_source"), Comfy()->GetBillingIdentity(Name).ToString());
		Entry->SetBoolField(TEXT("within_budget"), Comfy()->CheckRouterBudget(Quote, Count, Reason));
		if (!Reason.IsEmpty()) Entry->SetStringField(TEXT("budget_message"), Reason);
		Held->SetValue(Write(Entry));
	}, Profile.Name);
	return Result;
}

FString UComfyToolset::RunRouterModel(const FString& ModelId, const FString& RequestJson, bool bAllowCreditSpend, const FString& Backend)
{
	FComfyBackendProfile Profile;
	if (!Comfy() || !Comfy()->FindRouterProfile(BackendName(Backend), Profile)) return ToolError(TEXT("Select or explicitly name a Router profile from ListBackends."));
	FString CreditError;
	if (!CreditsAllowed(Profile.Name, nullptr, bAllowCreditSpend, true, CreditError))
	{
		return ToolError(CreditError);
	}
	UComfyJob* Job = Comfy()->RunRouterModel(ModelId, RequestJson, Profile.Name);
	return Job ? Job->ToJson() : ToolError(TEXT("The Router call couldn't start. See the Output Log."));
}

FString UComfyToolset::OpenStudio(const FString& View)
{
	TSharedRef<FJsonObject> Result = MakeShared<FJsonObject>();
	Result->SetBoolField(TEXT("opened"), UComfyEditorLibrary::OpenStudio(View));
	return Write(Result);
}
