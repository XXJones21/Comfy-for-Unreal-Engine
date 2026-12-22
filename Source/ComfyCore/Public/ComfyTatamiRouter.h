// Copyright Comfy Org. All Rights Reserved.

#pragma once

#include "CoreMinimal.h"
#include "ComfyRouterModel.h"

class FJsonObject;

/** Comfy Router's fixed Tatami models. These helpers do not upload or queue anything. */
namespace ComfyTatamiRouter
{
	COMFYCORE_API FString ModelId(bool bText);
	COMFYCORE_API bool IsModel(const FString& Id);

	COMFYCORE_API bool ValidatePrompt(const FString& Prompt, FString& Error);
	COMFYCORE_API TSharedPtr<FJsonObject> TextRequest(const FString& Prompt, int64 Seed, FString& Error);
	/** Url is the signed download link returned by the Comfy upload. */
	COMFYCORE_API TSharedPtr<FJsonObject> ImageRequest(const FString& Url, FString& Error);

	/** Read the complete named PNG set. Signed URLs are for immediate download only. */
	COMFYCORE_API bool ParseOutputs(const FString& Id, const TSharedPtr<FJsonObject>& Response,
		TArray<FComfyRouterOutput>& Results, FString& Error);
}
