// Copyright Comfy Org. All Rights Reserved.
#include "ComfyPrivacyFilter.h"

#if WITH_DEV_AUTOMATION_TESTS
#include "ComfySettings.h"
#include "ComfySubsystem.h"
#include "Engine/Engine.h"
#include "Misc/AutomationTest.h"
#include "Misc/ScopeExit.h"

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FComfyHistoryFilterTest, "Comfy.Job.HistoryFilter",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FComfyHistoryFilterTest::RunTest(const FString& Parameters)
{
	const FString Filtered = ComfyPrivacyFilter::SanitizeJson(TEXT(R"({
		"seed":9007199254740993, "mode":"fixed",
		"items":[{"apiKey":"test-only", "apikey":"test-only", "deep":[{"refresh_token":"test-only"}]},
			"https://cdn.example/file?sig=test-only","data:image/png;base64,test-only",
			{"more":{"headers":{"Authorization":"Bearer test-only"}}}],
		"https://cdn.example/file?sig=test-only":"url as key"
	})"));
	TestFalse(TEXT("No credentials or temporary media"), Filtered.Contains(TEXT("test-only")));
	TestTrue(TEXT("Keep exact integer seed"), Filtered.Contains(TEXT("9007199254740993")));
	TestTrue(TEXT("Keep safe settings"), Filtered.Contains(TEXT("fixed")));
	TestTrue(TEXT("Discard invalid diagnostic bodies"), ComfyPrivacyFilter::SanitizeJson(TEXT("test-only")).IsEmpty());
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FComfyRouterSelectionTest, "Comfy.Router.ProfileSelection",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FComfyRouterSelectionTest::RunTest(const FString& Parameters)
{
	// Use a separate instance so the editor's active account and delegates stay untouched.
	auto* Subsystem = NewObject<UComfySubsystem>(GEngine);
	auto& Profiles = GetMutableDefault<UComfySettings>()->Backends;
	auto Saved = MoveTemp(Profiles);
	ON_SCOPE_EXIT { Profiles = MoveTemp(Saved); };
	FComfyBackendProfile A, B, Resolved;
	A.Name = TEXT("First");
	A.Kind = EComfyBackendKind::Router;
	A.BaseUrl = TEXT("https://api.comfy.org");
	B = A;
	B.Name = TEXT("Second");
	FComfyBackendProfile Local;
	Local.Name = TEXT("Local");
	Local.BaseUrl = TEXT("http://127.0.0.1:8188");
	Profiles = {Local, A, B};
	Subsystem->SetActiveBackend(Local.Name, false);
	TestFalse(TEXT("Ambiguous billing never selects the first entry"), Subsystem->FindRouterProfile(NAME_None, Resolved));
	TestFalse(TEXT("Wrong kind does not fall back"), Subsystem->FindRouterProfile(Local.Name, Resolved));
	Subsystem->SetActiveBackend(B.Name, false);
	TestTrue(TEXT("Active Router"), Subsystem->FindRouterProfile(NAME_None, Resolved) && Resolved.Name == B.Name);
	TestTrue(TEXT("Explicit billing choice overrides active"), Subsystem->FindRouterProfile(A.Name, Resolved) && Resolved.Name == A.Name);
	Profiles[1].Name = TEXT("second");
	TestFalse(TEXT("Duplicate explicit profile"), Subsystem->FindRouterProfile(B.Name, Resolved));
	TestFalse(TEXT("Duplicate active profile"), Subsystem->FindRouterProfile(NAME_None, Resolved));
	Profiles[1] = A;
	Profiles.Pop();
	Subsystem->SetActiveBackend(Local.Name, false);
	TestTrue(TEXT("Single Router"), Subsystem->FindRouterProfile(NAME_None, Resolved) && Resolved.Name == A.Name);
	return true;
}
#endif
