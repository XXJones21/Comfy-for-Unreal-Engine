// Copyright Comfy Org. All Rights Reserved.

#include "SComfyRunView.h"

#if WITH_DEV_AUTOMATION_TESTS && !UE_BUILD_SHIPPING

#include "ComfyJob.h"
#include "ComfyOutputs.h"
#include "HAL/FileManager.h"
#include "ImageUtils.h"
#include "Misc/AutomationTest.h"
#include "Misc/Paths.h"
#include "Misc/ScopeExit.h"
#include "Widgets/Text/STextBlock.h"

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FComfyMixedPreviewTest, "Comfy.Editor.Gallery.MixedOutputs",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FComfyMixedPreviewTest::RunTest(const FString& Parameters)
{
	const FString Dir = FPaths::AutomationTransientDir() / FGuid::NewGuid().ToString();
	if (!IFileManager::Get().MakeDirectory(*Dir, true)) return false;
	ON_SCOPE_EXIT { IFileManager::Get().DeleteDirectory(*Dir, false, true); };
	const FString Cover = Dir / TEXT("cover.png");
	FImage Image(16, 16, ERawImageFormat::BGRA8);
	for (FColor& Pixel : Image.AsBGRA8()) Pixel = FColor::Blue;
	if (!TestTrue(TEXT("Write cover fixture"), FImageUtils::SaveImageByExtension(*Cover, Image))) return false;

	TStrongObjectPtr<UComfyJob> Job(NewObject<UComfyJob>());
	Job->BackendKind = EComfyBackendKind::Router;
	Job->State = EComfyJobState::Succeeded;
	Job->Outputs.SetNum(2);
	Job->Outputs[0].Kind = EComfyOutputKind::Image;
	Job->Outputs[0].FileName = TEXT("cover.png");
	Job->Outputs[0].LocalPath = Cover;
	Job->Outputs[0].Role = TEXT("preview");
	const TSharedRef<SComfyRunView> View = SNew(SComfyRunView);
	View->OpenRun(Job.Get());
	// A visible cover used to collapse the entire Play/Open overlay.
	TFunction<bool(TSharedRef<SWidget>, FText)> Visible;
	Visible = [&Visible](TSharedRef<SWidget> Widget, FText Label)
	{
		if (!Widget->GetVisibility().IsVisible()) return false;
		if (Widget->GetType() == TEXT("STextBlock") && StaticCastSharedRef<STextBlock>(Widget)->GetText().EqualTo(Label)) return true;
		FChildren* Children = Widget->GetChildren();
		for (int32 i = 0; Children && i < Children->Num(); ++i)
			if (Visible(Children->GetChildAt(i), Label)) return true;
		return false;
	};
	const auto Check = [&](EComfyOutputKind Kind, const TCHAR* File, FText Expected, bool bImport)
	{
		Job->Outputs[1].Kind = Kind;
		Job->Outputs[1].FileName = File;
		View->SlatePrepass(1.f);
		TestNotNull(TEXT("Cover is rendered"), View->GetJobBrush(Job.Get()));
		TestTrue(TEXT("Action remains visible above cover"), Visible(View, Expected));
		TestEqual(TEXT("Only supported formats can import"), View->CanImportPrimary(), bImport);
	};
	Check(EComfyOutputKind::Audio, TEXT("song.wav"), NSLOCTEXT("ComfyRunView", "PlaySound", "Play"), true);
	Check(EComfyOutputKind::Mesh, TEXT("thing.glb"), NSLOCTEXT("ComfyRunView", "OpenMesh", "Open mesh"), true);
	Check(EComfyOutputKind::Mesh, TEXT("thing.stl"), NSLOCTEXT("ComfyRunView", "RevealOutput", "Show file"), false);
	return true;
}

#endif
