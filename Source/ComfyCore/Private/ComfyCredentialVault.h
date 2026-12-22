// Copyright Comfy Org. All Rights Reserved.
#pragma once

#include "CoreMinimal.h"

#if WITH_EDITOR && (PLATFORM_WINDOWS || PLATFORM_MAC)
namespace ComfyCredentialVault
{
	enum class ERead : uint8 { Missing, Found, Error };

	// The target identifies the project, never the secret. Operations run on the editor thread.
	ERead Read(const FString& Target, FString& Key);
	bool Write(const FString& Target, const FString& Key);
	bool Remove(const FString& Target);
}
#endif
