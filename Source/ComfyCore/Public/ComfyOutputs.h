// Copyright Comfy Org. All Rights Reserved.

#pragma once

#include "ComfyRouterModel.h"

class UComfyJob;

/** Selection is by local filename. Provider URLs and signatures never enter a saved selection. */
namespace ComfyOutputs
{
	COMFYCORE_API FString ExtensionFromContentType(const FString& ContentType);
	COMFYCORE_API TArray<FComfyOutputFile> Describe(const TArray<FComfyRouterOutput>& Results, const FString& Directory);
	COMFYCORE_API bool IsDeliverable(const FComfyOutputFile& File);
	COMFYCORE_API bool SupportsImport(const FComfyOutputFile& File);
	COMFYCORE_API bool IsMixed(const UComfyJob* Job);
	COMFYCORE_API const FComfyOutputFile* Primary(const UComfyJob* Job);
	/** Moves the chosen deliverable first for GetOutput("mesh") and other existing consumers. */
	COMFYCORE_API void Prioritize(UComfyJob* Job, TArray<FComfyRouterOutput>* Results = nullptr);
	COMFYCORE_API bool ShouldImport(const UComfyJob* Job, const FComfyOutputFile& File);
	COMFYCORE_API bool ShouldDownload(const UComfyJob* Job, const FComfyOutputFile& File);
}
