// Copyright Comfy Org. All Rights Reserved.
#pragma once

#include "CoreMinimal.h"

class AActor;
class UMaterialInterface;
class UMeshComponent;
class UStaticMesh;

/** A selection frozen before a job/import. Never looks up a new selection when applying a result. */
class COMFYEDITOR_API FComfyReplacement
{
public:
	struct FResult
	{
		int32 Components = 0;
		int32 Skipped = 0;
		FText Message;
	};

	static FComfyReplacement Capture();
	FResult Apply(UMaterialInterface* Material, UStaticMesh* Mesh = nullptr, FComfyReplacement* Receipt = nullptr) const;
	FResult Revert();
	bool IsEmpty() const { return Targets.IsEmpty(); }

private:
	struct FSlot
	{
		FName Name;
		TWeakObjectPtr<UMaterialInterface> Effective;
		TWeakObjectPtr<UMaterialInterface> Override;
		bool operator==(const FSlot& Other) const;
	};

	struct FState
	{
		TWeakObjectPtr<UObject> Mesh;
		int32 NumSlots = 0;
		int32 Instances = 1;
		/** One entry for a material change, all slots for a mesh change. */
		TArray<FSlot> Slots;
		bool operator==(const FState& Other) const;
		static FState Read(UMeshComponent* Component, int32 Slot);
	};

	struct FTarget
	{
		TWeakObjectPtr<UMeshComponent> Component;
		TWeakObjectPtr<AActor> Owner;
		int32 Slot = INDEX_NONE; // INDEX_NONE replaces the mesh itself.
		FState Before;
		FState After;
		FText Label() const;
		bool Matches(const FState& Expected) const;
		bool Replace(UObject* Asset);
		bool Restore();
	};

	static bool Review(const TArray<FTarget>& Choices, UObject* Asset, TSet<int32>& Selected, bool bMultipleTargets);
	TArray<FTarget> Targets;

#if WITH_DEV_AUTOMATION_TESTS
	friend class FComfyReplacementTest;
#endif
};
