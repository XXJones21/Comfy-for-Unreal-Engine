// Copyright Comfy Org. All Rights Reserved.

#include "ComfyStudioAccount.h"
#include "ComfyJob.h"
#include "ComfySubsystem.h"
#include "Dom/JsonObject.h"
#include "Misc/ConfigCacheIni.h"

// Remember only whether to load the existing browser session at startup, even on a local backend.
bool FComfyStudioAccount::RestoreSession()
{
	bool bRestore = false;
	GConfig->GetBool(TEXT("Comfy.Studio"), TEXT("RestoreCloudSession"), bRestore, GEditorPerProjectIni);
	return bRestore;
}

void FComfyStudioAccount::SetRestoreSession(bool bRestore)
{
	if (RestoreSession() != bRestore)
	{
		GConfig->SetBool(TEXT("Comfy.Studio"), TEXT("RestoreCloudSession"), bRestore, GEditorPerProjectIni);
		GConfig->Flush(false, GEditorPerProjectIni);
	}
}

bool FComfyStudioAccount::IsCloudUrl(const FString& Url)
{
	return Url == TEXT("https://cloud.comfy.org") || Url.StartsWith(TEXT("https://cloud.comfy.org/"));
}

bool FComfyStudioAccount::ReadReport(const TSharedPtr<FJsonObject>& Json, FComfyCloudAccount& Out)
{
	bool bSignedIn = false;
	if (!Json || !Json->TryGetBoolField(TEXT("signedIn"), bSignedIn)) return false;

	Out = FComfyCloudAccount();
	Out.bSignedIn = bSignedIn;
	bool bReady = false;
	bSessionReady = bSignedIn && Json->TryGetBoolField(TEXT("sessionReady"), bReady) && bReady;
	bool bRestoring = false;
	Json->TryGetBoolField(TEXT("restoring"), bRestoring);
	bWaitingForSession = !bSessionReady && (bSignedIn || bRestoring);
	Out.UpdatedAt = FDateTime::UtcNow();
	WorkspaceId.Reset();
	Workspaces.Reset();
	bCanSwitchWorkspace = bCanSignOut = bHasCredits = false;
	if (bSignedIn)
	{
		Json->TryGetStringField(TEXT("displayName"), Out.DisplayName);
		Json->TryGetStringField(TEXT("email"), Out.Email);
		Json->TryGetStringField(TEXT("workspace"), Out.Workspace);
		Json->TryGetNumberField(TEXT("freeRunsRemaining"), Out.FreeRunsRemaining);
		Json->TryGetNumberField(TEXT("freeRunsAllowance"), Out.FreeRunsAllowance);
		bHasCredits = Json->TryGetNumberField(TEXT("credits"), Out.Credits);
		Json->TryGetStringField(TEXT("workspaceId"), WorkspaceId);
		Out.WorkspaceId = WorkspaceId;
		Json->TryGetBoolField(TEXT("canSignOut"), bCanSignOut);
		Json->TryGetBoolField(TEXT("canSwitchWorkspace"), bCanSwitchWorkspace);

		const TArray<TSharedPtr<FJsonValue>>* Choices = nullptr;
		if (Json->TryGetArrayField(TEXT("workspaces"), Choices))
		{
			TSet<FString> Seen;
			for (const auto& Item : *Choices)
			{
				const TSharedPtr<FJsonObject>* Object = nullptr;
				FComfyWorkspaceChoice Choice;
				if (Item && Item->TryGetObject(Object) && Object && Object->IsValid()
					&& (*Object)->TryGetStringField(TEXT("id"), Choice.Id) && !Choice.Id.IsEmpty()
					&& (*Object)->TryGetStringField(TEXT("name"), Choice.Name) && !Choice.Name.IsEmpty()
					&& !Seen.Contains(Choice.Id))
				{
					Seen.Add(Choice.Id);
					Workspaces.Add(MoveTemp(Choice));
				}
			}
			bCanSwitchWorkspace &= Seen.Contains(WorkspaceId);
		}
		else
		{
			bCanSwitchWorkspace = false;
		}
	}
	// A switch can span a full page reload. Ignore intermediate reports until the page confirms it.
	if (bPending && (Json->HasField(TEXT("actionError")) ||
		(PendingWorkspace.IsEmpty() ? (!bSignedIn && !bWaitingForSession) : (bSessionReady && WorkspaceId == PendingWorkspace))))
	{
		bPending = false;
		PendingWorkspace.Reset();
	}
	return true;
}

bool FComfyStudioAccount::Allows(const FString& Target) const
{
	if (bPending || !bSessionReady) return false;
	if (Target.IsEmpty()) return bCanSignOut;
	return bCanSwitchWorkspace && Target != WorkspaceId &&
		Workspaces.ContainsByPredicate([&Target](const FComfyWorkspaceChoice& Choice) { return Choice.Id == Target; });
}

bool FComfyStudioAccount::HasCloudJobs()
{
	if (const UComfySubsystem* Comfy = UComfySubsystem::Get())
	{
		for (const UComfyJob* Job : Comfy->GetJobs())
		{
			if (Job && Job->BackendKind == EComfyBackendKind::Cloud && !Job->IsFinished()) return true;
		}
	}
	return false;
}
