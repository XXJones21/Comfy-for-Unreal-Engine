// Copyright Comfy Org. All Rights Reserved.

#include "ComfyImportHistory.h"

#if WITH_DEV_AUTOMATION_TESTS && !UE_BUILD_SHIPPING

#include "AssetRegistry/AssetRegistryModule.h"
#include "ComfyEditorLibrary.h"
#include "ComfyJob.h"
#include "ComfyProvenanceUserData.h"
#include "HAL/FileManager.h"
#include "ImageCore.h"
#include "ImageUtils.h"
#include "Misc/AutomationTest.h"
#include "Misc/Paths.h"
#include "Misc/ScopeExit.h"
#include "UObject/Package.h"
#include "UObject/StrongObjectPtr.h"

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FComfyImportVariantsTest, "Comfy.Editor.Import.Variants",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FComfyImportVariantsTest::RunTest(const FString& Parameters)
{
	const FString Prompt = FString::ChrN(90, TEXT('A'));
	TSet<FString> Names;
	for (int32 Index = 0; Index < 57; ++Index)
	{
		const FString Id = FString::Printf(TEXT("20261222-1212%02d-abcdef"), Index);
		const FString Name = UComfyEditorLibrary::SuggestOutputAssetName(Id, Prompt, TEXT("mesh"), TEXT("model.glb"), EComfyImportRule::StaticMesh);
		Names.Add(Name);
		TestTrue(TEXT("Mesh type and output retained"), Name.StartsWith(TEXT("SM_")) && Name.EndsWith(TEXT("_mesh")));
	}
	TestEqual(TEXT("Repeated long titles in one month"), Names.Num(), 57);
	const FString D = ComfyImportHistory::Stem(TEXT("example"), Prompt, TEXT("D"));
	const FString N = ComfyImportHistory::Stem(TEXT("example"), Prompt, TEXT("N"));
	TestTrue(TEXT("Texture channels survive truncation"), D != N && D.EndsWith(TEXT("_D")) && N.EndsWith(TEXT("_N")));

	const FString Run = FGuid::NewGuid().ToString(EGuidFormats::Digits);
	const FString Folder = FPaths::ConvertRelativePathToFull(FPaths::AutomationTransientDir() / Run);
	const FString Parent = TEXT("/Game/ComfyAutomation/") + Run;
	const FString Destination = ComfyImportHistory::MeshDestination(Parent, TEXT("Variant"));
	if (!TestFalse(TEXT("Can allocate a mesh folder"), Destination.IsEmpty())) return false;
	TStrongObjectPtr<UComfyJob> Job(NewObject<UComfyJob>());
	Job->JobId = TEXT("20261201-123456-") + Run;
	Job->Title = Prompt;
	Job->Inputs.Add(TEXT("access_token"), TEXT("test-only"));
	Job->Inputs.Add(TEXT("image"), TEXT("https://cdn.example/img?sig=test-only"));
	Job->State = EComfyJobState::Succeeded;
	FComfyOutputFile& File = Job->Outputs.AddDefaulted_GetRef();
	File.Kind = EComfyOutputKind::Image;
	File.Name = TEXT("color");
	File.FileName = TEXT("color.png");
	File.LocalPath = Folder / File.FileName;
	const FString FirstId = Job->JobId;
	const FString IndexPath = ComfyImportHistory::FileFor(Job.Get());
	if (IndexPath.IsEmpty() || FPaths::FileExists(IndexPath) || !IFileManager::Get().MakeDirectory(*Folder, true)) return false;
	TArray<UObject*> Cleanup;
	ON_SCOPE_EXIT
	{
		for (UObject* Asset : Cleanup)
		{
			FAssetRegistryModule::AssetDeleted(Asset);
			Asset->ClearFlags(RF_Standalone | RF_Public);
			Asset->SetFlags(RF_Transient);
			Asset->GetOutermost()->SetDirtyFlag(false);
		}
		IFileManager::Get().Delete(*IndexPath);
		IFileManager::Get().DeleteDirectory(*Folder, false, true);
	};
	FImage Image(8, 8, ERawImageFormat::BGRA8, EGammaSpace::sRGB);
	for (FColor& Pixel : Image.AsBGRA8()) Pixel = FColor(100, 130, 240);
	if (!FImageUtils::SaveImageByExtension(*File.LocalPath, Image)) return false;
	auto Import = [&]()
	{
		auto Result = UComfyEditorLibrary::ImportJobOutputs(Job.Get(), Destination, false);
		for (UObject* Asset : Result) Cleanup.AddUnique(Asset);
		return Result;
	};
	const auto First = Import();
	if (!TestEqual(TEXT("Imported first texture"), First.Num(), 1)) return false;
	TestTrue(TEXT("Interchange cannot reuse an occupied companion folder"),
		ComfyImportHistory::MeshDestination(Parent, TEXT("Variant")) != Destination);
	TestTrue(TEXT("Browsing without a prior save is read-only"),
		ComfyImportHistory::Resolve(Job.Get()).IsEmpty() && !FPaths::FileExists(IndexPath));
	// Simulate the index written after a successful package save without writing project content.
	ComfyImportHistory::Record(Job.Get(), First);
	Job->JobId = TEXT("20261202-123456-") + Run;
	TestTrue(TEXT("A different job cannot reuse the first entry"), ComfyImportHistory::Resolve(Job.Get()).IsEmpty());
	const auto Second = Import();
	const auto Repeated = Import();
	if (!TestTrue(TEXT("All three packages remain distinct"), Second.Num() == 1 && Repeated.Num() == 1 && Cleanup.Num() == 3)) return false;
	const auto* Original = UComfyEditorLibrary::GetProvenance(First[0]);
	TestTrue(TEXT("First import still belongs to its original job"), Original && Original->JobId == FirstId);
	TestTrue(TEXT("No secrets or signed links in asset metadata"), Original && !Original->Inputs.Contains(TEXT("access_token"))
		&& Original->Inputs.FindRef(TEXT("image")) == TEXT("[private]"));
	TStrongObjectPtr<UComfyJob> Restored(NewObject<UComfyJob>());
	Restored->JobId = FirstId;
	Restored->Outputs = Job->Outputs;
	Restored->bFromHistory = true;
	TestTrue(TEXT("A job from another directory cannot claim the project's index"), ComfyImportHistory::Resolve(Restored.Get()).IsEmpty());
	Restored->Outputs[0].LocalPath = Restored->GetOutputDirectory() / File.FileName;
	First[0]->GetOutermost()->SetDirtyFlag(false);
	const auto Found = ComfyImportHistory::Resolve(Restored.Get());
	TestTrue(TEXT("Browsing a restored job only locates its existing asset"),
		Found.Num() == 1 && Found[0].GetSoftObjectPath().ToString() == First[0]->GetPathName()
		&& !First[0]->GetOutermost()->IsDirty() && Cleanup.Num() == 3);
	TestTrue(TEXT("Existing objects are reusable"), ComfyImportHistory::Load(Restored.Get()) == First);

	for (const TCHAR* Filename : {TEXT("mesh.glb"), TEXT("mesh.fbx")})
	{
		auto& Output = Restored->Outputs.AddDefaulted_GetRef();
		Output.Kind = EComfyOutputKind::Mesh;
		Output.FileName = Filename;
	}
	const FString Glb = ComfyImportHistory::FileFor(Restored.Get());
	Restored->StudioInputs.Add(TEXT("primary_output"), TEXT("mesh.fbx"));
	TestTrue(TEXT("Keep imported formats separate"), Glb != IndexPath && Glb != ComfyImportHistory::FileFor(Restored.Get()));
	return true;
}

#endif
