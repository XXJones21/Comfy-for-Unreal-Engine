// Copyright Comfy Org. All Rights Reserved.

#pragma once

#include "CoreMinimal.h"

class UComfyJob;
class UComfyWorkflow;

namespace ComfyTextureEnhance
{
	/** Build a separate prompt-writing job for the normal workflow runner. */
	UComfyWorkflow* Build(const FString& Prompt, FString& OutError);
	FString ReadResult(const UComfyJob* Job, FString& OutError);
}
