// Copyright Comfy Org. All Rights Reserved.

#include "ComfyOutputs.h"

#if WITH_DEV_AUTOMATION_TESTS

#include "ComfyJob.h"
#include "ComfyJson.h"
#include "ComfyPrivacyFilter.h"
#include "Dom/JsonObject.h"
#include "Misc/AutomationTest.h"
#include "Misc/Paths.h"

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FComfyMixedOutputTest, "Comfy.Router.MixedOutputs",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FComfyMixedOutputTest::RunTest(const FString& Parameters)
{
	using namespace ComfyOutputs;
	auto* Job = NewObject<UComfyJob>();
	Job->BackendKind = EComfyBackendKind::Router;
	const FString Directory = FPaths::AutomationTransientDir();
	const FString MeshResponse = TEXT(R"({
		"thumbnail_url":"https://cdn.example/art.png?sig=private",
		"models":{"fbx":"https://cdn.example/mesh.FBX?sig=private",
			"stl":"https://cdn.example/mesh.stl?sig=private",
			"obj":"https://cdn.example/download?sig=private",
			"usdz":"https://cdn.example/mesh.usdz?sig=private",
			"glb":"https://cdn.example/mesh.glb?sig=private"},
		"status_url":"https://router.example/status.glb",
		"other":"https://cdn.example/unsafe.exe"
	})");
	TSharedPtr<FJsonObject> Response;
	if (!TestTrue(TEXT("Read mesh response"), ComfyJson::Parse(MeshResponse, Response))) return false;
	const auto Mesh = UComfyRouterModel::ExtractOutputs(Response);
	if (!TestEqual(TEXT("Five mesh formats plus thumbnail"), Mesh.Num(), 6)) return false;
	TestFalse(TEXT("Signed links excluded from stored result"), ComfyPrivacyFilter::SanitizeJson(MeshResponse).Contains(TEXT("sig=private")));
	for (int32 Offset = 0; Offset < Mesh.Num(); ++Offset)
	{
		TArray<FComfyRouterOutput> Shuffled;
		for (int32 i = 0; i < Mesh.Num(); ++i) Shuffled.Add(Mesh[(i + Offset) % Mesh.Num()]);
		Job->Outputs = Describe(Shuffled, Directory);
		TestTrue(TEXT("Mixed job"), IsMixed(Job));
		TestTrue(TEXT("GLB before sorting"), Primary(Job)->FileName == TEXT("output.glb"));
		Prioritize(Job, &Shuffled);
		TestTrue(TEXT("Signed source stays aligned"), Shuffled[0].Url.EndsWith(TEXT("mesh.glb?sig=private")));
		FComfyOutputFile First;
		TestTrue(TEXT("GetOutput chooses GLB"), Job->GetOutput(TEXT("mesh"), First) && First.FileName == TEXT("output.glb"));
		for (const TCHAR* Ext : {TEXT("glb"), TEXT("fbx"), TEXT("obj"), TEXT("stl"), TEXT("usdz")})
		{
			const auto* File = Job->Outputs.FindByPredicate([Ext](const auto& F){ return FPaths::GetExtension(F.FileName) == Ext; });
			if (!TestNotNull(TEXT("Format preserved"), File)) return false;
			TestEqual(TEXT("Mesh kind"), File->Kind, EComfyOutputKind::Mesh);
			TestFalse(TEXT("Path has no signature"), File->LocalPath.Contains(TEXT("sig=")));
			TestEqual(TEXT("Only GLB downloaded by default"), ShouldDownload(Job, *File), File->FileName == TEXT("output.glb"));
			TestEqual(TEXT("Only GLB imported by default"), ShouldImport(Job, *File), File->FileName == TEXT("output.glb"));
		}
		TestTrue(TEXT("Cover is a preview only"), Job->GetOutput(TEXT("image"), First) && First.Role == TEXT("preview")
			&& ShouldDownload(Job, First) && !ShouldImport(Job, First));
		Job->StudioInputs.Add(TEXT("primary_output"), TEXT("output.fbx"));
		Prioritize(Job, &Shuffled);
		TestTrue(TEXT("Select FBX"), ShouldImport(Job, Job->Outputs[0]) && Shuffled[0].Url.Contains(TEXT("mesh.FBX")));
		Job->StudioInputs.Add(TEXT("primary_output"), TEXT("output.stl"));
		Prioritize(Job, &Shuffled);
		TestTrue(TEXT("STL is download only"), Primary(Job)->FileName == TEXT("output.stl")
			&& ShouldDownload(Job, Job->Outputs[0]) && !ShouldImport(Job, Job->Outputs[0]));
		Job->StudioInputs.Add(TEXT("primary_output"), TEXT("preview.png"));
		TestTrue(TEXT("Stale or tampered selection cannot promote a thumbnail"), Primary(Job)->FileName == TEXT("output.glb"));
		Job->StudioInputs.Reset();
	}

	const FString AudioResponse = TEXT(R"({"cover_url":"https://cdn.example/cover.jpeg?sig=private",
		"audio_url":"https://cdn.example/music.wav?sig=private"})");
	if (!TestTrue(TEXT("Read audio response"), ComfyJson::Parse(AudioResponse, Response))) return false;
	auto Audio = UComfyRouterModel::ExtractOutputs(Response);
	if (!TestEqual(TEXT("Sound and cover art"), Audio.Num(), 2)) return false;
	for (int32 i = 0; i < 2; ++i)
	{
		Job->Outputs = Describe(Audio, Directory);
		TestEqual(TEXT("Sound outranks cover in either order"), Primary(Job)->Kind, EComfyOutputKind::Audio);
		for (const auto& File : Job->Outputs)
			TestEqual(TEXT("Only sound is imported"), ShouldImport(Job, File), File.Kind == EComfyOutputKind::Audio);
		Audio.Swap(0, 1);
	}
	for (const TCHAR* Ext : {TEXT("glb"), TEXT("gltf"), TEXT("fbx"), TEXT("obj"), TEXT("usd"), TEXT("usdz"), TEXT("stl"),
		TEXT("exr"), TEXT("ogg"), TEXT("mp3"), TEXT("opus"), TEXT("wav"), TEXT("mov"), TEXT("webm")})
	{
		const FString Mime = ComfyTypes::ContentTypeFromFileName(FString(TEXT("file.")) + Ext);
		TestEqual(TEXT("Round-trip known types"), ExtensionFromContentType(Mime + TEXT("; charset=utf-8")), FString(Ext));
	}
	TestEqual(TEXT("No arbitrary MIME suffixes"), ExtensionFromContentType(TEXT("application/dangerous+png")), FString(TEXT("bin")));
	if (!TestTrue(TEXT("Read mesh with texture maps"), ComfyJson::Parse(TEXT(R"({
		"maps":{"normal":"https://cdn.example/bump.png","base_color":"https://cdn.example/paint.png"},
		"thumbnail_url":"https://cdn.example/image.png","mesh_url":"https://cdn.example/model.glb"
	})"), Response))) return false;
	Job->Outputs = Describe(UComfyRouterModel::ExtractOutputs(Response), Directory);
	if (!TestEqual(TEXT("Maps and artwork preserved"), Job->Outputs.Num(), 4)) return false;
	TestTrue(TEXT("Normal is not preview art"), Job->Outputs.ContainsByPredicate([](const FComfyOutputFile& File)
	{
		return File.Role == TEXT("normal") && File.FileName == TEXT("map_normal.png");
	}));
	TestTrue(TEXT("Thumbnail is labeled separately"), Job->Outputs.ContainsByPredicate([](const FComfyOutputFile& File)
	{
		return File.Role == TEXT("preview") && File.FileName == TEXT("preview.png");
	}));
	return true;
}

#endif
