// Copyright Comfy Org. All Rights Reserved.

#pragma once

#include "CoreMinimal.h"

namespace ComfyTatamiRouter
{
	// ImageWrapper must be loaded on the game thread before dispatching workers.
	// Compare the returned dimensions across material maps only, excluding "texture".
	bool ValidateMap(const FString& Name, const FString& FilePath, FIntPoint& OutSize, FString& Error);
}
