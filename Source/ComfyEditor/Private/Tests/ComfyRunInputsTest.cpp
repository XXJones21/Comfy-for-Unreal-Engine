// Copyright Comfy Org. All Rights Reserved.

#include "ComfyRunInputs.h"

#if WITH_DEV_AUTOMATION_TESTS

#include "HAL/FileManager.h"
#include "Misc/AutomationTest.h"
#include "Misc/FileHelper.h"
#include "Misc/ScopeExit.h"

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FComfyRunInputsTest, "Comfy.Studio.ReopenRun",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FComfyRunInputsTest::RunTest(const FString& Parameters)
{
	const FString Dir = FPaths::AutomationTransientDir() / FGuid::NewGuid().ToString();
	if (!IFileManager::Get().MakeDirectory(*Dir, true)) return false;
	ON_SCOPE_EXIT { IFileManager::Get().DeleteDirectory(*Dir, false, true); };
	const FString Record = TEXT(R"({"state":"Failed","inputs":{
		"seed":"9007199254740993","zero":"0","linked":"5","prompt":"A brook","lyrics":"","seconds":"12.5"}})");
	if (!FFileHelper::SaveStringToFile(Record, *(Dir / TEXT("job.json")))) return false;
	auto* Job = UComfyJob::LoadRecord(GetTransientPackage(), Dir);
	if (!TestNotNull(TEXT("Read a saved run"), Job)) return false;
	Job->UsedInputs = MakeShared<FJsonObject>();
	Job->UsedInputs->SetNumberField(TEXT("resolved"), 17);
	TArray<FComfyWorkflowInput> Inputs;
	auto Add = [&Inputs](const TCHAR* Name, EComfyInputType Type) -> FComfyWorkflowInput&
	{
		auto& Input = Inputs.AddDefaulted_GetRef();
		Input.Name = Name;
		Input.Type = Type;
		return Input;
	};
	Add(TEXT("seed"), EComfyInputType::Seed);
	auto& BinarySeed = Add(TEXT("zero"), EComfyInputType::Seed);
	BinarySeed.bHasMax = true;
	BinarySeed.Max = 1;
	Add(TEXT("resolved"), EComfyInputType::Seed);
	Add(TEXT("linked"), EComfyInputType::Seed).bLinked = true;
	Add(TEXT("prompt"), EComfyInputType::Text);
	Add(TEXT("lyrics"), EComfyInputType::Text);
	Add(TEXT("seconds"), EComfyInputType::Float);
	Add(TEXT("image"), EComfyInputType::File);
	Job->Inputs.Add(TEXT("image"), Dir / TEXT("job.json"));
	TSet<FString> Random = {TEXT("seed"), TEXT("zero"), TEXT("resolved")};
	TMap<FString, FString> Form = {{TEXT("lyrics"), TEXT("[Instrumental]")}};
	ComfyRunInputs::Restore(Inputs, *Job, false, Form, Random);
	TestEqual(TEXT("Exact large fixed seed"), Form.FindRef(TEXT("seed")), FString(TEXT("9007199254740993")));
	TestEqual(TEXT("Zero is a fixed seed"), Form.FindRef(TEXT("zero")), FString(TEXT("0")));
	TestEqual(TEXT("Resolve missing seed from provenance"), Form.FindRef(TEXT("resolved")), FString(TEXT("17")));
	TestTrue(TEXT("Fixed replay"), Random.IsEmpty());
	TestFalse(TEXT("Linked seed remains in graph"), Form.Contains(TEXT("linked")));
	TestTrue(TEXT("Intentional empty text"), Form.FindRef(TEXT("lyrics")).IsEmpty());
	ComfyRunInputs::NewVariation(Inputs, Form, Random);
	TestTrue(TEXT("New fixed seed"), Form.FindRef(TEXT("seed")).IsNumeric() && Form.FindRef(TEXT("seed")) != Job->Inputs.FindRef(TEXT("seed")));
	TestEqual(TEXT("Variation respects a two-seed range"), Form.FindRef(TEXT("zero")), FString(TEXT("1")));
	TestFalse(TEXT("Variation skips linked seeds"), Form.Contains(TEXT("linked")));
	TestEqual(TEXT("Unchanged prompt"), Form.FindRef(TEXT("prompt")), FString(TEXT("A brook")));
	TestEqual(TEXT("Unchanged duration"), Form.FindRef(TEXT("seconds")), FString(TEXT("12.5")));
	Form.Reset();
	ComfyRunInputs::Restore(Inputs, *Job, true, Form, Random);
	TestFalse(TEXT("Streamer mode skips private inputs"), Form.Contains(TEXT("image")) || Form.Contains(TEXT("prompt")));
	TestEqual(TEXT("Streamer mode can replay the same seed"), Form.FindRef(TEXT("seed")), FString(TEXT("9007199254740993")));
	return true;
}

#endif
