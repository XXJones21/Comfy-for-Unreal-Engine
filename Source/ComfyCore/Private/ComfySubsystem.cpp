// Copyright Comfy Org. All Rights Reserved.

#include "ComfySubsystem.h"
#include "ComfyInterface.h"
#include "ComfyPrivacyFilter.h"
#include "ComfyRouterModel.h"
#include "ComfyOutputs.h"
#include "ComfyTatamiRouter.h"
#include "ComfyTatamiMap.h"
#include "Async/Async.h"
#include "IImageWrapperModule.h"
#include "Backends/ComfyTatamiUpload.h"
#include "ComfyJson.h"
#include "ComfyInputsLibrary.h"
#include "ComfyCoreModule.h"
#include "ComfyJob.h"
#include "ComfySettings.h"
#include "ComfyWorkflow.h"
#include "ComfyLocalDetect.h"
#include "ComfyPageChannel.h"
#include "Backends/ComfyBackend.h"
#include "Backends/ComfyHttp.h"
#include "Dom/JsonObject.h"
#include "Dom/JsonValue.h"
#include "Serialization/JsonReader.h"
#include "Serialization/JsonSerializer.h"
#include "Engine/Engine.h"
#include "HAL/PlatformMisc.h"
#include "HAL/PlatformTime.h"
#include "Misc/Base64.h"
#include "Misc/FileHelper.h"
#include "Misc/Guid.h"
#include "Misc/PackageName.h"
#include "Misc/Paths.h"
#include "HAL/PlatformFileManager.h"
#include "HAL/FileManager.h"
#include "Interfaces/IPluginManager.h"
#include "Misc/App.h"
#include "UObject/Package.h"

namespace ComfyProfile
{
	// Desktop's Texture Generator sends these exact names to standard Cloud even when
	// its object_info omits them. Let the worker validate these five LoRAs at submission.
	static bool CanDeferTatamiLora(const UComfySubsystem& Comfy, FName Backend, const FString& Class,
		const FComfyWorkflowInput& Input, const FString& File)
	{
		if (Input.Type != EComfyInputType::Model || Input.bLinked
			|| !Class.Equals(TEXT("LoraLoaderModelOnly"), ESearchCase::CaseSensitive)
			|| !Input.InputName.Equals(TEXT("lora_name"), ESearchCase::CaseSensitive)) return false;
		static constexpr const TCHAR* Files[] = {
			TEXT("comfy_tatami_basecolor.safetensors"), TEXT("comfy_tatami_normal.safetensors"),
			TEXT("comfy_tatami_height.safetensors"), TEXT("comfy_tatami_roughness.safetensors"),
			TEXT("comfy_tatami_ao.safetensors")
		};
		for (const TCHAR* Allowed : Files)
		{
			if (!File.Equals(Allowed, ESearchCase::CaseSensitive)) continue;
			FComfyBackendProfile Profile;
			return Comfy.GetBackendProfile(Backend, Profile) && Profile.Kind == EComfyBackendKind::Cloud
				&& Profile.BaseUrl.Equals(TEXT("https://cloud.comfy.org"), ESearchCase::IgnoreCase);
		}
		return false;
	}

	static bool UsesSharedKey(const FComfyBackendProfile& Profile)
	{
		const FString Origin = ComfyHttp::Origin(Profile.BaseUrl);
		switch (Profile.Kind)
		{
		case EComfyBackendKind::Cloud: return Origin == TEXT("https://cloud.comfy.org");
		case EComfyBackendKind::Router: return Origin == TEXT("https://api.comfy.org");
		case EComfyBackendKind::Deployment: return Origin.StartsWith(TEXT("https://")) && Origin.EndsWith(TEXT(".run.comfy.app"));
		default: return false;
		}
	}

	static bool CanUsePage(const FComfyBackendProfile& Profile)
	{
		return Profile.Kind == EComfyBackendKind::Cloud && Profile.ProjectId.IsEmpty() && UsesSharedKey(Profile);
	}

	static FString Validate(const FComfyBackendProfile& Profile)
	{
		if (!ComfyHttp::IsValidBaseUrl(Profile.BaseUrl)) return TEXT("Use an HTTP(S) backend URL without credentials, query or fragment.");
		if (!Profile.ProjectId.IsEmpty())
		{
			if (Profile.Kind != EComfyBackendKind::Cloud && Profile.Kind != EComfyBackendKind::Deployment)
				return TEXT("Only Cloud and deployment profiles support a project id.");
			if (Profile.ProjectId.Len() > 128) return TEXT("A project id can have at most 128 characters.");
			for (TCHAR C : Profile.ProjectId)
				if (C < 33 || C > 126) return TEXT("Use printable ASCII without spaces for the project id.");
		}
		return {};
	}
}

bool UComfySubsystem::CanUseCloudPage(const FComfyBackendProfile& Profile) const
{
	return ComfyProfile::CanUsePage(Profile);
}

UComfySubsystem* UComfySubsystem::Get()
{
	return GEngine ? GEngine->GetEngineSubsystem<UComfySubsystem>() : nullptr;
}

void UComfySubsystem::Initialize(FSubsystemCollectionBase& Collection)
{
	Super::Initialize(Collection);
	LoadJobHistory();
}

void UComfySubsystem::LoadJobHistory()
{
	// Keep all actionable requests even when they predate the recent history window.
	static constexpr int32 MaxHistory = 200;
	const FString JobsDir = FPaths::ConvertRelativePathToFull(FPaths::ProjectSavedDir() / TEXT("Comfy") / TEXT("Jobs"));
	TArray<FString> Folders;
	IFileManager::Get().FindFiles(Folders, *(JobsDir / TEXT("*")), false, true);
	// Job ids start with their start time, so names sort by age.
	Folders.Sort();
	TArray<TObjectPtr<UComfyJob>> History;
	for (int32 Index = 0; Index < Folders.Num(); ++Index)
	{
		const FString& Folder = Folders[Index];
		if (Index < Folders.Num() - MaxHistory && !FPaths::FileExists(JobsDir / Folder / TEXT(".comfy-recoverable"))) continue;
		if (UComfyJob* Job = UComfyJob::LoadRecord(this, JobsDir / Folder))
		{
			History.Add(Job);
		}
	}
	History.Append(Jobs);
	Jobs = MoveTemp(History);
	UE_LOG(LogComfy, Log, TEXT("Read %d earlier run(s) from %s."), Jobs.Num(), *JobsDir);
}

void UComfySubsystem::Deinitialize()
{
	for (UComfyJob* Job : GetJobs())
	{
		if (Job && !Job->IsFinished())
		{
			// Never send a remote cancellation as a side effect of closing the editor.
			// A POST may still be awaiting acknowledgement. Keep its idempotency key.
			if (!Job->RecoveryScope.IsEmpty())
			{
				Job->Interrupt(Job->RemoteId.IsEmpty()
					? TEXT("Submission unconfirmed. Check the original backend before submitting again.")
					: TEXT("Tracking stopped when Unreal closed. Resume to collect this request."));
			}
			else Job->Cancel();
		}
	}
	BackendInstances.Reset();
	Super::Deinitialize();
}

// ---------------------------------------------------------------------------------------------
// Backends

TArray<FName> UComfySubsystem::GetBackendNames() const
{
	TArray<FName> Names;
	for (const FComfyBackendProfile& Profile : GetDefault<UComfySettings>()->Backends)
	{
		Names.Add(Profile.Name);
	}
	return Names;
}

bool UComfySubsystem::GetBackendProfile(FName Backend, FComfyBackendProfile& OutProfile) const
{
	if (const FComfyBackendProfile* Found = GetDefault<UComfySettings>()->FindBackend(Backend.IsNone() ? GetActiveBackend() : Backend))
	{
		OutProfile = *Found;
		// A local ComfyUI found on another port stands in for the configured address.
		OutProfile.BaseUrl.RemoveFromEnd(TEXT("/"));
		if (!ComfyProfile::Validate(OutProfile).IsEmpty()) return false;
		if (const FString* Resolved = ResolvedUrls.Find(Found->Name); Resolved && Found->Kind == EComfyBackendKind::Local
			&& Found->LocalProtocol == EComfyLocalProtocol::Native && Found->bFindLocalComfy && !Found->bSendPartnerNodeKey)
		{
			OutProfile.BaseUrl = *Resolved;
		}
		return true;
	}
	return false;
}

void UComfySubsystem::ResolveLocalProfile(const FComfyBackendProfile& Configured, bool bSearch, TFunction<void(const FComfyBackendProfile&, const FString&, EComfyDesktopInstall)> Done)
{
	if (Configured.Kind != EComfyBackendKind::Local || !Configured.bFindLocalComfy || Configured.UsesApiV2()
		|| Configured.bSendPartnerNodeKey)
	{
		Done(Configured, FString(), EComfyDesktopInstall::Unknown);
		return;
	}
	const FString* Remembered = ResolvedUrls.Find(Configured.Name);
	if (!bSearch && Remembered)
	{
		FComfyBackendProfile Resolved = Configured;
		Resolved.BaseUrl = *Remembered;
		Done(Resolved, FString(), EComfyDesktopInstall::Unknown);
		return;
	}

	const ComfyLocalDetect::FDesktopInfo Desktop = ComfyLocalDetect::ReadDesktop();
	const TArray<FString> Urls = ComfyLocalDetect::Candidates(Remembered ? *Remembered : FString(), Configured.BaseUrl, Desktop);
	TWeakObjectPtr<UComfySubsystem> WeakThis = this;
	ComfyLocalDetect::FindFirst(Urls, [WeakThis, Configured, Desktop, Urls, Done = MoveTemp(Done)](const FString& Found)
	{
		UComfySubsystem* This = WeakThis.Get();
		FComfyBackendProfile Resolved = Configured;
		Resolved.BaseUrl.RemoveFromEnd(TEXT("/"));
		if (Found.IsEmpty())
		{
			if (This)
			{
				This->ResolvedUrls.Remove(Configured.Name);
			}
			Done(Resolved, ComfyLocalDetect::DescribeNotFound(Desktop, Urls), Desktop.Install);
			return;
		}
		if (This)
		{
			This->ResolvedUrls.Add(Configured.Name, Found);
			if (Found != Resolved.BaseUrl)
			{
				UE_LOG(LogComfy, Log, TEXT("%s: found ComfyUI at %s"), *Configured.Name.ToString(), *Found);
			}
		}
		Resolved.BaseUrl = Found;
		Done(Resolved, FString(), Desktop.Install);
	});
}

FName UComfySubsystem::GetActiveBackend() const
{
	if (!SessionActiveBackend.IsNone())
	{
		return SessionActiveBackend;
	}
	const UComfyUserSettings* User = GetDefault<UComfyUserSettings>();
	// Keep a duplicate name unresolved instead of falling through to another payer.
	if (!User->ActiveBackend.IsNone() && GetDefault<UComfySettings>()->Backends.ContainsByPredicate(
		[User](const FComfyBackendProfile& Profile) { return Profile.Name == User->ActiveBackend; }))
	{
		return User->ActiveBackend;
	}
	return GetDefault<UComfySettings>()->DefaultBackend;
}

void UComfySubsystem::SetActiveBackend(FName Backend, bool bRemember)
{
	SessionActiveBackend = Backend;
	if (bRemember && GIsEditor)
	{
		UComfyUserSettings* User = GetMutableDefault<UComfyUserSettings>();
		User->ActiveBackend = Backend;
		User->SaveConfig();
	}
	OnActiveBackendChanged.Broadcast();
}

void UComfySubsystem::SetSessionApiKey(const FString& ApiKey)
{
	SessionApiKey = ApiKey;
	BackendInstances.Reset();
}

FString UComfySubsystem::ResolveApiKey(const FComfyBackendProfile& Profile) const
{
	FString Variable;
	switch (GetApiKeySource(Profile, Variable))
	{
	case EComfyApiKeySource::Environment: return FPlatformMisc::GetEnvironmentVariable(*Variable).TrimStartAndEnd();
	case EComfyApiKeySource::Session: return SessionApiKey.TrimStartAndEnd();
	case EComfyApiKeySource::EditorPreferences: return UComfyUserSettings::GetSavedApiKey();
	default: return {};
	}
}

EComfyApiKeySource UComfySubsystem::GetApiKeySource(const FComfyBackendProfile& Profile, FString& OutName) const
{
	OutName.Reset();
	if (!ComfyProfile::Validate(Profile).IsEmpty()) return EComfyApiKeySource::None;
	const bool bShared = ComfyProfile::UsesSharedKey(Profile);
	const FString Variable = Profile.ApiKeyEnvironmentVariable.TrimStartAndEnd();
	const bool bGlobal = Variable.Equals(TEXT("COMFY_API_KEY"), ESearchCase::IgnoreCase)
		|| Variable.Equals(TEXT("COMFY_CLOUD_API_KEY"), ESearchCase::IgnoreCase);
	// Local proxies and custom origins may only use a dedicated variable. Never infer a Cloud key.
	if (!bShared && (bGlobal || Variable.IsEmpty())) return EComfyApiKeySource::None;
	if (Profile.Kind == EComfyBackendKind::Local && !Profile.UsesApiV2() && !Profile.bSendPartnerNodeKey)
		return EComfyApiKeySource::None;
	if (!Variable.IsEmpty() && !FPlatformMisc::GetEnvironmentVariable(*Variable).TrimStartAndEnd().IsEmpty())
	{
		OutName = Variable;
		return EComfyApiKeySource::Environment;
	}
	if (!bShared || (!Variable.IsEmpty() && !bGlobal)) return EComfyApiKeySource::None;
	if (bGlobal && !FPlatformMisc::GetEnvironmentVariable(TEXT("COMFY_CLOUD_API_KEY")).TrimStartAndEnd().IsEmpty())
	{
		OutName = TEXT("COMFY_CLOUD_API_KEY");
		return EComfyApiKeySource::Environment;
	}
	if (!SessionApiKey.TrimStartAndEnd().IsEmpty()) return EComfyApiKeySource::Session;
	return UComfyUserSettings::GetSavedApiKey().IsEmpty() ? EComfyApiKeySource::None : EComfyApiKeySource::EditorPreferences;
}

bool UComfySubsystem::IsApiKeyRefused(const FComfyBackendProfile& Profile) const
{
	const FString* Refused = RefusedKeyHashes.Find(Profile.Name);
	const FString Key = Refused ? ResolveApiKey(Profile) : FString();
	return Refused && !Key.IsEmpty() && *Refused == FMD5::HashAnsiString(*Key);
}

TSharedPtr<IComfyBackend> UComfySubsystem::GetOrCreateBackend(const FComfyBackendProfile& Profile)
{
	const FString Key = ResolveApiKey(Profile);
	// Comfy Cloud without a usable key runs through the signed-in Comfy Studio page.
	const bool bViaPage = ComfyProfile::CanUsePage(Profile) && (Key.IsEmpty() || IsApiKeyRefused(Profile)) && PageChannel.IsValid();
	const FString Fingerprint = FString::Printf(TEXT("%d|%s|%d|%d|%s|%d"), int32(Profile.Kind), *Profile.BaseUrl, int32(Profile.LocalProtocol), Profile.bSendPartnerNodeKey ? 1 : 0, *FMD5::HashAnsiString(*Key), bViaPage ? 1 : 0) + TEXT("|") + Profile.ProjectId;
	if (TSharedPtr<IComfyBackend>* Existing = BackendInstances.Find(Profile.Name))
	{
		if (BackendFingerprints.FindRef(Profile.Name) == Fingerprint)
		{
			return *Existing;
		}
	}
	TSharedPtr<IComfyBackend> Backend;
	if (bViaPage)
	{
		Backend = MakeShared<FComfyPageBackend>(Profile, PageChannel.ToSharedRef());
	}
	else if (Profile.UsesApiV2())
	{
		Backend = MakeShared<FComfyApiV2Backend>(Profile, Key);
	}
	else
	{
		Backend = MakeShared<FComfyNativeBackend>(Profile, Key);
	}
	BackendInstances.Add(Profile.Name, Backend);
	BackendFingerprints.Add(Profile.Name, Fingerprint);
	return Backend;
}

void UComfySubsystem::ProbeBackend(FName Backend, FComfyBackendStatusDelegate OnStatus)
{
	FComfyBackendProfile Profile;
	if (!GetBackendProfile(Backend, Profile))
	{
		FComfyBackendStatus Status;
		Status.Backend = Backend;
		const auto* Configured = GetDefault<UComfySettings>()->FindBackend(Backend.IsNone() ? GetActiveBackend() : Backend);
		Status.Summary = Configured ? ComfyProfile::Validate(*Configured) : FString::Printf(TEXT("No backend named '%s' in Project Settings > Plugins > Comfy."), *Backend.ToString());
		OnStatus.ExecuteIfBound(Status);
		return;
	}

	Statuses.Remove(Profile.Name);
	TWeakObjectPtr<UComfySubsystem> WeakThis = this;
	const FString KeyHash = FMD5::HashAnsiString(*ResolveApiKey(Profile));
	auto Finish = [WeakThis, OnStatus, Profile, KeyHash](const FComfyBackendStatus& Raw)
	{
		FComfyBackendStatus Status = Raw;
		if (UComfySubsystem* This = WeakThis.Get())
		{
			FComfyBackendProfile Checked;
			if (!This->GetBackendProfile(Raw.Backend, Checked) || Profile.Kind != Checked.Kind
				|| Profile.ProjectId != Checked.ProjectId || Profile.LocalProtocol != Checked.LocalProtocol
				|| (Profile.Kind != EComfyBackendKind::Local && Profile.BaseUrl != Checked.BaseUrl)
				|| KeyHash != FMD5::HashAnsiString(*This->ResolveApiKey(Checked)))
			{
				Status.bReachable = false;
				Status.Summary = TEXT("Profile changed during the check. Probe it again.");
				OnStatus.ExecuteIfBound(Status);
				return;
			}
			if (Raw.bApiKeyRefused && !This->ResolveApiKey(Checked).IsEmpty() && !This->IsApiKeyRefused(Checked))
			{
				// Remember the refusal, so this key isn't used again; a different key is.
				This->RefusedKeyHashes.Add(Raw.Backend, FMD5::HashAnsiString(*This->ResolveApiKey(Checked)));
				This->RefusedKeyDetails.Add(Raw.Backend, Raw.Summary);
				if (ComfyProfile::CanUsePage(Checked) && This->PageChannel.IsValid())
				{
					// Comfy Cloud can still run with the sign-in: check it that way instead.
					This->ProbeBackend(Raw.Backend, OnStatus);
					return;
				}
			}
			if (Raw.bReachable && !Raw.bApiKeyRefused && !ComfyProfile::CanUsePage(Checked))
			{
				This->RefusedKeyHashes.Remove(Raw.Backend);
				This->RefusedKeyDetails.Remove(Raw.Backend);
			}
			This->Statuses.Add(Raw.Backend, Raw);
			Status = This->Decorate(Raw);
			This->OnBackendStatus.Broadcast(Status);
		}
		OnStatus.ExecuteIfBound(Status);
	};

	if (Profile.Kind == EComfyBackendKind::Router)
	{
		const FString Key = ResolveApiKey(Profile);
		FComfyBackendStatus Status;
		Status.Backend = Profile.Name;
		if (Key.IsEmpty())
		{
			Status.Summary = TEXT("No API key. Add one in Editor Preferences > Plugins > Comfy, or set COMFY_API_KEY.");
			Finish(Status);
			return;
		}
		ComfyHttp::Send(TEXT("GET"), Profile.BaseUrl + TEXT("/v2/models?limit=1"), { { TEXT("Authorization"), TEXT("Bearer ") + Key } }, [Status, Profile, Finish](const ComfyHttp::FResponse& Response) mutable
		{
			Status.bReachable = Response.IsOk();
			Status.bApiKeyRefused = Response.Code == 401 || Response.Code == 403;
			Status.Summary = Response.IsOk() ? FString::Printf(TEXT("Comfy Router at %s, key accepted"), *Profile.BaseUrl) : Response.Describe(TEXT("Comfy Router"));
			Finish(Status);
		}, 15.f);
		return;
	}

	if (Profile.Kind == EComfyBackendKind::Local)
	{
		// Probe the configured address and the usual local ports, then talk to whichever answered.
		const FComfyBackendProfile* Configured = GetDefault<UComfySettings>()->FindBackend(Profile.Name);
		ResolveLocalProfile(Configured ? *Configured : Profile, true, [WeakThis, Finish](const FComfyBackendProfile& Resolved, const FString& NotFound, EComfyDesktopInstall Desktop)
		{
			UComfySubsystem* This = WeakThis.Get();
			if (!This)
			{
				return;
			}
			if (!NotFound.IsEmpty())
			{
				FComfyBackendStatus Status;
				Status.Backend = Resolved.Name;
				Status.Url = Resolved.BaseUrl;
				Status.Summary = NotFound;
				Status.DesktopInstall = Desktop;
				Finish(Status);
				return;
			}
			This->GetOrCreateBackend(Resolved)->Probe([Finish, Resolved, Desktop](const FComfyBackendStatus& Probed)
			{
				FComfyBackendStatus Status = Probed;
				Status.Url = Resolved.BaseUrl;
				Status.DesktopInstall = Desktop;
				if (Status.bReachable)
				{
					Status.Summary = FString::Printf(TEXT("%s  ·  %s"), *ComfyLocalDetect::HostPort(Resolved.BaseUrl), *Status.Summary);
				}
				Finish(Status);
			});
		});
		return;
	}

	GetOrCreateBackend(Profile)->Probe([Finish, Url = Profile.BaseUrl](const FComfyBackendStatus& Probed)
	{
		FComfyBackendStatus Status = Probed;
		Status.Url = Url;
		Finish(Status);
	});
}

FComfyBackendStatus UComfySubsystem::Decorate(const FComfyBackendStatus& Raw) const
{
	FComfyBackendProfile Profile;
	if (!GetBackendProfile(Raw.Backend, Profile))
	{
		return Raw;
	}
	FComfyBackendStatus Status = Raw;
	Status.KeySource = GetApiKeySource(Profile, Status.KeySourceName);
	if (!ComfyProfile::CanUsePage(Profile)) return Status;
	Status.bApiKeyRefused = IsApiKeyRefused(Profile);
	if (Status.bApiKeyRefused)
	{
		Status.Detail = RefusedKeyDetails.FindRef(Profile.Name);
	}
	else if (Status.KeySource != EComfyApiKeySource::None)
	{
		// A browser balance can belong to a completely different account.
		Status.Summary += Status.KeySource == EComfyApiKeySource::Environment ? TEXT("  ·  Environment key")
			: Status.KeySource == EComfyApiKeySource::Session ? TEXT("  ·  Session key") : TEXT("  ·  Saved project key");
		return Status;
	}
	if (!CloudAccount.bSignedIn)
	{
		Status.bReachable = false;
		Status.bNeedsSignIn = true;
		if (Status.bApiKeyRefused)
		{
			const FString From = Status.KeySource == EComfyApiKeySource::Environment ? FString::Printf(TEXT("the %s environment variable"), *Status.KeySourceName)
				: Status.KeySource == EComfyApiKeySource::Session ? FString(TEXT("this session")) : FString(TEXT("Editor Preferences"));
			Status.Summary = FString::Printf(TEXT("Comfy Cloud refused the API key from %s. Sign in to Comfy Cloud instead, or replace the key."), *From);
		}
		else
		{
			Status.Summary = TEXT("Not signed in. Sign in to Comfy Cloud, or add an API key in Editor Preferences > Plugins > Comfy.");
		}
		return Status;
	}
	Status.bNeedsSignIn = false;
	Status.Summary = CloudAccount.Describe();
	if (!Raw.bReachable)
	{
		// Signed in moments ago: the check that follows hasn't finished yet.
		Status.Summary += Raw.bNeedsSignIn ? FString(TEXT("  ·  Checking...")) : TEXT("  ·  ") + Raw.Summary;
	}
	return Status;
}

void UComfySubsystem::SetCloudAccount(const FComfyCloudAccount& Account)
{
	const bool bSignInChanged = Account.bSignedIn != CloudAccount.bSignedIn || Account.Email != CloudAccount.Email;
	const bool bChanged = Account != CloudAccount;
	CloudAccount = Account;
	if (!bChanged)
	{
		return;
	}
	OnCloudAccountChanged.Broadcast(CloudAccount);
	if (bSignInChanged)
	{
		// Only refresh the selected browser-backed profile. Changing accounts must
		// not contact unrelated profiles or reuse another user's catalog.
		for (const FComfyBackendProfile& Profile : GetDefault<UComfySettings>()->Backends)
		{
			if (ComfyProfile::CanUsePage(Profile) && (ResolveApiKey(Profile).IsEmpty() || IsApiKeyRefused(Profile)))
			{
				if (Profile.Name == GetActiveBackend()) ProbeBackend(Profile.Name, FComfyBackendStatusDelegate());
				else Statuses.Remove(Profile.Name);
			}
		}
	}
	BroadcastCloudStatuses();
}

void UComfySubsystem::BroadcastCloudStatuses()
{
	for (const FComfyBackendProfile& Profile : GetDefault<UComfySettings>()->Backends)
	{
		if (Profile.Kind == EComfyBackendKind::Cloud)
		{
			if (const FComfyBackendStatus* Raw = Statuses.Find(Profile.Name))
			{
				OnBackendStatus.Broadcast(Decorate(*Raw));
			}
		}
	}
}

void UComfySubsystem::RefreshCloudAccount()
{
	OnCloudAccountRefreshRequested.Broadcast();
}

void UComfySubsystem::SetPageChannel(TSharedPtr<IComfyPageChannel> Channel)
{
	PageChannel = Channel;
	// Key-less Cloud backends run through the page, so they're rebuilt around the new one.
	for (const FComfyBackendProfile& Profile : GetDefault<UComfySettings>()->Backends)
	{
		if (Profile.Kind == EComfyBackendKind::Cloud)
		{
			BackendInstances.Remove(Profile.Name);
			BackendFingerprints.Remove(Profile.Name);
		}
	}
}

FComfyBackendStatus UComfySubsystem::GetLastStatus(FName Backend) const
{
	if (const FComfyBackendStatus* Found = Statuses.Find(Backend.IsNone() ? GetActiveBackend() : Backend))
	{
		return Decorate(*Found);
	}
	FComfyBackendStatus Unknown;
	Unknown.Backend = Backend;
	Unknown.Summary = TEXT("Not checked yet");
	return Unknown;
}

bool UComfySubsystem::SpendsCredits(FName Backend, const UComfyWorkflow* Workflow) const
{
	FComfyBackendProfile Profile;
	if (!GetBackendProfile(Backend, Profile))
	{
		return false;
	}
	if (Profile.Kind != EComfyBackendKind::Local) return true;
	if (!Workflow) return false;
	if (const auto* Status = Statuses.Find(Profile.Name); Status && Status->bCatalogChecked && !Status->NodeClasses.IsEmpty())
	{
		for (const auto& Node : Workflow->RequiredNodeClasses)
			if (Status->PartnerNodeClasses.Contains(Node)) return true;
	}
	return Workflow->bUsesPartnerNodes;
}

TArray<FString> UComfySubsystem::GetMissingNodeClasses(FName Backend, const UComfyWorkflow* Workflow) const
{
	TArray<FString> Missing;
	const FComfyBackendStatus* Status = Statuses.Find(Backend.IsNone() ? GetActiveBackend() : Backend);
	if (!Workflow || !Status || !Status->bCatalogChecked)
	{
		return Missing;
	}
	for (const FString& Class : Workflow->RequiredNodeClasses)
	{
		if (!Status->NodeClasses.Contains(Class))
		{
			Missing.Add(Class);
		}
	}
	return Missing;
}

TArray<FString> UComfySubsystem::GetInputOptions(FName Backend, const UComfyWorkflow* Workflow, const FString& InputName) const
{
	FComfyWorkflowInput Input;
	const FComfyBackendStatus* Status = Statuses.Find(Backend.IsNone() ? GetActiveBackend() : Backend);
	if (!Workflow || !Status || !Workflow->FindInput(InputName, Input))
	{
		return {};
	}
	const FString Class = Workflow->GetNodeClass(Input.NodeId);
	const auto* Catalog = Status->InputOptions.Find(Class + TEXT(".") + Input.InputName);
	if (!Catalog) return {};
	TArray<FString> Options = *Catalog;
	// Keep the form and agent schema in sync with GetDefaultInputValue. Prefer a real
	// catalog match (including a subfolder) and never change the cached backend status.
	const FString& Wanted = Input.Prefer.IsEmpty() ? Input.DefaultValue : Input.Prefer[0];
	if (ComfyProfile::CanDeferTatamiLora(*this, Backend, Class, Input, Wanted)
		&& ComfyTypes::MatchModel(Options, Input.Prefer).IsEmpty())
	{
		Options.AddUnique(Wanted);
	}
	return Options;
}

FString UComfySubsystem::GetDefaultInputValue(FName Backend, const UComfyWorkflow* Workflow, const FString& InputName) const
{
	FComfyWorkflowInput Input;
	if (!Workflow || !Workflow->FindInput(InputName, Input))
	{
		return FString();
	}
	if (Input.bLinked || Input.Type == EComfyInputType::File) return {};
	if (Input.Type != EComfyInputType::Model)
	{
		return Input.DefaultValue;
	}
	const TArray<FString> Options = GetInputOptions(Backend, Workflow, InputName);
	if (Input.Prefer.Num() > 0 && Options.Num() > 0)
	{
		// A workflow that names its models shouldn't quietly run with some other file.
		return ComfyTypes::MatchModel(Options, Input.Prefer);
	}
	return ComfyTypes::PickModel(Options, Input.Prefer, Input.DefaultValue);
}

TArray<FComfyWorkflowInput> UComfySubsystem::GetMissingModels(FName Backend, const UComfyWorkflow* Workflow, const TMap<FString, FString>& Inputs) const
{
	TArray<FComfyWorkflowInput> Missing;
	const FComfyBackendStatus* Status = Statuses.Find(Backend.IsNone() ? GetActiveBackend() : Backend);
	if (!Workflow || !Status)
	{
		return Missing;
	}
	for (const FComfyWorkflowInput& Input : Workflow->Inputs)
	{
		if (Input.bLinked || Input.Type != EComfyInputType::Model)
		{
			continue;
		}
		// An absent catalog entry is unknown. An explicit empty choice list means no models are installed.
		const FString Class = Workflow->GetNodeClass(Input.NodeId);
		const auto* Options = Status->InputOptions.Find(Class + TEXT(".") + Input.InputName);
		if (!Options)
		{
			continue;
		}
		const FString* Given = Inputs.Find(Input.Name);
		const FString Value = Given && !Given->IsEmpty() ? *Given : GetDefaultInputValue(Backend, Workflow, Input.Name);
		if (Value.IsEmpty() || (!Options->Contains(Value) && !ComfyProfile::CanDeferTatamiLora(*this, Backend, Class, Input, Value)))
		{
			Missing.Add(Input);
		}
	}
	return Missing;
}

FString UComfySubsystem::DescribeMissingModels(FName Backend, const TArray<FComfyWorkflowInput>& Missing)
{
	TArray<FString> Lines;
	for (const FComfyWorkflowInput& Input : Missing)
	{
		const FString File = !Input.Download.File.IsEmpty() ? Input.Download.File : Input.Prefer.Num() > 0 ? Input.Prefer[0] : Input.DefaultValue;
		FString Line = FString::Printf(TEXT("%s (%s)"), *File, *Input.Label);
		if (!Input.Download.Folder.IsEmpty())
		{
			Line += FString::Printf(TEXT(", %sin ComfyUI/models/%s"), Input.Download.Size.IsEmpty() ? TEXT("") : *(Input.Download.Size + TEXT(", ")), *Input.Download.Folder);
		}
		if (!Input.Download.Url.IsEmpty())
		{
			Line += FString::Printf(TEXT(": %s"), *Input.Download.Url);
		}
		Lines.Add(Line);
	}
	return FString::Printf(TEXT("%s doesn't have the models this workflow needs:\n%s"), *Backend.ToString(), *FString::Join(Lines, TEXT("\n")));
}

// ---------------------------------------------------------------------------------------------
// Jobs

TArray<UComfyJob*> UComfySubsystem::GetJobs() const
{
	TArray<UComfyJob*> Result;
	for (UComfyJob* Job : Jobs)
	{
		Result.Add(Job);
	}
	return Result;
}

UComfyJob* UComfySubsystem::FindJob(const FString& JobId) const
{
	for (UComfyJob* Job : Jobs)
	{
		if (Job && (Job->JobId == JobId || Job->RemoteId == JobId))
		{
			return Job;
		}
	}
	return nullptr;
}

void UComfySubsystem::ClearFinishedJobs()
{
	Jobs.RemoveAll([](const TObjectPtr<UComfyJob>& Job) { return !Job || (Job->IsFinished() && !Job->CanResume()); });
}

UComfyJob* UComfySubsystem::NewJob(FName Backend, const FString& Title)
{
	UComfyJob* Job = NewObject<UComfyJob>(this);
	Job->JobId = FString::Printf(TEXT("%s-%s"), *FDateTime::Now().ToString(TEXT("%Y%m%d-%H%M%S")), *FGuid::NewGuid().ToString(EGuidFormats::Digits).Left(6).ToLower());
	Job->Backend = Backend;
	Job->Title = Title;
	Job->CreatedAt = FDateTime::UtcNow();
	ObserveJob(Job);
	Jobs.Add(Job);
	OnJobAdded.Broadcast(Job);
	return Job;
}

void UComfySubsystem::ObserveJob(UComfyJob* Job)
{
	// Cloud runs spend free runs or credits, so the account shown in Comfy Studio is read again.
	TWeakObjectPtr<UComfySubsystem> WeakThis = this;
	Job->OnFinishedNative.AddLambda([WeakThis](UComfyJob* Finished)
	{
		if (Finished)
		{
			// Every run joins the project's history, kept beside its outputs.
			Finished->SaveRecord();
		}
		if (Finished && Finished->BackendKind == EComfyBackendKind::Cloud && WeakThis.IsValid())
		{
			WeakThis->RefreshCloudAccount();
		}
	});
}

UComfyJob* UComfySubsystem::RunWorkflowJson(const FString& ApiGraphJson, const TMap<FString, FString>& Inputs, FName Backend)
{
	FString Error;
	UComfyWorkflow* Workflow = UComfyWorkflow::CreateTransientFromJson(ApiGraphJson, Error);
	if (!Workflow)
	{
		UComfyJob* Job = NewJob(Backend.IsNone() ? GetActiveBackend() : Backend, TEXT("Inline workflow"));
		Job->Fail(Error);
		return Job;
	}
	return RunWorkflow(Workflow, Inputs, Backend);
}

UComfyJob* UComfySubsystem::RunWorkflowWithInputs(UComfyWorkflow* Workflow, const FComfyInputs& Inputs, FName Backend)
{
	if (!Workflow)
	{
		Workflow = Inputs.Workflow;
	}
	TMap<FString, FString> Values;
	FString Error;
	if (!UComfyInputsLibrary::ResolveComfyInputs(Workflow, Inputs, Values, Error))
	{
		UComfyJob* Job = NewJob(Backend.IsNone() ? GetActiveBackend() : Backend, Workflow ? Workflow->GetDisplayNameString() : TEXT("(no workflow)"));
		Job->Workflow = Workflow;
		Job->Fail(Error);
		return Job;
	}
	return RunWorkflow(Workflow, Values, Backend);
}

UComfyJob* UComfySubsystem::RunWorkflow(UComfyWorkflow* Workflow, const TMap<FString, FString>& Inputs, FName Backend)
{
	return RunWorkflowChecked(Workflow, Inputs, Backend, true);
}

UComfyJob* UComfySubsystem::RunWorkflowChecked(UComfyWorkflow* Workflow, const TMap<FString, FString>& Inputs, FName Backend, bool bAllowCreditSpend)
{
	const FName BackendName = Backend.IsNone() ? GetActiveBackend() : Backend;
	UComfyJob* Job = NewJob(BackendName, Workflow ? Workflow->GetDisplayNameString() : TEXT("(no workflow)"));
	Job->SourceWorkflow = Workflow;
	Job->Inputs = Inputs;
	if (Workflow)
	{
		Job->WorkflowPath = Workflow->HasAnyFlags(RF_Transient) ? FString() : Workflow->GetPathName();
		Job->WorkflowName = Workflow->GetDisplayNameString();
		Job->WorkflowSource = Workflow->SourceFile;
		Job->Workflow = DuplicateObject<UComfyWorkflow>(Workflow, Job);
		Job->Workflow->SetFlags(RF_Transient);
		Workflow = Job->Workflow;
		// Model files differ between machines and Cloud, so an unset model input takes this backend's best match.
		for (const FComfyWorkflowInput& Input : Workflow->Inputs)
		{
			const FString* Value = Inputs.Find(Input.Name);
			if (!Input.bLinked && Input.Type == EComfyInputType::Model && (!Value || Value->IsEmpty()))
			{
				Job->Inputs.Add(Input.Name, GetDefaultInputValue(BackendName, Workflow, Input.Name));
			}
		}
	}

	if (!Workflow)
	{
		Job->Fail(TEXT("No workflow given."));
		return Job;
	}
	FComfyBackendProfile Profile;
	if (!GetBackendProfile(BackendName, Profile))
	{
		if (const auto* Configured = GetDefault<UComfySettings>()->FindBackend(BackendName))
		{
			Job->Fail(ComfyProfile::Validate(*Configured));
			return Job;
		}
		Job->Fail(FString::Printf(TEXT("No backend named \"%s\". Backends: %s"), *BackendName.ToString(), *FString::JoinBy(GetBackendNames(), TEXT(", "), [](FName N) { return N.ToString(); })));
		return Job;
	}
	Job->BackendKind = Profile.Kind;
	Job->ProjectId = Profile.ProjectId;
	Job->bAllowCreditSpend = bAllowCreditSpend && Profile.bAllowCreditSpend;
	if (!Job->bAllowCreditSpend && Profile.Kind != EComfyBackendKind::Local)
	{
		Job->Fail(TEXT("This backend spends Comfy credits. Spending was not allowed."));
		return Job;
	}
	if (Profile.Kind != EComfyBackendKind::Local && (ResolveApiKey(Profile).IsEmpty() || IsApiKeyRefused(Profile))
		&& !(ComfyProfile::CanUsePage(Profile) && PageChannel.IsValid()))
	{
		Job->Fail(TEXT("This profile needs a valid API key. Project-scoped jobs cannot use page sign-in."));
		return Job;
	}
	if (Profile.Kind == EComfyBackendKind::Router)
	{
		Job->Fail(TEXT("For Router use Texture Generator, Run Tatami Router or Run Router Model. Choose Desktop, Cloud or a deployment for a ComfyUI graph."));
		return Job;
	}
	const TArray<FString> Missing = GetMissingNodeClasses(BackendName, Workflow);
	if (Job->bAllowCreditSpend && Missing.Num() > 0)
	{
		Job->Fail(FString::Printf(TEXT("%s doesn't have these nodes: %s. Install them (ComfyUI Manager) or run on another backend."), *BackendName.ToString(), *FString::Join(Missing, TEXT(", "))));
		return Job;
	}
	const TArray<FComfyWorkflowInput> MissingModels = GetMissingModels(BackendName, Workflow, Job->Inputs);
	if (Job->bAllowCreditSpend && MissingModels.Num() > 0)
	{
		Job->Fail(DescribeMissingModels(BackendName, MissingModels));
		return Job;
	}
	for (const FComfyWorkflowInput& Input : Workflow->Inputs)
	{
		const FString* Value = Inputs.Find(Input.Name);
		if (Input.Type == EComfyInputType::File && Value && !Value->IsEmpty() && !FPaths::FileExists(*Value))
		{
			Job->Fail(FString::Printf(TEXT("Input \"%s\": file not found: %s"), *Input.Name, **Value));
			return Job;
		}
	}

	// Check every field before discovery or upload. Freeze the random seeds for this job.
	Job->UsedInputs = MakeShared<FJsonObject>();
	FString Error;
	if (!Workflow->BuildGraph(Job->Inputs, {}, Error, Job->UsedInputs))
	{
		Job->Fail(Error);
		return Job;
	}
	for (const auto& Input : Workflow->Inputs)
	{
		if (Input.Type == EComfyInputType::Seed && !Input.bLinked)
		{
			const FString Given = Inputs.FindRef(Input.Name).TrimStartAndEnd();
			const bool bRandom = Given.IsEmpty() || Given == TEXT("-1") || Given == TEXT("random");
			Job->StudioInputs.Add(TEXT("seed_mode_") + Input.Name, bRandom ? TEXT("Random") : TEXT("Fixed"));
			const auto Seed = Job->UsedInputs->TryGetField(Input.Name);
			if (Seed && Seed->Type == EJson::Number) Job->Inputs.Add(Input.Name, Seed->AsString());
		}
	}
	if (Profile.Kind == EComfyBackendKind::Local && !ResolvedUrls.Contains(Profile.Name))
	{
		// Nothing has found this ComfyUI yet (a script or agent ran before Comfy Studio checked), so look for it first.
		TWeakObjectPtr<UComfyJob> WeakJob = Job;
		TWeakObjectPtr<UComfySubsystem> WeakThis = this;
		ResolveLocalProfile(Profile, false, [WeakJob, WeakThis](const FComfyBackendProfile& Resolved, const FString& NotFound, EComfyDesktopInstall)
		{
			UComfyJob* Job = WeakJob.Get();
			UComfySubsystem* This = WeakThis.Get();
			if (!Job || !This || Job->IsFinished())
			{
				return;
			}
			if (!NotFound.IsEmpty())
			{
				Job->Fail(NotFound);
				return;
			}
			This->StartJob(Job, Resolved);
		});
		return Job;
	}
	StartJob(Job, Profile);
	return Job;
}

void UComfySubsystem::StartJob(UComfyJob* Job, const FComfyBackendProfile& Profile)
{
	TSharedPtr<IComfyBackend> BackendImpl = GetOrCreateBackend(Profile);
	Job->BackendImpl = BackendImpl;
	if (Profile.Kind == EComfyBackendKind::Cloud || Profile.Kind == EComfyBackendKind::Deployment)
	{
		Job->bBrowserJob = !BackendImpl->HasApiKey() && ComfyProfile::CanUsePage(Profile) && PageChannel.IsValid();
		Job->RecoveryScope = RecoveryScopeFor(Job, Profile, ResolveApiKey(Profile));
		Job->OutputBindings = Job->Workflow->Outputs;
	}

	if (!Job->bAllowCreditSpend)
	{
		// Check the actual backend chosen for this job. Never reuse a stale catalog to permit a run.
		Statuses.Remove(Profile.Name);
		TWeakObjectPtr<UComfyJob> WeakJob = Job;
		TWeakObjectPtr<UComfySubsystem> WeakThis = this;
		BackendImpl->Probe([WeakJob, WeakThis, BackendImpl](const FComfyBackendStatus& Status)
		{
			auto* Current = WeakJob.Get();
			auto* This = WeakThis.Get();
			if (!Current || !This || Current->IsFinished()) return;
			This->Statuses.Add(Current->Backend, Status);
			if (!Status.bReachable || !Status.bCatalogChecked || Status.NodeClasses.IsEmpty())
			{
				Current->Fail(TEXT("Cannot verify credit use without a current node catalog."));
				return;
			}
			for (const auto& Node : Current->Workflow->RequiredNodeClasses)
			{
				if (!Status.NodeClasses.Contains(Node) || Status.PartnerNodeClasses.Contains(Node))
				{
					Current->Fail(TEXT("Unknown or paid node while credit spending is disabled: ") + Node);
					return;
				}
			}
			const auto Missing = This->GetMissingModels(Current->Backend, Current->Workflow, Current->Inputs);
			if (!Missing.IsEmpty())
			{
				Current->Fail(DescribeMissingModels(Current->Backend, Missing));
				return;
			}
			This->BeginUploads(Current);
		});
		return;
	}
	BeginUploads(Job);
}

void UComfySubsystem::BeginUploads(UComfyJob* Job)
{
	if (Job->IsFinished()) return;
	// Files to upload first: File inputs given a path on disk.
	TArray<TPair<FString, FString>> PendingFiles;
	for (const FComfyWorkflowInput& Input : Job->Workflow->Inputs)
	{
		const FString* Value = Job->Inputs.Find(Input.Name);
		if (Input.Type == EComfyInputType::File && Value && !Value->IsEmpty())
		{
			PendingFiles.Emplace(Input.Name, *Value);
		}
	}
	if (PendingFiles.Num() > 0)
	{
		Job->SetState(EComfyJobState::Uploading);
	}
	UploadInputs(Job, Job->BackendImpl, MoveTemp(PendingFiles), {});
}

void UComfySubsystem::UploadInputs(UComfyJob* Job, TSharedPtr<IComfyBackend> Backend, TArray<TPair<FString, FString>> PendingFiles, TMap<FString, TSharedPtr<FJsonValue>> References)
{
	if (Job->IsFinished())
	{
		return;
	}
	if (PendingFiles.Num() == 0)
	{
		SubmitGraph(Job, Backend, References);
		return;
	}
	const TPair<FString, FString> Next = PendingFiles.Pop();
	TWeakObjectPtr<UComfyJob> WeakJob = Job;
	TWeakObjectPtr<UComfySubsystem> WeakThis = this;
	Backend->UploadFile(Next.Value, [WeakJob, WeakThis, Backend, PendingFiles, References, Name = Next.Key](bool bOk, TSharedPtr<FJsonValue> Value, const FString& Error) mutable
	{
		UComfyJob* Job = WeakJob.Get();
		UComfySubsystem* This = WeakThis.Get();
		if (!Job || !This)
		{
			return;
		}
		if (!bOk)
		{
			Job->Fail(Error);
			return;
		}
		References.Add(Name, Value);
		This->UploadInputs(Job, Backend, MoveTemp(PendingFiles), MoveTemp(References));
	});
}

void UComfySubsystem::SubmitGraph(UComfyJob* Job, TSharedPtr<IComfyBackend> Backend, const TMap<FString, TSharedPtr<FJsonValue>>& References)
{
	FString Error;
	const TSharedPtr<FJsonObject> Graph = Job->Workflow->BuildGraph(Job->Inputs, References, Error);
	if (!Graph.IsValid())
	{
		Job->Fail(Error);
		return;
	}
	// Retain the server-assigned image name for reopening the graph on the
	// same backend. API v2 asset objects stay scoped to the upload request.
	if (Job->StudioInputs.Contains(TEXT("generator")))
	{
		if (const auto* Ref = References.Find(TEXT("image")); Ref && *Ref && (*Ref)->Type == EJson::String)
			Job->StudioInputs.Add(TEXT("uploaded_image"), (*Ref)->AsString());
	}
	Job->SetState(EComfyJobState::Queued);
	if (!Job->RecoveryScope.IsEmpty())
	{
		const auto& Profile = Backend->GetProfile();
		if (Job->RecoveryScope != RecoveryScopeFor(Job, Profile, ResolveApiKey(Profile)))
		{
			Job->Fail(TEXT("Comfy credentials or workspace changed before submission. Check the profile and run again."));
			return;
		}
		if (Job->bBrowserJob && !Job->SaveRecord())
		{
			Job->Fail(TEXT("Cannot checkpoint the Cloud job. Check the project's Saved folder. Nothing was submitted."));
			return;
		}
	}
	TWeakObjectPtr<UComfyJob> WeakJob = Job;
	TWeakObjectPtr<UComfySubsystem> WeakThis = this;
	Backend->Submit(Job, Graph.ToSharedRef(), [WeakJob, WeakThis, Backend](bool bOk, const FString& SubmitError)
	{
		UComfyJob* Job = WeakJob.Get();
		UComfySubsystem* This = WeakThis.Get();
		if (!Job || !This || Job->IsFinished())
		{
			return;
		}
		if (!bOk)
		{
			if (Job->CanDetach()) Job->Interrupt(SubmitError);
			else Job->Fail(SubmitError);
			return;
		}
		UE_LOG(LogComfy, Log, TEXT("Job %s submitted to %s as %s"), *Job->JobId, *Job->Backend.ToString(), *Job->RemoteId);
		if (Job->CanDetach()) Job->SaveRecord();
		This->PollJob(Job, Backend, FPlatformTime::Seconds());
	});
}

void UComfySubsystem::PollJob(UComfyJob* Job, TSharedPtr<IComfyBackend> Backend, double StartSeconds)
{
	if (Job->IsFinished())
	{
		return;
	}
	if (Job->bBrowserJob && Job->CanDetach() && Job->RecoveryScope != RecoveryScopeFor(Job, Backend->GetProfile(), {}))
	{
		Job->Interrupt(TEXT("The active Cloud account changed. Return to the original workspace to resume."));
		return;
	}
	const UComfySettings* Settings = GetDefault<UComfySettings>();
	if (FPlatformTime::Seconds() - StartSeconds > Settings->JobTimeoutMinutes * 60.0)
	{
		if (Job->CanDetach())
		{
			Job->Interrupt(TEXT("Tracking timed out. Resume to check the original request."));
			return;
		}
		Backend->CancelJob(Job);
		Job->Fail(FString::Printf(TEXT("Timed out after %d minutes. Raise the limit in Project Settings > Plugins > Comfy."), Settings->JobTimeoutMinutes));
		return;
	}
	TWeakObjectPtr<UComfyJob> WeakJob = Job;
	TWeakObjectPtr<UComfySubsystem> WeakThis = this;
	const float Base = Settings->PollIntervalSeconds;
	const uint32 Attempt = Job->RecoveryAttempt;
	Backend->Poll(Job, [WeakJob, WeakThis, Backend, StartSeconds, Base, Attempt](EComfyPollResult Result, const FString& Error, float NextPoll)
	{
		UComfyJob* Job = WeakJob.Get();
		UComfySubsystem* This = WeakThis.Get();
		if (!Job || !This || Job->IsFinished() || Job->RecoveryAttempt != Attempt)
		{
			return;
		}
		switch (Result)
		{
		case EComfyPollResult::Pending:
			ComfyHttp::Delay(FMath::Max(Base, NextPoll), [WeakJob, WeakThis, Backend, StartSeconds, Attempt]()
			{
				if (WeakJob.IsValid() && WeakThis.IsValid() && WeakJob->RecoveryAttempt == Attempt)
				{
					WeakThis->PollJob(WeakJob.Get(), Backend, StartSeconds);
				}
			});
			break;
		case EComfyPollResult::Failed:
			Job->Fail(Error);
			break;
		case EComfyPollResult::Canceled:
			Job->ConfirmCanceled(Error);
			break;
		case EComfyPollResult::Done:
			Job->bCancellationPending = false;
			Job->bGenerationCompleted = true;
			if (Job->Outputs.Num() == 0)
			{
				Job->Fail(TEXT("The workflow finished but produced no files. Check that it ends in a Save node."));
				return;
			}
			// The original workflow asset may no longer be installed or may have changed.
			if (!Job->Workflow)
			{
				for (auto& File : Job->Outputs)
				{
					const auto* Output = Job->OutputBindings.FindByPredicate([&File](const FComfyWorkflowOutput& Item)
						{ return !Item.NodeId.IsEmpty() && Item.NodeId == File.NodeId; });
					if (!Output) continue;
					File.Name = Output->Name;
					File.Role = Output->Role;
					File.ImportRule = Output->ImportRule;
					if (File.Kind == EComfyOutputKind::File) File.Kind = Output->Kind;
				}
			}
			Job->SetState(EComfyJobState::Downloading);
			This->DownloadOutputs(Job, Backend, 0);
			break;
		}
	});
}

void UComfySubsystem::DownloadOutputs(UComfyJob* Job, TSharedPtr<IComfyBackend> Backend, int32 Index)
{
	if (Job->IsFinished())
	{
		return;
	}
	while (Job->Outputs.IsValidIndex(Index) && Job->CanReuseDownloadedOutput(Job->Outputs[Index])) ++Index;
	if (Job->bBrowserJob && Job->CanDetach() && Job->RecoveryScope != RecoveryScopeFor(Job, Backend->GetProfile(), {}))
	{
		Job->Interrupt(TEXT("The active Cloud account changed. Return to the original workspace to collect this result."));
		return;
	}
	if (!Job->Outputs.IsValidIndex(Index))
	{
		Job->Complete();
		return;
	}
	FComfyProgress Progress = Job->Progress;
	Progress.Message = FString::Printf(TEXT("Downloading %d/%d"), Index + 1, Job->Outputs.Num());
	Job->SetProgress(Progress);

	TWeakObjectPtr<UComfyJob> WeakJob = Job;
	TWeakObjectPtr<UComfySubsystem> WeakThis = this;
	if (Job->IsFinished()) return;
	// Backends write to the supplied path before notifying us. A late transfer from
	// a detached attempt must never overwrite the successfully resumed output.
	FComfyOutputFile Transfer = Job->Outputs[Index];
	FString Staged;
	if (Job->CanDetach())
	{
		Staged = Job->GetOutputDirectory() / (TEXT(".transfer-") + FGuid::NewGuid().ToString(EGuidFormats::Digits));
		Transfer.LocalPath = Staged;
	}
	Backend->Download(Transfer, [WeakJob, WeakThis, Backend, Index, Staged, Attempt = Job->RecoveryAttempt](bool bOk, const FString& Error)
	{
		UComfyJob* Job = WeakJob.Get();
		UComfySubsystem* This = WeakThis.Get();
		if (!Staged.IsEmpty())
		{
			if (!Job || !This || Job->IsFinished() || Job->RecoveryAttempt != Attempt || !bOk)
				IFileManager::Get().Delete(*Staged, false, false, true);
			else if (IFileManager::Get().FileSize(*Staged) <= 0
				|| !IFileManager::Get().Move(*Job->Outputs[Index].LocalPath, *Staged, true, false, false, true))
			{
				IFileManager::Get().Delete(*Staged, false, false, true);
				Job->FailTransfer(TEXT("The downloaded output is empty or could not be saved."));
				return;
			}
		}
		if (!Job || !This || Job->IsFinished() || Job->RecoveryAttempt != Attempt)
		{
			return;
		}
		if (!bOk)
		{
			Job->FailTransfer(Error);
			return;
		}
		Job->MarkOutputDownloaded(Job->Outputs[Index]);
		This->DownloadOutputs(Job, Backend, Index + 1);
	});
}

// ---------------------------------------------------------------------------------------------
// Comfy Router

namespace ComfyRouterPrivate
{
	static FString ModelPath(const FComfyBackendProfile& Profile, const FString& ModelId)
	{
		FString Provider, Model;
		ModelId.Split(TEXT("/"), &Provider, &Model);
		return Profile.BaseUrl + TEXT("/v2/models/") + ComfyHttp::UrlEncode(Provider) + TEXT("/") + ComfyHttp::UrlEncode(Model);
	}

	using ComfyOutputs::ExtensionFromContentType;

	static bool ValidId(const FString& Id)
	{
		FString Provider, Model;
		if (!Id.Split(TEXT("/"), &Provider, &Model) || Provider.IsEmpty() || Model.IsEmpty() || Model.Contains(TEXT("/"))
			|| Provider == TEXT(".") || Provider == TEXT("..") || Model == TEXT(".") || Model == TEXT("..")) return false;
		for (TCHAR C : Id)
			if (!FChar::IsAlnum(C) && !FCString::Strchr(TEXT("-_./:"), C)) return false;
		return true;
	}

	static void RequestQuote(const FComfyBackendProfile& Profile, const FString& Key, const FString& Model,
		const TSharedPtr<FJsonObject>& Body, TFunction<void(bool, const FComfyCreditQuote&, const FString&)> Done)
	{
		const FString Url = ModelPath(Profile, Model) + TEXT("/estimate");
		ComfyHttp::SendJson(TEXT("POST"), Url, {{TEXT("Authorization"), TEXT("Bearer ") + Key}}, Body.ToSharedRef(),
			[Done = MoveTemp(Done), Url](const ComfyHttp::FResponse& Reply)
		{
			if (!Reply.IsOk() || !Reply.Json || !Reply.Raw || !ComfyHttp::IsSameOrigin(Url, Reply.Raw->GetEffectiveURL()))
			{
				Done(false, {}, FString::Printf(TEXT("Router could not quote this request (HTTP %d). No generation was submitted."), Reply.Code));
				return;
			}
			Done(true, FComfyCreditQuote::Parse(Reply.Json), {});
		});
	}

	static void ReadCharge(UComfyJob* Job, const ComfyHttp::FResponse& Response, const FString& BaseUrl)
	{
		if (!Response.Raw || !ComfyHttp::IsSameOrigin(BaseUrl, Response.Raw->GetEffectiveURL())) return;
		const double Previous = Job->Credits.ReportedCredits;
		Job->Credits.ReadReported(Response.Raw->GetHeader(TEXT("X-Comfy-Credits-Used")));
		if (Previous != Job->Credits.ReportedCredits) Job->SaveRecord();
	}
}

void UComfySubsystem::QuoteRouterModelNative(const FString& ModelId, const FString& RequestJson,
	TFunction<void(bool, const FComfyCreditQuote&, const FString&)> Done, FName Backend)
{
	FComfyBackendProfile Profile;
	TSharedPtr<FJsonObject> Body;
	if (!FindRouterProfile(Backend, Profile) || !ComfyRouterPrivate::ValidId(ModelId) || !ComfyJson::Parse(RequestJson, Body))
	{
		Done(false, {}, TEXT("Choose a valid Router profile, model ID and JSON request object."));
		return;
	}
	const FString Key = ResolveApiKey(Profile);
	if (Key.IsEmpty() || IsApiKeyRefused(Profile))
	{
		Done(false, {}, TEXT("Router needs a valid API key to quote the request."));
		return;
	}
	ComfyRouterPrivate::RequestQuote(Profile, Key, ModelId, Body, MoveTemp(Done));
}

UComfyJob* UComfySubsystem::RunRouterModelFromSchema(const FString& SchemaJson, const FString& InputsJson, FName Backend, bool bAllowCreditSpend)
{
	FString Model, Body, Used, Error;
	FComfyBackendProfile Profile;
	if (!FindRouterProfile(Backend, Profile)) Error = TEXT("No valid Router profile.");
	else if (!bAllowCreditSpend || !Profile.bAllowCreditSpend) Error = TEXT("Router spends Comfy credits. Spending was not allowed.");
	else if (UComfyRouterModel::BuildRouterRequest(SchemaJson, InputsJson, Model, Body, Used, Error))
	{
		auto* Job = RunRouterModel(Model, Body, Profile.Name);
		ComfyJson::Parse(ComfyPrivacyFilter::SanitizeJson(Used), Job->UsedInputs);
		if (Job->UsedInputs)
		{
			for (auto It = Job->UsedInputs->Values.CreateIterator(); It; ++It)
			{
				if ((It.Value()->Type == EJson::String && It.Value()->AsString().StartsWith(TEXT("data:")))
					|| (ComfyTatamiRouter::IsModel(Model) && It.Key() == TEXT("image_url"))) It.RemoveCurrent();
			}
		}
		return Job;
	}
	auto* Failed = NewJob(Backend, TEXT("Router model"));
	Failed->BackendKind = EComfyBackendKind::Router;
	Failed->Fail(Error);
	return Failed;
}

UComfyJob* UComfySubsystem::RunTatamiRouter(bool bText, const FString& Prompt, int64 Seed, const FString& ImageFile,
	FName Backend, bool bAllowCreditSpend)
{
	return RunTatamiRouterWithQuote(bText, Prompt, Seed, ImageFile, Backend, bAllowCreditSpend, {});
}

UComfyJob* UComfySubsystem::RunTatamiRouterWithQuote(bool bText, const FString& Prompt, int64 Seed, const FString& ImageFile,
	FName Backend, bool bAllowCreditSpend, TFunction<bool(const FComfyCreditQuote&)> Confirm)
{
	FComfyBackendProfile Profile;
	const bool bFound = FindRouterProfile(Backend, Profile);
	UComfyJob* Job = NewJob(bFound ? Profile.Name : Backend, bText ? TEXT("Text to Material") : TEXT("Image to Material"));
	Job->BackendKind = EComfyBackendKind::Router;
	Job->ModelId = ComfyTatamiRouter::ModelId(bText);
	Job->WorkflowName = Job->Title;
	// Reopen the corresponding native form in Recents. There is no executable ComfyUI graph.
	Job->WorkflowSource = bText ? TEXT("image_tatami_t2mat.json") : TEXT("image_tatami_i2mat.json");
	Job->bAllowCreditSpend = bFound && bAllowCreditSpend && Profile.bAllowCreditSpend;
	if (!bFound || !Job->bAllowCreditSpend)
	{
		Job->Fail(bFound ? TEXT("Router spends Comfy credits. Spending was not allowed.") : TEXT("No valid Router profile."));
		return Job;
	}
	const FString Key = ResolveApiKey(Profile);
	if (Key.IsEmpty() || IsApiKeyRefused(Profile))
	{
		Job->Fail(TEXT("Comfy Router needs a valid API key. Open Editor Preferences > Plugins > Comfy."));
		return Job;
	}
	if (bText)
	{
		FString Error;
		const auto Body = ComfyTatamiRouter::TextRequest(Prompt, Seed, Error);
		if (!Body) { Job->Fail(Error); return Job; }
		Job->Inputs.Add(TEXT("prompt"), Prompt);
		Job->Inputs.Add(TEXT("seed"), LexToString(Seed));
		Job->UsedInputs = Body;
		SubmitRouterRequest(Job, Profile, Key, Body, MoveTemp(Confirm));
		return Job;
	}

	// Validate before attaching to history. Only a user-selected local file can be uploaded.
	if (ImageFile.IsEmpty() || FPaths::IsRelative(ImageFile) || !FPaths::FileExists(ImageFile))
	{
		Job->Fail(TEXT("Select an existing local texture to send to Tatami."));
		return Job;
	}
	Job->Inputs.Add(TEXT("image"), ImageFile);
	ComfyTatamiUpload::Upload(Job, Profile, Key, ImageFile,
		[WeakThis = TWeakObjectPtr<UComfySubsystem>(this), WeakJob = TWeakObjectPtr<UComfyJob>(Job), Profile, Key, Confirm = MoveTemp(Confirm)]
		(const FString& SignedUrl, const FString& UploadError)
		{
			auto* This = WeakThis.Get();
			auto* Pending = WeakJob.Get();
			if (!This || !Pending || Pending->IsFinished()) return;
			if (!UploadError.IsEmpty()) { Pending->Fail(UploadError); return; }
			FComfyBackendProfile Current;
			if (!This->FindRouterProfile(Profile.Name, Current) || !Current.bAllowCreditSpend || Current.BaseUrl != Profile.BaseUrl
				|| !This->ResolveApiKey(Current).Equals(Key, ESearchCase::CaseSensitive) || This->IsApiKeyRefused(Current))
			{
				Pending->Fail(TEXT("Router settings changed during upload. Check the selected profile before running again."));
				return;
			}
			FString Error;
			const auto Body = ComfyTatamiRouter::ImageRequest(SignedUrl, Error);
			if (!Body) { Pending->Fail(Error); return; }
			This->SubmitRouterRequest(Pending, Profile, Key, Body, Confirm);
		});
	return Job;
}

UComfyJob* UComfySubsystem::RunRouterModel(const FString& ModelId, const FString& RequestJson, FName Backend)
{
	using namespace ComfyRouterPrivate;

	FComfyBackendProfile Profile;
	const bool bFound = FindRouterProfile(Backend, Profile);
	UComfyJob* Job = NewJob(bFound ? Profile.Name : Backend, ModelId);
	Job->ModelId = ModelId;
	Job->BackendKind = EComfyBackendKind::Router;
	if (!bFound)
	{
		Job->Fail(TEXT("Select a valid Comfy Router profile or specify its name. Multiple Router profiles require an explicit selection."));
		return Job;
	}
	if (!Profile.bAllowCreditSpend || !ValidId(ModelId))
	{
		Job->Fail(TEXT("Router credit spending is disabled or the model id is invalid."));
		return Job;
	}
	const FString Key = ResolveApiKey(Profile);
	if (Key.IsEmpty())
	{
		Job->Fail(TEXT("Comfy Router needs an API key. Add one in Editor Preferences > Plugins > Comfy, or set COMFY_API_KEY."));
		return Job;
	}
	TSharedPtr<FJsonObject> Body;
	if (!ComfyJson::Parse(RequestJson, Body))
	{
		Job->Fail(TEXT("The request body isn't a JSON object."));
		return Job;
	}

	// Record the provider parameters before dispatch. Keep exact numeric seeds and nested values.
	if (ComfyJson::Parse(ComfyPrivacyFilter::SanitizeJson(RequestJson), Job->UsedInputs))
	{
		for (const auto& Field : Job->UsedInputs->Values)
		{
			const auto& Value = Field.Value;
			FString Saved = Value->Type == EJson::String ? Value->AsString() : ComfyJson::Canonical(Value);
			if (Saved != TEXT("[private]") && Saved != TEXT("[inline data]")) Job->Inputs.Add(FString(Field.Key), MoveTemp(Saved));
		}
	}
	SubmitRouterRequest(Job, Profile, Key, Body);
	return Job;
}

void UComfySubsystem::SubmitRouterRequest(UComfyJob* Job, const FComfyBackendProfile& Profile, const FString& Key,
	const TSharedPtr<FJsonObject>& Body, TFunction<bool(const FComfyCreditQuote&)> Confirm)
{
	if (Job->IsFinished()) return;
	const auto* Settings = GetDefault<UComfySettings>();
	if (!Confirm && Settings->RouterBatchCreditLimit == 0 && Settings->RouterProjectCreditLimit == 0)
	{
		DispatchRouterRequest(Job, Profile, Key, Body);
		return;
	}
	ComfyRouterPrivate::RequestQuote(Profile, Key, Job->ModelId, Body,
		[WeakThis = TWeakObjectPtr<UComfySubsystem>(this), WeakJob = TWeakObjectPtr<UComfyJob>(Job), Profile, Key,
			Body, Confirm = MoveTemp(Confirm)](bool bOk, const FComfyCreditQuote& Quote, const FString& QuoteError)
	{
		auto* This = WeakThis.Get();
		auto* Pending = WeakJob.Get();
		if (!Pending || Pending->IsFinished() || !This) return;
		if (!bOk) { Pending->Fail(QuoteError); return; }
		Pending->Credits.Quote = Quote;
		FString Error;
		if (!This->CheckRouterBudget(Quote, 1, Error)) { Pending->Fail(Error); return; }
		if (Confirm && !Confirm(Quote)) { if (WeakJob.IsValid()) WeakJob->Cancel(); return; }
		if (!WeakJob.IsValid() || !WeakThis.IsValid() || Pending->IsFinished()) return;
		FComfyBackendProfile Current;
		if (!This->FindRouterProfile(Profile.Name, Current) || !Current.bAllowCreditSpend
			|| !Current.BaseUrl.Equals(Profile.BaseUrl, ESearchCase::CaseSensitive)
			|| !This->ResolveApiKey(Current).Equals(Key, ESearchCase::CaseSensitive) || This->IsApiKeyRefused(Current))
		{
			Pending->Fail(TEXT("Router settings changed during the quote. Check the profile before running again."));
			return;
		}
		This->DispatchRouterRequest(Pending, Profile, Key, Body);
	});
}

void UComfySubsystem::DispatchRouterRequest(UComfyJob* Job, const FComfyBackendProfile& Profile, const FString& Key,
	const TSharedPtr<FJsonObject>& Body)
{
	using namespace ComfyRouterPrivate;
	if (Job->IsFinished()) return;
	const FString ModelId = Job->ModelId;
	Job->IdempotencyKey = ComfyHttp::NewIdempotencyKey();
	Job->RecordGraph(Body);
	const ComfyHttp::FHeaders Headers = { { TEXT("Authorization"), TEXT("Bearer ") + Key }, { TEXT("Idempotency-Key"), Job->IdempotencyKey } };
	TWeakObjectPtr<UComfyJob> WeakJob = Job;
	TWeakObjectPtr<UComfySubsystem> WeakThis = this;
	Job->SetState(EComfyJobState::Queued);
	// An image submission may already have a listener that cancels during this broadcast.
	if (Job->IsFinished()) return;
	// Recheck after any modal or state listener. Reserve synchronously on the game thread.
	FString BudgetError;
	if (!CheckRouterBudget(Job->Credits.Quote, 1, BudgetError)) { Job->Fail(BudgetError); return; }
	Job->Credits.bSubmitted = true;
	Job->RecoveryScope = RecoveryScopeFor(Job, Profile, Key);
	if (!Job->SaveRecord())
	{
		Job->Credits.bSubmitted = false;
		Job->Fail(TEXT("Cannot checkpoint the Router request. Check the project's Saved folder. Nothing was submitted."));
		return;
	}
	ComfyHttp::SendJson(TEXT("POST"), ModelPath(Profile, ModelId) + TEXT("/requests"), Headers, Body.ToSharedRef(), [WeakJob, WeakThis, Profile, Key, ModelId](const ComfyHttp::FResponse& Response)
	{
		UComfyJob* Job = WeakJob.Get();
		UComfySubsystem* This = WeakThis.Get();
		if (!Job || !This) return;
		if (Response.IsOk() && Response.Json)
		{
			const TSharedPtr<FJsonObject>* Estimate = nullptr;
			if (Response.Json->TryGetObjectField(TEXT("estimate"), Estimate))
			{
				const FComfyCreditQuote Admission = FComfyCreditQuote::Parse(*Estimate);
				if (Admission.IsKnown() || !Job->Credits.Quote.IsKnown()) Job->Credits.Quote = Admission;
			}
		}
		else if (Response.Raw && ComfyHttp::IsSameOrigin(Profile.BaseUrl, Response.Raw->GetEffectiveURL()))
		{
			// Only documented pre-dispatch rejections release the reservation. Other
			// failures may still be charged even when no result was received.
			const FString ErrorType = Response.Raw->GetHeader(TEXT("X-Comfy-Error-Type"));
			Job->Credits.bRejectedBeforeDispatch = Response.Code == 402 || Response.Code == 403 || Response.Code == 404
				|| (Response.Code == 400 && ErrorType == TEXT("invalid_input"))
				|| (Response.Code == 429 && ErrorType == TEXT("rate_limited"))
				|| (Response.Code == 422 && Response.Raw->GetHeader(TEXT("X-Comfy-Upstream-Status")).IsEmpty());
		}
		ComfyRouterPrivate::ReadCharge(Job, Response, Profile.BaseUrl);
		if (!Response.IsOk() || !ComfyBackendShared::ReadId(Response.Json, TEXT("request_id"), Job->RemoteId))
		{
			Job->Fail(Response.Describe(FString::Printf(TEXT("Submitting to %s"), *ModelId))
				+ TEXT(" Check the request before retrying. Idempotency key: ") + Job->IdempotencyKey);
			return;
		}
		const bool bCanceledLocally = Job->State == EComfyJobState::Canceled;
		if (bCanceledLocally) Job->NoteLateCancellation();
		else Job->SaveRecord();
		const FString RequestUrl = ModelPath(Profile, ModelId) + TEXT("/requests/") + ComfyHttp::UrlEncode(Job->RemoteId);
		auto ControlUrl = [&](const TCHAR* Field, const FString& Default)
		{
			FString Link;
			if (!Response.Json->TryGetStringField(Field, Link)) return Default;
			FString Url = ComfyHttp::ResolveLink(Profile.BaseUrl, Link);
			// Untrusted links may never redirect a bearer token to a different origin.
			return ComfyHttp::IsSameOrigin(Profile.BaseUrl, Url) ? Url : Default;
		};
		const FString StatusUrl = ControlUrl(TEXT("status_url"), RequestUrl + TEXT("/status"));
		const FString ResponseUrl = ControlUrl(TEXT("response_url"), RequestUrl);
		const FString CancelUrl = ControlUrl(TEXT("cancel_url"), RequestUrl + TEXT("/cancel"));
		Job->CancelHandler = [CancelUrl, Key]()
		{
			ComfyHttp::Send(TEXT("PUT"), CancelUrl, { { TEXT("Authorization"), TEXT("Bearer ") + Key } }, [](const ComfyHttp::FResponse&) {});
		};
		if (bCanceledLocally)
		{
			Job->CancelHandler();
			return;
		}
		This->RouterPoll(Job, Profile, Key, StatusUrl, ResponseUrl, FPlatformTime::Seconds());
	});
}

FString UComfySubsystem::RecoveryScopeFor(const UComfyJob* Job, const FComfyBackendProfile& Profile, const FString& Key) const
{
	// A profile name is editable and an environment variable may point at a different
	// account after restart. Bind the checkpoint to the actual identity used at dispatch.
	auto Scope = MakeShared<FJsonObject>();
	Scope->SetStringField(TEXT("job"), Job->JobId);
	Scope->SetStringField(TEXT("profile"), Profile.Name.ToString());
	Scope->SetStringField(TEXT("url"), Profile.BaseUrl);
	Scope->SetStringField(TEXT("project"), Profile.ProjectId);
	Scope->SetStringField(TEXT("model"), Job->ModelId);
	Scope->SetNumberField(TEXT("kind"), int32(Profile.Kind));
	if (Job->bBrowserJob)
	{
		if (!CloudAccount.bSignedIn || (CloudAccount.Email.IsEmpty() && CloudAccount.WorkspaceId.IsEmpty())) return {};
		Scope->SetStringField(TEXT("account"), CloudAccount.Email);
		Scope->SetStringField(TEXT("workspace"), CloudAccount.WorkspaceId.IsEmpty() ? CloudAccount.Workspace : CloudAccount.WorkspaceId);
	}
	else
	{
		if (Key.IsEmpty()) return {};
		Scope->SetStringField(TEXT("credential"), Key);
	}
	return ComfyJson::Digest(Scope);
}

bool UComfySubsystem::DetachJob(UComfyJob* Job, FString& Error)
{
	Error.Reset();
	if (!IsValid(Job) || !Jobs.Contains(Job) || !Job->CanDetach())
	{
		Error = TEXT("Wait for an acknowledged Cloud or Router request before detaching.");
		return false;
	}
	if (!Job->SaveRecord())
	{
		Error = TEXT("Could not save the request ID. Check the project's Saved folder. Tracking continues.");
		return false;
	}
	Job->Interrupt(TEXT("Tracking stopped. Resume to check the existing request without generating again."));
	return true;
}

bool UComfySubsystem::ResumeJob(UComfyJob* Job, FString& Error, bool bFetchVariant)
{
	Error.Reset();
	if (!IsValid(Job) || !Jobs.Contains(Job) || Job->Backend.IsNone() || Job->RemoteId.IsEmpty()
		|| (bFetchVariant ? !Job->Succeeded() || Job->BackendKind != EComfyBackendKind::Router : !Job->CanResume()))
	{
		Error = TEXT("This run has no recoverable request. Check the original backend before starting a new run.");
		return false;
	}
	FComfyBackendProfile Profile;
	if (!GetBackendProfile(Job->Backend, Profile) || Profile.Kind != Job->BackendKind || Profile.ProjectId != Job->ProjectId
		|| (Profile.Kind != EComfyBackendKind::Router && Profile.Kind != EComfyBackendKind::Cloud && Profile.Kind != EComfyBackendKind::Deployment))
	{
		Error = TEXT("Restore this run's original backend profile and project before resuming.");
		return false;
	}
	const bool bRouter = Profile.Kind == EComfyBackendKind::Router;
	const FString Key = ResolveApiKey(Profile);
	if (Job->RecoveryScope.IsEmpty() || Job->RecoveryScope != RecoveryScopeFor(Job, Profile, Key)
		|| (bRouter && !ComfyRouterPrivate::ValidId(Job->ModelId))
		|| (Job->bBrowserJob && (!PageChannel || !PageChannel->IsReady()))
		|| (!Job->bBrowserJob && IsApiKeyRefused(Profile)))
	{
		Error = TEXT("Resume requires the original server and API key or the original signed-in Cloud workspace.");
		return false;
	}

	// The first attempt already notified its one-shot listeners. Do not re-run import,
	// replacement or Blueprint completion actions when fetching an existing result.
	Job->OnFinishedNative.Clear();
	Job->OnCompleted.Clear();
	Job->OnFailed.Clear();
	ObserveJob(Job);
	++Job->RecoveryAttempt;
	Job->bFetchingVariant = bFetchVariant;
	if (bFetchVariant) Job->PreviousOutputs = Job->Outputs;
	Job->ErrorMessage.Reset();
	Job->bTransferFailed = false;
	Job->FinishedAt = FDateTime();
	Job->Progress = FComfyProgress();
	Job->State = EComfyJobState::Pending;
	if (bRouter)
	{
		const FString Url = ComfyRouterPrivate::ModelPath(Profile, Job->ModelId) + TEXT("/requests/") + ComfyHttp::UrlEncode(Job->RemoteId);
		Job->CancelHandler = [Url, Key]()
		{
			ComfyHttp::Send(TEXT("PUT"), Url + TEXT("/cancel"), {{TEXT("Authorization"), TEXT("Bearer ") + Key}}, [](const ComfyHttp::FResponse&) {});
		};
		Job->SetState(EComfyJobState::Queued);
		if (Job->bGenerationCompleted) RouterCollect(Job, Profile, Key, Url, FPlatformTime::Seconds());
		else RouterPoll(Job, Profile, Key, Url + TEXT("/status"), Url, FPlatformTime::Seconds());
	}
	else
	{
		if (Job->bBrowserJob) Job->BackendImpl = MakeShared<FComfyPageBackend>(Profile, PageChannel.ToSharedRef());
		else Job->BackendImpl = MakeShared<FComfyApiV2Backend>(Profile, Key);
		Job->SetState(EComfyJobState::Queued);
		PollJob(Job, Job->BackendImpl, FPlatformTime::Seconds());
	}
	return true;
}

void UComfySubsystem::RouterPoll(UComfyJob* Job, FComfyBackendProfile Profile, FString ApiKey, FString StatusUrl, FString ResponseUrl, double StartSeconds)
{
	if (Job->IsFinished())
	{
		return;
	}
	if (FPlatformTime::Seconds() - StartSeconds > GetDefault<UComfySettings>()->JobTimeoutMinutes * 60.0)
	{
		Job->Interrupt(TEXT("Tracking timed out. Resume to check the original Router request."));
		return;
	}
	TWeakObjectPtr<UComfyJob> WeakJob = Job;
	TWeakObjectPtr<UComfySubsystem> WeakThis = this;
	const uint32 Attempt = Job->RecoveryAttempt;
	ComfyHttp::Send(TEXT("GET"), StatusUrl, { { TEXT("Authorization"), TEXT("Bearer ") + ApiKey } }, [WeakJob, WeakThis, Profile, ApiKey, StatusUrl, ResponseUrl, StartSeconds, Attempt](const ComfyHttp::FResponse& Response)
	{
		UComfyJob* Job = WeakJob.Get();
		UComfySubsystem* This = WeakThis.Get();
		if (!Job || !This || Job->IsFinished() || Job->RecoveryAttempt != Attempt)
		{
			return;
		}
		ComfyRouterPrivate::ReadCharge(Job, Response, Profile.BaseUrl);
		const float Wait = FMath::Clamp(Response.RetryAfter(2.f), 0.25f, 60.f);
		if (Response.IsOk() && !Response.Json)
		{
			Job->Interrupt(TEXT("Router returned an unreadable status. Resume to check the original request."));
			return;
		}
		if (Response.IsOk() && Response.Json.IsValid())
		{
			FString Status;
			Response.Json->TryGetStringField(TEXT("status"), Status);
			if (Status == TEXT("CANCELED") || Status == TEXT("CANCELLED"))
			{
				Job->ConfirmCanceled(TEXT("Canceled on Comfy Router."));
				return;
			}
			if (Status == TEXT("FAILED") || Status == TEXT("EXPIRED"))
			{
				Job->Fail(TEXT("Router reported a failed or expired request."));
				return;
			}
			if (Status != TEXT("IN_QUEUE") && Status != TEXT("IN_PROGRESS") && Status != TEXT("COMPLETED"))
			{
				Job->Interrupt(TEXT("Unknown Router status. Resume to check the original request."));
				return;
			}
			FComfyProgress Progress = Job->Progress;
			double Position = -1;
			if (Response.Json->TryGetNumberField(TEXT("queue_position"), Position))
			{
				Progress.QueuePosition = int32(Position);
			}
			Progress.Message = Status == TEXT("IN_QUEUE") ? FString::Printf(TEXT("In queue (%d)"), Progress.QueuePosition) : Status == TEXT("IN_PROGRESS") ? FString(TEXT("Generating")) : Status;
			Job->SetProgress(Progress);
			if (Status == TEXT("COMPLETED"))
			{
				FString ErrorType;
				if (Response.Json->TryGetStringField(TEXT("error_type"), ErrorType) && !ErrorType.IsEmpty())
				{
					Job->Fail(TEXT("Router could not complete the generation. Check the request in Comfy before trying again."));
					return;
				}
				Job->bCancellationPending = false;
				Job->bGenerationCompleted = true;
				Job->SaveRecord();
				This->RouterCollect(Job, Profile, ApiKey, ResponseUrl, StartSeconds);
				return;
			}
			Job->SetState(Status == TEXT("IN_PROGRESS") ? EComfyJobState::Running : EComfyJobState::Queued);
		}
		else if (Response.bConnected && Response.Code >= 400 && Response.Code < 500 && Response.Code != 429)
		{
			Job->Interrupt(Response.Describe(TEXT("Checking the Router request")));
			return;
		}
		ComfyHttp::Delay(Wait, [WeakJob, WeakThis, Profile, ApiKey, StatusUrl, ResponseUrl, StartSeconds, Attempt]()
		{
			if (WeakJob.IsValid() && WeakThis.IsValid() && WeakJob->RecoveryAttempt == Attempt)
			{
				WeakThis->RouterPoll(WeakJob.Get(), Profile, ApiKey, StatusUrl, ResponseUrl, StartSeconds);
			}
		});
	});
}

// Decode one map at a time off the game thread. A storage gateway can return HTTP 200
// with an error page, or a partial image, even when the queue reports success.
static void VerifyTatamiFiles(UComfyJob* Job)
{
	FModuleManager::LoadModuleChecked<IImageWrapperModule>(TEXT("ImageWrapper"));
	Async(EAsyncExecution::ThreadPool, [WeakJob = TWeakObjectPtr<UComfyJob>(Job), Files = Job->Outputs, Attempt = Job->RecoveryAttempt]()
	{
		FString Error, InvalidFile;
		FIntPoint Expected = FIntPoint::ZeroValue;
		for (const auto& File : Files)
		{
			FIntPoint Size;
			if (!ComfyTatamiRouter::ValidateMap(File.Name, File.LocalPath, Size, Error))
			{
				if (Error.IsEmpty()) Error = TEXT("A Tatami map could not be decoded.");
				InvalidFile = File.FileName;
				break;
			}
			if (File.Name == TEXT("texture")) continue;
			if (Expected == FIntPoint::ZeroValue) Expected = Size;
			else if (Expected != Size)
			{
				Error = TEXT("Tatami returned material maps with inconsistent dimensions.");
				InvalidFile = File.FileName;
				break;
			}
		}
		AsyncTask(ENamedThreads::GameThread, [WeakJob, Error, InvalidFile, Attempt]()
		{
			UComfyJob* Pending = WeakJob.Get();
			if (!Pending || Pending->IsFinished() || Pending->RecoveryAttempt != Attempt) return;
			if (Error.IsEmpty()) Pending->Complete();
			else
			{
				Pending->InvalidateDownload(InvalidFile);
				Pending->FailTransfer(Error);
			}
		});
	});
}

void UComfySubsystem::RouterCollect(UComfyJob* Job, FComfyBackendProfile Profile, FString ApiKey, FString ResponseUrl, double StartSeconds)
{
	using namespace ComfyRouterPrivate;

	if (Job->IsFinished()) return;
	if (FPlatformTime::Seconds() - StartSeconds > GetDefault<UComfySettings>()->JobTimeoutMinutes * 60.0)
	{
		Job->FailTransfer(TEXT("Timed out collecting the Router result."));
		return;
	}
	TWeakObjectPtr<UComfySubsystem> WeakThis = this;
	TWeakObjectPtr<UComfyJob> WeakJob = Job;
	const uint32 CollectionAttempt = Job->RecoveryAttempt;
	ComfyHttp::Send(TEXT("GET"), ResponseUrl, { { TEXT("Authorization"), TEXT("Bearer ") + ApiKey } }, [WeakThis, WeakJob, Profile, ApiKey, ResponseUrl, StartSeconds, CollectionAttempt](const ComfyHttp::FResponse& Response)
	{
		UComfyJob* Job = WeakJob.Get();
		if (!Job || Job->IsFinished() || Job->RecoveryAttempt != CollectionAttempt)
		{
			return;
		}
		ComfyRouterPrivate::ReadCharge(Job, Response, Profile.BaseUrl);
		// Completion can precede the result document. Retry the read, never the paid submission.
		if (Response.Code == 202 || Response.Code == 429)
		{
			ComfyHttp::Delay(FMath::Clamp(Response.RetryAfter(2.f), .25f, 60.f), [WeakThis, WeakJob, Profile, ApiKey, ResponseUrl, StartSeconds, CollectionAttempt]()
			{
				if (WeakThis.IsValid() && WeakJob.IsValid() && WeakJob->RecoveryAttempt == CollectionAttempt)
					WeakThis->RouterCollect(WeakJob.Get(), Profile, ApiKey, ResponseUrl, StartSeconds);
			});
			return;
		}
		if (!Response.IsOk())
		{
			Job->FailTransfer(Response.Describe(TEXT("Collecting the Router result")));
			return;
		}
		Job->bGenerationCompleted = true;
		const FString Directory = Job->GetOutputDirectory();
		FPlatformFileManager::Get().GetPlatformFile().CreateDirectoryTree(*Directory);
		const bool bTatami = ComfyTatamiRouter::IsModel(Job->ModelId);
		if (bTatami && !Response.Json)
		{
			Job->FailTransfer(TEXT("Tatami returned no material map list."));
			return;
		}
		// Some models answer raw bytes instead of JSON.
		if (!Response.Json.IsValid())
		{
			FComfyOutputFile File;
			File.Name = TEXT("result");
			File.FileName = FString::Printf(TEXT("result.%s"), *ExtensionFromContentType(Response.ContentType));
			File.Kind = ComfyTypes::KindFromFileName(File.FileName);
			File.LocalPath = Directory / File.FileName;
			if (Job->bFetchingVariant || Response.Bytes.IsEmpty() || (Response.ContentType.Contains(TEXT("json")) && !File.FileName.EndsWith(TEXT(".gltf")))
				|| Response.ContentType.Contains(TEXT("html")) || (!Job->CanReuseDownloadedOutput(File)
					&& !FFileHelper::SaveArrayToFile(Response.Bytes, *File.LocalPath)))
			{
				Job->FailTransfer(TEXT("Unreadable Router result or failed to save the file."));
				return;
			}
			Job->Outputs = { File };
			Job->MarkOutputDownloaded(File);
			Job->Complete();
			return;
		}
		FString ErrorType;
		if (Response.Json->TryGetStringField(TEXT("error_type"), ErrorType) && !ErrorType.IsEmpty())
		{
			Job->Fail(Response.Describe(TEXT("The Router request")));
			return;
		}
		TArray<FComfyRouterOutput> Results;
		if (bTatami)
		{
			// The native document contains temporary storage credentials. Keep it out of history.
			FString Error;
			if (!ComfyTatamiRouter::ParseOutputs(Job->ModelId, Response.Json, Results, Error))
			{
				Job->FailTransfer(Error);
				return;
			}
			Job->Outputs.Reset();
			for (const auto& Result : Results)
			{
				auto& File = Job->Outputs.AddDefaulted_GetRef();
				File.Name = Result.Name;
				File.Kind = Result.Kind;
				File.Role = Result.Name == TEXT("basecolor") ? TEXT("base_color")
					: Result.Name == TEXT("ao") ? TEXT("ambient_occlusion") : Result.Name;
				File.FileName = Result.Name + TEXT(".png");
				File.LocalPath = Directory / File.FileName;
			}
		}
		else
		{
			// Only this callback needs the signed storage links. Re-fetch them by
			// request ID for recovery and optional formats, never by re-submitting.
			Results = UComfyRouterModel::ExtractOutputs(Response.Json);
			Job->ResultJson = ComfyPrivacyFilter::SanitizeJson(Response.Body);
			if (Job->ResultJson.IsEmpty() || !FFileHelper::SaveStringToFile(Job->ResultJson, *(Directory / TEXT("result.json"))))
			{
				Job->FailTransfer(TEXT("Unable to save the sanitized Router result."));
				return;
			}
			Job->Outputs = ComfyOutputs::Describe(Results, Directory);
			ComfyOutputs::Prioritize(Job, &Results);
			if (Job->bFetchingVariant && (Job->Outputs.IsEmpty() ||
				Job->Outputs[0].FileName != Job->StudioInputs.FindRef(TEXT("primary_output"))))
			{
				Job->FailTransfer(TEXT("Router no longer lists the selected format."));
				return;
			}
		}
		if (Results.IsEmpty())
		{
			Job->Complete();
			return;
		}
		const uint32 DownloadAttempt = Job->RecoveryAttempt;
		Job->SetState(EComfyJobState::Downloading);
		if (Job->IsFinished() || Job->RecoveryAttempt != DownloadAttempt) return;
		Job->SaveRecord();

		struct FPending { int32 Remaining = 0; FString Error; };
		auto Pending = MakeShared<FPending>();
		Pending->Remaining = Results.Num();
		// Keep good downloads even when another transfer fails. A missing cover
		// must not turn a usable mesh or sound into a failed generation.
		const auto FinishOne = [WeakJob, DownloadAttempt, Pending, bTatami](const FComfyOutputFile& File, bool bSkipped, bool bOk)
		{
			UComfyJob* Current = WeakJob.Get();
			if (!Current || Current->IsFinished() || Current->RecoveryAttempt != DownloadAttempt) return;
			if (!bSkipped && bOk) Current->MarkOutputDownloaded(File);
			else if (!bOk && !(ComfyOutputs::IsMixed(Current) && (File.Role == TEXT("preview") || File.Role == TEXT("reference"))) && Pending->Error.IsEmpty())
				Pending->Error = FString::Printf(TEXT("Could not download or save %s."), *File.FileName);
			if (--Pending->Remaining > 0) return;
			if (!Pending->Error.IsEmpty()) Current->FailTransfer(Pending->Error);
			else if (bTatami) VerifyTatamiFiles(Current);
			else Current->Complete();
		};
		for (int32 i = 0; i < Results.Num(); ++i)
		{
			if (Job->IsFinished() || Job->RecoveryAttempt != DownloadAttempt) return;
			const auto& Result = Results[i];
			const FComfyOutputFile File = Job->Outputs[i];
			if (Job->CanReuseDownloadedOutput(File))
			{
				FinishOne(File, false, true);
				continue;
			}
			if (Result.Url.IsEmpty())
			{
				FinishOne(File, false, !Result.Bytes.IsEmpty() && FFileHelper::SaveArrayToFile(Result.Bytes, *File.LocalPath));
				continue;
			}
			if (!bTatami && !ComfyOutputs::ShouldDownload(Job, File))
			{
				FinishOne(File, true, true);
				continue;
			}
			if (ComfyHttp::Origin(Result.Url).IsEmpty())
			{
				FinishOne(File, false, false);
				continue;
			}
			// A detached attempt must not overwrite a file from a later resume.
			// Storage URLs carry their own authorization. No Router headers here.
			ComfyHttp::Send(TEXT("GET"), Result.Url, {}, [WeakJob, DownloadAttempt, File, FinishOne](const ComfyHttp::FResponse& Media)
			{
				const auto* Current = WeakJob.Get();
				if (!Current || Current->IsFinished() || Current->RecoveryAttempt != DownloadAttempt) return;
				const bool bReadable = Media.IsOk() && !Media.Bytes.IsEmpty() && !Media.ContentType.Contains(TEXT("html"))
					&& (File.Kind == EComfyOutputKind::Text || File.FileName.EndsWith(TEXT(".gltf")) || !Media.ContentType.Contains(TEXT("json")));
				FinishOne(File, false, bReadable && FFileHelper::SaveArrayToFile(Media.Bytes, *File.LocalPath));
			}, 600.f);
		}
	}, 120.f);
}

FName UComfySubsystem::GetBackendForTarget(EComfyBackendTarget Target) const
{
	EComfyBackendKind Kind;
	switch (Target)
	{
	case EComfyBackendTarget::Desktop: Kind = EComfyBackendKind::Local; break;
	case EComfyBackendTarget::Cloud: Kind = EComfyBackendKind::Cloud; break;
	case EComfyBackendTarget::Router:
	{
		FComfyBackendProfile Router;
		return FindRouterProfile(NAME_None, Router) ? Router.Name : FName(TEXT("Select a Router profile"));
	}
	default: return NAME_None;
	}

	FComfyBackendProfile Profile;
	const FName Active = GetActiveBackend();
	if (GetBackendProfile(Active, Profile) && Profile.Kind == Kind)
	{
		return Active;
	}
	const UComfySettings* Settings = GetDefault<UComfySettings>();
	if (GetBackendProfile(Settings->DefaultBackend, Profile) && Profile.Kind == Kind)
	{
		return Settings->DefaultBackend;
	}
	for (const FComfyBackendProfile& Candidate : Settings->Backends)
	{
		if (Candidate.Kind == Kind)
		{
			return Candidate.Name;
		}
	}
	return FName(*FString::Printf(TEXT("%s (none set up in Comfy settings)"), *StaticEnum<EComfyBackendTarget>()->GetDisplayNameTextByValue(static_cast<int64>(Target)).ToString()));
}

EComfyBackendTarget UComfySubsystem::GetTargetForBackend(FName Backend)
{
	const FComfyBackendProfile* Profile = Backend.IsNone() ? nullptr : GetDefault<UComfySettings>()->FindBackend(Backend);
	if (!Profile)
	{
		return EComfyBackendTarget::Active;
	}
	switch (Profile->Kind)
	{
	case EComfyBackendKind::Local: return EComfyBackendTarget::Desktop;
	case EComfyBackendKind::Cloud: return EComfyBackendTarget::Cloud;
	case EComfyBackendKind::Router: return EComfyBackendTarget::Router;
	default: return EComfyBackendTarget::Active;
	}
}

bool UComfySubsystem::FindRouterProfile(FName Backend, FComfyBackendProfile& OutProfile) const
{
	FName Name = Backend;
	if (Name.IsNone())
	{
		if (GetBackendProfile(GetActiveBackend(), OutProfile) && OutProfile.Kind == EComfyBackendKind::Router) return true;
		for (const FComfyBackendProfile& Candidate : GetDefault<UComfySettings>()->Backends)
		{
			if (Candidate.Kind != EComfyBackendKind::Router) continue;
			if (!Name.IsNone() || Candidate.Name.IsNone()) return false;
			Name = Candidate.Name;
		}
	}
	return !Name.IsNone() && GetBackendProfile(Name, OutProfile) && OutProfile.Kind == EComfyBackendKind::Router;
}

FText UComfySubsystem::GetBillingIdentity(FName Backend) const
{
	FComfyBackendProfile Profile;
	if (!GetBackendProfile(Backend, Profile)) return FText::FromString(TEXT("No valid backend selected"));
	FString Variable;
	const EComfyApiKeySource Source = GetApiKeySource(Profile, Variable);
	if (ComfyProfile::CanUsePage(Profile) && (Source == EComfyApiKeySource::None || IsApiKeyRefused(Profile)) && CloudAccount.bSignedIn)
		return FText::FromString(TEXT("Signed-in Comfy Cloud workspace"));
	switch (Source)
	{
	case EComfyApiKeySource::Environment: return FText::FromString(TEXT("Environment key · workspace set by key"));
	case EComfyApiKeySource::Session: return FText::FromString(TEXT("Session key · workspace set by key"));
	case EComfyApiKeySource::EditorPreferences: return FText::FromString(TEXT("Saved project key · workspace set by key"));
	default: return FText::FromString(Profile.Kind == EComfyBackendKind::Local ? TEXT("Local server") : TEXT("No verified billing identity"));
	}
}

void UComfySubsystem::GetRouterModelSchema(const FString& ModelId, FComfyTextResultDelegate OnResult, FName Backend)
{
	GetRouterModelSchemaNative(ModelId, [OnResult](bool bOk, const FString& Text) { OnResult.ExecuteIfBound(bOk, Text); }, Backend);
}

void UComfySubsystem::GetRouterModelSchemaNative(const FString& ModelId, TFunction<void(bool, const FString&)> OnResult, FName Backend)
{
	FComfyBackendProfile Profile;
	if (!FindRouterProfile(Backend, Profile) || ResolveApiKey(Profile).IsEmpty())
	{
		OnResult(false, TEXT("No Comfy Router backend configured."));
		return;
	}
	if (!ComfyRouterPrivate::ValidId(ModelId))
	{
		OnResult(false, TEXT("Invalid Router model id."));
		return;
	}
	ComfyHttp::Send(TEXT("GET"), ComfyRouterPrivate::ModelPath(Profile, ModelId) + TEXT("/openapi.json"), { { TEXT("Authorization"), TEXT("Bearer ") + ResolveApiKey(Profile) } }, [OnResult, ModelId](const ComfyHttp::FResponse& Response)
	{
		OnResult(Response.IsOk(), Response.IsOk() ? Response.Body : Response.Describe(FString::Printf(TEXT("Schema for %s"), *ModelId)));
	});
}

void UComfySubsystem::ListRouterModels(const FString& Cursor, FComfyTextResultDelegate OnResult, FName Backend)
{
	ListRouterModelsNative(Cursor, [OnResult](bool bOk, const FString& Text) { OnResult.ExecuteIfBound(bOk, Text); }, Backend);
}

void UComfySubsystem::ListRouterModelsNative(const FString& Cursor, TFunction<void(bool, const FString&)> OnResult, FName Backend)
{
	FComfyBackendProfile Profile;
	if (!FindRouterProfile(Backend, Profile) || ResolveApiKey(Profile).IsEmpty())
	{
		OnResult(false, TEXT("No Comfy Router backend configured."));
		return;
	}
	FString Url = Profile.BaseUrl + TEXT("/v2/models?limit=100");
	if (!Cursor.IsEmpty())
	{
		Url += TEXT("&cursor=") + ComfyHttp::UrlEncode(Cursor);
	}
	ComfyHttp::Send(TEXT("GET"), Url, { { TEXT("Authorization"), TEXT("Bearer ") + ResolveApiKey(Profile) } }, [OnResult](const ComfyHttp::FResponse& Response)
	{
		OnResult(Response.IsOk(), Response.IsOk() ? Response.Body : Response.Describe(TEXT("Listing Router models")));
	});
}

TArray<UComfyWorkflow*> UComfySubsystem::GetBuiltInWorkflows(bool bReload)
{
	if (!bBuiltInsLoaded || bReload)
	{
		bBuiltInsLoaded = true;
		BuiltInWorkflows.Reset();

		const TSharedPtr<IPlugin> Plugin = IPluginManager::Get().FindPlugin(TEXT("ComfyUnreal"));
		if (!Plugin.IsValid())
		{
			return {};
		}
		const FString Folder = Plugin->GetBaseDir() / TEXT("Resources") / TEXT("Workflows");
		TArray<FString> Files;
		IFileManager::Get().FindFiles(Files, *(Folder / TEXT("*.json")), true, false);
		Files.Sort();

		// Preserve the original starter order and append the paired editor templates.
		TArray<TObjectPtr<UComfyWorkflow>> Templates;
		for (const FString& File : Files)
		{
			const FString AssetName = FPaths::GetBaseFilename(File);
			const FString PackageName = FString(UComfyWorkflow::BuiltInAssetPath) / AssetName;
			UComfyWorkflow* Workflow = FPackageName::DoesPackageExist(PackageName)
				? LoadObject<UComfyWorkflow>(nullptr, *(PackageName + TEXT(".") + AssetName), nullptr, LOAD_NoWarn | LOAD_Quiet)
				: nullptr;
			FComfyBuiltInSource Source;
			FString Error;
			if (!Source.Read(Folder / File, Error))
			{
				UE_LOG(LogComfy, Warning, TEXT("Could not read built-in workflow %s: %s"), *File, *Error);
				if (!Workflow) continue;
			}
			// Prefer a current asset for Blueprint references. Commandlets and read-only plugin installs
			// cannot refresh a stale generated asset, so use the new document in memory only.
			else if (!Workflow || (!Workflow->BuiltInSourceHash.IsEmpty() && !Workflow->GetPackage()->IsDirty()
				&& Workflow->BuiltInSourceHash != Source.Hash))
			{
				const FName BaseName(*AssetName);
				const FName ObjectName = StaticFindObjectFast(nullptr, this, BaseName) ? MakeUniqueObjectName(this, UComfyWorkflow::StaticClass(), BaseName) : BaseName;
				UComfyWorkflow* Loaded = NewObject<UComfyWorkflow>(this, ObjectName, RF_Transient);
				if (Source.ApplyTo(*Loaded, Error))
				{
					Workflow = Loaded;
					Workflow->SourceFile = Folder / File;
					if (Workflow->DisplayName.IsEmpty())
					{
						Workflow->DisplayName = FText::FromString(FName::NameToDisplayString(AssetName, false));
					}
				}
				else
				{
					UE_LOG(LogComfy, Warning, TEXT("Invalid built-in workflow %s: %s"), *File, *Error);
					if (!Workflow) continue;
				}
			}
			(Workflow->UiGraphJson.IsEmpty() ? BuiltInWorkflows : Templates).Add(Workflow);
		}
		BuiltInWorkflows.Append(Templates);
	}
	return TArray<UComfyWorkflow*>(BuiltInWorkflows);
}

// ---------------------------------------------------------------------------------------------
// Comfy for Unreal extension: the server's workflow library and the editor heartbeat

namespace ComfyServerLibraryPrivate
{
	/** The extension's routes live on a ComfyUI server, so only local backends can have them. */
	static bool ServerBase(const UComfySubsystem* Comfy, FName Backend, FString& OutBase)
	{
		FComfyBackendProfile Profile;
		if (!Comfy->GetBackendProfile(Backend, Profile) || Profile.Kind != EComfyBackendKind::Local)
		{
			return false;
		}
		OutBase = Profile.BaseUrl;
		OutBase.RemoveFromEnd(TEXT("/"));
		return true;
	}
}

void UComfySubsystem::RefreshServerWorkflows(FName Backend)
{
	FString Base;
	if (!ComfyServerLibraryPrivate::ServerBase(this, Backend, Base))
	{
		if (ServerWorkflows.Num() > 0)
		{
			ServerWorkflows.Reset();
			OnServerWorkflowsChanged.Broadcast();
		}
		return;
	}
	TWeakObjectPtr<UComfySubsystem> WeakThis = this;
	ComfyHttp::Send(TEXT("GET"), Base + TEXT("/comfy_unreal/workflows"), {}, [WeakThis, Base](const ComfyHttp::FResponse& Response)
	{
		UComfySubsystem* This = WeakThis.Get();
		if (!This)
		{
			return;
		}
		TArray<TSharedPtr<FJsonValue>> Items;
		if (Response.IsOk())
		{
			TSharedPtr<FJsonValue> Parsed;
			const TSharedRef<TJsonReader<>> Reader = TJsonReaderFactory<>::Create(Response.Body);
			if (FJsonSerializer::Deserialize(Reader, Parsed) && Parsed.IsValid() && Parsed->Type == EJson::Array)
			{
				Items = Parsed->AsArray();
			}
		}
		This->ServerWorkflows.Reset();
		if (Items.Num() == 0)
		{
			This->OnServerWorkflowsChanged.Broadcast();
			return;
		}
		// Fetch each one; the list only carries summaries.
		TSharedRef<int32> Remaining = MakeShared<int32>(Items.Num());
		for (const TSharedPtr<FJsonValue>& Item : Items)
		{
			FString Id;
			const TSharedPtr<FJsonObject> Summary = Item.IsValid() ? Item->AsObject() : nullptr;
			if (!Summary.IsValid() || !Summary->TryGetStringField(TEXT("id"), Id))
			{
				--*Remaining;
				continue;
			}
			const FString Url = Base + TEXT("/comfy_unreal/workflows/") + ComfyHttp::UrlEncode(Id);
			ComfyHttp::Send(TEXT("GET"), Url, {}, [WeakThis, Url, Id, Remaining](const ComfyHttp::FResponse& File)
			{
				UComfySubsystem* This = WeakThis.Get();
				if (!This)
				{
					return;
				}
				const TSharedPtr<FJsonObject>* Prompt = nullptr;
				const TSharedPtr<FJsonObject>* Manifest = nullptr;
				if (File.IsOk() && File.Json.IsValid() && File.Json->TryGetObjectField(TEXT("prompt"), Prompt))
				{
					const TSharedRef<FJsonObject> Bundle = MakeShared<FJsonObject>();
					for (auto Key : {TEXT("comfy_interface"), TEXT("manifest"), TEXT("comfy_unreal"), TEXT("linearData")})
						if (File.Json->TryGetObjectField(Key, Manifest)) Bundle->SetObjectField(Key, *Manifest);
					Bundle->SetObjectField(TEXT("prompt"), *Prompt);
					const FName ObjectName = MakeUniqueObjectName(This, UComfyWorkflow::StaticClass(), FName(*(TEXT("server_") + Id)));
					UComfyWorkflow* Workflow = NewObject<UComfyWorkflow>(This, ObjectName, RF_Transient);
					FString Error;
					if (Workflow->SetGraphFromJson(ComfyHttp::JsonToString(Bundle), true, Error))
					{
						const TSharedPtr<FJsonObject>* Canvas = nullptr;
						if (File.Json->TryGetObjectField(TEXT("workflow"), Canvas))
						{
							Workflow->UiGraphJson = ComfyHttp::JsonToString(Canvas->ToSharedRef());
						}
						Workflow->SourceFile = Url;
						This->ServerWorkflows.Add(Workflow);
					}
					else
					{
						UE_LOG(LogComfy, Warning, TEXT("Skipped server workflow %s: %s"), *Id, *Error);
					}
				}
				if (--*Remaining <= 0)
				{
					This->OnServerWorkflowsChanged.Broadcast();
				}
			}, 30.f);
		}
		if (*Remaining <= 0)
		{
			This->OnServerWorkflowsChanged.Broadcast();
		}
	}, 10.f);
}

TArray<UComfyWorkflow*> UComfySubsystem::GetServerWorkflows() const
{
	return TArray<UComfyWorkflow*>(ServerWorkflows);
}

void UComfySubsystem::SendHeartbeat(FName Backend)
{
	FString Base;
	if (!ComfyServerLibraryPrivate::ServerBase(this, Backend, Base))
	{
		return;
	}
	const TSharedRef<FJsonObject> Body = MakeShared<FJsonObject>();
	Body->SetStringField(TEXT("client"), TEXT("unreal"));
	Body->SetStringField(TEXT("editor"), FApp::GetProjectName());
	ComfyHttp::SendJson(TEXT("POST"), Base + TEXT("/comfy_unreal/heartbeat"), {}, Body, [](const ComfyHttp::FResponse&) {}, 5.f);
}
