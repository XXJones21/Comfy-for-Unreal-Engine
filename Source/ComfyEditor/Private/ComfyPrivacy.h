// Copyright Comfy Org. All Rights Reserved.

#pragma once

#include "CoreMinimal.h"
#include "ComfySettings.h"

class UComfyJob;

namespace ComfyPrivacy
{
	inline bool Enabled()
	{
		return GetDefault<UComfyUserSettings>()->bStreamerMode;
	}

	inline FText Mask(const FText& Text, const FText& Replacement)
	{
		return Enabled() ? Replacement : Text;
	}

	/** Display-safe names keep multiple profiles of the same kind distinguishable. */
	FText Backend(FName Name);
	FText ModelFile(const FString& Value);
	FText Status(const FText& Text, bool bError);
	FText RunTooltip(const UComfyJob* Job);
}
