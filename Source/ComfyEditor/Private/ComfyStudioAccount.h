// Copyright Comfy Org. All Rights Reserved.

#pragma once

#include "CoreMinimal.h"
#include "ComfyTypes.h"

class FJsonObject;

struct FComfyWorkspaceChoice
{
	FString Id;
	FString Name;
};

/** Session-only controls for the Studio tab. Credentials stay in the embedded Cloud page. */
struct FComfyStudioAccount
{
	DECLARE_DELEGATE_OneParam(FAction, const FString& /* Workspace ID, empty for logout */);
	FSimpleDelegate OpenCloud;
	FAction Action;

	FString WorkspaceId;
	TArray<FComfyWorkspaceChoice> Workspaces;
	bool bCanSignOut = false;
	bool bCanSwitchWorkspace = false;
	bool bHasCredits = false;
	bool bSessionReady = false;
	bool bWaitingForSession = false;
	bool bPending = false;
	FString PendingWorkspace;

	static bool RestoreSession();
	static void SetRestoreSession(bool bRestore);
	static bool IsCloudUrl(const FString& Url);
	bool ReadReport(const TSharedPtr<FJsonObject>& Json, FComfyCloudAccount& Out);
	bool Allows(const FString& Target) const;
	static bool HasCloudJobs();
};
