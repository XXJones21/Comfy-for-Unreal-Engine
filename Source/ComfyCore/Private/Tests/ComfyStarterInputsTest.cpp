// Copyright Comfy Org. All Rights Reserved.

#include "ComfyWorkflow.h"

#if WITH_DEV_AUTOMATION_TESTS

#include "ComfyJson.h"
#include "ComfyInputsLibrary.h"
#include "Engine/StaticMesh.h"
#include "HAL/FileManager.h"
#include "Interfaces/IPluginManager.h"
#include "Misc/AutomationTest.h"
#include "Misc/FileHelper.h"
#include "Misc/Paths.h"
#include "Misc/ScopeExit.h"

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FComfyStarterInputsTest, "Comfy.Workflow.StarterInputs",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FComfyStarterInputsTest::RunTest(const FString& Parameters)
{
	const FString Root = IPluginManager::Get().FindPlugin(TEXT("ComfyUnreal"))->GetBaseDir() / TEXT("Resources/Workflows");
	const FString Dir = FPaths::AutomationTransientDir() / FGuid::NewGuid().ToString();
	if (!IFileManager::Get().MakeDirectory(*Dir, true)) return false;
	ON_SCOPE_EXIT { IFileManager::Get().DeleteDirectory(*Dir, false, true); };
	const FString RenamedMesh = Dir / TEXT("mesh.png");
	if (!FFileHelper::SaveStringToFile(TEXT("glTF binary mesh"), *RenamedMesh)) return false;

	struct FCase { const TCHAR* Id; const TCHAR* Name; double Min; double Max; };
	for (const FCase& Case : TArray<FCase>{
		{TEXT("audio_sound_effect"), TEXT("seconds"), 1, 47},
		{TEXT("audio_music"), TEXT("seconds"), 10, 240},
		{TEXT("audio_music"), TEXT("bpm"), 10, 300},
		{TEXT("mesh_image_to_mesh"), TEXT("octree_resolution"), 16, 512},
		{TEXT("texture_seamless"), TEXT("width"), 512, 2048},
		{TEXT("texture_seamless"), TEXT("height"), 512, 2048},
		{TEXT("texture_upscale"), TEXT("scale"), .01, 8},
		{TEXT("texture_restyle"), TEXT("megapixels"), .01, 16}})
	{
		const FString Id = Case.Id;
		FString Error;
		FComfyBuiltInSource Source;
		auto* Copy = NewObject<UComfyWorkflow>();
		if (!Source.Read(Root / (Id + TEXT(".json")), Error) || !Source.ApplyTo(*Copy, Error))
		{
			AddError(Id + TEXT(" ") + Error);
			continue;
		}
		const FString Path = FString(UComfyWorkflow::BuiltInAssetPath) / Id + TEXT(".") + Id;
		auto* Baked = LoadObject<UComfyWorkflow>(nullptr, *Path);
		if (!TestNotNull(Id + TEXT(" packaged workflow"), Baked)) continue;
		for (auto* Workflow : {Copy, Baked})
		{
			const FString Label = Id + TEXT(".") + Case.Name + (Workflow == Baked ? TEXT(" baked") : TEXT(" JSON"));
			TSharedPtr<FJsonObject> Schema;
			if (!TestTrue(Label + TEXT(" schema"), ComfyJson::Parse(Workflow->GetInputSchemaJson(), Schema))) continue;
			const auto Prop = Schema->GetObjectField(TEXT("properties"))->GetObjectField(Case.Name);
			TestEqual(Label + TEXT(" minimum"), Prop->GetNumberField(TEXT("minimum")), Case.Min);
			TestEqual(Label + TEXT(" maximum"), Prop->GetNumberField(TEXT("maximum")), Case.Max);
			for (const double Value : {Case.Min, Case.Max, Case.Min - 1, Case.Max + 1})
			{
				const bool bValid = Value >= Case.Min && Value <= Case.Max;
				const FString Text = FString::Printf(TEXT("%g"), Value);
				TMap<FString, FString> Values;
				const FString Json = FString::Printf(TEXT(R"({"%s":%s})"), Case.Name, *Text);
				TestEqual(Label + TEXT(" typed ") + Text, Workflow->BindInputsJson(Json, Values, Error), bValid);
				Values.Add(Case.Name, Text);
				TestEqual(Label + TEXT(" graph ") + Text, Workflow->BuildGraph(Values, {}, Error).IsValid(), bValid);
			}
			if (Id == TEXT("mesh_image_to_mesh"))
			{
				TMap<FString, FString> Values;
				TestFalse(Label + TEXT(" mesh in JSON"), Workflow->BindInputsJson(TEXT(R"({"image":"bad.glb"})"), Values, Error));
				TestFalse(Label + TEXT(" mesh in graph"), Workflow->BuildGraph({{TEXT("image"), TEXT("bad.FBX")}}, {}, Error).IsValid());
				TestFalse(Label + TEXT(" disguised mesh"), Workflow->BuildGraph({{TEXT("image"), RenamedMesh}}, {}, Error).IsValid());
				TestTrue(Label + TEXT(" image reference"), Workflow->BuildGraph({{TEXT("image"), TEXT("reference.PNG")}}, {}, Error).IsValid());
				FComfyInputs Pins;
				Pins.Values.Add(TEXT("image"), TEXT("mesh.glb"));
				TestFalse(Label + TEXT(" mesh on file pin"), UComfyInputsLibrary::ValidateComfyInputs(Workflow, Pins, Error));
				Pins.Values.Reset();
				Pins.Assets.Add(TEXT("image"), NewObject<UStaticMesh>());
				TestFalse(Label + TEXT(" non-texture asset"), UComfyInputsLibrary::ValidateComfyInputs(Workflow, Pins, Error));
			}
		}
	}
	return true;
}

#endif
