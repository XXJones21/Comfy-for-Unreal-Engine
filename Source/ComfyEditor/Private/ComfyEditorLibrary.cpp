// Copyright Comfy Org. All Rights Reserved.

#include "ComfyEditorLibrary.h"
#include "ComfyEditorModule.h"
#include "Framework/Docking/TabManager.h"
#include "Widgets/Docking/SDockTab.h"
#include "ComfyCoreModule.h"
#include "ComfyJob.h"
#include "ComfyProvenanceUserData.h"
#include "ComfyRuntimeLibrary.h"
#include "ComfySettings.h"
#include "ComfySubsystem.h"
#include "ComfyWorkflow.h"
#include "ComfyWorkflowFactory.h"
#include "Algo/AnyOf.h"
#include "AssetImportTask.h"
#include "AssetRegistry/AssetRegistryModule.h"
#include "AssetToolsModule.h"
#include "Components/MeshComponent.h"
#include "Editor.h"
#include "Engine/Selection.h"
#include "Engine/Texture.h"
#include "Engine/Texture2D.h"
#include "Engine/StaticMesh.h"
#include "EditorFramework/AssetImportData.h"
#include "ImageUtils.h"
#include "ImageCore.h"
#include "UnrealClient.h"
#include "Sound/SoundWave.h"
#include "Factories/MaterialFactoryNew.h"
#include "Factories/MaterialInstanceConstantFactoryNew.h"
#include "FileHelpers.h"
#include "IAssetTools.h"
#include "Interfaces/Interface_AssetUserData.h"
#include "MaterialEditingLibrary.h"
#include "Materials/Material.h"
#include "Materials/MaterialExpressionBumpOffset.h"
#include "Materials/MaterialExpressionMultiply.h"
#include "Materials/MaterialExpressionScalarParameter.h"
#include "Materials/MaterialExpressionTextureCoordinate.h"
#include "Materials/MaterialExpressionTextureSampleParameter2D.h"
#include "Materials/MaterialInstanceConstant.h"
#include "Misc/App.h"
#include "Misc/FileHelper.h"
#include "Misc/PackageName.h"
#include "Misc/Paths.h"
#include "Misc/ScopeExit.h"
#include "Serialization/JsonReader.h"
#include "Serialization/JsonSerializer.h"
#include "Dom/JsonObject.h"
#include "Dom/JsonValue.h"
#include "ScopedTransaction.h"
#include "UObject/Package.h"

#define LOCTEXT_NAMESPACE "ComfyEditor"

namespace ComfyEditorPrivate
{
	static const TCHAR* BaseMaterialFolder = TEXT("/Game/Comfy/Materials");
	static const TCHAR* BaseMaterialName = TEXT("M_Comfy_PBR");

	static FString ResolveDestination(const FString& DestinationPath)
	{
		FString Path = DestinationPath.IsEmpty() ? GetDefault<UComfySettings>()->DefaultImportFolder : DestinationPath;
		Path.RemoveFromEnd(TEXT("/"));
		return Path;
	}

	static bool SavePackagesOf(const TArray<UObject*>& Objects)
	{
		TArray<UPackage*> Packages;
		for (UObject* Object : Objects)
		{
			if (Object)
			{
				Packages.AddUnique(Object->GetOutermost());
			}
		}
		return Packages.IsEmpty() || UEditorLoadingAndSavingUtils::SavePackages(Packages, true);
	}

	static FString JobSource(const UComfyJob* Job)
	{
		if (!Job->Workflow)
		{
			// A run from the project's history knows its workflow only by name.
			return !Job->ModelId.IsEmpty() ? Job->ModelId : !Job->WorkflowPath.IsEmpty() ? Job->WorkflowPath : Job->WorkflowSource;
		}
		return Job->WorkflowPath.IsEmpty() ? Job->Workflow->SourceFile : Job->WorkflowPath;
	}

	static void AttachProvenance(UObject* Asset, const UComfyJob* Job, const FString& OutputName)
	{
		IInterface_AssetUserData* Owner = Cast<IInterface_AssetUserData>(Asset);
		if (!Owner || !Job)
		{
			return;
		}
		Asset->Modify();
		Owner->RemoveUserDataOfClass(UComfyProvenanceUserData::StaticClass());

		UComfyProvenanceUserData* Record = NewObject<UComfyProvenanceUserData>(Asset, NAME_None, RF_Public | RF_Transactional);
		Record->Source = JobSource(Job);
		Record->GraphHash = Job->GraphSha256;
		Record->ProvenanceJson = Job->GetProvenanceJson();
		Record->Backend = Job->Backend;
		Record->JobId = Job->JobId;
		Record->RemoteId = Job->RemoteId;
		Record->OutputName = OutputName;
		Record->Inputs = Job->Inputs;
		Record->CreatedAt = Job->FinishedAt;
		Owner->AddAssetUserData(Record);
		Asset->MarkPackageDirty();
	}

	static EComfyImportRule ResolveRule(const FComfyOutputFile& File)
	{
		if (File.ImportRule != EComfyImportRule::Auto)
		{
			return File.ImportRule;
		}
		const FString Name = File.Name.ToLower();
		switch (File.Kind)
		{
		case EComfyOutputKind::Image:
			if (Name.Contains(TEXT("normal")))
			{
				return EComfyImportRule::NormalMap;
			}
			if (Name.Contains(TEXT("rough")) || Name.Contains(TEXT("metal")) || Name.Contains(TEXT("orm")) || Name.Contains(TEXT("mask"))
				|| Name.Contains(TEXT("height")) || Name.Contains(TEXT("ao")))
			{
				return EComfyImportRule::Masks;
			}
			return EComfyImportRule::Texture;
		case EComfyOutputKind::Audio:
			return EComfyImportRule::Sound;
		case EComfyOutputKind::Mesh:
			return EComfyImportRule::StaticMesh;
		default:
			return EComfyImportRule::None;
		}
	}

	static const TCHAR* PrefixFor(EComfyImportRule Rule)
	{
		switch (Rule)
		{
		case EComfyImportRule::Sound: return TEXT("SW_");
		case EComfyImportRule::StaticMesh: return TEXT("SM_");
		case EComfyImportRule::None: return TEXT("");
		default: return TEXT("T_");
		}
	}

	static void ApplyTextureRule(UTexture* Texture, EComfyImportRule Rule)
	{
		if (!Texture)
		{
			return;
		}
		Texture->PreEditChange(nullptr);
		switch (Rule)
		{
		case EComfyImportRule::NormalMap:
			Texture->CompressionSettings = TC_Normalmap;
			Texture->SRGB = false;
			Texture->LODGroup = TEXTUREGROUP_WorldNormalMap;
			break;
		case EComfyImportRule::Masks:
			Texture->CompressionSettings = TC_Masks;
			Texture->SRGB = false;
			break;
		case EComfyImportRule::UserInterface:
			Texture->CompressionSettings = TC_EditorIcon;
			Texture->LODGroup = TEXTUREGROUP_UI;
			Texture->MipGenSettings = TMGS_NoMipmaps;
			break;
		default:
			Texture->CompressionSettings = TC_Default;
			Texture->SRGB = true;
			break;
		}
		Texture->PostEditChange();
	}

	static UTexture* FirstTexture(const TArray<UObject*>& Objects)
	{
		for (UObject* Object : Objects)
		{
			if (UTexture* Texture = Cast<UTexture>(Object))
			{
				return Texture;
			}
		}
		return nullptr;
	}
}

FString UComfyEditorLibrary::MakeAssetName(const FString& Prefix, const FString& Text)
{
	FString Clean;
	bool bLastUnderscore = false;
	for (const TCHAR Char : Text)
	{
		if (FChar::IsAlnum(Char))
		{
			Clean.AppendChar(Char);
			bLastUnderscore = false;
		}
		else if (!bLastUnderscore && !Clean.IsEmpty())
		{
			Clean.AppendChar(TEXT('_'));
			bLastUnderscore = true;
		}
	}
	Clean.RemoveFromEnd(TEXT("_"));
	Clean.LeftInline(48);
	if (Clean.IsEmpty())
	{
		Clean = TEXT("Comfy");
	}
	return Prefix + Clean;
}

UComfyWorkflow* UComfyEditorLibrary::ImportWorkflowFromFile(const FString& FilePath, const FString& DestinationPath, FString& OutError)
{
	FString Json;
	if (!FFileHelper::LoadFileToString(Json, *FilePath))
	{
		OutError = FString::Printf(TEXT("Couldn't read %s."), *FilePath);
		return nullptr;
	}
	// Validate first so the caller gets the reason, not just an empty import.
	if (!UComfyWorkflow::CreateTransientFromJson(Json, OutError))
	{
		return nullptr;
	}

	UAssetImportTask* Task = NewObject<UAssetImportTask>();
	Task->Filename = FilePath;
	Task->DestinationPath = DestinationPath.IsEmpty() ? FString(TEXT("/Game/Comfy/Workflows")) : DestinationPath;
	Task->DestinationName = MakeAssetName(TEXT("CW_"), FPaths::GetBaseFilename(FilePath));
	Task->Factory = NewObject<UComfyWorkflowFactory>();
	Task->bAutomated = true;
	Task->bReplaceExisting = true;
	Task->bSave = true;
	FAssetToolsModule::GetModule().Get().ImportAssetTasks({ Task });

	for (UObject* Object : Task->GetObjects())
	{
		if (UComfyWorkflow* Workflow = Cast<UComfyWorkflow>(Object))
		{
			return Workflow;
		}
	}
	OutError = TEXT("The import didn't create a workflow asset. See the Output Log.");
	return nullptr;
}

UComfyWorkflow* UComfyEditorLibrary::SaveWorkflowAsAsset(UComfyWorkflow* Workflow, const FString& DestinationPath, const FString& AssetName)
{
	if (!Workflow)
	{
		return nullptr;
	}
	FString PackageName;
	FString Name;
	const FString Folder = DestinationPath.IsEmpty() ? FString(TEXT("/Game/Comfy/Workflows")) : DestinationPath;
	FAssetToolsModule::GetModule().Get().CreateUniqueAssetName(Folder / MakeAssetName(TEXT("CW_"), AssetName.IsEmpty() ? Workflow->GetDisplayNameString() : AssetName), TEXT(""), PackageName, Name);

	UPackage* Package = CreatePackage(*PackageName);
	UComfyWorkflow* Copy = DuplicateObject<UComfyWorkflow>(Workflow, Package, FName(*Name));
	Copy->ClearFlags(RF_Transient);
	Copy->SetFlags(RF_Public | RF_Standalone | RF_Transactional);
	FAssetRegistryModule::AssetCreated(Copy);
	Copy->MarkPackageDirty();
	ComfyEditorPrivate::SavePackagesOf({ Copy });
	return Copy;
}

TArray<UComfyWorkflow*> UComfyEditorLibrary::GetAllWorkflows()
{
	TArray<UComfyWorkflow*> Result;
	TArray<FAssetData> Assets;
	FAssetRegistryModule::GetRegistry().GetAssetsByClass(UComfyWorkflow::StaticClass()->GetClassPathName(), Assets);
	Assets.Sort([](const FAssetData& A, const FAssetData& B) { return A.AssetName.LexicalLess(B.AssetName); });
	for (const FAssetData& Asset : Assets)
	{
		if (UComfyWorkflow* Workflow = Cast<UComfyWorkflow>(Asset.GetAsset()))
		{
			Result.Add(Workflow);
		}
	}
	if (UComfySubsystem* Comfy = UComfySubsystem::Get())
	{
		// Built-ins saved as assets are already in the list from the asset registry.
		for (UComfyWorkflow* Workflow : Comfy->GetBuiltInWorkflows())
		{
			if (Workflow->HasAnyFlags(RF_Transient))
			{
				// A read-only generated asset can lag behind its bundled JSON. Show the fallback once.
				const FString Package = FString(UComfyWorkflow::BuiltInAssetPath) / FPaths::GetBaseFilename(Workflow->SourceFile);
				const int32 Index = Result.IndexOfByPredicate([&Package](const UComfyWorkflow* Asset)
				{
					return Asset->GetPackage()->GetName() == Package;
				});
				if (Index != INDEX_NONE)
				{
					Result[Index] = Workflow;
					continue;
				}
			}
			Result.AddUnique(Workflow);
		}
		Result.Append(Comfy->GetServerWorkflows());
	}
	return Result;
}

UComfyWorkflow* UComfyEditorLibrary::FindWorkflow(const FString& NameOrPath)
{
	if (NameOrPath.StartsWith(TEXT("/")))
	{
		if (UComfyWorkflow* Loaded = LoadObject<UComfyWorkflow>(nullptr, *NameOrPath, nullptr, LOAD_NoWarn | LOAD_Quiet))
		{
			return Loaded;
		}
	}
	for (UComfyWorkflow* Workflow : GetAllWorkflows())
	{
		if (Workflow->GetName().Equals(NameOrPath, ESearchCase::IgnoreCase)
			|| Workflow->GetPathName().Equals(NameOrPath, ESearchCase::IgnoreCase)
			|| Workflow->GetDisplayNameString().Equals(NameOrPath, ESearchCase::IgnoreCase))
		{
			return Workflow;
		}
	}
	return nullptr;
}

TArray<UObject*> UComfyEditorLibrary::ImportFile(const FString& FilePath, const FString& DestinationPath, const FString& AssetName, EComfyImportRule Rule, bool bSave)
{
	using namespace ComfyEditorPrivate;

	if (Rule == EComfyImportRule::None || !FPaths::FileExists(FilePath))
	{
		return {};
	}

	UAssetImportTask* Task = NewObject<UAssetImportTask>();
	Task->Filename = FilePath;
	Task->DestinationPath = ResolveDestination(DestinationPath);
	Task->DestinationName = AssetName;
	Task->bAutomated = true;
	Task->bReplaceExisting = true;
	Task->bSave = false;
	FAssetToolsModule::GetModule().Get().ImportAssetTasks({ Task });

	TArray<UObject*> Objects = Task->GetObjects();
	for (UObject* Object : Objects)
	{
		ApplyTextureRule(Cast<UTexture>(Object), Rule);
	}
	if (Objects.Num() == 0)
	{
		UE_LOG(LogComfy, Warning, TEXT("Importing %s created no assets. See the Output Log for the importer's message."), *FilePath);
	}
	if (bSave)
	{
		SavePackagesOf(Objects);
	}
	return Objects;
}

namespace ComfyEditorPrivate
{
	struct FTatamiMap
	{
		const TCHAR* Output;
		const TCHAR* Parameter;
		TextureCompressionSettings Compression;
		EMaterialSamplerType Sampler;
		EMaterialProperty Property;
		bool bSource = false;
		const TCHAR* Role = nullptr;

		bool IsHeight() const { return !bSource && Property == MP_MAX; }
	};

	// TC_Grayscale reads red and retains G16 sources. Displacement compression reads alpha.
	static const FTatamiMap TatamiMaps[] = {
		{ TEXT("basecolor"), TEXT("BaseColor"), TC_Default, SAMPLERTYPE_Color, MP_BaseColor, false, TEXT("base_color") },
		{ TEXT("normal"), TEXT("Normal"), TC_Normalmap, SAMPLERTYPE_Normal, MP_Normal },
		{ TEXT("roughness"), TEXT("Roughness"), TC_Grayscale, SAMPLERTYPE_LinearGrayscale, MP_Roughness },
		{ TEXT("ao"), TEXT("AmbientOcclusion"), TC_Grayscale, SAMPLERTYPE_LinearGrayscale, MP_AmbientOcclusion, false, TEXT("ambient_occlusion") },
		{ TEXT("height"), TEXT("Height"), TC_Grayscale, SAMPLERTYPE_LinearGrayscale, MP_MAX },
		{ TEXT("texture"), TEXT("Source"), TC_Default, SAMPLERTYPE_Color, MP_MAX, true }
	};

	static bool IsTatamiSource(const FString& Path)
	{
		FString Id = FPaths::GetBaseFilename(Path);
		Id.RemoveFromStart(TEXT("CW_"));
		return Id.Equals(TEXT("image_tatami_i2mat"), ESearchCase::IgnoreCase)
			|| Id.Equals(TEXT("image_tatami_t2mat"), ESearchCase::IgnoreCase);
	}

	static bool HasTatamiSource(const UComfyJob& Job)
	{
		return IsTatamiSource(Job.WorkflowSource) || IsTatamiSource(Job.WorkflowPath)
			|| (Job.Workflow && (IsTatamiSource(Job.Workflow->SourceFile) || IsTatamiSource(Job.Workflow->GetName())));
	}

	static bool MatchesMap(const FComfyOutputFile& File, const FTatamiMap& Map)
	{
		return File.Kind == EComfyOutputKind::Image && (File.Name.Equals(Map.Output, ESearchCase::IgnoreCase)
			|| File.Role.Equals(Map.Output, ESearchCase::IgnoreCase)
			|| (Map.Role && File.Role.Equals(Map.Role, ESearchCase::IgnoreCase)));
	}

	static bool BuildTatamiGraph(UMaterial* Material, const TArray<UTexture2D*>& Textures, FString& OutError)
	{
		using Editor = UMaterialEditingLibrary;
		using Sample = UMaterialExpressionTextureSampleParameter2D;
		using Scalar = UMaterialExpressionScalarParameter;
		auto* UV = Editor::CreateMaterialExpression(Material, UMaterialExpressionTextureCoordinate::StaticClass(), -1500, 0);
		auto* Tiling = Cast<Scalar>(Editor::CreateMaterialExpression(Material, Scalar::StaticClass(), -1500, 180));
		auto* Scale = Cast<UMaterialExpressionMultiply>(Editor::CreateMaterialExpression(Material, UMaterialExpressionMultiply::StaticClass(), -1240, 60));
		auto* Ratio = Cast<Scalar>(Editor::CreateMaterialExpression(Material, Scalar::StaticClass(), -980, 480));
		auto* Bump = Cast<UMaterialExpressionBumpOffset>(Editor::CreateMaterialExpression(Material, UMaterialExpressionBumpOffset::StaticClass(), -680, 60));
		if (!UV || !Tiling || !Scale || !Ratio || !Bump) return false;
		Tiling->ParameterName = TEXT("Tiling");
		Tiling->DefaultValue = 1.f;
		Scale->A.Connect(0, UV);
		Scale->B.Connect(0, Tiling);
		Ratio->ParameterName = TEXT("HeightRatio");
		Ratio->DefaultValue = 0.02f;
		Bump->Coordinate.Connect(0, Scale);
		Bump->HeightRatioInput.Connect(0, Ratio);

		for (int32 Index = 0; Index < Textures.Num(); ++Index)
		{
			const FTatamiMap& Map = TatamiMaps[Index];
			if (Map.bSource) continue;
			const bool bHeight = Map.IsHeight();
			auto* Node = Cast<Sample>(Editor::CreateMaterialExpression(Material, Sample::StaticClass(),
				bHeight ? -980 : -360, bHeight ? 120 : Index * 310 - 350));
			if (!Node) return false;
			Node->ParameterName = Map.Parameter;
			Node->Texture = Textures[Index];
			Node->SamplerType = Map.Sampler;
			if (bHeight)
			{
				Node->Coordinates.Connect(0, Scale);
				Bump->Height.Connect(1, Node); // R, sampled before the parallax offset.
			}
			else
			{
				Node->Coordinates.Connect(0, Bump);
				if (!Editor::ConnectMaterialProperty(Node, Map.Compression == TC_Grayscale ? TEXT("R") : TEXT("RGB"), Map.Property))
					return false;
			}
		}
		if (FApp::CanEverRender())
		{
			const TArray<FString> Errors = Editor::RecompileMaterial(Material);
			if (!Errors.IsEmpty())
			{
				OutError = FString::Join(Errors, TEXT("\n"));
				return false;
			}
		}
		else
		{
			// The commandlet can build and validate the graph without a shader compiler.
			Material->PostEditChange();
		}
		return true;
	}

	static TArray<UObject*> ImportTatami(UComfyJob* Job, const FString& DestinationPath, const FString& MaterialName,
		const FComfyMaterialOptions* Options, FString& OutError, bool bSave)
	{
		OutError.Reset();
		if (!Job || !Job->Succeeded())
		{
			OutError = TEXT("Tatami needs a successful job with downloaded maps.");
			return {};
		}
		const FString Folder = ResolveDestination(DestinationPath);
		if (!FPackageName::IsValidLongPackageName(Folder / TEXT("Tatami")))
		{
			OutError = TEXT("Choose a writable Content Browser destination for Tatami.");
			return {};
		}

		// Decode and check the entire set before creating any package. Use the PNG samples
		// directly, bypassing automatic normal detection, color conversion and retiling.
		TArray<FImage> Images;
		TArray<const FComfyOutputFile*> Files;
		for (const FTatamiMap& Map : TatamiMaps)
		{
			const FComfyOutputFile* Found = nullptr;
			for (const FComfyOutputFile& File : Job->Outputs)
			{
				if (!MatchesMap(File, Map)) continue;
				if (Found || Files.Contains(&File))
				{
					OutError = FString::Printf(TEXT("Ambiguous Tatami output for %s. Use one set of maps per run."), Map.Output);
					return {};
				}
				Found = &File;
			}
			if (!Found && Map.bSource) continue;
			FImage Image;
			if (!Found || !FImageUtils::LoadImage(*Found->LocalPath, Image) || Image.NumSlices != 1)
			{
				OutError = FString::Printf(TEXT("Missing or unreadable Tatami %s image."), Map.Output);
				return {};
			}
			if (!Map.bSource && !Images.IsEmpty() && (Image.SizeX != Images[0].SizeX || Image.SizeY != Images[0].SizeY))
			{
				OutError = FString::Printf(TEXT("Tatami %s dimensions do not match base color."), Map.Output);
				return {};
			}
			if (Map.IsHeight() && Image.Format != ERawImageFormat::G16)
			{
				OutError = TEXT("Tatami height must be a 16-bit grayscale image. Check the Save Image Advanced node.");
				return {};
			}
			Files.Add(Found);
			Images.Add(MoveTemp(Image));
		}

		const FString Base = UComfyEditorLibrary::MakeAssetName(TEXT(""), MaterialName.IsEmpty() ? Job->Title : MaterialName);
		TArray<UObject*> Created;
		bool bPublished = false;
		ON_SCOPE_EXIT
		{
			if (!bPublished)
			{
				for (UObject* Asset : Created)
				{
					Asset->ClearFlags(RF_Public | RF_Standalone);
					Asset->SetFlags(RF_Transient);
					Asset->GetOutermost()->SetDirtyFlag(false);
				}
			}
		};
		auto NewAsset = [&](UClass* Class, const FString& AssetName) -> UObject*
		{
			FString PackageName, Unique;
			FAssetToolsModule::GetModule().Get().CreateUniqueAssetName(Folder / AssetName, TEXT(""), PackageName, Unique);
			// A not-yet-indexed package may still belong to the user.
			if (FindPackage(nullptr, *PackageName) || FPackageName::DoesPackageExist(PackageName))
			{
				OutError = FString::Printf(TEXT("An asset already occupies %s. Choose a different name."), *PackageName);
				return nullptr;
			}
			UObject* Asset = NewObject<UObject>(CreatePackage(*PackageName), Class, FName(*Unique), RF_Public | RF_Standalone | RF_Transactional);
			if (Asset->IsA<UMaterialInterface>()) Created.Insert(Asset, 0);
			else Created.Add(Asset);
			return Asset;
		};

		TArray<UTexture2D*> Textures;
		for (int32 Index = 0; Index < Images.Num(); ++Index)
		{
			const FTatamiMap& Map = TatamiMaps[Index];
			auto* Texture = Cast<UTexture2D>(NewAsset(UTexture2D::StaticClass(), TEXT("T_") + Base + TEXT("_") + Map.Parameter));
			if (!Texture) return {};
			Texture->PreEditChange(nullptr);
			Texture->Source.Init(Images[Index]);
			Texture->SRGB = Map.Sampler == SAMPLERTYPE_Color;
			Texture->CompressionSettings = Map.Compression;
			if (Map.Compression == TC_Normalmap)
			{
				Texture->LODGroup = TEXTUREGROUP_WorldNormalMap;
				// Stock Tatami normals use +Y up. Convert at texture build time and keep
				// the source PNG intact. Map names alone do not specify a convention.
				Texture->bFlipGreenChannel = HasTatamiSource(*Job);
			}
			if (Texture->AssetImportData) Texture->AssetImportData->Update(Files[Index]->LocalPath);
			Texture->PostEditChange();
			AttachProvenance(Texture, Job, Map.Output);
			Textures.Add(Texture);
		}

		UMaterialInstanceConstant* Instance = nullptr;
		if (Options)
		{
			// A per-set parent keeps all default texture references valid without rewriting
			// M_Comfy_PBR, sharing maps between unrelated jobs, or depending on engine samples.
			auto* Material = Cast<UMaterial>(NewAsset(UMaterial::StaticClass(), TEXT("M_") + Base));
			if (!Material) return {};
			if (!BuildTatamiGraph(Material, Textures, OutError))
			{
				if (OutError.IsEmpty()) OutError = TEXT("Could not connect the Tatami material graph.");
				return {};
			}
			AttachProvenance(Material, Job, TEXT("material"));
			Instance = Cast<UMaterialInstanceConstant>(NewAsset(UMaterialInstanceConstant::StaticClass(), TEXT("MI_") + Base));
			if (!Instance) return {};
			Instance->SetParentEditorOnly(Material);
			Instance->SetScalarParameterValueEditorOnly(FMaterialParameterInfo(FName(TEXT("Tiling"))), FMath::Max(0.01f, Options->Tiling));
			UMaterialEditingLibrary::UpdateMaterialInstance(Instance);
			AttachProvenance(Instance, Job, TEXT("material_instance"));
		}
		for (UObject* Asset : Created)
		{
			FAssetRegistryModule::AssetCreated(Asset);
			Asset->MarkPackageDirty();
		}
		bPublished = true;
		if (bSave && !SavePackagesOf(Created))
		{
			OutError = TEXT("Tatami assets were created but could not all be saved. Check the Output Log and save the remaining assets.");
			return {};
		}
		if (Instance && Options->bAssignToSelection) UComfyEditorLibrary::AssignMaterialToSelectedActors(Instance);
		return Created;
	}
}

bool UComfyEditorLibrary::IsTatamiJob(const UComfyJob* Job)
{
	using namespace ComfyEditorPrivate;
	if (!Job) return false;
	if (HasTatamiSource(*Job)) return true;
	// For runs without template metadata require exactly the map set. Generic workflows
	// with additional outputs must still use the normal importer for those files.
	if (Job->Outputs.Num() < 5 || Job->Outputs.Num() > 6) return false;
	for (const FComfyOutputFile& File : Job->Outputs)
	{
		if (!Algo::AnyOf(TatamiMaps, [&](const FTatamiMap& Map) { return MatchesMap(File, Map); })) return false;
	}
	for (const FTatamiMap& Map : TatamiMaps)
	{
		if (Map.bSource) continue;
		if (!Job->Outputs.ContainsByPredicate([&](const FComfyOutputFile& File) { return MatchesMap(File, Map); })) return false;
	}
	return true;
}

TArray<UObject*> UComfyEditorLibrary::ImportTatamiMaterial(UComfyJob* Job, const FString& DestinationPath, const FString& MaterialName,
	const FComfyMaterialOptions& Options, FString& OutError, bool bSave)
{
	return ComfyEditorPrivate::ImportTatami(Job, DestinationPath, MaterialName, &Options, OutError, bSave);
}

TArray<UObject*> UComfyEditorLibrary::ImportJobOutputs(UComfyJob* Job, const FString& DestinationPath, bool bSave)
{
	using namespace ComfyEditorPrivate;

	TArray<UObject*> Imported;
	if (!Job || !Job->Succeeded())
	{
		return Imported;
	}

	if (IsTatamiJob(Job))
	{
		FString Error;
		Imported = ImportTatami(Job, DestinationPath, FString(), nullptr, Error, bSave);
		if (!Error.IsEmpty()) UE_LOG(LogComfy, Warning, TEXT("%s"), *Error);
		return Imported;
	}

	const FString ShortId = Job->JobId.Left(6);
	for (const FComfyOutputFile& File : Job->Outputs)
	{
		const EComfyImportRule Rule = ResolveRule(File);
		if (Rule == EComfyImportRule::None)
		{
			continue;
		}
		const FString Name = MakeAssetName(PrefixFor(Rule), FString::Printf(TEXT("%s_%s_%s_%s"), *Job->Title, *File.Name, *FPaths::GetBaseFilename(File.FileName), *ShortId));
		for (UObject* Object : ImportFile(File.LocalPath, DestinationPath, Name, Rule, false))
		{
			AttachProvenance(Object, Job, File.Name);
			Imported.Add(Object);
		}
	}
	if (bSave)
	{
		SavePackagesOf(Imported);
	}
	return Imported;
}

UMaterialInterface* UComfyEditorLibrary::GetOrCreateBaseMaterial()
{
	using namespace ComfyEditorPrivate;

	const FString ObjectPath = FString::Printf(TEXT("%s/%s.%s"), BaseMaterialFolder, BaseMaterialName, BaseMaterialName);
	if (UMaterial* Existing = LoadObject<UMaterial>(nullptr, *ObjectPath, nullptr, LOAD_NoWarn | LOAD_Quiet))
	{
		return Existing;
	}

	UMaterialFactoryNew* Factory = NewObject<UMaterialFactoryNew>();
	UMaterial* Material = Cast<UMaterial>(FAssetToolsModule::GetModule().Get().CreateAsset(BaseMaterialName, BaseMaterialFolder, UMaterial::StaticClass(), Factory));
	if (!Material)
	{
		return nullptr;
	}

	auto* Coordinates = Cast<UMaterialExpressionTextureCoordinate>(UMaterialEditingLibrary::CreateMaterialExpression(Material, UMaterialExpressionTextureCoordinate::StaticClass(), -900, 0));
	auto* Tiling = Cast<UMaterialExpressionScalarParameter>(UMaterialEditingLibrary::CreateMaterialExpression(Material, UMaterialExpressionScalarParameter::StaticClass(), -900, 120));
	Tiling->ParameterName = TEXT("Tiling");
	Tiling->DefaultValue = 1.f;
	auto* Multiply = UMaterialEditingLibrary::CreateMaterialExpression(Material, UMaterialExpressionMultiply::StaticClass(), -700, 40);
	UMaterialEditingLibrary::ConnectMaterialExpressions(Coordinates, TEXT(""), Multiply, TEXT("A"));
	UMaterialEditingLibrary::ConnectMaterialExpressions(Tiling, TEXT(""), Multiply, TEXT("B"));

	auto* BaseColor = Cast<UMaterialExpressionTextureSampleParameter2D>(UMaterialEditingLibrary::CreateMaterialExpression(Material, UMaterialExpressionTextureSampleParameter2D::StaticClass(), -450, -200));
	BaseColor->ParameterName = TEXT("BaseColor");
	BaseColor->Texture = LoadObject<UTexture2D>(nullptr, TEXT("/Engine/EngineResources/DefaultTexture.DefaultTexture"));
	BaseColor->SamplerType = SAMPLERTYPE_Color;
	UMaterialEditingLibrary::ConnectMaterialExpressions(Multiply, TEXT(""), BaseColor, TEXT("UVs"));
	UMaterialEditingLibrary::ConnectMaterialProperty(BaseColor, TEXT("RGB"), MP_BaseColor);

	auto* Normal = Cast<UMaterialExpressionTextureSampleParameter2D>(UMaterialEditingLibrary::CreateMaterialExpression(Material, UMaterialExpressionTextureSampleParameter2D::StaticClass(), -450, 150));
	Normal->ParameterName = TEXT("Normal");
	Normal->Texture = LoadObject<UTexture2D>(nullptr, TEXT("/Engine/EngineMaterials/DefaultNormal.DefaultNormal"));
	Normal->SamplerType = SAMPLERTYPE_Normal;
	UMaterialEditingLibrary::ConnectMaterialExpressions(Multiply, TEXT(""), Normal, TEXT("UVs"));
	UMaterialEditingLibrary::ConnectMaterialProperty(Normal, TEXT("RGB"), MP_Normal);

	auto* Roughness = Cast<UMaterialExpressionScalarParameter>(UMaterialEditingLibrary::CreateMaterialExpression(Material, UMaterialExpressionScalarParameter::StaticClass(), -450, 450));
	Roughness->ParameterName = TEXT("Roughness");
	Roughness->DefaultValue = 0.6f;
	UMaterialEditingLibrary::ConnectMaterialProperty(Roughness, TEXT(""), MP_Roughness);

	UMaterialEditingLibrary::RecompileMaterial(Material);
	ComfyEditorPrivate::SavePackagesOf({ Material });
	return Material;
}

UMaterialInstanceConstant* UComfyEditorLibrary::CreatePBRMaterialInstance(const FString& DestinationPath, const FString& MaterialName, UTexture* BaseColor, UTexture* Normal, float Roughness, float Tiling)
{
	UMaterialInterface* Parent = GetOrCreateBaseMaterial();
	if (!Parent)
	{
		return nullptr;
	}

	IAssetTools& AssetTools = FAssetToolsModule::GetModule().Get();
	FString PackageName;
	FString Name;
	AssetTools.CreateUniqueAssetName(ComfyEditorPrivate::ResolveDestination(DestinationPath) / MakeAssetName(TEXT("MI_"), MaterialName), TEXT(""), PackageName, Name);

	UMaterialInstanceConstantFactoryNew* Factory = NewObject<UMaterialInstanceConstantFactoryNew>();
	Factory->InitialParent = Parent;
	UMaterialInstanceConstant* Instance = Cast<UMaterialInstanceConstant>(AssetTools.CreateAsset(Name, FPackageName::GetLongPackagePath(PackageName), UMaterialInstanceConstant::StaticClass(), Factory));
	if (!Instance)
	{
		return nullptr;
	}

	if (BaseColor)
	{
		UMaterialEditingLibrary::SetMaterialInstanceTextureParameterValue(Instance, TEXT("BaseColor"), BaseColor);
	}
	if (Normal)
	{
		UMaterialEditingLibrary::SetMaterialInstanceTextureParameterValue(Instance, TEXT("Normal"), Normal);
	}
	UMaterialEditingLibrary::SetMaterialInstanceScalarParameterValue(Instance, TEXT("Roughness"), Roughness);
	UMaterialEditingLibrary::SetMaterialInstanceScalarParameterValue(Instance, TEXT("Tiling"), Tiling);
	UMaterialEditingLibrary::UpdateMaterialInstance(Instance);
	return Instance;
}

UMaterialInstanceConstant* UComfyEditorLibrary::CreateMaterialFromJob(UComfyJob* Job, const FString& DestinationPath, const FString& MaterialName, const FComfyMaterialOptions& Options)
{
	using namespace ComfyEditorPrivate;

	if (!Job || !Job->Succeeded())
	{
		return nullptr;
	}

	if (IsTatamiJob(Job))
	{
		FString Error;
		const TArray<UObject*> Assets = ImportTatamiMaterial(Job, DestinationPath, MaterialName, Options, Error);
		if (!Error.IsEmpty()) UE_LOG(LogComfy, Warning, TEXT("%s"), *Error);
		return Assets.IsEmpty() ? nullptr : Cast<UMaterialInstanceConstant>(Assets[0]);
	}

	const FComfyOutputFile* Color = nullptr;
	const FComfyOutputFile* NormalOutput = nullptr;
	for (const FComfyOutputFile& File : Job->Outputs)
	{
		if (File.Kind != EComfyOutputKind::Image)
		{
			continue;
		}
		const EComfyImportRule Rule = ResolveRule(File);
		if (Rule == EComfyImportRule::NormalMap && !NormalOutput)
		{
			NormalOutput = &File;
		}
		else if (Rule == EComfyImportRule::Texture && !Color)
		{
			Color = &File;
		}
	}
	if (!Color)
	{
		UE_LOG(LogComfy, Warning, TEXT("Job %s has no color image to build a material from."), *Job->JobId);
		return nullptr;
	}

	const FString BaseName = MaterialName.IsEmpty() ? FString::Printf(TEXT("%s_%s"), *Job->Title, *Job->JobId.Left(6)) : MaterialName;
	const FString WorkFolder = Job->GetOutputDirectory();

	FString ColorPath = Color->LocalPath;
	if (Options.bMakeTileable)
	{
		const FString Tiled = WorkFolder / FPaths::GetBaseFilename(Color->FileName) + TEXT("_tile.png");
		if (UComfyRuntimeLibrary::MakeTileable(ColorPath, Tiled))
		{
			ColorPath = Tiled;
		}
	}

	FString NormalPath = NormalOutput ? NormalOutput->LocalPath : FString();
	if (NormalPath.IsEmpty() && Options.bDeriveNormalMap)
	{
		const FString Derived = WorkFolder / FPaths::GetBaseFilename(Color->FileName) + TEXT("_normal.png");
		if (UComfyRuntimeLibrary::MakeNormalMap(ColorPath, Derived, Options.NormalStrength))
		{
			NormalPath = Derived;
		}
	}

	TArray<UObject*> Created;
	UTexture* BaseTexture = FirstTexture(ImportFile(ColorPath, DestinationPath, MakeAssetName(TEXT("T_"), BaseName + TEXT("_D")), EComfyImportRule::Texture, false));
	UTexture* NormalTexture = NormalPath.IsEmpty() ? nullptr : FirstTexture(ImportFile(NormalPath, DestinationPath, MakeAssetName(TEXT("T_"), BaseName + TEXT("_N")), EComfyImportRule::NormalMap, false));
	if (BaseTexture)
	{
		AttachProvenance(BaseTexture, Job, Color->Name);
		Created.Add(BaseTexture);
	}
	if (NormalTexture)
	{
		AttachProvenance(NormalTexture, Job, NormalOutput ? NormalOutput->Name : FString(TEXT("derived_normal")));
		Created.Add(NormalTexture);
	}

	UMaterialInstanceConstant* Instance = CreatePBRMaterialInstance(DestinationPath, BaseName, BaseTexture, NormalTexture, Options.Roughness, Options.Tiling);
	if (Instance)
	{
		AttachProvenance(Instance, Job, Color->Name);
		Created.Add(Instance);
		if (Options.bAssignToSelection)
		{
			AssignMaterialToSelectedActors(Instance);
		}
	}
	SavePackagesOf(Created);
	return Instance;
}

int32 UComfyEditorLibrary::AssignMaterialToSelectedActors(UMaterialInterface* Material)
{
	if (!Material || !GEditor)
	{
		return 0;
	}

	const FScopedTransaction Transaction(LOCTEXT("AssignMaterial", "Assign Comfy Material"));
	int32 Changed = 0;
	for (FSelectionIterator It(GEditor->GetSelectedActorIterator()); It; ++It)
	{
		AActor* Actor = Cast<AActor>(*It);
		if (!Actor)
		{
			continue;
		}
		TInlineComponentArray<UMeshComponent*> Components(Actor);
		for (UMeshComponent* Component : Components)
		{
			const int32 Slots = FMath::Max(1, Component->GetNumMaterials());
			Component->Modify();
			for (int32 Slot = 0; Slot < Slots; ++Slot)
			{
				Component->SetMaterial(Slot, Material);
			}
			++Changed;
		}
	}
	return Changed;
}

UComfyProvenanceUserData* UComfyEditorLibrary::GetProvenance(UObject* Asset)
{
	IInterface_AssetUserData* Owner = Cast<IInterface_AssetUserData>(Asset);
	return Owner ? Cast<UComfyProvenanceUserData>(Owner->GetAssetUserDataOfClass(UComfyProvenanceUserData::StaticClass())) : nullptr;
}

UComfyWorkflow* UComfyEditorLibrary::SaveGraphAsWorkflow(const FString& WorkflowJson, const FString& ApiJson, const FString& Name, FString& OutError)
{
	const FString Folder = TEXT("/Game/Comfy/Workflows");
	const FString AssetName = MakeAssetName(TEXT("CW_"), FPaths::GetBaseFilename(Name.IsEmpty() ? FString(TEXT("Graph")) : Name));
	const FString PackageName = Folder / AssetName;

	UComfyWorkflow* Workflow = LoadObject<UComfyWorkflow>(nullptr, *(PackageName + TEXT(".") + AssetName), nullptr, LOAD_NoWarn | LOAD_Quiet);
	const bool bExisting = Workflow != nullptr;
	if (!Workflow)
	{
		UPackage* Package = CreatePackage(*PackageName);
		Workflow = NewObject<UComfyWorkflow>(Package, FName(*AssetName), RF_Public | RF_Standalone | RF_Transactional);
	}
	if (!Workflow->LoadCanvas(WorkflowJson, ApiJson, !bExisting, OutError))
	{
		return nullptr;
	}
	if (Workflow->DisplayName.IsEmpty())
	{
		Workflow->DisplayName = FText::FromString(FPaths::GetBaseFilename(Name.IsEmpty() ? FString(TEXT("Graph")) : Name));
	}

	if (!bExisting)
	{
		FAssetRegistryModule::AssetCreated(Workflow);
	}
	Workflow->MarkPackageDirty();
	ComfyEditorPrivate::SavePackagesOf({ Workflow });
	return Workflow;
}

namespace ComfyEditorPrivate
{
	static FString InputsFolder()
	{
		return FPaths::ConvertRelativePathToFull(FPaths::ProjectSavedDir() / TEXT("Comfy") / TEXT("Inputs"));
	}
}

FString UComfyEditorLibrary::ExportAssetForInput(UObject* Asset, FString& OutError)
{
	if (UTexture2D* Texture = Cast<UTexture2D>(Asset))
	{
		FImage Image;
		if (!FImageUtils::GetTexture2DSourceImage(Texture, Image))
		{
			OutError = FString::Printf(TEXT("%s has no source image to export."), *Texture->GetName());
			return FString();
		}
		const FString Path = ComfyEditorPrivate::InputsFolder() / Texture->GetName() + TEXT(".png");
		if (!FImageUtils::SaveImageByExtension(*Path, Image))
		{
			OutError = FString::Printf(TEXT("Couldn't write %s."), *Path);
			return FString();
		}
		return Path;
	}
	// Meshes and sounds go as the file they came from; ComfyUI can't read Unreal's own formats.
	UAssetImportData* ImportData = nullptr;
	if (const UStaticMesh* Mesh = Cast<UStaticMesh>(Asset))
	{
		ImportData = Mesh->GetAssetImportData();
	}
	else if (const USoundWave* Sound = Cast<USoundWave>(Asset))
	{
		ImportData = Sound->AssetImportData;
	}
	const FString Source = ImportData ? ImportData->GetFirstFilename() : FString();
	if (Source.IsEmpty() || !FPaths::FileExists(Source))
	{
		OutError = Asset ? FString::Printf(TEXT("%s has no source file on disk to send."), *Asset->GetName()) : FString(TEXT("Nothing selected."));
		return FString();
	}
	return Source;
}

FString UComfyEditorLibrary::CaptureActiveViewport(FString& OutError)
{
	FViewport* Viewport = GEditor ? GEditor->GetActiveViewport() : nullptr;
	TArray<FColor> Pixels;
	if (!Viewport || !Viewport->ReadPixels(Pixels) || Pixels.Num() == 0)
	{
		OutError = TEXT("Couldn't read the active viewport.");
		return FString();
	}
	const FIntPoint Size = Viewport->GetSizeXY();
	FImage Image(Size.X, Size.Y, ERawImageFormat::BGRA8, EGammaSpace::sRGB);
	FMemory::Memcpy(Image.RawData.GetData(), Pixels.GetData(), FMath::Min<int64>(Image.RawData.Num(), Pixels.Num() * sizeof(FColor)));
	for (FColor& Pixel : Image.AsBGRA8())
	{
		Pixel.A = 255;
	}
	const FString Path = ComfyEditorPrivate::InputsFolder() / FString::Printf(TEXT("Viewport_%s.png"), *FDateTime::Now().ToString(TEXT("%Y%m%d_%H%M%S")));
	if (!FImageUtils::SaveImageByExtension(*Path, Image))
	{
		OutError = FString::Printf(TEXT("Couldn't write %s."), *Path);
		return FString();
	}
	return Path;
}

bool UComfyEditorLibrary::OpenStudio(const FString& View)
{
	const TSharedPtr<SDockTab> Tab = FGlobalTabmanager::Get()->TryInvokeTab(FComfyEditorModule::StudioTabName);
	if (Tab.IsValid() && !View.IsEmpty())
	{
		FComfyEditorModule::SetStudioView(View);
	}
	return Tab.IsValid();
}

#undef LOCTEXT_NAMESPACE
