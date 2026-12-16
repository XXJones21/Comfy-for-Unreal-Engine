// Copyright Comfy Org. All Rights Reserved.

#include "ComfyWorkflow.h"

#if WITH_DEV_AUTOMATION_TESTS

#include "Backends/ComfyBackend.h"
#include "ComfyJson.h"
#include "ComfySettings.h"
#include "ComfySubsystem.h"
#include "Interfaces/IPluginManager.h"
#include "Misc/AutomationTest.h"
#include "Misc/FileHelper.h"
#include "Misc/Paths.h"
#include "Misc/ScopeExit.h"

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FComfyTatamiWorkflowTest, "Comfy.Workflow.Tatami",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FComfyTatamiWorkflowTest::RunTest(const FString& Parameters)
{
	auto* Comfy = UComfySubsystem::Get();
	if (!TestNotNull(TEXT("Runtime subsystem"), Comfy)) return false;
	const FString Resources = IPluginManager::Get().FindPlugin(TEXT("ComfyUnreal"))->GetBaseDir() / TEXT("Resources");
	const auto Library = Comfy->GetBuiltInWorkflows();
	for (const FString Id : { FString(TEXT("image_tatami_i2mat")), FString(TEXT("image_tatami_t2mat")) })
	{
		const bool bText = Id.EndsWith(TEXT("_t2mat"));
		const FString File = Id + TEXT(".json");
		const auto Found = Library.FilterByPredicate([&Id](const UComfyWorkflow* Item)
		{
			return (Item->HasAnyFlags(RF_Transient) ? FPaths::GetBaseFilename(Item->SourceFile) : Item->GetName()) == Id;
		});
		if (!TestEqual(Id + TEXT(" registered once"), Found.Num(), 1)) continue;
		const UComfyWorkflow* Workflow = Found[0];
		TestTrue(Id + TEXT(" built-in"), Workflow->IsBuiltIn());
		TestEqual(Id + TEXT(" interface"), Workflow->InterfaceOrigin, FString(TEXT("comfy_interface")));
		TestFalse(Id + TEXT(" uses local nodes"), Workflow->bUsesPartnerNodes);
		TestEqual(Id + TEXT(" output count"), Workflow->Outputs.Num(), bText ? 6 : 5);

		FString Layout;
		if (!TestTrue(Id + TEXT(" packaged layout"), FFileHelper::LoadFileToString(Layout, *(Resources / TEXT("Templates") / File)))) continue;
		TestTrue(Id + TEXT(" original layout retained"), Workflow->UiGraphJson == Layout);
		FComfyBuiltInSource Source;
		FString Error;
		UComfyWorkflow* Copy = NewObject<UComfyWorkflow>();
		if (!Source.Read(Resources / TEXT("Workflows") / File, Error) || !Source.ApplyTo(*Copy, Error))
		{
			AddError(Id + TEXT(" ") + Error);
			continue;
		}
		TestEqual(Id + TEXT(" current generated asset"), Workflow->BuiltInSourceHash, Source.Hash);
		TestTrue(Id + TEXT(" transient and generated prompts match"), Workflow->ApiGraphJson == Copy->ApiGraphJson);
		TMap<FString, FString> Values;
		if (bText)
		{
			Values.Add(TEXT("prompt"), TEXT("green leaves"));
			Values.Add(TEXT("seed"), TEXT("123"));
		}
		else Values.Add(TEXT("image"), TEXT("stone.png"));
		const auto Graph = Workflow->BuildGraph(Values, {}, Error);
		if (!TestTrue(Id + TEXT(" build prompt ") + Error, Graph.IsValid())) continue;
		TestFalse(Id + TEXT(" no layout in prompt"), Graph->HasField(TEXT("nodes")) || Graph->HasField(TEXT("links")));
		const auto* Node = bText ? TEXT("115") : TEXT("99");
		const auto* Widget = bText ? TEXT("prompt") : TEXT("image");
		if (!TestTrue(Id + TEXT(" source node"), Graph->HasTypedField<EJson::Object>(Node))) continue;
		TestEqual(Id + TEXT(" form value"), Graph->GetObjectField(Node)->GetObjectField(TEXT("inputs"))->GetStringField(Widget),
			Values.FindChecked(Widget));
	}
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FComfyTatamiCatalogTest, "Comfy.Backend.TatamiCatalog",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FComfyTatamiCatalogTest::RunTest(const FString& Parameters)
{
	TSharedPtr<FJsonObject> Catalog;
	const FString Json = TEXT(R"({
		"MiniMaxH3ImageConditioning":{"api_node":true},
		"ConditioningLoader":{"input":{"required":{"conditioning_name":["COMBO",{"options":["depth.safetensors"]}]}}},
		"VAELoader":{"input":{"required":{"vae_name":[[]]}}},
		"LoraLoaderModelOnly":{"input":{"optional":{"lora_name":["COMBO",{"options":[]}],"unknown":["COMBO",{}]}}}
	})");
	if (!TestTrue(TEXT("Read fixture"), ComfyJson::Parse(Json, Catalog))) return false;
	FComfyBackendStatus Status;
	ComfyBackendShared::ReadCatalog(Catalog, Status);
	const auto* Names = Status.InputOptions.Find(TEXT("ConditioningLoader.conditioning_name"));
	TestTrue(TEXT("COMBO model options"), Names && Names->Contains(TEXT("depth.safetensors")));
	for (const TCHAR* Key : { TEXT("VAELoader.vae_name"), TEXT("LoraLoaderModelOnly.lora_name") })
	{
		const auto* Empty = Status.InputOptions.Find(Key);
		TestTrue(Key, Empty && Empty->IsEmpty());
	}
	TestFalse(TEXT("Unknown choices remain unknown"), Status.InputOptions.Contains(TEXT("LoraLoaderModelOnly.unknown")));
	TestTrue(TEXT("A backend can still classify the conditioner as paid"),
		Status.PartnerNodeClasses.Contains(TEXT("MiniMaxH3ImageConditioning")));
	FString Error;
	auto* Partner = UComfyWorkflow::CreateTransientFromJson(TEXT(R"({"1":{"class_type":"MiniMaxVideoGeneration","inputs":{}}})"), Error);
	TestTrue(TEXT("Other MiniMax nodes still require credit confirmation"), Partner && Partner->bUsesPartnerNodes);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FComfyTatamiCloudTest, "Comfy.Backend.TatamiCloud",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FComfyTatamiCloudTest::RunTest(const FString& Parameters)
{
	auto* Comfy = UComfySubsystem::Get();
	if (!TestNotNull(TEXT("Runtime subsystem"), Comfy)) return false;
	const FName Name(TEXT("TatamiCloudCatalogFixture"));
	auto* Settings = GetMutableDefault<UComfySettings>();
	if (!TestTrue(TEXT("Isolated fixture"), !Settings->FindBackend(Name) && !Comfy->Statuses.Contains(Name))) return false;
	auto& Profile = Settings->Backends.AddDefaulted_GetRef();
	Profile.Name = Name;
	Profile.Kind = EComfyBackendKind::Cloud;
	Profile.BaseUrl = TEXT("https://cloud.comfy.org/");
	auto& Status = Comfy->Statuses.Add(Name);
	ON_SCOPE_EXIT
	{
		Comfy->Statuses.Remove(Name);
		Settings->Backends.RemoveAll([Name](const FComfyBackendProfile& P) { return P.Name == Name; });
	};

	auto* Workflow = NewObject<UComfyWorkflow>();
	Workflow->ApiGraphJson = TEXT(R"({"1":{"class_type":"LoraLoaderModelOnly","inputs":{}},"2":{"class_type":"LoraLoader","inputs":{}}})");
	auto& Input = Workflow->Inputs.AddDefaulted_GetRef();
	Input.Name = TEXT("adapter");
	Input.NodeId = TEXT("1");
	Input.InputName = TEXT("lora_name");
	Input.Type = EComfyInputType::Model;
	auto& Catalog = Status.InputOptions.Add(TEXT("LoraLoaderModelOnly.lora_name"));
	Catalog.Add(TEXT("other.safetensors"));
	const auto Missing = [&]() { return Comfy->GetMissingModels(Name, Workflow, {}).Num(); };
	for (const TCHAR* Role : { TEXT("basecolor"), TEXT("normal"), TEXT("height"), TEXT("roughness"), TEXT("ao") })
	{
		Input.DefaultValue = FString::Printf(TEXT("comfy_tatami_%s.safetensors"), Role);
		Input.Prefer = { Input.DefaultValue };
		TestEqual(TEXT("Recover preferred name from incomplete catalog"), Comfy->GetDefaultInputValue(Name, Workflow, Input.Name), Input.DefaultValue);
		TestTrue(TEXT("Choice includes resolved default"), Comfy->GetInputOptions(Name, Workflow, Input.Name).Contains(Input.DefaultValue));
		TestEqual(TEXT("Worker validates exact name"), Missing(), 0);
		TestEqual(TEXT("Raw catalog is unchanged"), Catalog.Num(), 1);
	}
	TestTrue(TEXT("Still spends Cloud credits"), Comfy->SpendsCredits(Name, Workflow));
	for (const TCHAR* Invalid : { TEXT("comfy_tatami_bad.safetensors"), TEXT("comfy_tatami_AO.safetensors"), TEXT("dir/comfy_tatami_ao.safetensors") })
	{
		TestEqual(TEXT("Reject unknown override"), Comfy->GetMissingModels(Name, Workflow, {{Input.Name, FString(Invalid)}}).Num(), 1);
	}
	const FString Installed = TEXT("folder/") + Input.DefaultValue;
	Catalog.Add(Installed);
	TestEqual(TEXT("Prefer a catalog match"), Comfy->GetDefaultInputValue(Name, Workflow, Input.Name), Installed);
	Catalog.Reset();
	TestEqual(TEXT("Empty Cloud list"), Missing(), 0);
	Profile.Kind = EComfyBackendKind::Local;
	TestEqual(TEXT("Local still checks empty list"), Missing(), 1);
	Profile.Kind = EComfyBackendKind::Deployment;
	TestEqual(TEXT("Deployment still checks empty list"), Missing(), 1);
	Profile.Kind = EComfyBackendKind::Cloud;
	Profile.BaseUrl = TEXT("https://cloud.comfy.org.example.invalid");
	Catalog.Add(TEXT("other.safetensors"));
	TestTrue(TEXT("Custom endpoint has no matching default"), Comfy->GetDefaultInputValue(Name, Workflow, Input.Name).IsEmpty());
	TestEqual(TEXT("Custom endpoint checks models"), Missing(), 1);
	Profile.BaseUrl = TEXT("https://cloud.comfy.org");
	Input.NodeId = TEXT("2");
	Status.InputOptions.Add(TEXT("LoraLoader.lora_name"));
	TestEqual(TEXT("Another loader is checked"), Missing(), 1);
	Input.NodeId = TEXT("1");
	Input.InputName = TEXT("other");
	Status.InputOptions.Add(TEXT("LoraLoaderModelOnly.other"));
	TestEqual(TEXT("Another field is checked"), Missing(), 1);
	return true;
}

#endif
