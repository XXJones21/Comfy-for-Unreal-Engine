// Copyright Comfy Org. All Rights Reserved.

#include "ComfyEditorLibrary.h"

#if WITH_DEV_AUTOMATION_TESTS && !UE_BUILD_SHIPPING

#include "AssetRegistry/AssetRegistryModule.h"
#include "ComfyJob.h"
#include "ComfyProvenanceUserData.h"
#include "Engine/Texture2D.h"
#include "HAL/FileManager.h"
#include "ImageCore.h"
#include "ImageUtils.h"
#include "MaterialEditingLibrary.h"
#include "Materials/Material.h"
#include "Materials/MaterialExpressionBumpOffset.h"
#include "Materials/MaterialExpressionMultiply.h"
#include "Materials/MaterialExpressionScalarParameter.h"
#include "Materials/MaterialExpressionTextureSampleParameter2D.h"
#include "Materials/MaterialInstanceConstant.h"
#include "Misc/AutomationTest.h"
#include "Misc/Paths.h"
#include "Misc/ScopeExit.h"
#include "UObject/Package.h"
#include "UObject/StrongObjectPtr.h"

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FComfyTatamiImportTest, "Comfy.Editor.Tatami.Import",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FComfyTatamiImportTest::RunTest(const FString& Parameters)
{
	using Editor = UMaterialEditingLibrary;
	using Sample = UMaterialExpressionTextureSampleParameter2D;
	const FString RunId = FGuid::NewGuid().ToString(EGuidFormats::Digits);
	const FString Folder = FPaths::ConvertRelativePathToFull(FPaths::AutomationTransientDir() / RunId);
	const FString Destination = TEXT("/Game/ComfyAutomation/") + RunId;
	TStrongObjectPtr<UComfyJob> Job(NewObject<UComfyJob>());
	Job->JobId = RunId;
	Job->Title = TEXT("TatamiTest");
	Job->State = EComfyJobState::Succeeded;
	Job->WorkflowSource = TEXT("Templates/image_tatami_t2mat.json");
	TArray<UObject*> Cleanup;
	if (!IFileManager::Get().MakeDirectory(*Folder, true)) return false;
	ON_SCOPE_EXIT
	{
		// No packages are saved. Unregister just the assets made by this invocation.
		for (UObject* Asset : Cleanup)
		{
			FAssetRegistryModule::AssetDeleted(Asset);
			Asset->ClearFlags(RF_Standalone | RF_Public);
			Asset->SetFlags(RF_Transient);
			Asset->GetOutermost()->SetDirtyFlag(false);
		}
		IFileManager::Get().DeleteDirectory(*Folder, false, true);
	};

	auto AddOutput = [&](const TCHAR* Role, const FImage& Image)
	{
		FComfyOutputFile& File = Job->Outputs.AddDefaulted_GetRef();
		File.Name = Role;
		File.Kind = EComfyOutputKind::Image;
		File.FileName = File.Name + TEXT(".png");
		File.LocalPath = Folder / File.FileName;
		return FImageUtils::SaveImageByExtension(*File.LocalPath, Image);
	};
	FImage Color(8, 8, ERawImageFormat::BGRA8, EGammaSpace::sRGB);
	FImage Gray(8, 8, ERawImageFormat::G8, EGammaSpace::Linear);
	FImage Height(8, 8, ERawImageFormat::G16, EGammaSpace::Linear);
	for (FColor& Pixel : Color.AsBGRA8()) Pixel = FColor(128, 192, 238);
	for (uint8& Pixel : Gray.AsG8()) Pixel = 86;
	for (int32 Index = 0; Index < 64; ++Index) Height.AsG16()[Index] = uint16(30000 + Index);
	// Reverse the usual order, including the extra color image before the actual base color.
	if (!AddOutput(TEXT("texture"), Color) || !AddOutput(TEXT("ao"), Gray) || !AddOutput(TEXT("normal"), Color)
		|| !AddOutput(TEXT("roughness"), Gray) || !AddOutput(TEXT("basecolor"), Color))
	{
		AddError(TEXT("Could not write Tatami fixtures."));
		return false;
	}
	FComfyMaterialOptions Options;
	Options.Tiling = 3.f;
	FString Error;
	auto Import = [&]()
	{
		auto Result = UComfyEditorLibrary::ImportTatamiMaterial(Job.Get(), Destination, TEXT("Test"), Options, Error, false);
		Cleanup.Append(Result);
		return Result;
	};
	TestTrue(TEXT("Text template recognized despite missing height"), UComfyEditorLibrary::IsTatamiJob(Job.Get()));
	TestTrue(TEXT("Incomplete set rejected before creating assets"), Import().IsEmpty() && Error.Contains(TEXT("height")));
	if (!AddOutput(TEXT("height"), Height)) return false;
	const FString HeightPath = Job->Outputs.Last().LocalPath;
	Job->Outputs.Last().LocalPath = Job->Outputs[1].LocalPath;
	TestTrue(TEXT("Reject an 8-bit height instead of inventing precision"), Import().IsEmpty() && Error.Contains(TEXT("16-bit")));
	Job->Outputs.Last().LocalPath = HeightPath;
	const auto First = Import();
	if (!TestEqual(*FString::Printf(TEXT("Five maps, source, material and instance (%s)"), *Error), First.Num(), 8)) return false;
	auto* Instance = Cast<UMaterialInstanceConstant>(First[0]);
	auto* Material = Cast<UMaterial>(First[1]);
	if (!TestTrue(TEXT("Instance comes first and uses its own parent"), Instance && Material && Instance->Parent == Material)) return false;
	TestEqual(TEXT("Requested tiling"), Editor::GetMaterialInstanceScalarParameterValue(Instance, TEXT("Tiling")), 3.f);

	TMap<FString, UTexture2D*> Maps;
	for (UObject* Asset : First)
	{
		const auto* Record = UComfyEditorLibrary::GetProvenance(Asset);
		if (!TestTrue(TEXT("Job attached to all assets"), Record && Record->JobId == RunId)) return false;
		if (auto* Texture = Cast<UTexture2D>(Asset)) Maps.Add(Record->OutputName, Texture);
	}
	if (!TestEqual(TEXT("Source distinct from the five maps"), Maps.Num(), 6)) return false;

	UMaterialExpressionBumpOffset* Offset = nullptr;
	auto CheckProperty = [&](EMaterialProperty Property, const TCHAR* Role, const TCHAR* Parameter,
		TextureCompressionSettings Compression, EMaterialSamplerType Sampler)
	{
		auto* Texture = Maps.FindRef(Role);
		auto* Node = Cast<Sample>(Editor::GetMaterialPropertyInputNode(Material, Property));
		if (!Texture || !Node || Node->ParameterName != FName(Parameter) || Node->Texture != Texture
			|| Texture->CompressionSettings != Compression || Node->SamplerType != Sampler
			|| Texture->SRGB != (Sampler == SAMPLERTYPE_Color)) return false;
		if (Editor::GetMaterialPropertyInputNodeOutputName(Material, Property) != (Compression == TC_Grayscale ? TEXT("R") : TEXT("RGB"))) return false;
		if (!Offset) Offset = Cast<UMaterialExpressionBumpOffset>(Node->Coordinates.Expression);
		return Offset && Node->Coordinates.Expression == Offset;
	};
	TestTrue(TEXT("sRGB albedo excludes the original texture"), CheckProperty(MP_BaseColor, TEXT("basecolor"), TEXT("BaseColor"), TC_Default, SAMPLERTYPE_Color));
	TestTrue(TEXT("Tangent normal"), CheckProperty(MP_Normal, TEXT("normal"), TEXT("Normal"), TC_Normalmap, SAMPLERTYPE_Normal));
	TestTrue(TEXT("Linear roughness red"), CheckProperty(MP_Roughness, TEXT("roughness"), TEXT("Roughness"), TC_Grayscale, SAMPLERTYPE_LinearGrayscale));
	TestTrue(TEXT("Linear occlusion red"), CheckProperty(MP_AmbientOcclusion, TEXT("ao"), TEXT("AmbientOcclusion"), TC_Grayscale, SAMPLERTYPE_LinearGrayscale));
	if (!TestNotNull(TEXT("Maps share a bump offset"), Offset)) return false;
	auto* HeightNode = Cast<Sample>(Offset->Height.Expression);
	auto* HeightTexture = Maps.FindRef(TEXT("height"));
	TestTrue(TEXT("Height samples the original tiled coordinates through its red channel"),
		HeightNode && HeightTexture && HeightNode->Texture == HeightTexture && Offset->Height.OutputIndex == 1
		&& HeightNode->Coordinates.Expression == Offset->Coordinate.Expression
		&& Cast<UMaterialExpressionMultiply>(Offset->Coordinate.Expression) && HeightNode->SamplerType == SAMPLERTYPE_LinearGrayscale);
	auto* Ratio = Cast<UMaterialExpressionScalarParameter>(Offset->HeightRatioInput.Expression);
	TestTrue(TEXT("Relief adjustable without geometry displacement"), Ratio && Ratio->ParameterName == TEXT("HeightRatio")
		&& Ratio->DefaultValue > 0.f && !Editor::GetMaterialPropertyInputNode(Material, MP_WorldPositionOffset));
	FImage Recovered;
	TestTrue(TEXT("All 64 distinct 16-bit values survive PNG decode and texture creation"),
		HeightTexture && !HeightTexture->SRGB && HeightTexture->CompressionSettings == TC_Grayscale
		&& HeightTexture->Source.GetFormat() == TSF_G16 && HeightTexture->Source.GetMipImage(Recovered, 0)
		&& Recovered.RawData == Height.RawData);

	// Flip only the built normal texture. Reimport and export must see the original PNG.
	auto CheckNormals = [&](const TArray<UObject*>& Assets, bool bExpectFlip)
	{
		bool bFound = false;
		for (UObject* Asset : Assets)
		{
			auto* Texture = Cast<UTexture2D>(Asset);
			if (!Texture) continue;
			const bool bNormal = Texture->CompressionSettings == TC_Normalmap;
			if (bool(Texture->bFlipGreenChannel) != (bNormal && bExpectFlip)) return false;
			if (bNormal)
			{
				FImage Source;
				if (!Texture->Source.GetMipImage(Source, 0) || Source.RawData != Color.RawData) return false;
				bFound = true;
			}
		}
		return bFound;
	};
	TestTrue(TEXT("Text to Material converts +Y normals and keeps source pixels"), CheckNormals(First, true));

	Job->WorkflowSource.Reset();
	Job->Outputs.RemoveAt(0);
	Job->Outputs[0].Name = TEXT("79");
	Job->Outputs[0].Role = TEXT("ambient_occlusion");
	Job->Outputs[3].Name = TEXT("69");
	Job->Outputs[3].Role = TEXT("base_color");
	TestTrue(TEXT("History without workflow metadata recognized by maps"), UComfyEditorLibrary::IsTatamiJob(Job.Get()));
	TestTrue(TEXT("Map names alone do not imply a normal convention"), CheckNormals(Import(), false));
	Job->WorkflowPath = TEXT("/ComfyUnreal/Workflows/image_tatami_i2mat.image_tatami_i2mat");
	const auto Second = Import();
	if (!TestEqual(TEXT("Image template needs no source output"), Second.Num(), 7)) return false;
	TestTrue(TEXT("Image to Material converts +Y normals and keeps source pixels"), CheckNormals(Second, true));
	Job->WorkflowPath = TEXT("/Game/Comfy/CW_image_tatami_i2mat.CW_image_tatami_i2mat");
	for (int32 Index = 0; Index < Second.Num(); ++Index)
	{
		TestTrue(TEXT("Same destination and name preserve earlier assets"), Second[Index]->GetPathName() != First[Index]->GetPathName());
	}
	Job->Outputs.Pop();
	TestTrue(TEXT("Baked image workflow recognized with incomplete outputs"), UComfyEditorLibrary::IsTatamiJob(Job.Get()));
	Job->WorkflowPath.Reset();
	TestFalse(TEXT("Unrelated partial image set stays on the regular path"), UComfyEditorLibrary::IsTatamiJob(Job.Get()));
	return true;
}

#endif
