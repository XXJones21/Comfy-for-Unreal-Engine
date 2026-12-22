// Copyright Comfy Org. All Rights Reserved.

#if WITH_DEV_AUTOMATION_TESTS
#include "ComfyEditorLibrary.h"
#include "ComfyJob.h"
#include "ComfyOutputs.h"
#include "ComfyPrivacyFilter.h"
#include "Dom/JsonObject.h"
#include "HAL/FileManager.h"
#include "Misc/AutomationTest.h"
#include "Misc/CommandLine.h"
#include "Misc/FileHelper.h"
#include "Misc/Paths.h"
#include "Serialization/JsonSerializer.h"

// Opt in with both paths. Never resume remote work, save a foreign job or print its payload.
IMPLEMENT_COMPLEX_AUTOMATION_TEST(FComfyArchiveReplayTest, "Comfy.Editor.Archive",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

void FComfyArchiveReplayTest::GetTests(TArray<FString>& Names, TArray<FString>& Commands) const
{
	FString Manifest, Root;
	if (FParse::Value(FCommandLine::Get(), TEXT("ComfyArchiveManifest="), Manifest) &&
		FParse::Value(FCommandLine::Get(), TEXT("ComfyArchiveJobs="), Root))
	{
		Names.Add(TEXT("Lethariel"));
		Commands.Add(TEXT("Lethariel"));
	}
}

namespace ComfyArchiveTest
{
	static bool Read(const FString& Path, TSharedPtr<FJsonObject>& Out, FString& Raw)
	{
		return FFileHelper::LoadFileToString(Raw, *Path) &&
			FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(Raw), Out) && Out.IsValid();
	}

	static bool SafeComponent(const FString& Name)
	{
		if (Name.IsEmpty() || Name.StartsWith(TEXT(".")) || Name.Contains(TEXT(".."))) return false;
		for (const TCHAR Char : Name)
			if (!FChar::IsAlnum(Char) && Char != '_' && Char != '-' && Char != '.') return false;
		return true;
	}

	static bool CheckFile(const FString& Path, bool bMesh, bool bHeight)
	{
		TUniquePtr<FArchive> Stream(IFileManager::Get().CreateFileReader(*Path));
		if (!Stream || Stream->TotalSize() < 26) return false;
		uint8 Header[26];
		Stream->Serialize(Header, sizeof(Header));
		if (Stream->IsError()) return false;
		if (bMesh)
		{
			uint32 Size;
			FMemory::Memcpy(&Size, Header + 8, sizeof(Size));
			return FMemory::Memcmp(Header, "glTF\x02\0\0\0", 8) == 0 && Size == Stream->TotalSize();
		}
		return FMemory::Memcmp(Header, "\x89PNG\r\n\x1a\n", 8) == 0 &&
			FMemory::Memcmp(Header + 12, "IHDR\0\0\x08\0\0\0\x08\0", 12) == 0 &&
			(!bHeight || (Header[24] == 16 && Header[25] == 0));
	}
}

bool FComfyArchiveReplayTest::RunTest(const FString& Parameters)
{
	using namespace ComfyArchiveTest;
	FString Manifest, Root, Raw;
	FParse::Value(FCommandLine::Get(), TEXT("ComfyArchiveManifest="), Manifest);
	FParse::Value(FCommandLine::Get(), TEXT("ComfyArchiveJobs="), Root);
	TSharedPtr<FJsonObject> Index;
	if (!TestTrue(TEXT("Open archive manifest"), Read(Manifest, Index, Raw))) return false;
	TSet<FName> UniqueNames;
	TSet<FString> Seen;
	int32 Meshes = 0, Sets = 0, Images = 0, Heights = 0, MultiFormat = 0;
	for (const auto& Pair : Index->Values)
	{
		FString Id;
		if (Pair.Value->Type != EJson::Object || !Pair.Value->AsObject()->TryGetStringField(TEXT("id"), Id) ||
			!SafeComponent(Id) || Seen.Contains(Id)) return false;
		Seen.Add(Id);
		const FString Folder = Root / Id;
		TSharedPtr<FJsonObject> Record;
		if (!TestTrue(TEXT("Read archived record"), Read(Folder / TEXT("job.json"), Record, Raw))) return false;
		if (!TestTrue(TEXT("Record matches manifest"), Record->GetStringField(TEXT("job_id")) == Id &&
			Record->GetStringField(TEXT("state")) == TEXT("Succeeded"))) return false;
		auto* Job = NewObject<UComfyJob>();
		bool bMesh = false;
		const auto& Files = Record->GetArrayField(TEXT("outputs"));
		for (const auto& Item : Files)
		{
			const auto& Object = Item->AsObject();
			const FString Path = Object->GetStringField(TEXT("file"));
			if (!TestTrue(TEXT("Safe output filename"), SafeComponent(Path))) return false;
			if (Path.EndsWith(TEXT(".glb")))
			{
				bMesh = true;
				TestTrue(TEXT("Valid GLB 2 header and size"), CheckFile(Folder / Path, true, false));
			}
			if (Files.Num() != 6 || !Path.EndsWith(TEXT(".png"))) continue;
			auto& File = Job->Outputs.AddDefaulted_GetRef();
			File.Name = Object->GetStringField(TEXT("name"));
			File.FileName = Path;
			File.Kind = EComfyOutputKind::Image;
			const bool bHeight = File.Name == TEXT("height");
			Heights += bHeight ? 1 : 0;
			TestTrue(TEXT("2K PNG, 16-bit grayscale for height"), CheckFile(Folder / Path, false, bHeight));
			++Images;
		}
		if (!Job->Outputs.IsEmpty())
		{
			TestTrue(TEXT("Legacy Tatami set recognized by channel"), UComfyEditorLibrary::IsTatamiJob(Job));
			++Sets;
		}
		if (!bMesh) continue;
		++Meshes;
		TSharedPtr<FJsonObject> Response;
		if (!TestTrue(TEXT("Read archived Router response"), Read(Folder / TEXT("result.json"), Response, Raw))) return false;
		const FString Safe = ComfyPrivacyFilter::SanitizeJson(Raw);
		TestTrue(TEXT("Persisted result drops signed URLs"), !Safe.IsEmpty() && !Safe.Contains(TEXT("Signature="))
			&& !Safe.Contains(TEXT("sig=")) && !Safe.Contains(TEXT("token=")));
		Job->BackendKind = EComfyBackendKind::Router;
		Job->Outputs = ComfyOutputs::Describe(UComfyRouterModel::ExtractOutputs(Response), FPaths::AutomationTransientDir());
		const auto* Main = ComfyOutputs::Primary(Job);
		if (!TestTrue(TEXT("Select GLB before preview or alternate"), Main && Main->FileName.EndsWith(TEXT(".glb")))) continue;
		TSet<FString> Formats;
		for (const auto& File : Job->Outputs)
		{
			TestTrue(TEXT("Only chosen mesh imports"), ComfyOutputs::ShouldImport(Job, File) == (&File == Main));
			if (File.Kind == EComfyOutputKind::Mesh) Formats.Add(FPaths::GetExtension(File.FileName));
		}
		if (Record->GetStringField(TEXT("model_id")).StartsWith(TEXT("meshy/")))
		{
			for (const TCHAR* Ext : {TEXT("fbx"), TEXT("glb"), TEXT("obj"), TEXT("stl"), TEXT("usdz")})
				TestTrue(TEXT("All Meshy formats recognized"), Formats.Contains(Ext));
			++MultiFormat;
		}
		UniqueNames.Add(FName(*UComfyEditorLibrary::SuggestOutputAssetName(Id, Record->GetStringField(TEXT("title")),
			Main->Name, Main->FileName, EComfyImportRule::StaticMesh)));
	}
	TestEqual(TEXT("Curated successes"), Seen.Num(), 90);
	TestEqual(TEXT("Mesh jobs"), Meshes, 57);
	TestEqual(TEXT("Distinct requested asset names"), UniqueNames.Num(), 57);
	TestEqual(TEXT("Multi-format jobs"), MultiFormat, 17);
	TestEqual(TEXT("Tatami sets"), Sets, 16);
	TestEqual(TEXT("2K maps and source images"), Images, 96);
	TestEqual(TEXT("Height maps"), Heights, 16);
	return true;
}
#endif
