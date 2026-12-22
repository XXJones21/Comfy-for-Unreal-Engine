// Copyright Comfy Org. All Rights Reserved.
#include "ComfyReplacement.h"

#include "Components/InstancedStaticMeshComponent.h"
#include "Components/SkinnedMeshComponent.h"
#include "Components/StaticMeshComponent.h"
#include "Editor.h"
#include "Engine/Selection.h"
#include "Engine/SkinnedAsset.h"
#include "Engine/StaticMesh.h"
#include "Framework/Application/SlateApplication.h"
#include "GameFramework/Actor.h"
#include "LevelUtils.h"
#include "Materials/MaterialInterface.h"
#include "Misc/App.h"
#include "ScopedTransaction.h"
#include "UObject/StrongObjectPtr.h"
#include "Widgets/Input/SButton.h"
#include "Widgets/Input/SCheckBox.h"
#include "Widgets/Layout/SScrollBox.h"
#include "Widgets/SBoxPanel.h"
#include "Widgets/SWindow.h"
#include "Widgets/Text/STextBlock.h"

#define LOCTEXT_NAMESPACE "ComfyReplacement"

namespace
{
	bool CanEditComfyTarget(UMeshComponent* Component)
	{
		if (!GEditor || !IsValid(Component) || !Component->IsRegistered() || Component->IsEditorOnly()
			|| Component->GetWorld() != GEditor->GetEditorWorldContext().World()) return false;
		AActor* Actor = Component->GetOwner();
		return IsValid(Actor) && Actor->IsEditable() && !FLevelUtils::IsLevelLocked(Actor);
	}
}

bool FComfyReplacement::FSlot::operator==(const FSlot& Other) const
{
	return Name == Other.Name && Effective.HasSameIndexAndSerialNumber(Other.Effective)
		&& Override.HasSameIndexAndSerialNumber(Other.Override);
}

bool FComfyReplacement::FState::operator==(const FState& Other) const
{
	return Mesh.HasSameIndexAndSerialNumber(Other.Mesh) && NumSlots == Other.NumSlots
		&& Instances == Other.Instances && Slots == Other.Slots;
}

FComfyReplacement::FState FComfyReplacement::FState::Read(UMeshComponent* Component, int32 Slot)
{
	FState State;
	if (const auto* Static = Cast<UStaticMeshComponent>(Component)) State.Mesh = Static->GetStaticMesh();
	if (const auto* Skinned = Cast<USkinnedMeshComponent>(Component)) State.Mesh = Skinned->GetSkinnedAsset();
	if (const auto* Instanced = Cast<UInstancedStaticMeshComponent>(Component)) State.Instances = Instanced->GetInstanceCount();
	State.NumSlots = Component->GetNumMaterials();
	const TArray<FName> Names = Component->GetMaterialSlotNames();
	const int32 End = Slot == INDEX_NONE ? FMath::Max(State.NumSlots, Component->OverrideMaterials.Num()) : FMath::Min(Slot + 1, State.NumSlots);
	for (int32 Index = FMath::Max(0, Slot); Index < End; ++Index)
	{
		FSlot& Item = State.Slots.AddDefaulted_GetRef();
		if (Names.IsValidIndex(Index)) Item.Name = Names[Index];
		if (Index < State.NumSlots) Item.Effective = Component->GetMaterial(Index);
		if (Component->OverrideMaterials.IsValidIndex(Index)) Item.Override = Component->OverrideMaterials[Index].Get();
	}
	return State;
}

bool FComfyReplacement::FTarget::Matches(const FState& Expected) const
{
	UMeshComponent* Current = Component.Get();
	return Current && Owner.Get() == Current->GetOwner() && FState::Read(Current, Slot) == Expected;
}

bool FComfyReplacement::FTarget::Replace(UObject* Asset)
{
	if (!IsValid(Asset) || !Matches(Before)) return false;
	UMeshComponent* Current = Component.Get();
	Current->Modify();
	if (Slot == INDEX_NONE)
	{
		if (!CastChecked<UStaticMeshComponent>(Current)->SetStaticMesh(CastChecked<UStaticMesh>(Asset))) return false;
	}
	else
	{
		Current->SetMaterial(Slot, CastChecked<UMaterialInterface>(Asset));
	}
	if (!Component.IsValid()) return false;
	After = FState::Read(Current, Slot);
	return Slot == INDEX_NONE ? After.Mesh.Get() == Asset : !After.Slots.IsEmpty() && After.Slots[0].Override.Get() == Asset;
}

bool FComfyReplacement::FTarget::Restore()
{
	if (!Matches(After)) return false;
	UMeshComponent* Current = Component.Get();
	if (Slot == INDEX_NONE)
	{
		if (Before.Mesh.IsStale()) return false;
		Current->Modify();
		return CastChecked<UStaticMeshComponent>(Current)->SetStaticMesh(Cast<UStaticMesh>(Before.Mesh.Get()));
	}
	// Clearing an inherited slot must restore inheritance, not pin the old effective material.
	if (Before.Slots[0].Override.IsStale()) return false;
	Current->Modify();
	Current->SetMaterial(Slot, Before.Slots[0].Override.Get());
	return Component.IsValid() && Current->OverrideMaterials.IsValidIndex(Slot)
		&& Current->OverrideMaterials[Slot].Get() == Before.Slots[0].Override.Get();
}

FComfyReplacement FComfyReplacement::Capture()
{
	FComfyReplacement Selection;
	if (!GEditor || IsRunningCommandlet()) return Selection;
	auto CaptureComponent = [&Selection](UMeshComponent* Component)
	{
		if (!CanEditComfyTarget(Component)) return;
		const bool bStatic = Component->IsA<UStaticMeshComponent>();
		if (!bStatic && !Component->IsA<USkinnedMeshComponent>()) return;
		const int32 Count = Component->GetNumMaterials();
		for (int32 Index = bStatic ? INDEX_NONE : 0; Index < Count; ++Index)
		{
			FTarget& Target = Selection.Targets.AddDefaulted_GetRef();
			Target.Component = Component;
			Target.Owner = Component->GetOwner();
			Target.Slot = Index;
			Target.Before = FState::Read(Component, Index);
		}
	};
	// An explicit component selection must never expand to its owner's other meshes.
	if (GEditor->GetSelectedComponentCount() > 0)
	{
		for (FSelectionIterator It(GEditor->GetSelectedComponentIterator()); It; ++It) CaptureComponent(Cast<UMeshComponent>(*It));
	}
	else
	{
		for (FSelectionIterator It(GEditor->GetSelectedActorIterator()); It; ++It)
		{
			if (AActor* Actor = Cast<AActor>(*It))
			{
				TInlineComponentArray<UMeshComponent*> Components(Actor);
				for (UMeshComponent* Component : Components) CaptureComponent(Component);
			}
		}
	}
	return Selection;
}

FText FComfyReplacement::FTarget::Label() const
{
	FString Text = Owner->GetActorLabel() / Component->GetName();
	if (Slot == INDEX_NONE) Text += TEXT("   ·   ") + GetNameSafe(Before.Mesh.Get());
	else Text += FString::Printf(TEXT("   ·   #%d %s   ·   %s"), Slot, *Before.Slots[0].Name.ToString(), *GetNameSafe(Before.Slots[0].Effective.Get()));
	if (Before.Instances > 1) Text += FString::Printf(TEXT("   (%d instances)"), Before.Instances);
	return FText::FromString(Text);
}

bool FComfyReplacement::Review(const TArray<FTarget>& Choices, UObject* Asset, TSet<int32>& Selected, bool bMultipleTargets)
{
	if (!bMultipleTargets && Choices.Num() == 1 && Choices[0].Before.Instances <= 1)
	{
		Selected.Add(0);
		return true;
	}
	// An unattended tool must never interpret a broad selection as permission to edit every slot.
	if (!FSlateApplication::IsInitialized() || !FApp::CanEverRender() || FApp::IsUnattended()
		|| GIsRunningUnattendedScript || GIsAutomationTesting || IsRunningCommandlet()) return false;

	struct FReview
	{
		TSet<int32> Checked;
		bool bAccepted = false;
	};
	const auto State = MakeShared<FReview>();
	const TSharedRef<SWindow> Window = SNew(SWindow).Title(LOCTEXT("Review", "Review Comfy replacement"))
		.ClientSize(FVector2D(660, 420)).SupportsMinimize(false).SupportsMaximize(false);
	const TWeakPtr<SWindow> WeakWindow(Window);
	const TSharedRef<SScrollBox> Rows = SNew(SScrollBox);
	for (int32 Index = 0; Index < Choices.Num(); ++Index)
	{
		Rows->AddSlot().Padding(0, 4)
		[
			SNew(SCheckBox)
			.IsChecked_Lambda([State, Index]() { return State->Checked.Contains(Index) ? ECheckBoxState::Checked : ECheckBoxState::Unchecked; })
			.OnCheckStateChanged_Lambda([State, Index](ECheckBoxState Check)
			{
				if (Check == ECheckBoxState::Checked) State->Checked.Add(Index);
				else State->Checked.Remove(Index);
			})
			[SNew(STextBlock).AutoWrapText(true).Text(Choices[Index].Label())]
		];
	}
	Window->SetContent(
		SNew(SVerticalBox)
		+ SVerticalBox::Slot().AutoHeight().Padding(14)
		[SNew(STextBlock).AutoWrapText(true).Text(FText::Format(LOCTEXT("Choose", "Choose where to apply {0}. Unchecked targets will stay unchanged."), FText::FromString(Asset->GetName())))]
		+ SVerticalBox::Slot().FillHeight(1).Padding(14, 0)[Rows]
		+ SVerticalBox::Slot().AutoHeight().Padding(14)
		[
			SNew(SHorizontalBox)
			+ SHorizontalBox::Slot().FillWidth(1).VAlign(VAlign_Center)
			[
				SNew(SCheckBox)
				.IsChecked_Lambda([State, Count = Choices.Num()]()
				{
					return State->Checked.Num() == Count ? ECheckBoxState::Checked :
						State->Checked.IsEmpty() ? ECheckBoxState::Unchecked : ECheckBoxState::Undetermined;
				})
				.OnCheckStateChanged_Lambda([State, Count = Choices.Num()](ECheckBoxState Check)
				{
					State->Checked.Reset();
					if (Check == ECheckBoxState::Checked)
						for (int32 Index = 0; Index < Count; ++Index) State->Checked.Add(Index);
				})
				[SNew(STextBlock).Text(LOCTEXT("All", "Select all"))]
			]
			+ SHorizontalBox::Slot().AutoWidth().Padding(6, 0)
			[
				SNew(SButton).Text(LOCTEXT("Cancel", "Cancel")).OnClicked_Lambda([WeakWindow]()
				{
					if (const auto Pinned = WeakWindow.Pin()) Pinned->RequestDestroyWindow();
					return FReply::Handled();
				})
			]
			+ SHorizontalBox::Slot().AutoWidth()
			[
				SNew(SButton).Text(LOCTEXT("Apply", "Apply checked"))
				.IsEnabled_Lambda([State]() { return !State->Checked.IsEmpty(); })
				.OnClicked_Lambda([State, WeakWindow]()
				{
					State->bAccepted = true;
					if (const auto Pinned = WeakWindow.Pin()) Pinned->RequestDestroyWindow();
					return FReply::Handled();
				})
			]
		]);
	FSlateApplication::Get().AddModalWindow(Window, nullptr);
	Selected = MoveTemp(State->Checked);
	return State->bAccepted;
}

FComfyReplacement::FResult FComfyReplacement::Apply(UMaterialInterface* Material, UStaticMesh* Mesh, FComfyReplacement* Receipt) const
{
	FResult Result;
	// A mesh import can include supporting materials. Do not apply them to unrelated components.
	const TStrongObjectPtr<UObject> Asset(Mesh ? static_cast<UObject*>(Mesh) : Material);
	if (!Asset.IsValid()) return Result;
	TArray<FTarget> Choices;
	int32 OriginalCount = 0;
	for (const FTarget& Target : Targets)
	{
		if ((Target.Slot == INDEX_NONE) != (Mesh != nullptr)) continue;
		++OriginalCount;
		if (!CanEditComfyTarget(Target.Component.Get()) || !Target.Matches(Target.Before))
		{
			++Result.Skipped;
			continue;
		}
		if (Mesh ? Target.Before.Mesh.Get() == Mesh : Target.Before.Slots[0].Effective.Get() == Material) continue;
		Choices.Add(Target);
	}
	if (Choices.IsEmpty())
	{
		Result.Message = Result.Skipped ? LOCTEXT("Stale", "The original targets changed or are unavailable. Nothing was replaced.")
			: LOCTEXT("NoChange", "No eligible targets need replacing. Select a mesh component or actor in the level.");
		return Result;
	}
	TSet<int32> Selected;
	// A stale slot or an already applied material must not turn a bulk request into a silent edit.
	if (!Review(Choices, Asset.Get(), Selected, OriginalCount > 1))
	{
		Result.Message = LOCTEXT("Canceled", "No changes made. Multiple targets or instances require interactive review.");
		return Result;
	}
	const FScopedTransaction Transaction(LOCTEXT("Replace", "Replace with Comfy result"));
	TSet<UMeshComponent*> Changed;
	for (int32 Index : Selected)
	{
		FTarget& Target = Choices[Index];
		if (!CanEditComfyTarget(Target.Component.Get()) || !Target.Replace(Asset.Get()))
		{
			++Result.Skipped;
			continue;
		}
		Changed.Add(Target.Component.Get());
		if (Receipt)
		{
			// A newer explicit replacement supersedes a stale receipt for this same slot.
			Receipt->Targets.RemoveAll([&Target](const FTarget& Old) { return Old.Component == Target.Component && Old.Slot == Target.Slot; });
			Receipt->Targets.Add(MoveTemp(Target));
		}
	}
	Result.Components = Changed.Num();
	Result.Message = FText::Format(LOCTEXT("Applied", "Updated {0} component(s). Skipped {1} changed or unavailable target(s)."),
		FText::AsNumber(Result.Components), FText::AsNumber(Result.Skipped));
	return Result;
}

FComfyReplacement::FResult FComfyReplacement::Revert()
{
	FResult Result;
	const FScopedTransaction Transaction(LOCTEXT("Revert", "Revert Comfy result"));
	TSet<UMeshComponent*> Changed;
	for (int32 Index = Targets.Num() - 1; Index >= 0; --Index)
	{
		FTarget& Target = Targets[Index];
		if (CanEditComfyTarget(Target.Component.Get()) && Target.Restore()) Changed.Add(Target.Component.Get());
		else ++Result.Skipped;
	}
	Targets.Reset();
	Result.Components = Changed.Num();
	Result.Message = FText::Format(LOCTEXT("Reverted", "Restored {0} component(s). Skipped {1} changed or unavailable target(s). Imported assets are kept."),
		FText::AsNumber(Result.Components), FText::AsNumber(Result.Skipped));
	return Result;
}

#undef LOCTEXT_NAMESPACE
