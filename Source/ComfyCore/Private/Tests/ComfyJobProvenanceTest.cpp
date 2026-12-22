// Copyright Comfy Org. All Rights Reserved.

#include "ComfyJob.h"

#if WITH_DEV_AUTOMATION_TESTS

#include "ComfyJson.h"
#include "Dom/JsonObject.h"
#include "HAL/FileManager.h"
#include "Interfaces/IPluginManager.h"
#include "Misc/AutomationTest.h"
#include "Misc/FileHelper.h"
#include "Misc/Paths.h"
#include "Misc/ScopeExit.h"

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FComfyJobProvenanceTest, "Comfy.Job.ProvenanceVersion",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FComfyJobProvenanceTest::RunTest(const FString& Parameters)
{
	const auto Plugin = IPluginManager::Get().FindPlugin(TEXT("ComfyUnreal"));
	if (!TestTrue(TEXT("Plugin descriptor available"), Plugin.IsValid())) return false;
	auto* Job = NewObject<UComfyJob>();
	Job->RecordGraph(MakeShared<FJsonObject>());
	TSharedPtr<FJsonObject> Record;
	if (!TestTrue(TEXT("New job provenance"), ComfyJson::Parse(Job->GetProvenanceJson(), Record))) return false;
	TestEqual(TEXT("New job uses the current descriptor version"), Record->GetStringField(TEXT("sdk_version")),
		TEXT("comfy-unreal/") + Plugin->GetDescriptor().VersionName);

	const FString Dir = FPaths::AutomationTransientDir() / FGuid::NewGuid().ToString();
	if (!IFileManager::Get().MakeDirectory(*Dir, true)) return false;
	ON_SCOPE_EXIT { IFileManager::Get().DeleteDirectory(*Dir, false, true); };
	const FString Fixture = FString::Printf(
		TEXT(R"({"state":"Failed","provenance":{"sdk_version":"comfy-unreal/older","graph_sha256":"%s"}})"),
		*Job->GraphSha256);
	if (!TestTrue(TEXT("Write historical job"), FFileHelper::SaveStringToFile(Fixture, *(Dir / TEXT("job.json"))))) return false;
	auto* Restored = UComfyJob::LoadRecord(GetTransientPackage(), Dir);
	if (!TestNotNull(TEXT("Restored job"), Restored)) return false;
	if (!TestTrue(TEXT("Restored job provenance"), ComfyJson::Parse(Restored->GetProvenanceJson(), Record))) return false;
	TestEqual(TEXT("History preserves the original version"), Record->GetStringField(TEXT("sdk_version")),
		FString(TEXT("comfy-unreal/older")));
	return true;
}

#endif
