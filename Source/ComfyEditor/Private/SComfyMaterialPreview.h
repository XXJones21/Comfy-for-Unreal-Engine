// Copyright Comfy Org. All Rights Reserved.

#pragma once

#include "CoreMinimal.h"
#include "Widgets/SCompoundWidget.h"

class SComfyTextureViewport;

/** Interactive, transient material study. Never creates project assets or modifies the level. */
class SComfyMaterialPreview final : public SCompoundWidget
{
public:
	SLATE_BEGIN_ARGS(SComfyMaterialPreview) {}
	SLATE_END_ARGS()

	void Construct(const FArguments& InArgs);
	void SetMaps(const TMap<FString, FString>& MapPaths);
	void SetMesh(const FString& Name);
	void SetRepeat(float Repeat);
	void SetStrength(const FString& Role, float Value);

private:
	void SetParameter(FName Name, float Value);
	void ApplyParameter(FName Name, float Value);
	TMap<FName, float> Parameters;
	bool bUseHeight = false;
	bool bUseRoughness = false;
	FString Shape = TEXT("cylinder");
	TSharedPtr<SComfyTextureViewport> Surface;
};
