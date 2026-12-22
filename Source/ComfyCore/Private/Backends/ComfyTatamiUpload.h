// Copyright Comfy Org. All Rights Reserved.

#pragma once

#include "CoreMinimal.h"

class UComfyJob;
struct FComfyBackendProfile;

namespace ComfyTatamiUpload
{
	/** The URL is for the next Router request only. It must not be persisted in history. */
	void Upload(UComfyJob* Job, const FComfyBackendProfile& Router, const FString& Key, const FString& LocalFile,
		TFunction<void(const FString& SignedUrl, const FString& Error)> Done);

	/** Internal preflight checks shared with the offline tests. */
	FString AssetsUrl(const FString& BaseUrl, int32 LoopbackTestPort = 0);
	bool InspectImage(const TArray<uint8>& Bytes, FString& ContentType, FString& Error);
}
