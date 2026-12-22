// Copyright Comfy Org. All Rights Reserved.

#include "ComfyImportHistory.h"
#include "ComfyCoreModule.h"
#include "ComfyEditorLibrary.h"
#include "ComfyJob.h"
#include "ComfyOutputs.h"
#include "ComfyProvenanceUserData.h"
#include "AssetRegistry/AssetRegistryModule.h"
#include "Dom/JsonObject.h"
#include "HAL/FileManager.h"
#include "Misc/Crc.h"
#include "Misc/FileHelper.h"
#include "Misc/PackageName.h"
#include "Misc/Paths.h"
#include "Misc/SecureHash.h"
#include "Serialization/JsonSerializer.h"
#include "UObject/Package.h"
#include "UObject/UObjectIterator.h"

namespace ComfyImportHistory
{
	FString Stem(const FString& JobId, const FString& Description, const FString& Channel)
	{
		// A short, stable label for the full job ID. AssetTools handles actual package uniqueness.
		const FTCHARToUTF8 Bytes(*JobId);
		FString Tail = TEXT("_") + FMD5::HashBytes(reinterpret_cast<const uint8*>(Bytes.Get()), Bytes.Length()).Left(10);
		if (!Channel.IsEmpty()) Tail += TEXT("_") + UComfyEditorLibrary::MakeAssetName({}, Channel).Left(12);
		FString Name = UComfyEditorLibrary::MakeAssetName({}, Description).Left(48 - Tail.Len());
		Name.RemoveFromEnd(TEXT("_"));
		return Name + Tail;
	}

	FString MeshDestination(const FString& Parent, const FString& AssetName)
	{
		// Keep paths short. The suffix only labels the folder. Never reuse one, even
		// when a previous import has been renamed, partially deleted or left unsaved.
		const FString Base = Parent / FString::Printf(TEXT("Mesh_%08x"), FCrc::StrCrc32(*AssetName));
		auto& Registry = FAssetRegistryModule::GetRegistry();
		for (int32 Index = 1; Index <= 10000; ++Index)
		{
			const FString Folder = Index == 1 ? Base : Base + TEXT("_") + LexToString(Index);
			FString DiskPath;
			if (!FPackageName::TryConvertLongPackageNameToFilename(Folder, DiskPath)) return {};
			if (IFileManager::Get().DirectoryExists(*DiskPath) || Registry.HasAssets(FName(*Folder), true)
				|| FindPackage(nullptr, *Folder) || FPackageName::DoesPackageExist(Folder)) continue;
			// Interchange can create an unsaved package before the registry indexes its path.
			const FString Prefix = Folder + TEXT("/");
			bool bOccupied = false;
			for (TObjectIterator<UPackage> It; It; ++It)
			{
				if (It->GetName().StartsWith(Prefix))
				{
					bOccupied = true;
					break;
				}
			}
			if (!bOccupied) return Folder;
		}
		return {};
	}

	FString CacheKey(const UComfyJob* Job)
	{
		if (!Job) return {};
		if (ComfyOutputs::IsMixed(Job))
		{
			if (const auto* File = ComfyOutputs::Primary(Job)) return Job->JobId + TEXT("/") + File->FileName;
		}
		return Job->JobId;
	}

	FString FileFor(const UComfyJob* Job)
	{
		if (!Job || Job->JobId.IsEmpty() || !FPaths::IsProjectFilePathSet()) return {};
		// LoadRecord can also inspect an archive elsewhere on disk. Never associate
		// a foreign job with a local job that happens to have the same ID.
		if (Job->bFromHistory)
		{
			const FString Directory = Job->GetOutputDirectory();
			if (!FPaths::IsUnderDirectory(Directory, FPaths::ProjectSavedDir() / TEXT("Comfy/Jobs"))) return {};
			for (const auto& Output : Job->Outputs)
			{
				if (!Output.LocalPath.IsEmpty() && !FPaths::IsUnderDirectory(Output.LocalPath, Directory)) return {};
			}
		}
		FString Project = FPaths::ConvertRelativePathToFull(FPaths::GetProjectFilePath());
		FPaths::NormalizeFilename(Project);
#if PLATFORM_WINDOWS
		Project.ToLowerInline();
#endif
		// Keep the index outside Jobs. Older builds interpret unknown files in a job folder as outputs.
		const FGuid Id = FGuid::NewDeterministicGuid(Project + TEXT("\n") + CacheKey(Job));
		return FPaths::ProjectSavedDir() / TEXT("Comfy/Imports") / (Id.ToString(EGuidFormats::Digits) + TEXT(".json"));
	}

	void Record(const UComfyJob* Job, const TArray<UObject*>& Assets)
	{
		const FString Path = FileFor(Job);
		if (Path.IsEmpty() || Assets.IsEmpty()) return;
		TArray<TSharedPtr<FJsonValue>> Paths;
		for (const UObject* Asset : Assets)
		{
			if (IsValid(Asset) && Asset->IsAsset() && Asset->GetPathName().StartsWith(TEXT("/Game/")))
			{
				Paths.Add(MakeShared<FJsonValueString>(Asset->GetPathName()));
			}
		}
		if (Paths.IsEmpty()) return;
		const auto Data = MakeShared<FJsonObject>();
		Data->SetStringField(TEXT("id"), FPaths::GetBaseFilename(Path));
		Data->SetArrayField(TEXT("assets"), MoveTemp(Paths));
		FString Json;
		const FString Temp = Path + TEXT(".tmp");
		IFileManager& Files = IFileManager::Get();
		if (!FJsonSerializer::Serialize(Data, TJsonWriterFactory<>::Create(&Json))
			|| !Files.MakeDirectory(*FPaths::GetPath(Path), true)
			|| !FFileHelper::SaveStringToFile(Json, *Temp, FFileHelper::EEncodingOptions::ForceUTF8WithoutBOM)
			|| !Files.Move(*Path, *Temp))
		{
			Files.Delete(*Temp);
			UE_LOG(LogComfy, Warning, TEXT("Could not record imported assets for job %s."), *Job->JobId);
		}
	}

	TArray<FAssetData> Resolve(const UComfyJob* Job)
	{
		const FString Path = FileFor(Job);
		TArray<FAssetData> Assets;
		FString Json, Id;
		TSharedPtr<FJsonObject> Data;
		TArray<FString> Paths;
		if (Path.IsEmpty() || !FPaths::FileExists(Path) || !FFileHelper::LoadFileToString(Json, *Path)
			|| !FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(Json), Data) || !Data
			|| !Data->TryGetStringField(TEXT("id"), Id) || Id != FPaths::GetBaseFilename(Path)
			|| !Data->TryGetStringArrayField(TEXT("assets"), Paths)) return Assets;
		IAssetRegistry& Registry = FAssetRegistryModule::GetRegistry();
		for (const FString& ObjectPath : Paths)
		{
			if (!ObjectPath.StartsWith(TEXT("/Game/")) || !FPackageName::IsValidObjectPath(ObjectPath)) continue;
			const FAssetData Asset = Registry.GetAssetByObjectPath(FSoftObjectPath(ObjectPath));
			if (Asset.IsValid() && !Asset.IsRedirector()) Assets.Add(Asset);
		}
		return Assets;
	}

	TArray<UObject*> Load(const UComfyJob* Job)
	{
		TArray<UObject*> Assets;
		for (const FAssetData& Asset : Resolve(Job))
		{
			UObject* Object = Asset.GetAsset();
			const auto* Record = UComfyEditorLibrary::GetProvenance(Object);
			if (Record && Record->JobId == Job->JobId) Assets.Add(Object);
		}
		return Assets;
	}
}
