// Copyright Comfy Org. All Rights Reserved.

#include "ComfyEditorLibrary.h"

#if WITH_DEV_AUTOMATION_TESTS && !UE_BUILD_SHIPPING

#include "AssetRegistry/AssetRegistryModule.h"
#include "ComfyJob.h"
#include "ComfyTatamiRouter.h"
#include "ComfyProvenanceUserData.h"
#include "ComfyTatamiGraph.h"
#include "ComfyTextureRecipe.h"
#include "Engine/Texture2D.h"
#include "HAL/FileManager.h"
#include "ImageCore.h"
#include "ImageUtils.h"
#include "MaterialEditingLibrary.h"
#include "Materials/Material.h"
#include "Materials/MaterialExpressionAdd.h"
#include "Materials/MaterialExpressionBumpOffset.h"
#include "Materials/MaterialExpressionConstant3Vector.h"
#include "Materials/MaterialExpressionLinearInterpolate.h"
#include "Materials/MaterialExpressionMultiply.h"
#include "Materials/MaterialExpressionNormalize.h"
#include "Materials/MaterialExpressionSaturate.h"
#include "Materials/MaterialExpressionScalarParameter.h"
#include "Materials/MaterialExpressionTextureCoordinate.h"
#include "Materials/MaterialExpressionTextureSampleParameter2D.h"
#include "Materials/MaterialExpressionVectorParameter.h"
#include "Materials/MaterialInstanceConstant.h"
#include "Misc/App.h"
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
	auto CheckTextureResources = [this](const TArray<UObject*>& Assets)
	{
		if (!FApp::CanEverRender()) return;
		// Validate before any test-side edits or saves can trigger another build.
		for (UObject* Asset : Assets)
		{
			auto* Texture = Cast<UTexture2D>(Asset);
			if (!Texture) continue;
			TestTrue(*FString::Printf(TEXT("%s is ready after import, without a placeholder resource"), *Texture->GetName()),
				Texture->GetResource() && !Texture->IsDefaultTexture()
				&& Texture->GetSizeX() == Texture->Source.GetSizeX() && Texture->GetSizeY() == Texture->Source.GetSizeY());
		}
	};
	auto Import = [&]()
	{
		auto Result = UComfyEditorLibrary::ImportTatamiMaterial(Job.Get(), Destination, TEXT("Test"), Options, Error, false);
		Cleanup.Append(Result);
		CheckTextureResources(Result);
		return Result;
	};
	TestTrue(TEXT("Text template recognized despite missing height"), UComfyEditorLibrary::IsTatamiJob(Job.Get()));
	TestTrue(TEXT("Incomplete set rejected before creating assets"), Import().IsEmpty() && Error.Contains(TEXT("height")));
	if (!AddOutput(TEXT("height"), Height)) return false;
	const FString HeightPath = Job->Outputs.Last().LocalPath;
	UTexture2D* Thumbnail = FComfyTextureRecipe::LoadThumbnail(HeightPath);
	TestTrue(TEXT("A 16-bit height gets a transient color preview without upscaling"),
		Thumbnail && Thumbnail->HasAnyFlags(RF_Transient) && Thumbnail->GetPixelFormat() == PF_B8G8R8A8
		&& Thumbnail->GetSizeX() == Height.SizeX && Thumbnail->GetSizeY() == Height.SizeY);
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

	auto MatchesScalar = [](UMaterialExpression* Expression, FName Name, FName Group,
		float Default, float Min, float Max, int32 Priority = 1)
	{
		const auto* Node = Cast<UMaterialExpressionScalarParameter>(Expression);
		return Node && Node->ParameterName == Name && Node->Group == Group && Node->SortPriority == Priority
			&& Node->DefaultValue == Default && Node->SliderMin == Min && Node->SliderMax == Max;
	};
	// Follow actual input connections so an exposed but disconnected control fails this test.
	auto AdjustedSample = [&](UMaterial* Parent, EMaterialProperty Property) -> Sample*
	{
		UMaterialExpression* Output = Editor::GetMaterialPropertyInputNode(Parent, Property);
		if (Property == MP_BaseColor)
		{
			auto* Product = Cast<UMaterialExpressionMultiply>(Output);
			auto* ColorProduct = Product ? Cast<UMaterialExpressionMultiply>(Product->A.Expression) : nullptr;
			auto* Tint = ColorProduct ? Cast<UMaterialExpressionVectorParameter>(ColorProduct->B.Expression) : nullptr;
			auto* Node = ColorProduct ? Cast<Sample>(ColorProduct->A.Expression) : nullptr;
			if (!Node || !Tint || ColorProduct->A.OutputIndex != 0 || ColorProduct->B.OutputIndex != 0
				|| Tint->ParameterName != TEXT("BaseColorTint") || Tint->DefaultValue != FLinearColor::White
				|| Tint->Group != Node->Group || Tint->SortPriority != 1
				|| !MatchesScalar(Product->B.Expression, TEXT("BaseColorStrength"), Node->Group, 1.f, 0.f, 2.f, 2)) return nullptr;
			return Node;
		}
		if (Property == MP_Normal)
		{
			auto* Unit = Cast<UMaterialExpressionNormalize>(Output);
			auto* Product = Unit ? Cast<UMaterialExpressionMultiply>(Unit->VectorInput.Expression) : nullptr;
			auto* Factors = Product ? Cast<UMaterialExpressionLinearInterpolate>(Product->B.Expression) : nullptr;
			auto* Axis = Factors ? Cast<UMaterialExpressionConstant3Vector>(Factors->A.Expression) : nullptr;
			auto* Node = Product ? Cast<Sample>(Product->A.Expression) : nullptr;
			if (!Node || !Axis || Product->A.OutputIndex != 0 || Axis->Constant != FLinearColor(0.f, 0.f, 1.f)
				|| Factors->B.Expression || Factors->ConstB != 1.f
				|| !MatchesScalar(Factors->Alpha.Expression, TEXT("NormalStrength"), Node->Group, 1.f, 0.f, 2.f)) return nullptr;
			return Node;
		}
		auto* Clamped = Cast<UMaterialExpressionSaturate>(Output);
		if (!Clamped) return nullptr;
		if (Property == MP_Roughness)
		{
			auto* Sum = Cast<UMaterialExpressionAdd>(Clamped->Input.Expression);
			auto* Product = Sum ? Cast<UMaterialExpressionMultiply>(Sum->A.Expression) : nullptr;
			auto* Node = Product ? Cast<Sample>(Product->A.Expression) : nullptr;
			if (!Node || Product->A.OutputIndex != 1
				|| !MatchesScalar(Product->B.Expression, TEXT("RoughnessScale"), Node->Group, 1.f, 0.f, 2.f)
				|| !MatchesScalar(Sum->B.Expression, TEXT("RoughnessBias"), Node->Group, 0.f, -1.f, 1.f, 2)) return nullptr;
			return Node;
		}
		auto* Blend = Cast<UMaterialExpressionLinearInterpolate>(Clamped->Input.Expression);
		auto* Node = Blend ? Cast<Sample>(Blend->B.Expression) : nullptr;
		if (!Node || Blend->A.Expression || Blend->ConstA != 1.f || Blend->B.OutputIndex != 1
			|| !MatchesScalar(Blend->Alpha.Expression, TEXT("AmbientOcclusionStrength"), Node->Group, 1.f, 0.f, 1.f)) return nullptr;
		return Node;
	};
	TestTrue(TEXT("Surface defaults match Unreal's unconnected metallic and specular pins"),
		MatchesScalar(Editor::GetMaterialPropertyInputNode(Material, MP_Metallic), TEXT("Metallic"), TEXT("07 Surface"), 0.f, 0.f, 1.f, 0)
		&& MatchesScalar(Editor::GetMaterialPropertyInputNode(Material, MP_Specular), TEXT("Specular"), TEXT("07 Surface"), 0.5f, 0.f, 1.f));
	UMaterialExpressionBumpOffset* Offset = nullptr;
	auto CheckProperty = [&](EMaterialProperty Property, const TCHAR* Role, const TCHAR* Parameter,
		TextureCompressionSettings Compression, EMaterialSamplerType Sampler)
	{
		auto* Texture = Maps.FindRef(Role);
		auto* Node = AdjustedSample(Material, Property);
		if (!Texture || !Node || Node->ParameterName != FName(Parameter) || Node->Texture != Texture
			|| Texture->CompressionSettings != Compression || Node->SamplerType != Sampler
			|| Texture->SRGB != (Sampler == SAMPLERTYPE_Color)) return false;
		if (Node->Group.IsNone() || Node->SortPriority != 0) return false;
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
	auto* Scale = Cast<UMaterialExpressionMultiply>(Offset->Coordinate.Expression);
	TestTrue(TEXT("Shared UV scale is adjustable per instance"), Scale && Cast<UMaterialExpressionTextureCoordinate>(Scale->A.Expression)
		&& MatchesScalar(Scale->B.Expression, TEXT("Tiling"), TEXT("01 UV"), 1.f, 0.01f, 16.f, 0));
	TestTrue(TEXT("Relief adjustable without geometry displacement"), HeightNode && HeightNode->Group == TEXT("06 Height")
		&& MatchesScalar(Offset->HeightRatioInput.Expression, TEXT("HeightRatio"), HeightNode->Group, 0.02f, 0.f, 0.08f)
		&& !Editor::GetMaterialPropertyInputNode(Material, MP_WorldPositionOffset));

	TStrongObjectPtr<UMaterialInstanceConstant> Sibling(NewObject<UMaterialInstanceConstant>(GetTransientPackage(), NAME_None, RF_Transient));
	Sibling->SetParentEditorOnly(Material);
	Editor::UpdateMaterialInstance(Sibling.Get());
	const FLinearColor Tint(0.8f, 0.5f, 0.25f);
	TestTrue(TEXT("Instance accepts independent tint and roughness overrides"),
		Editor::SetMaterialInstanceVectorParameterValue(Instance, TEXT("BaseColorTint"), Tint)
		&& Editor::SetMaterialInstanceScalarParameterValue(Instance, TEXT("RoughnessBias"), -0.25f));
	Editor::UpdateMaterialInstance(Instance);
	TestTrue(TEXT("An edited instance retains its overrides"),
		Editor::GetMaterialInstanceVectorParameterValue(Instance, TEXT("BaseColorTint")) == Tint
		&& Editor::GetMaterialInstanceScalarParameterValue(Instance, TEXT("RoughnessBias")) == -0.25f);
	TestTrue(TEXT("Sibling still uses the same parent's defaults"),
		Editor::GetMaterialInstanceVectorParameterValue(Sibling.Get(), TEXT("BaseColorTint")) == FLinearColor::White
		&& Editor::GetMaterialInstanceScalarParameterValue(Sibling.Get(), TEXT("RoughnessBias")) == 0.f
		&& Editor::GetMaterialInstanceScalarParameterValue(Sibling.Get(), TEXT("Tiling")) == 1.f);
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

	auto ImportSelected = [&](const TSet<FString>& Keys, bool bMaterial)
	{
		auto Result = UComfyEditorLibrary::ImportTatamiSelection(Job.Get(), Destination, TEXT("Selected"), Keys,
			bMaterial ? &Options : nullptr, Error, false);
		Cleanup.Append(Result);
		CheckTextureResources(Result);
		return Result;
	};
	TestTrue(TEXT("Explicit selection cannot be empty"), ImportSelected({}, false).IsEmpty() && !Error.IsEmpty());
	TestTrue(TEXT("Unknown entries cannot silently shrink a selection"),
		ImportSelected({ TEXT("normal"), TEXT("invalid") }, false).IsEmpty() && Error.Contains(TEXT("invalid")));
	Job->Outputs[2].Role = TEXT("base_color");
	TestTrue(TEXT("Reject conflicting output roles even when the other map is off"),
		ImportSelected({ TEXT("normal") }, false).IsEmpty() && Error.Contains(TEXT("Ambiguous")));
	Job->Outputs[2].Role.Reset();
	TestTrue(TEXT("Height alone requires texture export"), ImportSelected({ TEXT("height") }, true).IsEmpty());
	const auto OnlyHeight = ImportSelected({ TEXT("height") }, false);
	if (!TestEqual(TEXT("One selected texture needs no material"), OnlyHeight.Num(), 1)) return false;
	auto* SelectedHeight = Cast<UTexture2D>(OnlyHeight[0]);
	TestTrue(TEXT("Sparse texture export keeps 16-bit height intact"), SelectedHeight && !SelectedHeight->SRGB
		&& SelectedHeight->Source.GetMipImage(Recovered, 0) && Recovered.RawData == Height.RawData);

	const auto Partial = ImportSelected({ TEXT("texture"), TEXT("normal") }, true);
	if (!TestEqual(TEXT("Normal and source create only the two selected textures and a material pair"), Partial.Num(), 4)) return false;
	auto* PartialParent = Cast<UMaterial>(Partial[1]);
	auto* Fallback = AdjustedSample(PartialParent, MP_BaseColor);
	auto* Normal = AdjustedSample(PartialParent, MP_Normal);
	TestTrue(TEXT("Missing base color samples the source without relabeling the asset"),
		Fallback && Fallback->Texture == Partial[3] && Fallback->ParameterName == TEXT("BaseColor")
		&& UComfyEditorLibrary::GetProvenance(Partial[3]) && UComfyEditorLibrary::GetProvenance(Partial[3])->OutputName == TEXT("texture"));
	TestTrue(TEXT("No height uses tiled UVs directly and preserves the normal orientation"),
		Normal && Normal->Texture == Partial[2] && CheckNormals(Partial, true) && Fallback
		&& Cast<UMaterialExpressionMultiply>(Normal->Coordinates.Expression)
		&& Fallback->Coordinates.Expression == Normal->Coordinates.Expression);
	TestTrue(TEXT("Omitted maps stay disconnected"), !Editor::GetMaterialPropertyInputNode(PartialParent, MP_Roughness)
		&& !Editor::GetMaterialPropertyInputNode(PartialParent, MP_AmbientOcclusion));

	const auto OnlySource = ImportSelected({ TEXT("texture") }, true);
	if (!TestEqual(TEXT("Text mode supports disabling every generated map"), OnlySource.Num(), 3)) return false;
	auto* SourceSample = AdjustedSample(Cast<UMaterial>(OnlySource[1]), MP_BaseColor);
	TestTrue(TEXT("A texture-only material uses the source as its albedo"), SourceSample && SourceSample->Texture == OnlySource[2]);

	auto ScalarDefaults = [](UMaterial* Parent)
	{
		TMap<FName, float> Scalars;
		for (UMaterialExpression* Expression : Parent->GetExpressions())
		{
			if (auto* Scalar = Cast<UMaterialExpressionScalarParameter>(Expression))
				Scalars.Add(Scalar->ParameterName, Scalar->DefaultValue);
		}
		return Scalars;
	};
	const auto PartialScalars = ScalarDefaults(PartialParent);
	TestTrue(TEXT("Partial parent has no controls for missing maps"),
		PartialScalars.Num() == 5 && !PartialScalars.Contains(TEXT("RoughnessScale")) && !PartialScalars.Contains(TEXT("RoughnessBias"))
		&& !PartialScalars.Contains(TEXT("AmbientOcclusionStrength")) && !PartialScalars.Contains(TEXT("HeightRatio")));
	const auto OnlyRoughness = ImportSelected({ TEXT("roughness") }, true);
	if (!TestEqual(TEXT("A roughness-only material is supported"), OnlyRoughness.Num(), 3)) return false;
	auto* RoughnessParent = Cast<UMaterial>(OnlyRoughness[1]);
	const auto RoughnessScalars = ScalarDefaults(RoughnessParent);
	TArray<FName> Vectors;
	Editor::GetVectorParameterNames(RoughnessParent, Vectors);
	TestTrue(TEXT("No color or normal controls without their inputs"), AdjustedSample(RoughnessParent, MP_Roughness)
		&& Vectors.IsEmpty() && !RoughnessScalars.Contains(TEXT("BaseColorStrength")) && !RoughnessScalars.Contains(TEXT("NormalStrength")));

	TStrongObjectPtr<UMaterial> Preview(NewObject<UMaterial>(GetTransientPackage(), NAME_None, RF_Transient));
	if (!TestTrue(TEXT("Preview accepts the same maps"), ComfyEditorPrivate::BuildTatamiGraph(Preview.Get(), Maps, Error))) return false;
	const auto Scalars = ScalarDefaults(Preview.Get());
	TestTrue(TEXT("Preview retains its independent strengths and direct albedo"),
		Scalars.Num() == 5 && Scalars.FindRef(TEXT("HeightRatio")) == 0.03f && Scalars.FindRef(TEXT("NormalStrength")) == 1.f
		&& Scalars.FindRef(TEXT("RoughnessScale")) == 1.f && Scalars.FindRef(TEXT("AmbientOcclusionStrength")) == 1.f
		&& Cast<Sample>(Editor::GetMaterialPropertyInputNode(Preview.Get(), MP_BaseColor)));

	Job->WorkflowSource.Reset();
	Job->Outputs.RemoveAt(0);
	Job->Outputs[0].Name = TEXT("79");
	Job->Outputs[0].Role = TEXT("ambient_occlusion");
	Job->Outputs[3].Name = TEXT("69");
	Job->Outputs[3].Role = TEXT("base_color");
	TestTrue(TEXT("History without workflow metadata recognized by maps"), UComfyEditorLibrary::IsTatamiJob(Job.Get()));
	TestTrue(TEXT("Map names alone do not imply a normal convention"), CheckNormals(Import(), false));
	Job->ModelId = ComfyTatamiRouter::ModelId(false);
	const auto Routed = Import();
	TestTrue(TEXT("Tatami Router keeps the five maps, material pair and Unreal normal orientation"),
		Routed.Num() == 7 && CheckNormals(Routed, true));
	Job->ModelId.Reset();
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
	TestTrue(TEXT("Strict import still requires all five maps"), Import().IsEmpty() && Error.Contains(TEXT("height")));
	TestTrue(TEXT("Explicit requests still require every selected map"),
		ImportSelected({ TEXT("ao"), TEXT("height") }, false).IsEmpty() && Error.Contains(TEXT("height")));
	TestTrue(TEXT("An explicitly selected source cannot silently disappear"),
		ImportSelected({ TEXT("texture") }, false).IsEmpty() && Error.Contains(TEXT("texture")));
	const auto OnlyAO = ImportSelected({ TEXT("ao") }, false);
	TestTrue(TEXT("A partial job can select AO by manifest role"), OnlyAO.Num() == 1
		&& UComfyEditorLibrary::GetProvenance(OnlyAO[0]) && UComfyEditorLibrary::GetProvenance(OnlyAO[0])->OutputName == TEXT("ao"));
	Job->WorkflowPath.Reset();
	TestFalse(TEXT("Unrelated partial image set stays on the regular path"), UComfyEditorLibrary::IsTatamiJob(Job.Get()));
	return true;
}

#endif
