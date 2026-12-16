// Copyright Comfy Org. All Rights Reserved.

#include "ComfyBuiltInAssets.h"
#include "ComfyCoreModule.h"
#include "ComfySubsystem.h"
#include "ComfyWorkflow.h"
#include "AssetRegistry/AssetRegistryModule.h"
#include "HAL/FileManager.h"
#include "Interfaces/IPluginManager.h"
#include "Misc/PackageName.h"
#include "Misc/Paths.h"
#include "UObject/Package.h"
#include "UObject/SavePackage.h"

void ComfyBuiltInAssets::Sync()
{
	if (IsRunningCommandlet() || !GIsEditor)
	{
		return;
	}
	const TSharedPtr<IPlugin> Plugin = IPluginManager::Get().FindPlugin(TEXT("ComfyUnreal"));
	if (!Plugin.IsValid() || !Plugin->CanContainContent())
	{
		return;
	}

	const FString Folder = Plugin->GetBaseDir() / TEXT("Resources") / TEXT("Workflows");
	TArray<FString> Files;
	IFileManager::Get().FindFiles(Files, *(Folder / TEXT("*.json")), true, false);

	int32 SavedCount = 0;
	for (const FString& File : Files)
	{
		FComfyBuiltInSource Source;
		FString Error;
		if (!Source.Read(Folder / File, Error))
		{
			UE_LOG(LogComfy, Warning, TEXT("Skipped built-in workflow %s: %s"), *File, *Error);
			continue;
		}
		const FString AssetName = FPaths::GetBaseFilename(File);
		const FString PackageName = FString(UComfyWorkflow::BuiltInAssetPath) / AssetName;

		const bool bExists = FPackageName::DoesPackageExist(PackageName);
		UComfyWorkflow* Workflow = bExists
			? LoadObject<UComfyWorkflow>(nullptr, *(PackageName + TEXT(".") + AssetName), nullptr, LOAD_NoWarn | LOAD_Quiet)
			: nullptr;
		if (Workflow && Workflow->BuiltInSourceHash == Source.Hash)
		{
			continue;
		}

		const FString Filename = FPackageName::LongPackageNameToFilename(PackageName, FPackageName::GetAssetPackageExtension());
		// Only refresh assets this generator owns. Never replace an unrelated, unloadable or edited package.
		if (Workflow ? Workflow->BuiltInSourceHash.IsEmpty() || Workflow->GetPackage()->IsDirty()
			: bExists || FPaths::FileExists(Filename) || FindPackage(nullptr, *PackageName))
		{
			UE_LOG(LogComfy, Warning, TEXT("Skipping built-in workflow sync to preserve existing package %s."), *PackageName);
			continue;
		}
		if (bExists && IFileManager::Get().IsReadOnly(*Filename))
		{
			UE_LOG(LogComfy, Warning, TEXT("Built-in workflow %s changed, but %s is read-only (checked in?). Studio uses the JSON until it's writable."), *File, *Filename);
			continue;
		}

		// Parse before creating a package so a malformed source cannot leave an empty asset behind.
		if (!Workflow) Workflow = NewObject<UComfyWorkflow>();
		if (!Source.ApplyTo(*Workflow, Error))
		{
			UE_LOG(LogComfy, Warning, TEXT("Skipped built-in workflow %s: %s"), *File, *Error);
			continue;
		}
		UPackage* Package = bExists ? Workflow->GetPackage() : CreatePackage(*PackageName);
		if (!bExists)
		{
			Workflow = DuplicateObject<UComfyWorkflow>(Workflow, Package, FName(*AssetName));
			Workflow->SetFlags(RF_Public | RF_Standalone | RF_Transactional);
		}
		if (Workflow->DisplayName.IsEmpty())
		{
			Workflow->DisplayName = FText::FromString(FName::NameToDisplayString(AssetName, false));
		}
		Package->MarkPackageDirty();
		if (!bExists)
		{
			FAssetRegistryModule::AssetCreated(Workflow);
		}

		FSavePackageArgs SaveArgs;
		SaveArgs.TopLevelFlags = RF_Public | RF_Standalone;
		SaveArgs.SaveFlags = SAVE_NoError;
		if (UPackage::SavePackage(Package, Workflow, *Filename, SaveArgs))
		{
			++SavedCount;
		}
		else
		{
			UE_LOG(LogComfy, Warning, TEXT("Couldn't save built-in workflow asset %s."), *Filename);
		}
	}

	if (SavedCount > 0)
	{
		UE_LOG(LogComfy, Log, TEXT("Saved %d built-in workflow asset(s) in %s."), SavedCount, UComfyWorkflow::BuiltInAssetPath);
		if (UComfySubsystem* Comfy = UComfySubsystem::Get())
		{
			Comfy->GetBuiltInWorkflows(true);
		}
	}
}
