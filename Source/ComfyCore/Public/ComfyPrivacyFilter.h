// Copyright Comfy Org. All Rights Reserved.
#pragma once
#include "CoreMinimal.h"

/** For history, diagnostics and provider responses. Never use sanitized values for dispatch. */
namespace ComfyPrivacyFilter
{
	COMFYCORE_API bool SensitiveName(FString Key);
	COMFYCORE_API FString SafeText(const FString& Value);
	/** Empty on invalid input. Removes credentials and transient media references at any depth. */
	COMFYCORE_API FString SanitizeJson(const FString& Json);
}
