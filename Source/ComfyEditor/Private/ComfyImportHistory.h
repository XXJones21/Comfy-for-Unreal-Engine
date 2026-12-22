// Copyright Comfy Org. All Rights Reserved.

#pragma once

#include "CoreMinimal.h"
#include "AssetRegistry/AssetData.h"

class UComfyJob;

namespace ComfyImportHistory
{
	/** Reserve space for the job identifier and output channel before shortening the description. */
	FString Stem(const FString& JobId, const FString& Description, const FString& Channel);
	/** Interchange may ignore the asset name for embedded materials and textures. */
	FString MeshDestination(const FString& Parent, const FString& AssetName);
	FString CacheKey(const UComfyJob* Job);
	FString FileFor(const UComfyJob* Job);
	void Record(const UComfyJob* Job, const TArray<UObject*>& Assets);
	/** Registry lookup only. Browsing never loads packages, creates assets or updates the sidecar. */
	TArray<FAssetData> Resolve(const UComfyJob* Job);
	/** For an explicit action that needs objects, load only assets still owned by this job. */
	TArray<UObject*> Load(const UComfyJob* Job);
}
