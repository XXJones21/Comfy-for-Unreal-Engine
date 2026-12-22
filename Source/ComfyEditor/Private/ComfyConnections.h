// Copyright Comfy Org. All Rights Reserved.

#pragma once

#include "ComfySettings.h"

/** UI-only summary. It deliberately has no fields for URLs, names, keys or server messages. */
struct FComfyConnectionInfo
{
	enum class EState : uint8 { Unknown, Checking, Ready, Action, Failed, Invalid };
	EState State = EState::Unknown;
	FText Status;
	FText Credential;

	static FComfyConnectionInfo Describe(const FComfyBackendProfile& Profile, const FComfyBackendStatus& Report,
		bool bChecked, bool bChecking, bool bCanUsePage, bool bSignedIn, EComfySavedApiKeyState Saved);
};
