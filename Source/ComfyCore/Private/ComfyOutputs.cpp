// Copyright Comfy Org. All Rights Reserved.

#include "ComfyOutputs.h"
#include "ComfyJob.h"
#include "Misc/Paths.h"

namespace ComfyOutputs
{
	bool IsDeliverable(const FComfyOutputFile& File)
	{
		return File.Kind == EComfyOutputKind::Mesh || File.Kind == EComfyOutputKind::Audio;
	}

	bool SupportsImport(const FComfyOutputFile& File)
	{
		if (File.ImportRule == EComfyImportRule::None) return false;
		const FString Ext = FPaths::GetExtension(File.FileName).ToLower();
		if (File.Kind == EComfyOutputKind::Mesh)
			return Ext == TEXT("glb") || Ext == TEXT("gltf") || Ext == TEXT("fbx") || Ext == TEXT("obj");
		if (File.Kind == EComfyOutputKind::Audio)
			return ComfyTypes::KindFromFileName(File.FileName) == EComfyOutputKind::Audio;
		return true;
	}

	static int32 Priority(const FComfyOutputFile& File)
	{
		if (!IsDeliverable(File)) return File.Kind == EComfyOutputKind::Image ? 1 : 0;
		if (!SupportsImport(File)) return 2;
		const FString Ext = FPaths::GetExtension(File.FileName).ToLower();
		if (Ext == TEXT("glb")) return 8;
		if (Ext == TEXT("fbx")) return 7;
		if (Ext == TEXT("gltf")) return 6;
		if (Ext == TEXT("obj")) return 5;
		if (Ext == TEXT("wav")) return 4;
		return 3;
	}

	bool IsMixed(const UComfyJob* Job)
	{
		return Job && Job->Outputs.Num() > 1 && Job->Outputs.ContainsByPredicate(IsDeliverable);
	}

	const FComfyOutputFile* Primary(const UComfyJob* Job)
	{
		if (!Job) return nullptr;
		const FString* Selection = Job->StudioInputs.Find(TEXT("primary_output"));
		const FComfyOutputFile* Best = nullptr;
		int32 BestPriority = -1;
		for (const FComfyOutputFile& File : Job->Outputs)
		{
			if (Selection && IsDeliverable(File) && File.FileName == *Selection) return &File;
			const int32 Rank = Priority(File);
			if (Rank > BestPriority)
			{
				Best = &File;
				BestPriority = Rank;
			}
		}
		return Best;
	}

	void Prioritize(UComfyJob* Job, TArray<FComfyRouterOutput>* Results)
	{
		if (!IsMixed(Job) || Job->BackendKind != EComfyBackendKind::Router) return;
		const int32 Index = int32(Primary(Job) - Job->Outputs.GetData());
		if (Index != 0)
		{
			Job->Outputs.Swap(0, Index);
			if (Results) Results->Swap(0, Index);
		}
		for (auto& File : Job->Outputs)
		{
			if (IsDeliverable(File))
				File.Role = &File == &Job->Outputs[0] ? TEXT("primary") : TEXT("alternative");
		}
	}

	bool ShouldImport(const UComfyJob* Job, const FComfyOutputFile& File)
	{
		if (!Job || !SupportsImport(File)) return false;
		if (!IsMixed(Job)) return true;
		const auto* Main = Primary(Job);
		return Main && Main->FileName == File.FileName;
	}

	bool ShouldDownload(const UComfyJob* Job, const FComfyOutputFile& File)
	{
		// Keep thumbnails and other companion files. Alternate mesh and audio
		// formats are fetched by re-reading the existing, already paid result.
		if (!Job || Job->BackendKind != EComfyBackendKind::Router || !IsDeliverable(File)) return true;
		const auto* Main = Primary(Job);
		return Main && Main->FileName == File.FileName;
	}

	TArray<FComfyOutputFile> Describe(const TArray<FComfyRouterOutput>& Results, const FString& Directory)
	{
		const bool bHasMedia = Results.ContainsByPredicate([](const FComfyRouterOutput& Result)
		{
			return Result.Kind == EComfyOutputKind::Mesh || Result.Kind == EComfyOutputKind::Audio;
		});
		TArray<FComfyOutputFile> Files;
		Files.Reserve(Results.Num());
		TMap<FString, int32> Counts;
		for (int32 Index = 0; Index < Results.Num(); ++Index)
		{
			const auto& Result = Results[Index];
			auto& File = Files.AddDefaulted_GetRef();
			File.Name = Result.Name;
			File.Kind = Result.Kind;
			FString Ext = ExtensionFromContentType(Result.ContentType);
			// URL path components never become local filenames. Preserve only a
			// known extension consistent with the provider's media type.
			FString Path = Result.Url;
			int32 End;
			if (Path.FindChar(TEXT('?'), End)) Path.LeftInline(End);
			if (Path.FindChar(TEXT('#'), End)) Path.LeftInline(End);
			if (File.Kind != EComfyOutputKind::File && ComfyTypes::KindFromFileName(Path) == File.Kind)
				Ext = FPaths::GetExtension(Path).ToLower();

			if (bHasMedia && File.Kind == EComfyOutputKind::Image)
			{
				File.Role = Result.ImageRole.IsEmpty() ? TEXT("preview") : Result.ImageRole;
				File.ImportRule = EComfyImportRule::None;
			}
			else if (Result.ImageRole == TEXT("preview") && File.Kind == EComfyOutputKind::Image)
			{
				File.Role = TEXT("preview");
			}
			if (bHasMedia)
			{
				// Stable across reordered provider fields and refreshed signatures.
				// Prefix map names to avoid collisions with job metadata or reserved filenames.
				FString Stem = TEXT("output");
				if (File.Role == TEXT("preview")) Stem = TEXT("preview");
				else if (File.Role == TEXT("reference")) Stem = TEXT("reference");
				else if (!File.Role.IsEmpty() && File.Role.Len() <= 32)
				{
					bool bSafe = true;
					for (TCHAR C : File.Role) bSafe &= (C >= TEXT('a') && C <= TEXT('z')) || C == TEXT('_');
					if (bSafe) Stem = TEXT("map_") + File.Role;
				}
				const int32 Ordinal = ++Counts.FindOrAdd(Stem + TEXT(".") + Ext);
				File.FileName = Stem + (Ordinal == 1 ? FString() : TEXT("_") + LexToString(Ordinal)) + TEXT(".") + Ext;
			}
			else File.FileName = FString::Printf(TEXT("output_%d.%s"), Index, *Ext);
			File.LocalPath = Directory / File.FileName;
			if (IsDeliverable(File) && !SupportsImport(File)) File.ImportRule = EComfyImportRule::None;
		}
		return Files;
	}
}
