// Copyright Comfy Org. All Rights Reserved.

#include "ComfyBackend.h"
#include "ComfyCoreModule.h"
#include "ComfyJob.h"
#include "Dom/JsonObject.h"
#include "Dom/JsonValue.h"
#include "HAL/PlatformTime.h"
#include "Misc/FileHelper.h"
#include "Misc/Paths.h"

namespace ComfyApiV2
{
	ComfyHttp::FHeaders WriteHeaders(const FComfyBackendProfile& Profile, ComfyHttp::FHeaders Headers)
	{
		Headers.Add(TEXT("Idempotency-Key"), ComfyHttp::NewIdempotencyKey());
		if ((Profile.Kind == EComfyBackendKind::Cloud || Profile.Kind == EComfyBackendKind::Deployment) && !Profile.ProjectId.IsEmpty())
		{
			Headers.Add(TEXT("X-Comfy-Project-ID"), Profile.ProjectId);
		}
		return Headers;
	}

	// A definite busy response releases the key. Never replay a timeout or 5xx, which could already have created a paid job.
	float RetryDelay(const ComfyHttp::FResponse& Response, double RemainingSeconds)
	{
		if (!Response.bConnected || Response.Code != 429 || RemainingSeconds < 1.) return 0.f;
		const TSharedPtr<FJsonObject>* Error = nullptr;
		FString Code;
		if (Response.Json && Response.Json->TryGetObjectField(TEXT("error"), Error))
		{
			(*Error)->TryGetStringField(TEXT("code"), Code);
		}
		const float Delay = Response.RetryAfter(Code == TEXT("queue_full") ? 2.f : 0.f);
		return Delay > 0.f && Delay <= RemainingSeconds ? FMath::Max(1.f, Delay) : 0.f;
	}

	EComfyPollResult ParseStatus(const FString& Status)
	{
		if (Status == TEXT("queued") || Status == TEXT("running") || Status == TEXT("canceling")) return EComfyPollResult::Pending;
		if (Status == TEXT("succeeded")) return EComfyPollResult::Done;
		if (Status == TEXT("canceled")) return EComfyPollResult::Canceled;
		return EComfyPollResult::Failed;
	}

	bool ParseOutputs(UComfyJob* Job, const TSharedPtr<FJsonObject>& Snapshot)
	{
		const TArray<TSharedPtr<FJsonValue>>* Outputs = nullptr;
		if (!Snapshot || !Snapshot->TryGetArrayField(TEXT("outputs"), Outputs) || !Outputs) return false;
		TArray<FComfyOutputFile> Files;
		for (const TSharedPtr<FJsonValue>& Item : *Outputs)
		{
			if (!Item || Item->Type != EJson::Object) return false;
			const TSharedPtr<FJsonObject> Asset = Item->AsObject();
			FComfyOutputFile& File = Files.AddDefaulted_GetRef();
			if (!ComfyBackendShared::ReadId(Asset, TEXT("id"), File.RemoteRef)
				|| !Asset->HasTypedField<EJson::String>(TEXT("name")) || !Asset->TryGetStringField(TEXT("name"), File.FileName)
				|| File.FileName.IsEmpty()) return false;
			Asset->TryGetStringField(TEXT("node_id"), File.NodeId);
			FString Type;
			Asset->TryGetStringField(TEXT("type"), Type);
			if (Type == TEXT("image")) File.Kind = EComfyOutputKind::Image;
			else if (Type == TEXT("video")) File.Kind = EComfyOutputKind::Video;
			else if (Type == TEXT("audio")) File.Kind = EComfyOutputKind::Audio;
			else if (Type == TEXT("text")) File.Kind = EComfyOutputKind::Text;
			else if (Type == TEXT("latent")) File.Kind = EComfyOutputKind::Latent;
		}
		ComfyBackendShared::BindOutputs(Job, Files);
		Job->Outputs = MoveTemp(Files);
		return true;
	}
}

ComfyHttp::FHeaders FComfyApiV2Backend::AuthHeaders() const
{
	ComfyHttp::FHeaders Headers;
	if (!ApiKey.IsEmpty())
	{
		Headers.Add(TEXT("Authorization"), TEXT("Bearer ") + ApiKey);
	}
	return Headers;
}

void FComfyApiV2Backend::Probe(TFunction<void(const FComfyBackendStatus&)> Callback)
{
	FComfyBackendStatus Status;
	Status.Backend = Profile.Name;
	if (ApiKey.IsEmpty() && Profile.Kind != EComfyBackendKind::Local)
	{
		Status.Summary = TEXT("No API key. Add one in Editor Preferences > Plugins > Comfy, or set COMFY_API_KEY.");
		Callback(Status);
		return;
	}
	// Asking for an asset that can't exist checks reachability and the key without side effects:
	// 404 means the key was accepted, 401 means it wasn't.
	const FString Url = Profile.BaseUrl + TEXT("/api/v2/assets/00000000-0000-0000-0000-000000000000");
	const FString Base = Profile.BaseUrl;
	const ComfyHttp::FHeaders Auth = AuthHeaders();
	const bool bLocal = Profile.Kind == EComfyBackendKind::Local;
	ComfyHttp::Send(TEXT("GET"), Url, Auth, [Status, Base, Auth, Callback, bLocal](const ComfyHttp::FResponse& Response) mutable
	{
		if (!Response.bConnected || (Response.Code != 404 && !Response.IsOk()))
		{
			Status.bApiKeyRefused = Response.bConnected && (Response.Code == 401 || Response.Code == 403);
			Status.Summary = Response.Describe(FString::Printf(TEXT("Comfy API v2 at %s"), *Base));
			Callback(Status);
			return;
		}
		Status.bReachable = true;
		Status.Summary = FString::Printf(TEXT("Comfy API v2 at %s%s"), *Base, Auth.IsEmpty() ? TEXT("") : TEXT(", key accepted"));
		auto ReadCatalog = [Status, Callback](const ComfyHttp::FResponse& Info) mutable
		{
			if (Info.IsOk() && Info.Json.IsValid())
			{
				ComfyBackendShared::ReadCatalog(Info.Json, Status);
				Status.Summary += FString::Printf(TEXT(", %d node types"), Status.NodeClasses.Num());
			}
			Callback(Status);
		};
		if (!bLocal)
		{
			ComfyHttp::Send(TEXT("GET"), Base + TEXT("/api/object_info"), Auth, ReadCatalog, 120.f);
			return;
		}
		// A local comfy-api-proxy reports its upstream ComfyUI, which never needs the proxy token.
		ComfyHttp::Send(TEXT("GET"), Base + TEXT("/api/v2/health"), {}, [Base, Auth, ReadCatalog](const ComfyHttp::FResponse& Health)
		{
			FString State, Upstream;
			if (Health.IsOk() && Health.Json && Health.Json->TryGetStringField(TEXT("status"), State) && State == TEXT("healthy")
				&& Health.Json->TryGetStringField(TEXT("upstream"), Upstream) && ComfyHttp::IsValidBaseUrl(Upstream)
				&& (ComfyHttp::IsSameOrigin(Base, Upstream) || (ComfyHttp::IsLoopback(Base) && ComfyHttp::IsLoopback(Upstream))))
			{
				Upstream.RemoveFromEnd(TEXT("/"));
				ComfyHttp::Send(TEXT("GET"), Upstream + TEXT("/object_info"), {}, ReadCatalog, 120.f);
				return;
			}
			ComfyHttp::Send(TEXT("GET"), Base + TEXT("/api/object_info"), Auth, ReadCatalog, 120.f);
		}, 3.f);
	}, 15.f);
}

void FComfyApiV2Backend::UploadFile(const FString& LocalPath, FUploadCallback Callback)
{
	TArray<uint8> Bytes;
	if (!FFileHelper::LoadFileToArray(Bytes, *LocalPath))
	{
		Callback(false, nullptr, FString::Printf(TEXT("Couldn't read %s."), *LocalPath));
		return;
	}
	const FString FileName = FPaths::GetCleanFilename(LocalPath);
	const FString ContentType = ComfyTypes::ContentTypeFromFileName(FileName);
	const ComfyHttp::FHeaders Headers = ComfyApiV2::WriteHeaders(Profile, AuthHeaders());
	TArray<ComfyHttp::FMultipartField> Fields = { { TEXT("content_type"), ContentType }, { TEXT("file_path"), FileName }, { TEXT("tags"), TEXT("input") } };
	ComfyHttp::SendMultipart(Profile.BaseUrl + TEXT("/api/v2/assets"), Headers, Fields, TEXT("file"), FileName, ContentType, Bytes,
		[FileName, Callback](const ComfyHttp::FResponse& Response)
	{
		if (!Response.IsOk() || !Response.Json.IsValid())
		{
			Callback(false, nullptr, Response.Describe(FString::Printf(TEXT("Uploading %s"), *FileName)));
			return;
		}
		FString Id, Hash;
		if (!ComfyBackendShared::ReadId(Response.Json, TEXT("id"), Id))
		{
			Callback(false, nullptr, TEXT("The upload succeeded but the backend returned no usable asset ID."));
			return;
		}
		// The typed reference API v2 expects wherever a graph names a file.
		const TSharedRef<FJsonObject> Info = MakeShared<FJsonObject>();
		Info->SetStringField(TEXT("id"), Id);
		if (Response.Json->TryGetStringField(TEXT("hash"), Hash) && !Hash.IsEmpty()) Info->SetStringField(TEXT("hash"), Hash);
		Info->SetStringField(TEXT("file_path"), FileName);
		const TSharedRef<FJsonObject> Reference = MakeShared<FJsonObject>();
		Reference->SetStringField(TEXT("__type"), TEXT("core/ASSET"));
		Reference->SetObjectField(TEXT("info"), Info);
		Callback(true, MakeShared<FJsonValueObject>(Reference), FString());
	});
}

void FComfyApiV2Backend::Submit(UComfyJob* Job, const TSharedRef<FJsonObject>& Graph, FResultCallback Callback)
{
	if (Job->IsFinished()) return;
	Job->RecordGraph(Graph);
	const TSharedRef<FJsonObject> Body = MakeShared<FJsonObject>();
	Body->SetObjectField(TEXT("workflow"), Graph);
	// A token configured for a local proxy is never a Comfy partner credential.
	if (Profile.Kind != EComfyBackendKind::Local && Profile.bSendPartnerNodeKey && !ApiKey.IsEmpty())
	{
		const TSharedRef<FJsonObject> Extra = MakeShared<FJsonObject>();
		Extra->SetStringField(TEXT("api_key_comfy_org"), ApiKey);
		Body->SetObjectField(TEXT("extra_data"), Extra);
	}
	const ComfyHttp::FHeaders Headers = ComfyApiV2::WriteHeaders(Profile, AuthHeaders());
	Job->IdempotencyKey = Headers.FindChecked(TEXT("Idempotency-Key"));
	if (Profile.Kind != EComfyBackendKind::Local && !Job->SaveRecord())
	{
		Callback(false, TEXT("Cannot save this request. Check the project's Saved folder. Nothing was submitted."));
		return;
	}
	SubmitAttempt(Job, Body, Headers, FPlatformTime::Seconds() + 60., MoveTemp(Callback));
}

void FComfyApiV2Backend::SubmitAttempt(UComfyJob* Job, const TSharedRef<FJsonObject>& Body,
	const ComfyHttp::FHeaders& Headers, double Deadline, FResultCallback Callback)
{
	if (Job->IsFinished()) return;
	TWeakObjectPtr<UComfyJob> WeakJob = Job;
	TWeakPtr<IComfyBackend> WeakThis = AsShared();
	const FString Base = Profile.BaseUrl;
	ComfyHttp::SendJson(TEXT("POST"), Base + TEXT("/api/v2/jobs"), Headers, Body, [WeakJob, WeakThis, Base, Body, Headers, Deadline, Callback](const ComfyHttp::FResponse& Response)
	{
		UComfyJob* Job = WeakJob.Get();
		TSharedPtr<IComfyBackend> Pinned = WeakThis.Pin();
		if (!Job || !Pinned.IsValid())
		{
			return;
		}
		const float Delay = ComfyApiV2::RetryDelay(Response, Deadline - FPlatformTime::Seconds());
		if (Delay > 0.f && !Job->IsFinished())
		{
			ComfyHttp::Delay(Delay, [WeakThis, WeakJob, Headers, Body, Deadline, Callback]()
			{
				if (TSharedPtr<IComfyBackend> Backend = WeakThis.Pin(); Backend && WeakJob.IsValid())
				{
					StaticCastSharedPtr<FComfyApiV2Backend>(Backend)->SubmitAttempt(WeakJob.Get(), Body, Headers, Deadline, Callback);
				}
			});
			return;
		}
		if (!Response.IsOk() || !ComfyBackendShared::ReadId(Response.Json, TEXT("id"), Job->RemoteId))
		{
			FString Error = Response.IsOk() ? FString(TEXT("The response had no usable job ID.")) : Response.Describe(TEXT("Submitting the workflow"));
			if (Response.IsOk() || !Response.bConnected || Response.Code >= 500 || Error.Contains(TEXT("idempotency_key_reuse")))
			{
				Error += TEXT(" A job may already exist. Check job history before submitting again.");
			}
			Callback(false, Error);
			return;
		}
		FComfyApiV2Backend* This = static_cast<FComfyApiV2Backend*>(Pinned.Get());
		const bool bCanceledLocally = Job->State == EComfyJobState::Canceled;
		if (bCanceledLocally) Job->NoteLateCancellation();
		else if (This->GetProfile().Kind != EComfyBackendKind::Local) Job->SaveRecord();
		const TSharedPtr<FJsonObject>* Urls = nullptr;
		FString Self = Base + TEXT("/api/v2/jobs/") + ComfyHttp::UrlEncode(Job->RemoteId);
		FString Cancel = Self + TEXT("/cancel");
		if (Response.Json->TryGetObjectField(TEXT("urls"), Urls) && Urls)
		{
			FString Link;
			if ((*Urls)->TryGetStringField(TEXT("self"), Link)) Self = ComfyHttp::ResolveLink(Base, Link);
			if ((*Urls)->TryGetStringField(TEXT("cancel"), Link)) Cancel = ComfyHttp::ResolveLink(Base, Link);
		}
		if (!ComfyHttp::IsSameOrigin(Base, Self) || !ComfyHttp::IsSameOrigin(Base, Cancel))
		{
			if (bCanceledLocally) This->CancelJob(Job); // Only the canonical, trusted route.
			Callback(false, TEXT("The backend returned invalid or cross-origin job links. Check job history before submitting again."));
			return;
		}
		This->SelfUrls.Add(Job->JobId, Self);
		This->CancelUrls.Add(Job->JobId, Cancel);
		if (Job->IsFinished())
		{
			if (bCanceledLocally) This->CancelJob(Job);
			This->SelfUrls.Remove(Job->JobId);
			This->CancelUrls.Remove(Job->JobId);
			return;
		}
		Job->OnFinishedNative.AddLambda([WeakThis](UComfyJob* Finished)
		{
			if (TSharedPtr<FComfyApiV2Backend> Backend = StaticCastSharedPtr<FComfyApiV2Backend>(WeakThis.Pin()))
			{
				Backend->SelfUrls.Remove(Finished->JobId);
				Backend->CancelUrls.Remove(Finished->JobId);
			}
		});
		Job->SetState(EComfyJobState::Queued);
		Callback(true, FString());
	});
}

void FComfyApiV2Backend::Poll(UComfyJob* Job, FPollCallback Callback)
{
	FString Self = SelfUrls.FindRef(Job->JobId);
	if (Self.IsEmpty() && !Job->RemoteId.IsEmpty())
		Self = Profile.BaseUrl + TEXT("/api/v2/jobs/") + ComfyHttp::UrlEncode(Job->RemoteId);
	if (Self.IsEmpty())
	{
		Callback(EComfyPollResult::Failed, TEXT("Lost track of the job's URL."), 0.f);
		return;
	}
	TWeakObjectPtr<UComfyJob> WeakJob = Job;
	ComfyHttp::Send(TEXT("GET"), Self, AuthHeaders(), [WeakJob, Callback, Attempt = Job->RecoveryAttempt](const ComfyHttp::FResponse& Response)
	{
		UComfyJob* Job = WeakJob.Get();
		if (!Job || Job->IsFinished() || Job->RecoveryAttempt != Attempt)
		{
			return;
		}
		if (Response.Code == 429 || !Response.bConnected || Response.Code >= 500)
		{
			Callback(EComfyPollResult::Pending, FString(), Response.RetryAfter(3.f));
			return;
		}
		if (!Response.IsOk() || !Response.Json.IsValid())
		{
			if (Job->CanDetach()) Job->Interrupt(Response.Describe(TEXT("Checking the job")));
			else Callback(EComfyPollResult::Failed, Response.Describe(TEXT("Checking the job")), 0.f);
			return;
		}
		const TSharedPtr<FJsonObject>& J = Response.Json;
		FString Status;
		J->TryGetStringField(TEXT("status"), Status);
		const EComfyPollResult Result = ComfyApiV2::ParseStatus(Status);
		// v2 delivers a full snapshot, so clear any stale queue position or node.
		FComfyProgress Progress;
		double QueuePosition = -1;
		if (J->TryGetNumberField(TEXT("queue_position"), QueuePosition))
		{
			Progress.QueuePosition = int32(QueuePosition);
		}
		const TSharedPtr<FJsonObject>* ProgressObject = nullptr;
		if (J->TryGetObjectField(TEXT("progress"), ProgressObject) && ProgressObject)
		{
			double Value = 0;
			if ((*ProgressObject)->TryGetNumberField(TEXT("value"), Value))
			{
				Progress.Fraction = FMath::Clamp(float(Value), 0.f, 1.f);
			}
			(*ProgressObject)->TryGetStringField(TEXT("message"), Progress.Message);
			(*ProgressObject)->TryGetStringField(TEXT("current_node"), Progress.CurrentNode);
		}
		else if (Status == TEXT("queued") && Progress.QueuePosition >= 0)
		{
			Progress.Message = FString::Printf(TEXT("Queued, position %d"), Progress.QueuePosition);
		}
		Job->SetProgress(Progress);
		if (Job->IsFinished() || Job->RecoveryAttempt != Attempt) return;

		if (Result == EComfyPollResult::Pending)
		{
			const bool bQueued = Status == TEXT("queued");
			Job->SetState(bQueued ? EComfyJobState::Queued : EComfyJobState::Running);
			Callback(Result, FString(), Response.RetryAfter(bQueued ? 1.5f : 1.f));
			return;
		}
		if (Result == EComfyPollResult::Canceled)
		{
			Callback(Result, TEXT("Canceled."), 0.f);
			return;
		}
		if (Result == EComfyPollResult::Failed)
		{
			if (Status != TEXT("failed") && Status != TEXT("expired") && Job->CanDetach())
			{
				Job->Interrupt(TEXT("Unknown API v2 job status. Resume to check the original request."));
				return;
			}
			FString Message = Status == TEXT("failed") || Status == TEXT("expired")
				? FString::Printf(TEXT("The job %s."), *Status) : FString::Printf(TEXT("Unknown or missing API v2 job status '%s'."), *Status);
			const TSharedPtr<FJsonObject>* Error = nullptr;
			if (J->TryGetObjectField(TEXT("error"), Error) && Error)
			{
				FString Code, Text, NodeId, ClassType;
				(*Error)->TryGetStringField(TEXT("code"), Code);
				(*Error)->TryGetStringField(TEXT("message"), Text);
				(*Error)->TryGetStringField(TEXT("node_id"), NodeId);
				(*Error)->TryGetStringField(TEXT("class_type"), ClassType);
				if (!Text.IsEmpty()) Message = NodeId.IsEmpty() ? Text : FString::Printf(TEXT("Node %s (%s): %s"), *NodeId, *ClassType, *Text);
				if (!Code.IsEmpty()) Message += FString::Printf(TEXT(" (%s)"), *Code);
			}
			Callback(EComfyPollResult::Failed, Message, 0.f);
			return;
		}

		if (!ComfyApiV2::ParseOutputs(Job, J))
		{
			Job->FailTransfer(TEXT("The completed job returned missing or malformed output references."));
			return;
		}
		Callback(EComfyPollResult::Done, FString(), 0.f);
	}, 30.f);
}

void FComfyApiV2Backend::Download(const FComfyOutputFile& OutputFile, FResultCallback Callback)
{
	// Resolve the asset to its short-lived download URL, then fetch that. Signed storage URLs
	// carry their own authorization, so the API key is only sent back to our own origin.
	const FString Base = Profile.BaseUrl;
	const ComfyHttp::FHeaders Auth = AuthHeaders();
	const FString LocalPath = OutputFile.LocalPath;
	ComfyHttp::Send(TEXT("GET"), Base + TEXT("/api/v2/assets/") + ComfyHttp::UrlEncode(OutputFile.RemoteRef), Auth, [Base, Auth, LocalPath, Callback](const ComfyHttp::FResponse& Response)
	{
		if (!Response.IsOk() || !Response.Json.IsValid())
		{
			Callback(false, Response.Describe(TEXT("Looking up an output")));
			return;
		}
		FString Link;
		Response.Json->TryGetStringField(TEXT("url"), Link);
		const FString Url = ComfyHttp::ResolveLink(Base, Link);
		if (Url.IsEmpty())
		{
			Callback(false, TEXT("The backend returned no usable asset URL."));
			return;
		}
		const bool bSameOrigin = ComfyHttp::IsSameOrigin(Base, Url);
		ComfyHttp::Download(Url, bSameOrigin ? Auth : ComfyHttp::FHeaders(), LocalPath, Callback);
	});
}

void FComfyApiV2Backend::CancelJob(UComfyJob* Job)
{
	FString Cancel = CancelUrls.FindRef(Job->JobId);
	if (Cancel.IsEmpty() && !Job->RemoteId.IsEmpty())
		Cancel = Profile.BaseUrl + TEXT("/api/v2/jobs/") + ComfyHttp::UrlEncode(Job->RemoteId) + TEXT("/cancel");
	if (!Cancel.IsEmpty())
	{
		ComfyHttp::Send(TEXT("POST"), Cancel, AuthHeaders(), [](const ComfyHttp::FResponse&) {});
	}
}
