// Copyright Comfy Org. All Rights Reserved.

#include "Backends/ComfyBackend.h"

#if WITH_DEV_AUTOMATION_TESTS

#include "ComfyJob.h"
#include "ComfyJson.h"
#include "ComfyWorkflow.h"
#include "Interfaces/IPluginManager.h"
#include "Misc/AutomationTest.h"
#include "Misc/FileHelper.h"
#include "Misc/Paths.h"

// Exercise the real workflow binder and native /history parser with in-memory upload and result
// fixtures. No backend profile, model weights, network request or project asset is required.
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FComfyTatamiBackendTest, "Comfy.Backend.Tatami",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FComfyTatamiBackendTest::RunTest(const FString& Parameters)
{
	const auto Plugin = IPluginManager::Get().FindPlugin(TEXT("ComfyUnreal"));
	if (!TestTrue(TEXT("Comfy plugin installed"), Plugin.IsValid())) return false;
	const FString Root = Plugin->GetBaseDir() / TEXT("Resources/Workflows");
	for (const bool bText : {false, true})
	{
		UComfyJob* Job = NewObject<UComfyJob>();
		Job->JobId = bText ? TEXT("image_tatami_t2mat") : TEXT("image_tatami_i2mat");
		UComfyWorkflow* Workflow = NewObject<UComfyWorkflow>(Job);
		Job->Workflow = Workflow;
		FString Bundle, Error;
		const FString Path = Root / (Job->JobId + TEXT(".json"));
		if (!TestTrue(Path, FFileHelper::LoadFileToString(Bundle, *Path))) continue;
		if (!Workflow->LoadDocument(Bundle, true, false, Error))
		{
			AddError(Job->JobId + TEXT(" ") + Error);
			continue;
		}
		TestEqual(TEXT("Material form"), Workflow->Category, FString(TEXT("Material")));
		int32 ModelCount = 0;
		for (const auto& Input : Workflow->Inputs)
		{
			if (Input.Type != EComfyInputType::Model) continue;
			++ModelCount;
			TestTrue(Input.Name, !Input.bLinked && !Input.DefaultValue.IsEmpty() &&
				Input.Prefer.Contains(Input.DefaultValue) && Input.Download.File == Input.DefaultValue);
		}
		TestEqual(TEXT("All loader selections"), ModelCount, bText ? 15 : 12);
		FComfyWorkflowInput Source;
		if (!TestTrue(TEXT("Source binding"), Workflow->FindInput(bText ? TEXT("prompt") : TEXT("image"), Source))) continue;
		TestEqual(TEXT("Host source"), Source.Source, FString(bText ? TEXT("Prompt") : TEXT("SelectedTextures")));
		TestTrue(TEXT("Source type"), Source.Type == (bText ? EComfyInputType::Text : EComfyInputType::File));

		const FString LocalImage = TEXT("C:/fixture/surface.png");
		const FString Uploaded = TEXT("unreal/surface (1).png");
		const FString Prompt = TEXT("Worn slate tiles with fine quartz veins");
		const FString Seed = TEXT("9007199254740993");
		const FString NormalLoRA = TEXT("Tatami/comfy_tatami_normal.safetensors");
		Job->Inputs.Add(TEXT("normal_lora"), NormalLoRA);
		TMap<FString, TSharedPtr<FJsonValue>> UploadedFiles;
		if (bText)
		{
			Job->Inputs.Add(TEXT("prompt"), Prompt);
			Job->Inputs.Add(TEXT("seed"), Seed);
		}
		else
		{
			Job->Inputs.Add(TEXT("image"), LocalImage);
			UploadedFiles.Add(TEXT("image"), MakeShared<FJsonValueString>(Uploaded));
		}
		const auto Graph = Workflow->BuildGraph(Job->Inputs, UploadedFiles, Error);
		if (!TestTrue(Job->JobId + TEXT(" ") + Error, Graph.IsValid())) continue;
		const auto Widget = [&Graph](const TCHAR* Id, const TCHAR* Key) -> FString
		{
			const TSharedPtr<FJsonObject>* Node = nullptr;
			const TSharedPtr<FJsonObject>* Inputs = nullptr;
			if (!Graph->TryGetObjectField(Id, Node) || !(*Node)->TryGetObjectField(TEXT("inputs"), Inputs)) return {};
			const auto Value = (*Inputs)->TryGetField(Key);
			if (!Value) return {};
			return Value->Type == EJson::String ? Value->AsString() : ComfyJson::Canonical(Value);
		};
		TestEqual(TEXT("Normal LoRA override"), Widget(TEXT("83"), TEXT("lora_name")), NormalLoRA);
		TestEqual(TEXT("Height precision"), Widget(TEXT("82"), TEXT("format.bit_depth")), FString(TEXT("16-bit")));
		if (bText)
		{
			TestEqual(TEXT("Prompt override"), Widget(TEXT("115"), TEXT("prompt")), Prompt);
			TestEqual(TEXT("Exact seed token"), Widget(TEXT("117"), TEXT("seed")), Seed);
			TestFalse(TEXT("Bypassed offset is absent"), Graph->HasField(TEXT("120")));
			TestEqual(TEXT("Texture receives decoded pixels"), Widget(TEXT("121"), TEXT("images")), FString(TEXT("[\"124\",0]")));
		}
		else
		{
			TestEqual(TEXT("Native upload can rename the image"), Widget(TEXT("99"), TEXT("image")), Uploaded);
			TestFalse(TEXT("Local path excluded from wire prompt"), ComfyJson::Write(Graph).Contains(LocalImage));
		}
		for (const TCHAR* Encoder : {TEXT("101"), TEXT("105"), TEXT("109")})
		{
			TestEqual(TEXT("All encoders use the source"), Widget(Encoder, TEXT("pixels")),
				FString(bText ? TEXT("[\"121\",0]") : TEXT("[\"99\",0]")));
		}

		// Deliberately shuffle the results and use opaque filenames. Only the save-node IDs
		// identify the maps. The unrelated preview must not become a material input.
		TSharedPtr<FJsonObject> History;
		if (!TestTrue(TEXT("Native history fixture"), ComfyJson::Parse(TEXT(R"({
			"121":{"images":[{"filename":"f.png","type":"output"}]},
			"79":{"images":[{"filename":"d.png","type":"output"}]},
			"999":{"images":[{"filename":"preview.png","type":"temp"}]},
			"91":{"images":[{"filename":"b.png","type":"output"}]},
			"82":{"images":[{"filename":"e.png","type":"output"}]},
			"69":{"images":[{"filename":"a.png","type":"output"}]},
			"66":{"images":[{"filename":"c.png","type":"output"}]}
		})"), History))) return false;
		if (!bText) History->RemoveField(TEXT("121"));
		Job->Outputs = ComfyBackendShared::CollectOutputs(Job, History);
		TestEqual(TEXT("All saved images, no previews"), Job->Outputs.Num(), bText ? 6 : 5);
		const auto Check = [this, Job](const TCHAR* Name, const TCHAR* Filename, const TCHAR* Role, EComfyImportRule Rule)
		{
			FComfyOutputFile File;
			const FString Label = Job->JobId + TEXT(" / ") + Name;
			if (!TestTrue(Label, Job->GetOutput(Name, File))) return;
			TestEqual(Label + TEXT(" file"), File.RemoteRef, FString(Filename));
			TestEqual(Label + TEXT(" role"), File.Role, FString(Role));
			TestTrue(Label + TEXT(" import"), File.Kind == EComfyOutputKind::Image && File.ImportRule == Rule);
		};
		Check(TEXT("basecolor"), TEXT("a.png"), TEXT("base_color"), EComfyImportRule::Texture);
		Check(TEXT("normal"), TEXT("b.png"), TEXT("normal"), EComfyImportRule::NormalMap);
		Check(TEXT("roughness"), TEXT("c.png"), TEXT("roughness"), EComfyImportRule::Masks);
		Check(TEXT("ao"), TEXT("d.png"), TEXT("ambient_occlusion"), EComfyImportRule::Masks);
		Check(TEXT("height"), TEXT("e.png"), TEXT("height"), EComfyImportRule::Masks);
		if (bText) Check(TEXT("texture"), TEXT("f.png"), TEXT("texture"), EComfyImportRule::Texture);
	}
	return true;
}

#endif
