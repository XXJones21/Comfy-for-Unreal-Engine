// Copyright Comfy Org. All Rights Reserved.

#include "ComfyWorkflow.h"

#if WITH_DEV_AUTOMATION_TESTS

#include "Backends/ComfyHttp.h"
#include "ComfyInputsLibrary.h"
#include "ComfyJson.h"
#include "ComfyLocalDetect.h"
#include "ComfySubsystem.h"
#include "Misc/AutomationTest.h"
#include "Misc/FileHelper.h"
#include "Interfaces/IPluginManager.h"

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FComfyWorkflowRegression, "Comfy.Workflow.Regression",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FComfyWorkflowRegression::RunTest(const FString& Parameters)
{
	const FString Document = TEXT(R"({
		"comfy_interface":{"version":1,
			"inputs":[
				{"name":"image","type":"File","node_id":"1","input":"image","default":"C:/private/example.png"},
				{"name":"seed","type":"Seed","node_id":"2","input":"seed","default":7},
				{"name":"enabled","type":"Bool","node_id":"2","input":"enabled"},
				{"name":"steps","type":"Int","node_id":"2","input":"steps","min":1,"max":25,"default":11}],
			"outputs":[{"name":"color","kind":"Image","node_id":"3","role":"base_color"}]},
		"prompt":{"1":{"class_type":"LoadImage","inputs":{"image":"remote.png"}},
			"2":{"class_type":"Sampler","inputs":{"seed":["4",0],"enabled":true,"steps":12,"B":3,"b":1}},
			"3":{"class_type":"SaveImage","inputs":{"images":["2",0]}},
			"4":{"class_type":"PrimitiveInt","inputs":{"value":9}}}
	})");
	UComfyWorkflow* Workflow = NewObject<UComfyWorkflow>();
	FString Error;
	if (!TestTrue(TEXT("Import a typed graph"), Workflow->SetGraphFromJson(Document, true, Error))) return false;
	const auto Graph = Workflow->BuildGraph({}, {}, Error);
	if (!TestTrue(TEXT("Materialize defaults"), Graph.IsValid())) return false;
	const auto Widgets = Graph->GetObjectField(TEXT("2"))->GetObjectField(TEXT("inputs"));
	TestTrue(TEXT("A manifest seed never severs an existing graph link"), Widgets->HasTypedField<EJson::Array>(TEXT("seed")));
	TestEqual(TEXT("Manifest default wins"), Widgets->GetNumberField(TEXT("steps")), 11.0);
	TestEqual(TEXT("File default stays remote"), Graph->GetObjectField(TEXT("1"))->GetObjectField(TEXT("inputs"))->GetStringField(TEXT("image")), FString(TEXT("remote.png")));
	TestFalse(TEXT("Agent schema does not suggest a local file"), Workflow->GetInputSchemaJson().Contains(TEXT("private")));
	TestEqual(TEXT("SDK role maps to Unreal"), Workflow->Outputs[0].Slot, FString(TEXT("BaseColor")));
	TestTrue(TEXT("Distinct case-sensitive keys survive serialization"), ComfyHttp::JsonToString(Graph.ToSharedRef()).Contains(TEXT("\"B\":3,\"b\":1"), ESearchCase::CaseSensitive));
	for (const auto& Pair : TMap<FString, FString>{{TEXT("enabled"), TEXT("garbage")}, {TEXT("steps"), TEXT("1.25")}, {TEXT("seed"), TEXT("88")}})
		TestFalse(Pair.Key, Workflow->BuildGraph({{Pair.Key, Pair.Value}}, {}, Error).IsValid());
	FComfyInputs Inputs;
	Inputs.Values.Add(TEXT("steps"), TEXT("26"));
	TestFalse(TEXT("Blueprint checks bounds"), UComfyInputsLibrary::ValidateComfyInputs(Workflow, Inputs, Error));
	const FString Snapshot = Workflow->ApiGraphJson;
	TestFalse(TEXT("Reject duplicate input names"), Workflow->SetGraphFromJson(Document.Replace(TEXT("\"name\":\"enabled\""), TEXT("\"name\":\"steps\"")), true, Error));
	TestEqual(TEXT("Failed import preserves previous graph"), Workflow->ApiGraphJson, Snapshot);
	TestFalse(TEXT("Reject file selections in downloaded presets"), Workflow->SetGraphFromJson(
		Document.Replace(TEXT("\"version\":1"), TEXT("\"version\":1,\"presets\":[{\"name\":\"unsafe\",\"values\":{\"image\":\"secret.txt\"}}]")), true, Error));
	TestFalse(TEXT("Exact duplicate keys are ambiguous"), Workflow->SetGraphFromJson(Document.Replace(TEXT("\"B\":3"), TEXT("\"b\":3"), ESearchCase::CaseSensitive), true, Error));
	TestFalse(TEXT("Invalid digest length"), ComfyJson::IsDigest(TEXT("abc")));
	TestFalse(TEXT("Invalid digest alphabet"), ComfyJson::IsDigest(FString::ChrN(64, 'z')));
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FComfyLegacyRegression, "Comfy.Workflow.Migration",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FComfyLegacyRegression::RunTest(const FString& Parameters)
{
	UComfyWorkflow* Workflow = NewObject<UComfyWorkflow>();
	FString Error;
	const FString Bundle = TEXT(R"({"comfy_unreal":{"version":1,"group":"Custom",
		"inputs":[{"name":"size","node_id":"1","input":"width","type":"Int","default":"128"}],
		"outputs":[{"name":"normal","node_id":"2","kind":"Texture","slot":"Normal"}]},
		"prompt":{"1":{"class_type":"Size","inputs":{"width":12}},"2":{"class_type":"SaveImage","inputs":{}}}})");
	if (!TestTrue(TEXT("Old Unreal bundle"), Workflow->SetGraphFromJson(Bundle, true, Error))) return false;
	TestTrue(TEXT("Preserves NormalMap import"), Workflow->Outputs[0].ImportRule == EComfyImportRule::NormalMap);
	auto Migrated = TEXT("{\"comfy_interface\":") + Workflow->GetInterfaceManifestJson() + TEXT(",\"prompt\":") + Workflow->ApiGraphJson + TEXT("}");
	if (!TestTrue(TEXT("Portable export reimports without legacy adapter"), Workflow->LoadDocument(Migrated, true, false, Error))) return false;
	TestEqual(TEXT("Unreal hint round trip"), Workflow->Group, FString(TEXT("Custom")));
	TestEqual(TEXT("Texture slot"), Workflow->Outputs[0].Slot, FString(TEXT("Normal")));
	const FString Root = IPluginManager::Get().FindPlugin(TEXT("ComfyUnreal"))->GetBaseDir() / TEXT("Resources/Workflows");
	TArray<FString> Files;
	IFileManager::Get().FindFiles(Files, *(Root / TEXT("*.json")), true, false);
	TestTrue(TEXT("Starter library present"), Files.Num() >= 8 && Files.Contains(TEXT("image_tatami_t2mat.json")) && Files.Contains(TEXT("image_tatami_i2mat.json")));
	for (const FString& Name : Files)
	{
		FString Text;
		if (!TestTrue(Name, FFileHelper::LoadFileToString(Text, *(Root / Name)) && Workflow->LoadDocument(Text, true, false, Error))) continue;
		TestEqual(Name, Workflow->InterfaceOrigin, FString(TEXT("comfy_interface")));
		TMap<FString, FString> Values;
		for (const auto& Input : Workflow->Inputs)
			if (Input.Type == EComfyInputType::File) Values.Add(Input.Name, TEXT("explicit.png"));
		const auto Graph = Workflow->BuildGraph(Values, {}, Error);
		TestTrue(Name + TEXT(" ") + Error, Graph.IsValid());
	}
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FComfyIsolationRegression, "Comfy.Backend.Isolation",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FComfyIsolationRegression::RunTest(const FString& Parameters)
{
	auto* Comfy = UComfySubsystem::Get();
	if (!TestNotNull(TEXT("Runtime subsystem"), Comfy)) return false;
	FComfyBackendProfile Profile;
	Profile.BaseUrl = TEXT("http://127.0.0.1:8189");
	Profile.LocalProtocol = EComfyLocalProtocol::ApiV2;
	Profile.bSendPartnerNodeKey = true;
	TestTrue(TEXT("Local proxy ignores ambient credentials"), Comfy->ResolveApiKey(Profile).IsEmpty());
	Profile.Kind = EComfyBackendKind::Router;
	Profile.BaseUrl = TEXT("https://example.invalid");
	TestTrue(TEXT("Custom Router never inherits a Cloud key"), Comfy->ResolveApiKey(Profile).IsEmpty());
	ComfyLocalDetect::FDesktopInfo Desktop;
	Desktop.RemoteUrls = {TEXT("https://unconfigured.invalid"), TEXT("http://user:pass@localhost:8188")};
	const FString Configured = TEXT("http://192.168.0.5:8188");
	const auto Candidates = ComfyLocalDetect::Candidates({}, Configured, Desktop);
	TestTrue(TEXT("Explicit LAN server is retained"), Candidates.Contains(Configured));
	const FString Fallback = TEXT("http://127.0.0.1:8189");
	TestFalse(TEXT("No extra port without Desktop"), Candidates.Contains(Fallback));
	Desktop.Install = EComfyDesktopInstall::HasLocal;
	const auto WithDesktop = ComfyLocalDetect::Candidates({}, Configured, Desktop);
	TestTrue(TEXT("Automatic alternate Desktop port"), WithDesktop.Contains(Fallback) && WithDesktop[0] == Configured);
	for (const auto& Url : Desktop.RemoteUrls) TestFalse(TEXT("No implicit remote uploads"), Candidates.Contains(Url));
	return true;
}

#endif
