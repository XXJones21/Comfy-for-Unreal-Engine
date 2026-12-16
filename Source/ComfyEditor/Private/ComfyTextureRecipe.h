// Copyright Comfy Org. All Rights Reserved.

#pragma once

#include "CoreMinimal.h"

class FJsonObject;
class UComfyWorkflow;
class UTexture2D;

struct FComfyTextureModel
{
	FString Id, Name, Maker;
	bool bPartner = false;
	bool bSeamless = false;
	bool bBig = false;
	bool bSeed = false;

private:
	friend struct FComfyTextureRecipe;
	TSharedPtr<const FJsonObject> Definition;
};

/** One Texture Generator run. The supplied Tatami workflow determines Text or Image mode. */
struct FComfyTextureRecipe
{
	FString ModelId = TEXT("h3");
	FString Prompt;
	int64 Seed = 0;
	bool b4K = false;
	bool bSeamless = true;
	TSet<FString> Maps = { TEXT("basecolor"), TEXT("normal"), TEXT("height"), TEXT("roughness"), TEXT("ao") };

	static const TArray<FComfyTextureModel>& Models();

	/** Game-thread only. Returns a transient Slate preview, at most 256 pixels on either side. */
	static UTexture2D* LoadThumbnail(const FString& Path);

	/** Returns a transient workflow. Text runs also save the generated source texture. */
	UComfyWorkflow* Build(UComfyWorkflow* Base, FString& OutError) const;
};
