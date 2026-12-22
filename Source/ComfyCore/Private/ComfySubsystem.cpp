// Copyright Comfy Org. All Rights Reserved.

#include "ComfySubsystem.h"
#include "ComfyInterface.h"
#include "ComfyRouterModel.h"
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
	// The newest runs only: enough to browse, without loading a long project's whole history.
	static constexpr int32 MaxHistory = 200;
	const FString JobsDir = FPaths::ConvertRelativePathToFull(FPaths::ProjectSavedDir() / TEXT("Comfy") / TEXT("Jobs"));
	TArray<FString> Folders;
	IFileManager::Get().FindFiles(Folders, *(JobsDir / TEXT("*")), false, true);
	// Job ids start with their start time, so names sort by age.
	Folders.Sort();
	if (Folders.Num() > MaxHistory)
	{
		Folders.RemoveAt(0, Folders.Num() - MaxHistory);
	}
	TArray<TObjectPtr<UComfyJob>> History;
	for (const FString& Folder : Folders)
	{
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
	for (UComfyJob* Job : Jobs)
	{
		if (Job && !Job->IsFinished())
		{
			Job->Cancel();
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
	if (!User->ActiveBackend.IsNone() && GetDefault<UComfySettings>()->FindBackend(User->ActiveBackend))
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
		// Signing in or out changes what a key-less Cloud backend can do: check it again, which also reads its models.
		for (const FComfyBackendProfile& Profile : GetDefault<UComfySettings>()->Backends)
		{
			if (Profile.Kind == EComfyBackendKind::Cloud && (ResolveApiKey(Profile).IsEmpty() || IsApiKeyRefused(Profile)))
			{
				ProbeBackend(Profile.Name, FComfyBackendStatusDelegate());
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
	Jobs.RemoveAll([](const TObjectPtr<UComfyJob>& Job) { return !Job || Job->IsFinished(); });
}

UComfyJob* UComfySubsystem::NewJob(FName Backend, const FString& Title)
{
	UComfyJob* Job = NewObject<UComfyJob>(this);
	Job->JobId = FString::Printf(TEXT("%s-%s"), *FDateTime::Now().ToString(TEXT("%Y%m%d-%H%M%S")), *FGuid::NewGuid().ToString(EGuidFormats::Digits).Left(6).ToLower());
	Job->Backend = Backend;
	Job->Title = Title;
	Job->CreatedAt = FDateTime::UtcNow();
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
	Jobs.Add(Job);
	OnJobAdded.Broadcast(Job);
	return Job;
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
			Job->Fail(SubmitError);
			return;
		}
		UE_LOG(LogComfy, Log, TEXT("Job %s submitted to %s as %s"), *Job->JobId, *Job->Backend.ToString(), *Job->RemoteId);
		This->PollJob(Job, Backend, FPlatformTime::Seconds());
	});
}

void UComfySubsystem::PollJob(UComfyJob* Job, TSharedPtr<IComfyBackend> Backend, double StartSeconds)
{
	if (Job->IsFinished())
	{
		return;
	}
	const UComfySettings* Settings = GetDefault<UComfySettings>();
	if (FPlatformTime::Seconds() - StartSeconds > Settings->JobTimeoutMinutes * 60.0)
	{
		Backend->CancelJob(Job);
		Job->Fail(FString::Printf(TEXT("Timed out after %d minutes. Raise the limit in Project Settings > Plugins > Comfy."), Settings->JobTimeoutMinutes));
		return;
	}
	TWeakObjectPtr<UComfyJob> WeakJob = Job;
	TWeakObjectPtr<UComfySubsystem> WeakThis = this;
	const float Base = Settings->PollIntervalSeconds;
	Backend->Poll(Job, [WeakJob, WeakThis, Backend, StartSeconds, Base](EComfyPollResult Result, const FString& Error, float NextPoll)
	{
		UComfyJob* Job = WeakJob.Get();
		UComfySubsystem* This = WeakThis.Get();
		if (!Job || !This || Job->IsFinished())
		{
			return;
		}
		switch (Result)
		{
		case EComfyPollResult::Pending:
			ComfyHttp::Delay(FMath::Max(Base, NextPoll), [WeakJob, WeakThis, Backend, StartSeconds]()
			{
				if (WeakJob.IsValid() && WeakThis.IsValid())
				{
					WeakThis->PollJob(WeakJob.Get(), Backend, StartSeconds);
				}
			});
			break;
		case EComfyPollResult::Failed:
			Job->Fail(Error);
			break;
		case EComfyPollResult::Canceled:
			Job->ErrorMessage = Error;
			Job->FinishedAt = FDateTime::UtcNow();
			Job->SetState(EComfyJobState::Canceled);
			Job->OnFailed.Broadcast(Job);
			Job->OnFinishedNative.Broadcast(Job);
			break;
		case EComfyPollResult::Done:
			if (Job->Outputs.Num() == 0)
			{
				Job->Fail(TEXT("The workflow finished but produced no files. Check that it ends in a Save node."));
				return;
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
	Backend->Download(Job->Outputs[Index], [WeakJob, WeakThis, Backend, Index](bool bOk, const FString& Error)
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

	static FString ExtensionFromContentType(const FString& ContentType)
	{
		if (ContentType.Contains(TEXT("text/plain"))) return TEXT("txt");
		if (ContentType.Contains(TEXT("flac"))) return TEXT("flac");
		if (ContentType.Contains(TEXT("gif"))) return TEXT("gif");
		if (ContentType.Contains(TEXT("png"))) return TEXT("png");
		if (ContentType.Contains(TEXT("jpeg"))) return TEXT("jpg");
		if (ContentType.Contains(TEXT("webp"))) return TEXT("webp");
		if (ContentType.Contains(TEXT("wav"))) return TEXT("wav");
		if (ContentType.Contains(TEXT("mpeg"))) return TEXT("mp3");
		if (ContentType.Contains(TEXT("mp4"))) return TEXT("mp4");
		if (ContentType.Contains(TEXT("gltf-binary"))) return TEXT("glb");
		return TEXT("bin");
	}

	static bool ValidId(const FString& Id)
	{
		FString Provider, Model;
		if (!Id.Split(TEXT("/"), &Provider, &Model) || Provider.IsEmpty() || Model.IsEmpty() || Model.Contains(TEXT("/"))
			|| Provider == TEXT(".") || Provider == TEXT("..") || Model == TEXT(".") || Model == TEXT("..")) return false;
		for (TCHAR C : Id)
			if (!FChar::IsAlnum(C) && !FCString::Strchr(TEXT("-_./:"), C)) return false;
		return true;
	}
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
		ComfyJson::Parse(Used, Job->UsedInputs);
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
		SubmitRouterRequest(Job, Profile, Key, Body);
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
		[WeakThis = TWeakObjectPtr<UComfySubsystem>(this), WeakJob = TWeakObjectPtr<UComfyJob>(Job), Profile, Key]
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
			This->SubmitRouterRequest(Pending, Profile, Key, Body);
		});
	return Job;
}

UComfyJob* UComfySubsystem::RunRouterModel(const FString& ModelId, const FString& RequestJson, FName Backend)
{
	using namespace ComfyRouterPrivate;

	FComfyBackendProfile Profile;
	FName BackendName = Backend;
	if (BackendName.IsNone())
	{
		// Router calls go to the first Router profile unless one is named.
		for (const FComfyBackendProfile& Candidate : GetDefault<UComfySettings>()->Backends)
		{
			if (Candidate.Kind == EComfyBackendKind::Router)
			{
				BackendName = Candidate.Name;
				break;
			}
		}
	}
	UComfyJob* Job = NewJob(BackendName, ModelId);
	Job->ModelId = ModelId;
	Job->BackendKind = EComfyBackendKind::Router;
	if (!GetBackendProfile(BackendName, Profile) || Profile.Kind != EComfyBackendKind::Router)
	{
		Job->Fail(TEXT("No Comfy Router backend. Add one in Project Settings > Plugins > Comfy with Kind = Router and URL https://api.comfy.org."));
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

	SubmitRouterRequest(Job, Profile, Key, Body);
	return Job;
}

void UComfySubsystem::SubmitRouterRequest(UComfyJob* Job, const FComfyBackendProfile& Profile, const FString& Key,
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
	ComfyHttp::SendJson(TEXT("POST"), ModelPath(Profile, ModelId) + TEXT("/requests"), Headers, Body.ToSharedRef(), [WeakJob, WeakThis, Profile, Key, ModelId](const ComfyHttp::FResponse& Response)
	{
		UComfyJob* Job = WeakJob.Get();
		UComfySubsystem* This = WeakThis.Get();
		if (!Job || !This) return;
		if (!Response.IsOk() || !ComfyBackendShared::ReadId(Response.Json, TEXT("request_id"), Job->RemoteId))
		{
			Job->Fail(Response.Describe(FString::Printf(TEXT("Submitting to %s"), *ModelId))
				+ TEXT(" Check the request before retrying. Idempotency key: ") + Job->IdempotencyKey);
			return;
		}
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
		if (Job->State == EComfyJobState::Canceled)
		{
			Job->CancelHandler();
			Job->SaveRecord();
			return;
		}
		This->RouterPoll(Job, Profile, Key, StatusUrl, ResponseUrl, FPlatformTime::Seconds());
	});
}

void UComfySubsystem::RouterPoll(UComfyJob* Job, FComfyBackendProfile Profile, FString ApiKey, FString StatusUrl, FString ResponseUrl, double StartSeconds)
{
	if (Job->IsFinished())
	{
		return;
	}
	if (FPlatformTime::Seconds() - StartSeconds > GetDefault<UComfySettings>()->JobTimeoutMinutes * 60.0)
	{
		Job->Fail(TEXT("Timed out waiting for Comfy Router."));
		return;
	}
	TWeakObjectPtr<UComfyJob> WeakJob = Job;
	TWeakObjectPtr<UComfySubsystem> WeakThis = this;
	ComfyHttp::Send(TEXT("GET"), StatusUrl, { { TEXT("Authorization"), TEXT("Bearer ") + ApiKey } }, [WeakJob, WeakThis, Profile, ApiKey, StatusUrl, ResponseUrl, StartSeconds](const ComfyHttp::FResponse& Response)
	{
		UComfyJob* Job = WeakJob.Get();
		UComfySubsystem* This = WeakThis.Get();
		if (!Job || !This || Job->IsFinished())
		{
			return;
		}
		const float Wait = FMath::Clamp(Response.RetryAfter(2.f), 0.25f, 60.f);
		if (Response.IsOk() && Response.Json.IsValid())
		{
			FString Status;
			if (!Response.Json->TryGetStringField(TEXT("status"), Status) ||
				(Status != TEXT("IN_QUEUE") && Status != TEXT("IN_PROGRESS") && Status != TEXT("COMPLETED")))
			{
				Job->Fail(TEXT("Router returned a failed or unknown status."));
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
				This->RouterCollect(Job, Profile, ApiKey, ResponseUrl, StartSeconds);
				return;
			}
			Job->SetState(Status == TEXT("IN_PROGRESS") ? EComfyJobState::Running : EComfyJobState::Queued);
		}
		else if (Response.bConnected && Response.Code >= 400 && Response.Code < 500 && Response.Code != 429)
		{
			Job->Fail(Response.Describe(TEXT("Checking the Router request")));
			return;
		}
		ComfyHttp::Delay(Wait, [WeakJob, WeakThis, Profile, ApiKey, StatusUrl, ResponseUrl, StartSeconds]()
		{
			if (WeakJob.IsValid() && WeakThis.IsValid())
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
	Async(EAsyncExecution::ThreadPool, [WeakJob = TWeakObjectPtr<UComfyJob>(Job), Files = Job->Outputs]()
	{
		FString Error;
		FIntPoint Expected = FIntPoint::ZeroValue;
		for (const auto& File : Files)
		{
			FIntPoint Size;
			if (!ComfyTatamiRouter::ValidateMap(File.Name, File.LocalPath, Size, Error))
			{
				if (Error.IsEmpty()) Error = TEXT("A Tatami map could not be decoded.");
				break;
			}
			if (File.Name == TEXT("texture")) continue;
			if (Expected == FIntPoint::ZeroValue) Expected = Size;
			else if (Expected != Size)
			{
				Error = TEXT("Tatami returned material maps with inconsistent dimensions.");
				break;
			}
		}
		AsyncTask(ENamedThreads::GameThread, [WeakJob, Error]()
		{
			UComfyJob* Pending = WeakJob.Get();
			if (!Pending || Pending->IsFinished()) return;
			if (Error.IsEmpty()) Pending->Complete();
			else Pending->Fail(Error);
		});
	});
}

void UComfySubsystem::RouterCollect(UComfyJob* Job, FComfyBackendProfile Profile, FString ApiKey, FString ResponseUrl, double StartSeconds)
{
	using namespace ComfyRouterPrivate;

	if (Job->IsFinished()) return;
	if (FPlatformTime::Seconds() - StartSeconds > GetDefault<UComfySettings>()->JobTimeoutMinutes * 60.0)
	{
		Job->Fail(TEXT("Timed out collecting the Router result."));
		return;
	}
	TWeakObjectPtr<UComfySubsystem> WeakThis = this;
	TWeakObjectPtr<UComfyJob> WeakJob = Job;
	ComfyHttp::Send(TEXT("GET"), ResponseUrl, { { TEXT("Authorization"), TEXT("Bearer ") + ApiKey } }, [WeakThis, WeakJob, Profile, ApiKey, ResponseUrl, StartSeconds](const ComfyHttp::FResponse& Response)
	{
		UComfyJob* Job = WeakJob.Get();
		if (!Job || Job->IsFinished())
		{
			return;
		}
		// Completion can precede the result document. Retry the read, never the paid submission.
		if (Response.Code == 202 || Response.Code == 429)
		{
			ComfyHttp::Delay(FMath::Clamp(Response.RetryAfter(2.f), .25f, 60.f), [WeakThis, WeakJob, Profile, ApiKey, ResponseUrl, StartSeconds]()
			{
				if (WeakThis.IsValid() && WeakJob.IsValid())
					WeakThis->RouterCollect(WeakJob.Get(), Profile, ApiKey, ResponseUrl, StartSeconds);
			});
			return;
		}
		if (!Response.IsOk())
		{
			Job->Fail(Response.Describe(TEXT("Collecting the Router result")));
			return;
		}
		IPlatformFile& PlatformFile = FPlatformFileManager::Get().GetPlatformFile();
		PlatformFile.CreateDirectoryTree(*Job->GetOutputDirectory());

		const bool bTatami = ComfyTatamiRouter::IsModel(Job->ModelId);
		if (bTatami && !Response.Json)
		{
			Job->Fail(TEXT("Tatami returned no material map list."));
			return;
		}
		// Some models answer raw bytes instead of JSON.
		if (!Response.Json.IsValid())
		{
			FComfyOutputFile File;
			File.Name = TEXT("result");
			File.FileName = FString::Printf(TEXT("result.%s"), *ExtensionFromContentType(Response.ContentType));
			File.Kind = ComfyTypes::KindFromFileName(File.FileName);
			File.LocalPath = Job->GetOutputDirectory() / File.FileName;
			if (Response.Bytes.IsEmpty() || Response.ContentType.Contains(TEXT("json")) || !FFileHelper::SaveArrayToFile(Response.Bytes, *File.LocalPath))
			{
				Job->Fail(TEXT("Unreadable Router result or failed to save the file."));
				return;
			}
			Job->Outputs.Add(File);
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
				Job->Fail(Error);
				return;
			}
		}
		else
		{
			Job->ResultJson = Response.Body;
			FFileHelper::SaveStringToFile(Response.Body, *(Job->GetOutputDirectory() / TEXT("result.json")));
			Results = UComfyRouterModel::ExtractOutputs(Response.Json);
		}
		if (Results.IsEmpty())
		{
			// Retain provider-specific JSON results for raw Router clients.
			Job->Complete();
			return;
		}
		Job->SetState(EComfyJobState::Downloading);
		struct FPending { int32 Remaining = 0; bool bFailed = false; };
		auto Pending = MakeShared<FPending>();
		Pending->Remaining = Results.Num();
		for (int32 i = 0; i < Results.Num(); ++i)
		{
			if (Job->IsFinished()) return;
			const auto& Result = Results[i];
			FComfyOutputFile File;
			File.Name = Result.Name;
			File.Kind = Result.Kind;
			if (bTatami)
			{
				File.Role = Result.Name == TEXT("basecolor") ? TEXT("base_color")
					: Result.Name == TEXT("ao") ? TEXT("ambient_occlusion") : Result.Name;
				File.FileName = Result.Name + TEXT(".png");
			}
			else File.FileName = FString::Printf(TEXT("output_%d.%s"), i, *ExtensionFromContentType(Result.ContentType));
			File.LocalPath = Job->GetOutputDirectory() / File.FileName;
			Job->Outputs.Add(File);
			if (Result.Url.IsEmpty())
			{
				if (!FFileHelper::SaveArrayToFile(Result.Bytes, *File.LocalPath))
				{
					Job->Fail(TEXT("Could not write the inline Router result."));
					return;
				}
				if (--Pending->Remaining == 0) Job->Complete();
				continue;
			}
			if (ComfyHttp::Origin(Result.Url).IsEmpty())
			{
				Job->Fail(TEXT("Invalid Router media URL."));
				return;
			}
			ComfyHttp::Download(Result.Url, {}, File.LocalPath, [WeakJob, Pending, bTatami](bool bOk, const FString& Error)
			{
				UComfyJob* Job = WeakJob.Get();
				if (!Job || Job->IsFinished() || Pending->bFailed)
				{
					return;
				}
				if (!bOk)
				{
					Pending->bFailed = true;
					Job->Fail(Error);
					return;
				}
				if (--Pending->Remaining == 0)
				{
					if (bTatami) VerifyTatamiFiles(Job);
					else Job->Complete();
				}
			});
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
	case EComfyBackendTarget::Router: Kind = EComfyBackendKind::Router; break;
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
		for (const FComfyBackendProfile& Candidate : GetDefault<UComfySettings>()->Backends)
		{
			if (Candidate.Kind == EComfyBackendKind::Router)
			{
				Name = Candidate.Name;
				break;
			}
		}
	}
	return GetBackendProfile(Name, OutProfile) && OutProfile.Kind == EComfyBackendKind::Router;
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
