// Copyright Comfy Org. All Rights Reserved.

#pragma once

#include "CoreMinimal.h"

class UMaterial;
class UTexture2D;

namespace ComfyEditorPrivate
{
	/** Populate a new preview or asset material from textures keyed by Tatami output name. */
	bool BuildTatamiGraph(UMaterial* Material, const TMap<FString, UTexture2D*>& Textures, FString& OutError);
}
