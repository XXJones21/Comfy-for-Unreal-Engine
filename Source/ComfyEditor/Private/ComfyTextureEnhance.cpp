// Copyright Comfy Org. All Rights Reserved.

#include "ComfyTextureEnhance.h"
#include "ComfyJob.h"
#include "ComfyWorkflow.h"
#include "Dom/JsonObject.h"
#include "HAL/FileManager.h"
#include "Misc/FileHelper.h"
#include "Misc/Guid.h"
#include "Serialization/JsonReader.h"
#include "Serialization/JsonSerializer.h"
#include "Serialization/JsonWriter.h"

namespace ComfyTextureEnhance
{
	UComfyWorkflow* Build(const FString& Prompt, FString& OutError)
	{
		OutError.Reset();
		const FString Surface = Prompt.TrimStartAndEnd();
		if (Surface.IsEmpty())
		{
			OutError = TEXT("Describe a surface before enhancing the prompt.");
			return nullptr;
		}

		// Match Comfy Desktop's Texture Generator writer and sampling settings.
		// https://comfy.org/apps/texture-generator/enhance.js?v=390b66545291
		const FString Spec = TEXT(R"({
			"comfy_interface": {
				"version": 1, "display_name": "Enhance texture prompt",
				"inputs": [{
					"name": "writer_model", "label": "Qwen 3.5 prompt writer", "type": "Model",
					"node_id": "writer", "input": "clip_name",
					"prefer": ["qwen3.5_9b_w4a8_gptq.safetensors"],
					"download": {
						"file": "qwen3.5_9b_w4a8_gptq.safetensors", "folder": "text_encoders", "size": "7.34 GB",
						"url": "https://huggingface.co/Comfy-Org/MOSS-Image/resolve/main/text_encoders/qwen3.5_9b_w4a8_gptq.safetensors"
					}
				}],
				"outputs": [{"name":"enhanced", "node_id":"enhanced", "kind":"Text", "hints":{"unreal":{"import":"None"}}}]
			},
			"prompt": {
				"writer": {"class_type":"CLIPLoader", "inputs":{
					"clip_name":"qwen3.5_9b_w4a8_gptq.safetensors", "type":"moss_image", "device":"default"
				}},
				"write": {"class_type":"TextGenerateV2", "inputs":{
					"clip":["writer",0], "max_length":400, "sampling_mode":"on",
					"sampling_mode.temperature":0.7, "sampling_mode.top_k":64, "sampling_mode.top_p":0.95,
					"sampling_mode.min_p":0.05, "sampling_mode.repetition_penalty":1.05,
					"sampling_mode.presence_penalty":0, "thinking":false, "use_default_template":true, "mtp":"off"
				}},
				"enhanced": {"class_type":"PreviewAny", "inputs":{"source":["write",0]}}
			}
		})");
		TSharedPtr<FJsonObject> Document;
		if (!FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(Spec), Document) || !Document)
		{
			OutError = TEXT("Unable to load the prompt enhancement workflow.");
			return nullptr;
		}
		const auto Write = Document->GetObjectField(TEXT("prompt"))->GetObjectField(TEXT("write"))->GetObjectField(TEXT("inputs"));
		Write->SetStringField(TEXT("prompt"), TEXT("Surface: ") + Surface);
		Write->SetStringField(TEXT("system_prompt"),
			TEXT("Expand the requested surface into one plain paragraph of 60 to 120 words for a PBR material generator. ")
			TEXT("Begin with a noun phrase identifying the material. Describe a single continuous surface from directly overhead. ")
			TEXT("Respect every requested feature. Add compatible details about hues, spacing, scale, repeating shapes and fine wear. ")
			TEXT("Make the relief and the difference between matte and glossy areas easy to visualize. ")
			TEXT("Leave out scenery, surrounding objects, camera terms, lighting, shadows, borders and lettering. ")
			TEXT("Return only the description, without a heading, quotation marks or comments. ")
			TEXT("The application supplies the words seamless, tileable and texture, so omit those words."));
		Write->SetNumberField(TEXT("sampling_mode.seed"), FGuid::NewGuid().A & 0x7fffffffU);
		FString Json;
		if (!FJsonSerializer::Serialize(Document.ToSharedRef(), TJsonWriterFactory<>::Create(&Json)))
		{
			OutError = TEXT("Unable to prepare the prompt enhancement workflow.");
			return nullptr;
		}
		return UComfyWorkflow::CreateTransientFromJson(Json, OutError);
	}

	FString ReadResult(const UComfyJob* Job, FString& OutError)
	{
		OutError.Reset();
		if (!Job || !Job->Succeeded())
		{
			OutError = Job && !Job->ErrorMessage.IsEmpty() ? Job->ErrorMessage : TEXT("Prompt enhancement did not complete.");
			return {};
		}
		for (const FComfyOutputFile& File : Job->Outputs)
		{
			if (File.Kind != EComfyOutputKind::Text || (File.NodeId != TEXT("enhanced") && File.Name != TEXT("enhanced"))) continue;
			FString Text;
			if (File.InlineText.IsSet())
			{
				Text = File.InlineText.GetValue();
			}
			else if (!File.LocalPath.IsEmpty())
			{
				// API v2 can return a downloaded text asset instead of an inline PreviewAny result.
				const int64 Bytes = IFileManager::Get().FileSize(*File.LocalPath);
				if (Bytes <= 0 || Bytes > 64 * 1024 || !FFileHelper::LoadFileToString(Text, *File.LocalPath)) continue;
			}
			auto IsPadding = [](TCHAR C) { return FChar::IsWhitespace(C) || C == TEXT('"') || C == TEXT('\''); };
			int32 Begin = 0, End = Text.Len();
			while (Begin < End && IsPadding(Text[Begin])) ++Begin;
			while (End > Begin && IsPadding(Text[End - 1])) --End;
			if (Begin < End) return Text.Mid(Begin, End - Begin);
		}
		OutError = TEXT("The prompt writer returned no description.");
		return {};
	}
}

#if WITH_DEV_AUTOMATION_TESTS
#include "Misc/AutomationTest.h"

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FComfyTextureEnhanceTest, "Comfy.Editor.TextureEnhance",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FComfyTextureEnhanceTest::RunTest(const FString& Parameters)
{
	FString Error;
	TestNull(TEXT("Empty prompts are rejected"), ComfyTextureEnhance::Build(TEXT(" \t "), Error));
	auto* Workflow = ComfyTextureEnhance::Build(TEXT("  red \"stone\"\nand ivy  "), Error);
	if (!TestNotNull(TEXT("Prepared writer workflow ") + Error, Workflow)) return false;
	FComfyWorkflowInput Writer;
	if (!TestTrue(TEXT("Writer dependency"), Workflow->FindInput(TEXT("writer_model"), Writer))) return false;
	TestEqual(TEXT("Writer filename"), Writer.DefaultValue, FString(TEXT("qwen3.5_9b_w4a8_gptq.safetensors")));
	TestEqual(TEXT("Writer download matches model"), Writer.Download.File, Writer.DefaultValue);
	const auto Graph = Workflow->BuildGraph({}, {}, Error);
	if (!TestTrue(TEXT("Compiled writer graph ") + Error, Graph.IsValid())) return false;
	const auto Write = Graph->GetObjectField(TEXT("write"))->GetObjectField(TEXT("inputs"));
	TestEqual(TEXT("Preserve user text"), Write->GetStringField(TEXT("prompt")), FString(TEXT("Surface: red \"stone\"\nand ivy")));
	const double Seed = Write->GetNumberField(TEXT("sampling_mode.seed"));
	TestTrue(TEXT("31-bit writer seed"), Seed >= 0 && Seed < 2147483648.0);
	TestEqual(TEXT("Output class"), Workflow->GetNodeClass(TEXT("enhanced")), FString(TEXT("PreviewAny")));

	auto* Job = NewObject<UComfyJob>();
	Job->State = EComfyJobState::Succeeded;
	auto& File = Job->Outputs.AddDefaulted_GetRef();
	File.Kind = EComfyOutputKind::Text;
	File.NodeId = TEXT("unrelated");
	File.InlineText = FString(TEXT("  \"red stone, fresh ivy\" \n"));
	TestTrue(TEXT("Ignore other nodes"), ComfyTextureEnhance::ReadResult(Job, Error).IsEmpty() && !Error.IsEmpty());
	File.NodeId = TEXT("enhanced");
	TestEqual(TEXT("Read clean prompt"), ComfyTextureEnhance::ReadResult(Job, Error), FString(TEXT("red stone, fresh ivy")));
	TestTrue(TEXT("Success clears old error"), Error.IsEmpty());
	Job->State = EComfyJobState::Failed;
	Job->ErrorMessage = TEXT("fixture failure");
	TestTrue(TEXT("Do not read failed jobs"), ComfyTextureEnhance::ReadResult(Job, Error).IsEmpty() && Error == Job->ErrorMessage);
	return true;
}
#endif
