// Copyright Comfy Org. All Rights Reserved.

#pragma once

#include "ComfyTextureRecipe.h"
#include "ComfyJob.h"
#include "ComfyWorkflow.h"
#include "UObject/StrongObjectPtr.h"

class SComfyMaterialPreview;
class SBox;
class SHorizontalBox;

/** One editor tab's draft, separate from the immutable recipe attached to each run. */
struct FComfyTextureState
{
	static constexpr int64 MaxSeed = 9007199254740991LL;
	FComfyTextureRecipe Draft;
	FString SeedMode = TEXT("Random");
	FString Seed;
	FString Image;
	bool bText = true;
	bool bDetails = false;
	bool bExamples = false;
	FString Mesh = TEXT("Cylinder");
	int32 Repeat = 2;
	TMap<FString, float> Strengths = {
		{TEXT("height"), .03f}, {TEXT("normal"), 1.f}, {TEXT("roughness"), 1.f}, {TEXT("ao"), 1.f}
	};
	TMap<FString, FString> Files;
	TSet<FString> Hidden;
	TWeakObjectPtr<UComfyJob> Pending;
	TWeakObjectPtr<UComfyJob> Enhancing;
	TStrongObjectPtr<UComfyWorkflow> Graph;
	TSharedPtr<SComfyMaterialPreview> Preview;
	TSharedPtr<SBox> Tools;
	TSharedPtr<SHorizontalBox> History;

	const FComfyTextureModel* Model() const
	{
		return FComfyTextureRecipe::Models().FindByPredicate([this](const auto& M){ return M.Id == Draft.ModelId; });
	}

	bool CanSeam() const { return !bText || (Model() && Model()->bSeamless); }
	bool IsPartner() const { return bText && Model() && Model()->bPartner; }
	UComfyJob* Busy() const
	{
		if (Enhancing.IsValid() && !Enhancing->IsFinished()) return Enhancing.Get();
		return Pending.IsValid() && !Pending->IsFinished() ? Pending.Get() : nullptr;
	}

	void Record(UComfyJob& Job) const
	{
		auto& Fields = Job.StudioInputs;
		Fields.Add(TEXT("generator"), TEXT("1"));
		Fields.Add(TEXT("maps"), FString::Join(Draft.Maps.Array(), TEXT(",")));
		Fields.Add(TEXT("seamless"), CanSeam() && Draft.bSeamless ? TEXT("1") : TEXT("0"));
		if (!bText) return;
		Fields.Add(TEXT("model"), Draft.ModelId);
		Fields.Add(TEXT("prompt"), Draft.Prompt);
		Fields.Add(TEXT("size"), Draft.b4K && Model() && Model()->bBig ? TEXT("4k") : TEXT("2k"));
		Fields.Add(TEXT("seed"), LexToString(Draft.Seed));
	}

	void AdvanceSeed()
	{
		if (!bText) return;
		int64 Next = Draft.Seed;
		if (SeedMode == TEXT("Increment")) Next = Next == MaxSeed ? 0 : Next + 1;
		if (SeedMode == TEXT("Decrement")) Next = Next == 0 ? MaxSeed : Next - 1;
		Seed = SeedMode == TEXT("Random") ? FString() : LexToString(Next);
	}
};
