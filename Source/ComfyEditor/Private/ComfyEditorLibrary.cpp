// Copyright Comfy Org. All Rights Reserved.

#include "ComfyEditorLibrary.h"
#include "ComfyReplacement.h"
#include "ComfyImportHistory.h"
#include "ComfyOutputs.h"
#include "ComfyPrivacyFilter.h"
#include "ComfyTatamiRouter.h"
#include "ComfyEditorModule.h"
#include "ComfyTatamiGraph.h"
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
#include "Editor.h"
#include "Engine/Texture.h"
#include "Engine/Texture2D.h"
#include "Engine/StaticMesh.h"
#include "EditorFramework/AssetImportData.h"
#include "ImageUtils.h"
#include "ImageCore.h"
#include "TextureCompiler.h"
#include "UnrealClient.h"
#include "Sound/SoundWave.h"
#include "Factories/MaterialFactoryNew.h"
#include "Factories/MaterialInstanceConstantFactoryNew.h"
#include "FileHelpers.h"
#include "IAssetTools.h"
#include "Interfaces/Interface_AssetUserData.h"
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
#include "Misc/FileHelper.h"
#include "Misc/PackageName.h"
#include "Misc/Paths.h"
#include "Misc/ScopeExit.h"
#include "Serialization/JsonReader.h"
#include "Serialization/JsonSerializer.h"
#include "Dom/JsonObject.h"
#include "Dom/JsonValue.h"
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
		for (const auto& Field : Job->Inputs)
		{
			if (!ComfyPrivacyFilter::SensitiveName(Field.Key) && ComfyPrivacyFilter::SafeText(Field.Key) == Field.Key)
				Record->Inputs.Add(Field.Key, ComfyPrivacyFilter::SafeText(Field.Value));
		}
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

FString UComfyEditorLibrary::SuggestOutputAssetName(const FString& JobId, const FString& Title, const FString& OutputName,
	const FString& FileName, EComfyImportRule Rule)
{
	return ComfyEditorPrivate::PrefixFor(Rule) + ComfyImportHistory::Stem(JobId, Title + TEXT("_") + FPaths::GetBaseFilename(FileName), OutputName);
}

TArray<UObject*> UComfyEditorLibrary::ImportFile(const FString& FilePath, const FString& DestinationPath, const FString& AssetName, EComfyImportRule Rule, bool bSave)
{
	using namespace ComfyEditorPrivate;

	if (Rule == EComfyImportRule::None || !FPaths::FileExists(FilePath))
	{
		return {};
	}

	FString Folder = ResolveDestination(DestinationPath);
	const FString Base = AssetName.IsEmpty() ? MakeAssetName(PrefixFor(Rule), FPaths::GetBaseFilename(FilePath)) : AssetName;
	const bool bMesh = Rule == EComfyImportRule::StaticMesh ||
		(Rule == EComfyImportRule::Auto && ComfyTypes::KindFromFileName(FilePath) == EComfyOutputKind::Mesh);
	if (bMesh)
	{
		Folder = ComfyImportHistory::MeshDestination(Folder, Base);
		if (Folder.IsEmpty())
		{
			UE_LOG(LogComfy, Warning, TEXT("Could not allocate a separate import folder for this mesh."));
			return {};
		}
	}
	IAssetTools& Tools = FAssetToolsModule::GetModule().Get();
	FString PackageName, Unique;
	Tools.CreateUniqueAssetName(Folder / Base, TEXT(""), PackageName, Unique);
	// A user package may already be loaded or on disk while its registry entry is still missing.
	if (FindPackage(nullptr, *PackageName) || FPackageName::DoesPackageExist(PackageName))
	{
		UE_LOG(LogComfy, Warning, TEXT("An asset already occupies %s. Choose another name."), *PackageName);
		return {};
	}
	UAssetImportTask* Task = NewObject<UAssetImportTask>();
	Task->Filename = FilePath;
	Task->DestinationPath = FPackageName::GetLongPackagePath(PackageName);
	Task->DestinationName = Unique;
	Task->bAutomated = true;
	Task->bReplaceExisting = false;
	Task->bSave = false;
	Tools.ImportAssetTasks({ Task });

	TArray<UObject*> Objects = Task->GetObjects();
	for (UObject* Object : Objects)
	{
		// Interchange assigns normal and mask compression for textures embedded in a mesh.
		if (!bMesh) ApplyTextureRule(Cast<UTexture>(Object), Rule);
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
		const TCHAR* Group;
		TextureCompressionSettings Compression;
		EMaterialSamplerType Sampler;
		EMaterialProperty Property;
		bool bSource = false;
		const TCHAR* Role = nullptr;

		bool IsHeight() const { return !bSource && Property == MP_MAX; }
	};

	// TC_Grayscale reads red and retains G16 sources. Displacement compression reads alpha.
	static const FTatamiMap TatamiMaps[] = {
		{ TEXT("basecolor"), TEXT("BaseColor"), TEXT("02 Base Color"), TC_Default, SAMPLERTYPE_Color, MP_BaseColor, false, TEXT("base_color") },
		{ TEXT("normal"), TEXT("Normal"), TEXT("03 Normal"), TC_Normalmap, SAMPLERTYPE_Normal, MP_Normal },
		{ TEXT("roughness"), TEXT("Roughness"), TEXT("04 Roughness"), TC_Grayscale, SAMPLERTYPE_LinearGrayscale, MP_Roughness },
		{ TEXT("ao"), TEXT("AmbientOcclusion"), TEXT("05 Ambient Occlusion"), TC_Grayscale, SAMPLERTYPE_LinearGrayscale, MP_AmbientOcclusion, false, TEXT("ambient_occlusion") },
		{ TEXT("height"), TEXT("Height"), TEXT("06 Height"), TC_Grayscale, SAMPLERTYPE_LinearGrayscale, MP_MAX },
		{ TEXT("texture"), TEXT("Source"), TEXT("02 Base Color"), TC_Default, SAMPLERTYPE_Color, MP_MAX, true }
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
		return ComfyTatamiRouter::IsModel(Job.ModelId) || IsTatamiSource(Job.WorkflowSource) || IsTatamiSource(Job.WorkflowPath)
			|| (Job.Workflow && (IsTatamiSource(Job.Workflow->SourceFile) || IsTatamiSource(Job.Workflow->GetName())));
	}

	static bool MatchesMap(const FComfyOutputFile& File, const FTatamiMap& Map)
	{
		return File.Kind == EComfyOutputKind::Image && (File.Name.Equals(Map.Output, ESearchCase::IgnoreCase)
			|| File.Role.Equals(Map.Output, ESearchCase::IgnoreCase)
			|| (Map.Role && File.Role.Equals(Map.Role, ESearchCase::IgnoreCase)));
	}

	// Preview and exported materials share map math. The preview has its own
	// defaults and never carries the viewer's overrides into an exported asset.
	struct FTatamiGraphBuilder
	{
		UMaterial* Material;
		bool bPreview;

		template<typename T>
		T* Add(int32 X, int32 Y) const
		{
			return Cast<T>(UMaterialEditingLibrary::CreateMaterialExpressionEx(
				Material, nullptr, T::StaticClass(), nullptr, X, Y, !bPreview));
		}

		UMaterialExpressionScalarParameter* Scalar(FName Name, FName Group, int32 Priority,
			float Default, float Min, float Max, int32 X, int32 Y) const
		{
			auto* Node = Add<UMaterialExpressionScalarParameter>(X, Y);
			if (Node)
			{
				Node->ParameterName = Name;
				Node->Group = Group;
				Node->SortPriority = Priority;
				Node->DefaultValue = Default;
				Node->SliderMin = Min;
				Node->SliderMax = Max;
			}
			return Node;
		}

		UMaterialExpression* ModulateMap(EMaterialProperty Property, UMaterialExpressionTextureSampleParameter2D* Sample, int32 Y) const
		{
			const FName Group = Sample->Group;
			if (Property == MP_BaseColor)
			{
				auto* Tint = Add<UMaterialExpressionVectorParameter>(-1220, Y + 320);
				auto* Strength = Scalar(TEXT("BaseColorStrength"), Group, 2, 1.f, 0.f, 2.f, -900, Y + 400);
				auto* Color = Add<UMaterialExpressionMultiply>(-900, Y + 100);
				auto* Product = Add<UMaterialExpressionMultiply>(-530, Y + 100);
				if (!Tint || !Strength || !Color || !Product) return nullptr;
				Tint->ParameterName = TEXT("BaseColorTint");
				Tint->Group = Group;
				Tint->SortPriority = 1;
				Tint->DefaultValue = FLinearColor::White;
				Color->A.Connect(0, Sample);
				Color->B.Connect(0, Tint); // RGB only
				Product->A.Connect(0, Color);
				Product->B.Connect(0, Strength);
				return Product;
			}

			if (Property == MP_Normal)
			{
				// Scale only X and Y. Keeping Z fixed avoids inverting steep normals above 1.
				auto* Strength = Scalar(TEXT("NormalStrength"), Group, 1, 1.f, 0.f, 2.f, -900, Y + 450);
				auto* Axis = Add<UMaterialExpressionConstant3Vector>(-1220, Y + 320);
				auto* Factors = Add<UMaterialExpressionLinearInterpolate>(-650, Y + 290);
				auto* Product = Add<UMaterialExpressionMultiply>(-440, Y + 100);
				auto* Unit = Add<UMaterialExpressionNormalize>(-240, Y + 100);
				if (!Strength || !Axis || !Factors || !Product || !Unit) return nullptr;
				Axis->Constant = FLinearColor(0.f, 0.f, 1.f);
				Factors->A.Connect(0, Axis);
				Factors->ConstB = 1.f;
				Factors->Alpha.Connect(0, Strength);
				Product->A.Connect(0, Sample);
				Product->B.Connect(0, Factors);
				Unit->VectorInput.Connect(0, Product);
				return Unit;
			}

			auto* Clamped = Add<UMaterialExpressionSaturate>(-240, Y + 100);
			if (!Clamped) return nullptr;
			if (Property == MP_Roughness)
			{
				auto* Strength = Scalar(TEXT("RoughnessScale"), Group, 1, 1.f, 0.f, 2.f, -1220, Y + 320);
				auto* Product = Add<UMaterialExpressionMultiply>(-870, Y + 100);
				if (!Strength || !Product) return nullptr;
				Product->A.Connect(1, Sample);
				Product->B.Connect(0, Strength);
				if (bPreview)
				{
					Clamped->Input.Connect(0, Product);
				}
				else
				{
					auto* Bias = Scalar(TEXT("RoughnessBias"), Group, 2, 0.f, -1.f, 1.f, -870, Y + 320);
					auto* Sum = Add<UMaterialExpressionAdd>(-530, Y + 100);
					if (!Bias || !Sum) return nullptr;
					Sum->A.Connect(0, Product);
					Sum->B.Connect(0, Bias);
					Clamped->Input.Connect(0, Sum);
				}
			}
			else
			{
				auto* Strength = Scalar(TEXT("AmbientOcclusionStrength"), Group, 1, 1.f, 0.f, 1.f, -1220, Y + 320);
				auto* Blend = Add<UMaterialExpressionLinearInterpolate>(-600, Y + 100);
				if (!Strength || !Blend) return nullptr;
				Blend->ConstA = 1.f;
				Blend->B.Connect(1, Sample);
				Blend->Alpha.Connect(0, Strength);
				Clamped->Input.Connect(0, Blend);
			}
			return Clamped;
		}
	};

	bool BuildTatamiGraph(UMaterial* Material, const TMap<FString, UTexture2D*>& Textures, FString& OutError)
	{
		using Editor = UMaterialEditingLibrary;
		using Sample = UMaterialExpressionTextureSampleParameter2D;
		OutError.Reset();
		if (!Material || Textures.IsEmpty()) return false;
		const bool bPreview = Material->HasAnyFlags(RF_Transient);
		const FTatamiGraphBuilder Graph{Material, bPreview};
		auto* UV = Graph.Add<UMaterialExpressionTextureCoordinate>(-2520, 0);
		auto* Tiling = Graph.Scalar(TEXT("Tiling"), TEXT("01 UV"), 0, 1.f, 0.01f, 16.f, -2520, 180);
		auto* Scale = Graph.Add<UMaterialExpressionMultiply>(-2260, 60);
		if (!UV || !Tiling || !Scale) return false;
		Scale->A.Connect(0, UV);
		Scale->B.Connect(0, Tiling);

		// Only create relief controls when a height map can affect the other samples.
		UMaterialExpression* Coordinates = Scale;
		if (UTexture2D* Height = Textures.FindRef(TEXT("height")))
		{
			auto* Node = Graph.Add<Sample>(-1980, 120);
			if (!Node) return false;
			Node->ParameterName = TEXT("Height");
			Node->Group = TEXT("06 Height");
			Node->SortPriority = 0;
			Node->Texture = Height;
			Node->SamplerType = SAMPLERTYPE_LinearGrayscale;
			Node->Coordinates.Connect(0, Scale);
			if (bPreview && Textures.Num() == 1)
			{
				if (!Editor::ConnectMaterialProperty(Node, TEXT("R"), MP_BaseColor)) return false;
			}
			else
			{
				auto* Ratio = Graph.Scalar(TEXT("HeightRatio"), Node->Group, 1, bPreview ? 0.03f : 0.02f, 0.f, 0.08f, -1980, 480);
				auto* Bump = Graph.Add<UMaterialExpressionBumpOffset>(-1600, 60);
				if (!Ratio || !Bump) return false;
				Bump->Coordinate.Connect(0, Scale);
				Bump->HeightRatioInput.Connect(0, Ratio);
				Bump->Height.Connect(1, Node); // R, sampled before the parallax offset.
				Coordinates = Bump;
			}
		}

		if (!bPreview)
		{
			auto* Metallic = Graph.Scalar(TEXT("Metallic"), TEXT("07 Surface"), 0, 0.f, 0.f, 1.f, -250, -340);
			auto* Specular = Graph.Scalar(TEXT("Specular"), TEXT("07 Surface"), 1, 0.5f, 0.f, 1.f, -250, -150);
			if (!Metallic || !Specular || !Editor::ConnectMaterialProperty(Metallic, TEXT(""), MP_Metallic)
				|| !Editor::ConnectMaterialProperty(Specular, TEXT(""), MP_Specular)) return false;
		}

		int32 Y = -700;
		for (const FTatamiMap& Map : TatamiMaps)
		{
			if (Map.bSource || Map.IsHeight()) continue;
			UTexture2D* Texture = Textures.FindRef(Map.Output);
			if (!Texture && Map.Property == MP_BaseColor) Texture = Textures.FindRef(TEXT("texture"));
			if (!Texture) continue;
			auto* Node = Graph.Add<Sample>(-1220, Y);
			if (!Node) return false;
			Node->ParameterName = Map.Parameter;
			Node->Group = Map.Group;
			Node->SortPriority = 0;
			Node->Texture = Texture;
			Node->SamplerType = Map.Sampler;
			Node->Coordinates.Connect(0, Coordinates);
			if (bPreview && Map.Property == MP_BaseColor)
			{
				if (!Editor::ConnectMaterialProperty(Node, TEXT("RGB"), Map.Property)) return false;
			}
			else
			{
				auto* Adjusted = Graph.ModulateMap(Map.Property, Node, Y);
				if (!Adjusted || !Editor::ConnectMaterialProperty(Adjusted, TEXT(""), Map.Property)) return false;
			}
			Y += 640;
		}
		if (!bPreview && FApp::CanEverRender())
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
			// The preview can compile asynchronously. Commandlets can validate the graph without a renderer.
			Material->PostEditChange();
		}
		return true;
	}

	static TArray<UObject*> ImportTatami(UComfyJob* Job, const FString& DestinationPath, const FString& MaterialName,
		const FComfyMaterialOptions* Options, FString& OutError, bool bSave, const TSet<FString>* SelectedOutputs = nullptr)
	{
		const FComfyReplacement Targets = Options && Options->bAssignToSelection ? FComfyReplacement::Capture() : FComfyReplacement();
		OutError.Reset();
		if (!Job || !Job->Succeeded())
		{
			OutError = TEXT("Tatami needs a successful job with downloaded maps.");
			return {};
		}
		if (SelectedOutputs)
		{
			if (SelectedOutputs->IsEmpty())
			{
				OutError = TEXT("Select at least one Tatami output to import.");
				return {};
			}
			for (const FString& Name : *SelectedOutputs)
			{
				if (!Algo::AnyOf(TatamiMaps, [&](const FTatamiMap& Map) { return Name == Map.Output; }))
				{
					OutError = FString::Printf(TEXT("Unknown Tatami output '%s'."), *Name);
					return {};
				}
			}
			if (Options && SelectedOutputs->Num() == 1 && SelectedOutputs->Contains(TEXT("height")))
			{
				OutError = TEXT("Import height as a texture or select another map for parallax.");
				return {};
			}
		}
		const FString Folder = ResolveDestination(DestinationPath);
		if (!FPackageName::IsValidLongPackageName(Folder / TEXT("Tatami")))
		{
			OutError = TEXT("Choose a writable Content Browser destination for Tatami.");
			return {};
		}

		// Decode and check the entire set before creating any package. Use the PNG samples
		// directly, bypassing automatic normal detection, color conversion and retiling.
		struct FMapInput
		{
			const FTatamiMap* Map;
			const FComfyOutputFile* File;
			FImage Image;
		};
		TArray<FMapInput> Inputs;
		for (const FTatamiMap& Map : TatamiMaps)
		{
			if (SelectedOutputs && !SelectedOutputs->Contains(Map.Output)) continue;
			const FComfyOutputFile* Found = nullptr;
			for (const FComfyOutputFile& File : Job->Outputs)
			{
				if (!MatchesMap(File, Map)) continue;
				// A conflicting name and role must not slip through just because the other map is off.
				if (Found || Algo::AnyOf(TatamiMaps, [&](const FTatamiMap& Other) { return &Other != &Map && MatchesMap(File, Other); }))
				{
					OutError = FString::Printf(TEXT("Ambiguous Tatami output for %s. Use one set of maps per run."), Map.Output);
					return {};
				}
				Found = &File;
			}
			if (!Found && Map.bSource && !SelectedOutputs) continue;
			FImage Image;
			if (!Found || !FImageUtils::LoadImage(*Found->LocalPath, Image) || Image.NumSlices != 1)
			{
				OutError = FString::Printf(TEXT("Missing or unreadable Tatami %s image."), Map.Output);
				return {};
			}
			if (!Map.bSource && !Inputs.IsEmpty() && (Image.SizeX != Inputs[0].Image.SizeX || Image.SizeY != Inputs[0].Image.SizeY))
			{
				OutError = FString::Printf(TEXT("Tatami %s dimensions do not match %s."), Map.Output, Inputs[0].Map->Output);
				return {};
			}
			if (Map.IsHeight() && Image.Format != ERawImageFormat::G16)
			{
				OutError = TEXT("Tatami height must be a 16-bit grayscale image. Check the Save Image Advanced node.");
				return {};
			}
			Inputs.Add({ &Map, Found, MoveTemp(Image) });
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

		TMap<FString, UTexture2D*> Textures;
		TArray<UTexture*> ImportedTextures;
		ImportedTextures.Reserve(Inputs.Num());
		for (const FMapInput& Input : Inputs)
		{
			const FTatamiMap& Map = *Input.Map;
			auto* Texture = Cast<UTexture2D>(NewAsset(UTexture2D::StaticClass(), TEXT("T_") + Base + TEXT("_") + Map.Parameter));
			if (!Texture) return {};
			Texture->PreEditChange(nullptr);
			Texture->Source.Init(Input.Image);
			Texture->SRGB = Map.Sampler == SAMPLERTYPE_Color;
			Texture->CompressionSettings = Map.Compression;
			if (Map.Compression == TC_Normalmap)
			{
				Texture->LODGroup = TEXTUREGROUP_WorldNormalMap;
				// Stock Tatami normals use +Y up. Convert at texture build time and keep
				// the source PNG intact. Map names alone do not specify a convention.
				Texture->bFlipGreenChannel = HasTatamiSource(*Job);
			}
			if (Texture->AssetImportData) Texture->AssetImportData->Update(Input.File->LocalPath);
			// AttachProvenance calls Modify(), which can cancel the asynchronous
			// texture build started by PostEditChange and leave a proxy behind.
			AttachProvenance(Texture, Job, Map.Output);
			Texture->PostEditChange();
			ImportedTextures.Add(Texture);
			Textures.Add(Map.Output, Texture);
		}
		// Finish this batch before material compilation or PreSave can touch the maps.
		if (FApp::CanEverRender())
		{
			FTextureCompilingManager::Get().FinishCompilation(ImportedTextures);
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
		if (bSave) ComfyImportHistory::Record(Job, Created);
		if (Instance && Options && Options->bAssignToSelection) Targets.Apply(Instance);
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

TArray<UObject*> UComfyEditorLibrary::ImportTatamiSelection(UComfyJob* Job, const FString& DestinationPath, const FString& MaterialName,
	const TSet<FString>& SelectedOutputs, const FComfyMaterialOptions* Options, FString& OutError, bool bSave)
{
	return ComfyEditorPrivate::ImportTatami(Job, DestinationPath, MaterialName, Options, OutError, bSave, &SelectedOutputs);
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

	for (const FComfyOutputFile& File : Job->Outputs)
	{
		if (!ComfyOutputs::ShouldImport(Job, File)) continue;
		const EComfyImportRule Rule = ResolveRule(File);
		if (Rule == EComfyImportRule::None)
		{
			continue;
		}
		const FString Name = SuggestOutputAssetName(Job->JobId, Job->Title, File.Name, File.FileName, Rule);
		for (UObject* Object : ImportFile(File.LocalPath, DestinationPath, Name, Rule, false))
		{
			AttachProvenance(Object, Job, File.Name);
			Imported.Add(Object);
		}
	}
	if (bSave && SavePackagesOf(Imported))
	{
		ComfyImportHistory::Record(Job, Imported);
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

	const FComfyReplacement Targets = Options.bAssignToSelection ? FComfyReplacement::Capture() : FComfyReplacement();
	const FComfyOutputFile* Color = nullptr;
	const FComfyOutputFile* NormalOutput = nullptr;
	for (const FComfyOutputFile& File : Job->Outputs)
	{
		if (File.Kind != EComfyOutputKind::Image || !ComfyOutputs::ShouldImport(Job, File))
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

	const FString BaseName = MaterialName.IsEmpty() ? ComfyImportHistory::Stem(Job->JobId, Job->Title, {}) : MakeAssetName({}, MaterialName);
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
	const FString& Description = MaterialName.IsEmpty() ? Job->Title : MaterialName;
	const FString DiffuseName = TEXT("T_") + ComfyImportHistory::Stem(Job->JobId, Description, TEXT("D"));
	const FString NormalName = TEXT("T_") + ComfyImportHistory::Stem(Job->JobId, Description, TEXT("N"));
	UTexture* BaseTexture = FirstTexture(ImportFile(ColorPath, DestinationPath, DiffuseName, EComfyImportRule::Texture, false));
	if (!BaseTexture) return nullptr;
	UTexture* NormalTexture = NormalPath.IsEmpty() ? nullptr : FirstTexture(ImportFile(NormalPath, DestinationPath, NormalName, EComfyImportRule::NormalMap, false));
	AttachProvenance(BaseTexture, Job, Color->Name);
	Created.Add(BaseTexture);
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
			Targets.Apply(Instance);
		}
	}
	if (SavePackagesOf(Created)) ComfyImportHistory::Record(Job, Created);
	return Instance;
}

int32 UComfyEditorLibrary::AssignMaterialToSelectedActors(UMaterialInterface* Material)
{
	return Material ? FComfyReplacement::Capture().Apply(Material).Components : 0;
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
