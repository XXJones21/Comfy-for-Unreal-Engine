// Copyright Comfy Org. All Rights Reserved.
#include "ComfyReplacement.h"

#if WITH_DEV_AUTOMATION_TESTS && !UE_BUILD_SHIPPING
#include "Components/StaticMeshComponent.h"
#include "Engine/StaticMesh.h"
#include "Materials/Material.h"
#include "Misc/AutomationTest.h"

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FComfyReplacementTest, "Comfy.Editor.Replacement.ConflictSafety",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FComfyReplacementTest::RunTest(const FString& Parameters)
{
	// Transient fixtures only. Neither select objects nor touch the current editor level.
	using FTarget = FComfyReplacement::FTarget;
	using FState = FComfyReplacement::FState;
	UMaterial* Inherited = NewObject<UMaterial>();
	UMaterial* Generated = NewObject<UMaterial>();
	UMaterial* Edit = NewObject<UMaterial>();
	auto MakeMesh = [Inherited]()
	{
		UStaticMesh* Mesh = NewObject<UStaticMesh>();
		for (FName Name : { FName(TEXT("Wood")), FName(TEXT("Metal")) })
		{
			FStaticMaterial& Slot = Mesh->GetStaticMaterials().AddDefaulted_GetRef();
			Slot.MaterialSlotName = Name;
			Slot.MaterialInterface = Inherited;
		}
		return Mesh;
	};
	UStaticMesh* A = MakeMesh();
	UStaticMesh* B = MakeMesh();
	UStaticMesh* C = MakeMesh();
	UStaticMeshComponent* Original = NewObject<UStaticMeshComponent>();
	UStaticMeshComponent* Other = NewObject<UStaticMeshComponent>();
	Original->SetStaticMesh(A);
	Other->SetStaticMesh(A);
	auto Snapshot = [Original](int32 Slot)
	{
		FTarget Target;
		Target.Component = Original;
		Target.Slot = Slot;
		Target.Before = FState::Read(Original, Slot);
		return Target;
	};

	FTarget Wood = Snapshot(0);
	FTarget Metal = Snapshot(1);
	TSet<int32> Selected;
	TestFalse(TEXT("Automation cannot confirm a bulk edit"), FComfyReplacement::Review({ Wood, Metal }, Generated, Selected, true));
	TestFalse(TEXT("One remaining slot still needs review"), FComfyReplacement::Review({ Wood }, Generated, Selected, true));
	TestTrue(TEXT("Bulk selection defaults to nothing"), Selected.IsEmpty());
	TestTrue(TEXT("One chosen slot updates"), Wood.Replace(Generated));
	TestTrue(TEXT("Only captured targets change"), Original->GetMaterial(0) == Generated && Original->GetMaterial(1) == Inherited
		&& Other->GetMaterial(0) == Inherited);
	TestTrue(TEXT("Changing a different slot is not a conflict"), Metal.Replace(Generated));
	Original->SetMaterial(1, Edit);
	TestFalse(TEXT("Later edits to the same slot win"), Metal.Restore());
	TestTrue(TEXT("Revert restores inheritance and keeps the other edit"), Wood.Restore()
		&& !Original->OverrideMaterials[0] && Original->GetMaterial(0) == Inherited && Original->GetMaterial(1) == Edit);
	Metal = Snapshot(1);
	TestTrue(TEXT("Revert restores explicit override"), Metal.Replace(Generated) && Metal.Restore() && Original->GetMaterial(1) == Edit);
	Original->SetMaterial(0, Edit);
	TestFalse(TEXT("Late generation cannot replace a newer edit"), Wood.Replace(Generated));
	Original->SetMaterial(0, nullptr);
	A->GetStaticMaterials()[0].MaterialSlotName = TEXT("Different");
	TestFalse(TEXT("Renamed slot is a conflict"), Wood.Replace(Generated));
	A->GetStaticMaterials()[0].MaterialSlotName = TEXT("Wood");
	FTarget Mesh = Snapshot(INDEX_NONE);
	Original->SetStaticMesh(B);
	TestFalse(TEXT("Another mesh with identical slot names is a conflict"), Wood.Replace(Generated));
	TestFalse(TEXT("Late mesh generation cannot replace a newer mesh"), Mesh.Replace(C));
	Original->SetStaticMesh(A);
	TestTrue(TEXT("Unchanged mesh can be restored"), Mesh.Replace(B) && Mesh.Restore() && Original->GetStaticMesh() == A);
	TestTrue(TEXT("Apply generated mesh"), Mesh.Replace(B));
	Original->SetMaterial(1, Generated);
	TestFalse(TEXT("Reverting a mesh cannot hide a newer material edit"), Mesh.Restore());
	Original->SetStaticMesh(C);
	TestTrue(TEXT("Reverting a mesh cannot overwrite a newer mesh"), !Mesh.Restore() && Original->GetStaticMesh() == C);
	return true;
}
#endif
