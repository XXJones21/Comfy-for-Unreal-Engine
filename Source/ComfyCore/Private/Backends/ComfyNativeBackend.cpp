// Copyright Comfy Org. All Rights Reserved.

#include "ComfyBackend.h"
#include "ComfyCoreModule.h"
#include "ComfyJob.h"
#include "ComfyWorkflow.h"
#include "Dom/JsonObject.h"
#include "Dom/JsonValue.h"
#include "Serialization/JsonReader.h"
#include "Serialization/JsonSerializer.h"
#include "WebSocketsModule.h"
#include "IWebSocket.h"
#include "Misc/FileHelper.h"
#include "Misc/Guid.h"
#include "Misc/Paths.h"

namespace ComfyBackendShared
{
	TArray<FComfyOutputFile> CollectOutputs(UComfyJob* Job, const TSharedPtr<FJsonObject>& NodeOutputs)
	{
		TArray<FComfyOutputFile> Saved;
		TArray<FComfyOutputFile> Previews;
		if (!NodeOutputs) return Saved;
		for (const auto& NodePair : NodeOutputs->Values)
		{
			const TSharedPtr<FJsonObject> NodeObject = NodePair.Value && NodePair.Value->Type == EJson::Object ? NodePair.Value->AsObject() : nullptr;
			if (!NodeObject.IsValid())
			{
				continue;
			}
			const FString NodeId(NodePair.Key);
			const FComfyWorkflowOutput* Manifest = Job->Workflow ? Job->Workflow->FindOutputForNode(NodeId) : nullptr;
			for (const auto& Field : NodeObject->Values)
			{
				if (!Field.Value || Field.Value->Type != EJson::Array)
				{
					continue;
				}
				for (const TSharedPtr<FJsonValue>& Item : Field.Value->AsArray())
				{
					if (Item && Item->Type == EJson::String && FString(Field.Key) == TEXT("text"))
					{
						FComfyOutputFile& Text = Saved.AddDefaulted_GetRef();
						Text.NodeId = NodeId;
						Text.FileName = (Manifest ? Manifest->Name : NodeId) + TEXT(".txt");
						Text.Kind = EComfyOutputKind::Text;
						Text.InlineText = Item->AsString();
						continue;
					}
					if (!Item || Item->Type != EJson::Object) continue;
					const TSharedPtr<FJsonObject> FileObject = Item->AsObject();
					FString FileName;
					if (!FileObject || !FileObject->HasTypedField<EJson::String>(TEXT("filename"))
						|| !FileObject->TryGetStringField(TEXT("filename"), FileName) || FileName.IsEmpty())
					{
						continue;
					}
					FComfyOutputFile File;
					File.NodeId = NodeId;
					File.FileName = FileName;
					File.RemoteRef = FileName;
					FileObject->TryGetStringField(TEXT("subfolder"), File.RemoteSubfolder);
					FileObject->TryGetStringField(TEXT("type"), File.RemoteType);
					(File.RemoteType == TEXT("temp") && !Manifest ? Previews : Saved).Add(MoveTemp(File));
				}
			}
		}
		if (Saved.IsEmpty()) Saved = MoveTemp(Previews);
		BindOutputs(Job, Saved);
		return Saved;
	}
}

FComfyNativeBackend::FComfyNativeBackend(const FComfyBackendProfile& InProfile, const FString& InApiKey)
	: IComfyBackend(InProfile, InApiKey)
	, ClientId(FGuid::NewGuid().ToString(EGuidFormats::DigitsWithHyphensLower))
{
}

FComfyNativeBackend::~FComfyNativeBackend()
{
	if (Socket.IsValid())
	{
		Socket->OnMessage().Clear();
		Socket->Close();
	}
}

void FComfyNativeBackend::Probe(TFunction<void(const FComfyBackendStatus&)> Callback)
{
	const FName Name = Profile.Name;
	const FString Base = Profile.BaseUrl;
	ComfyHttp::Send(TEXT("GET"), Base + TEXT("/system_stats"), {}, [Name, Base, Callback](const ComfyHttp::FResponse& Stats)
	{
		FComfyBackendStatus Status;
		Status.Backend = Name;
		if (!Stats.IsOk() || !Stats.Json.IsValid())
		{
			Status.Summary = Stats.Describe(FString::Printf(TEXT("ComfyUI at %s"), *Base));
			Callback(Status);
			return;
		}
		Status.bReachable = true;
		FString Version = TEXT("ComfyUI");
		const TSharedPtr<FJsonObject>* System = nullptr;
		if (Stats.Json->TryGetObjectField(TEXT("system"), System) && System)
		{
			FString V;
			if ((*System)->TryGetStringField(TEXT("comfyui_version"), V))
			{
				Version = FString::Printf(TEXT("ComfyUI %s"), *V);
			}
		}
		FString Device;
		const TArray<TSharedPtr<FJsonValue>>* Devices = nullptr;
		if (Stats.Json->TryGetArrayField(TEXT("devices"), Devices) && Devices && Devices->Num() > 0)
		{
			const TSharedPtr<FJsonObject> First = (*Devices)[0]->AsObject();
			if (First.IsValid())
			{
				FString DeviceName = First->GetStringField(TEXT("name"));
				int32 Colon = INDEX_NONE;
				if (DeviceName.FindChar(TEXT(':'), Colon))
				{
					DeviceName = DeviceName.Mid(Colon + 1).TrimStartAndEnd();
				}
				const double FreeGB = First->GetNumberField(TEXT("vram_free")) / (1024.0 * 1024.0 * 1024.0);
				Device = FString::Printf(TEXT(", %s, %.1f GB VRAM free"), *DeviceName, FreeGB);
			}
		}
		Status.Summary = Version + Device;

		// Node classes, for checking a workflow before submitting it.
		ComfyHttp::Send(TEXT("GET"), Base + TEXT("/object_info"), {}, [Status, Callback](const ComfyHttp::FResponse& Info) mutable
		{
			if (Info.IsOk() && Info.Json.IsValid())
			{
				ComfyBackendShared::ReadCatalog(Info.Json, Status);
				Status.Summary += FString::Printf(TEXT(", %d node types"), Status.NodeClasses.Num());
			}
			Callback(Status);
		}, 120.f);
	}, 10.f);
}

void FComfyNativeBackend::UploadFile(const FString& LocalPath, FUploadCallback Callback)
{
	TArray<uint8> Bytes;
	if (!FFileHelper::LoadFileToArray(Bytes, *LocalPath))
	{
		Callback(false, nullptr, FString::Printf(TEXT("Couldn't read %s."), *LocalPath));
		return;
	}
	const FString FileName = FPaths::GetCleanFilename(LocalPath);
	// /upload/image stores any file in ComfyUI's input folder; the frontend uses it for audio too.
	// Let ComfyUI disambiguate same-named inputs, including files from concurrent runs.
	TArray<ComfyHttp::FMultipartField> Fields = { { TEXT("type"), TEXT("input") }, { TEXT("overwrite"), TEXT("false") }, { TEXT("subfolder"), TEXT("unreal") } };
	ComfyHttp::SendMultipart(Profile.BaseUrl + TEXT("/upload/image"), {}, Fields, TEXT("image"), FileName, ComfyTypes::ContentTypeFromFileName(FileName), Bytes,
		[FileName, Callback](const ComfyHttp::FResponse& Response)
	{
		if (!Response.IsOk() || !Response.Json.IsValid())
		{
			Callback(false, nullptr, Response.Describe(FString::Printf(TEXT("Uploading %s"), *FileName)));
			return;
		}
		FString Name, Subfolder;
		if (!Response.Json->HasTypedField<EJson::String>(TEXT("name")) || !Response.Json->TryGetStringField(TEXT("name"), Name) || Name.IsEmpty())
		{
			Callback(false, nullptr, TEXT("ComfyUI returned no uploaded file name."));
			return;
		}
		Response.Json->TryGetStringField(TEXT("subfolder"), Subfolder);
		const FString GraphName = Subfolder.IsEmpty() ? Name : Subfolder + TEXT("/") + Name;
		Callback(true, MakeShared<FJsonValueString>(GraphName), FString());
	});
}

void FComfyNativeBackend::EnsureSocket()
{
	if (Socket.IsValid() && Socket->IsConnected())
	{
		return;
	}
	FString WsUrl = Profile.BaseUrl;
	WsUrl.ReplaceInline(TEXT("https://"), TEXT("wss://"));
	WsUrl.ReplaceInline(TEXT("http://"), TEXT("ws://"));
	WsUrl += FString::Printf(TEXT("/ws?clientId=%s"), *ClientId);

	Socket = FWebSocketsModule::Get().CreateWebSocket(WsUrl, TEXT(""));
	TWeakPtr<IComfyBackend> WeakThis = AsShared();
	Socket->OnMessage().AddLambda([WeakThis](const FString& Message)
	{
		if (TSharedPtr<IComfyBackend> Pinned = WeakThis.Pin())
		{
			StaticCastSharedPtr<FComfyNativeBackend>(Pinned)->HandleSocketMessage(Message);
		}
	});
	Socket->OnConnectionError().AddLambda([WsUrl](const FString& Error)
	{
		// Progress falls back to polling /history; nothing else depends on the socket.
		UE_LOG(LogComfy, Verbose, TEXT("ComfyUI websocket %s unavailable: %s"), *WsUrl, *Error);
	});
	Socket->Connect();
}

void FComfyNativeBackend::HandleSocketMessage(const FString& Message)
{
	TSharedPtr<FJsonObject> Root;
	const TSharedRef<TJsonReader<>> Reader = TJsonReaderFactory<>::Create(Message);
	if (!FJsonSerializer::Deserialize(Reader, Root) || !Root.IsValid())
	{
		return;
	}
	FString Type;
	const TSharedPtr<FJsonObject>* Data = nullptr;
	if (!Root->TryGetStringField(TEXT("type"), Type) || !Root->TryGetObjectField(TEXT("data"), Data) || !Data)
	{
		return;
	}
	FString PromptId;
	(*Data)->TryGetStringField(TEXT("prompt_id"), PromptId);
	const TWeakObjectPtr<UComfyJob>* WeakJob = JobsByPromptId.Find(PromptId);
	UComfyJob* Job = WeakJob ? WeakJob->Get() : nullptr;
	if (!Job || Job->IsFinished())
	{
		return;
	}

	FComfyProgress Progress = Job->Progress;
	if (Type == TEXT("execution_start"))
	{
		Job->SetState(EComfyJobState::Running);
		Progress.QueuePosition = 0;
		Progress.Message = TEXT("Started");
	}
	else if (Type == TEXT("executing"))
	{
		FString Node;
		if ((*Data)->TryGetStringField(TEXT("node"), Node))
		{
			Job->SetState(EComfyJobState::Running);
			Progress.CurrentNode = Node;
			Progress.Message = FString::Printf(TEXT("Node %s"), *Node);
		}
	}
	else if (Type == TEXT("progress"))
	{
		double Value, Max;
		if (!(*Data)->TryGetNumberField(TEXT("value"), Value) || !(*Data)->TryGetNumberField(TEXT("max"), Max)) return;
		FString Node;
		(*Data)->TryGetStringField(TEXT("node"), Node);
		Progress.Fraction = Max > 0 ? FMath::Clamp(float(Value / Max), 0.f, 1.f) : -1.f;
		Progress.CurrentNode = Node;
		Progress.Message = FString::Printf(TEXT("Node %s: %d/%d"), *Node, int32(Value), int32(Max));
		Job->SetState(EComfyJobState::Running);
	}
	else
	{
		return;
	}
	Job->SetProgress(Progress);
}

void FComfyNativeBackend::Submit(UComfyJob* Job, const TSharedRef<FJsonObject>& Graph, FResultCallback Callback)
{
	if (Job->IsFinished()) return;
	EnsureSocket();
	Job->RecordGraph(Graph);

	const TSharedRef<FJsonObject> Body = MakeShared<FJsonObject>();
	Body->SetObjectField(TEXT("prompt"), Graph);
	Body->SetStringField(TEXT("client_id"), ClientId);
	if (Job->bAllowCreditSpend && Profile.bSendPartnerNodeKey && !ApiKey.IsEmpty())
	{
		const TSharedRef<FJsonObject> Extra = MakeShared<FJsonObject>();
		Extra->SetStringField(TEXT("api_key_comfy_org"), ApiKey);
		Body->SetObjectField(TEXT("extra_data"), Extra);
	}

	TWeakObjectPtr<UComfyJob> WeakJob = Job;
	TWeakPtr<IComfyBackend> WeakThis = AsShared();
	ComfyHttp::SendJson(TEXT("POST"), Profile.BaseUrl + TEXT("/prompt"), {}, Body, [WeakJob, WeakThis, Callback](const ComfyHttp::FResponse& Response)
	{
		UComfyJob* Job = WeakJob.Get();
		TSharedPtr<IComfyBackend> Pinned = WeakThis.Pin();
		if (!Job || !Pinned.IsValid())
		{
			return;
		}
		if (!Response.IsOk() || !Response.Json.IsValid())
		{
			FString Message = Response.Describe(TEXT("Submitting the workflow"));
			// ComfyUI lists per-node validation errors separately.
			const TSharedPtr<FJsonObject>* NodeErrors = nullptr;
			if (Response.Json.IsValid() && Response.Json->TryGetObjectField(TEXT("node_errors"), NodeErrors) && NodeErrors)
			{
				for (const auto& Pair : (*NodeErrors)->Values)
				{
					if (!Pair.Value || Pair.Value->Type != EJson::Object) continue;
					const TSharedPtr<FJsonObject> NodeError = Pair.Value->AsObject();
					if (!NodeError.IsValid())
					{
						continue;
					}
					const TArray<TSharedPtr<FJsonValue>>* Errors = nullptr;
					if (NodeError->TryGetArrayField(TEXT("errors"), Errors) && Errors)
					{
						for (const TSharedPtr<FJsonValue>& Error : *Errors)
						{
							if (!Error || Error->Type != EJson::Object) continue;
							const TSharedPtr<FJsonObject> ErrorObject = Error->AsObject();
							if (ErrorObject.IsValid())
							{
								FString Class, Reason, Details;
								NodeError->TryGetStringField(TEXT("class_type"), Class);
								ErrorObject->TryGetStringField(TEXT("message"), Reason);
								ErrorObject->TryGetStringField(TEXT("details"), Details);
								Message += FString::Printf(TEXT("\n  Node %s (%s): %s %s"), *FString(Pair.Key), *Class, *Reason, *Details);
							}
						}
					}
				}
			}
			Callback(false, Message);
			return;
		}
		if (!ComfyBackendShared::ReadId(Response.Json, TEXT("prompt_id"), Job->RemoteId))
		{
			Callback(false, TEXT("ComfyUI returned no usable prompt ID. Check the queue before submitting again."));
			return;
		}
		if (Job->IsFinished())
		{
			// A cancel while /prompt was in flight had no remote ID to act on yet.
			if (Job->State == EComfyJobState::Canceled) Pinned->CancelJob(Job);
			return;
		}
		StaticCastSharedPtr<FComfyNativeBackend>(Pinned)->JobsByPromptId.Add(Job->RemoteId, Job);
		Job->OnFinishedNative.AddLambda([WeakThis](UComfyJob* Finished)
		{
			if (TSharedPtr<IComfyBackend> Backend = WeakThis.Pin())
			{
				StaticCastSharedPtr<FComfyNativeBackend>(Backend)->JobsByPromptId.Remove(Finished->RemoteId);
			}
		});
		Callback(true, FString());
	});
}

void FComfyNativeBackend::Poll(UComfyJob* Job, FPollCallback Callback)
{
	const float Interval = 1.0f;
	TWeakObjectPtr<UComfyJob> WeakJob = Job;
	ComfyHttp::Send(TEXT("GET"), Profile.BaseUrl + TEXT("/history/") + ComfyHttp::UrlEncode(Job->RemoteId), {}, [WeakJob, Interval, Callback](const ComfyHttp::FResponse& Response)
	{
		UComfyJob* Job = WeakJob.Get();
		if (!Job || Job->IsFinished())
		{
			return;
		}
		if (!Response.IsOk() || !Response.Json.IsValid())
		{
			const bool bTransient = !Response.bConnected || Response.Code == 429 || Response.Code >= 500;
			Callback(bTransient ? EComfyPollResult::Pending : EComfyPollResult::Failed, Response.Describe(TEXT("Checking the job")), Response.RetryAfter(2.f));
			return;
		}
		const TSharedPtr<FJsonObject>* Entry = nullptr;
		if (!Response.Json->TryGetObjectField(Job->RemoteId, Entry) || !Entry)
		{
			if (Job->State == EComfyJobState::Pending)
			{
				Job->SetState(EComfyJobState::Queued);
			}
			Callback(EComfyPollResult::Pending, FString(), Interval);
			return;
		}

		const TSharedPtr<FJsonObject>* StatusObject = nullptr;
		if ((*Entry)->TryGetObjectField(TEXT("status"), StatusObject) && StatusObject)
		{
			FString StatusStr;
			(*StatusObject)->TryGetStringField(TEXT("status_str"), StatusStr);
			if (StatusStr == TEXT("error"))
			{
				FString Message = TEXT("The workflow failed in ComfyUI.");
				const TArray<TSharedPtr<FJsonValue>>* Messages = nullptr;
				if ((*StatusObject)->TryGetArrayField(TEXT("messages"), Messages) && Messages)
				{
					for (const TSharedPtr<FJsonValue>& Item : *Messages)
					{
						if (!Item || Item->Type != EJson::Array) continue;
						const TArray<TSharedPtr<FJsonValue>>& Pair = Item->AsArray();
						if (Pair.Num() == 2 && Pair[0]->AsString() == TEXT("execution_error") && Pair[1]->Type == EJson::Object)
						{
							const TSharedPtr<FJsonObject> Detail = Pair[1]->AsObject();
							if (Detail.IsValid())
							{
								FString Id, Type, Reason;
								Detail->TryGetStringField(TEXT("node_id"), Id);
								Detail->TryGetStringField(TEXT("node_type"), Type);
								Detail->TryGetStringField(TEXT("exception_message"), Reason);
								Message = FString::Printf(TEXT("Node %s (%s) raised: %s"), *Id, *Type, *Reason);
							}
						}
						else if (Pair.Num() == 2 && Pair[0]->AsString() == TEXT("execution_interrupted"))
						{
							Callback(EComfyPollResult::Canceled, TEXT("Interrupted in ComfyUI."), 0.f);
							return;
						}
					}
				}
				Callback(EComfyPollResult::Failed, Message, 0.f);
				return;
			}
		}

		const TSharedPtr<FJsonObject>* NodeOutputs = nullptr;
		if (!(*Entry)->TryGetObjectField(TEXT("outputs"), NodeOutputs) || !NodeOutputs)
		{
			Callback(EComfyPollResult::Pending, FString(), Interval);
			return;
		}

		Job->Outputs = ComfyBackendShared::CollectOutputs(Job, *NodeOutputs);
		Callback(EComfyPollResult::Done, FString(), 0.f);
	}, 30.f);
}

void FComfyNativeBackend::Download(const FComfyOutputFile& OutputFile, FResultCallback Callback)
{
	if (OutputFile.InlineText.IsSet())
	{
		ComfyBackendShared::SaveText(OutputFile, MoveTemp(Callback));
		return;
	}
	const FString Url = FString::Printf(TEXT("%s/view?filename=%s&subfolder=%s&type=%s"), *Profile.BaseUrl,
		*ComfyHttp::UrlEncode(OutputFile.RemoteRef), *ComfyHttp::UrlEncode(OutputFile.RemoteSubfolder),
		*ComfyHttp::UrlEncode(OutputFile.RemoteType.IsEmpty() ? FString(TEXT("output")) : OutputFile.RemoteType));
	ComfyHttp::Download(Url, {}, OutputFile.LocalPath, MoveTemp(Callback));
}

void FComfyNativeBackend::CancelJob(UComfyJob* Job)
{
	if (Job->RemoteId.IsEmpty())
	{
		return;
	}
	// Remove it from the queue if it hasn't started, and interrupt it if it has.
	const TSharedRef<FJsonObject> Delete = MakeShared<FJsonObject>();
	Delete->SetArrayField(TEXT("delete"), { MakeShared<FJsonValueString>(Job->RemoteId) });
	ComfyHttp::SendJson(TEXT("POST"), Profile.BaseUrl + TEXT("/queue"), {}, Delete, [](const ComfyHttp::FResponse&) {});
	const TSharedRef<FJsonObject> Interrupt = MakeShared<FJsonObject>();
	Interrupt->SetStringField(TEXT("prompt_id"), Job->RemoteId);
	ComfyHttp::SendJson(TEXT("POST"), Profile.BaseUrl + TEXT("/interrupt"), {}, Interrupt, [](const ComfyHttp::FResponse&) {});
	JobsByPromptId.Remove(Job->RemoteId);
}
