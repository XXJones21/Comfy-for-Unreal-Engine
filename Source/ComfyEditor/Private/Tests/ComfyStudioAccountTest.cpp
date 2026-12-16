// Copyright Comfy Org. All Rights Reserved.

#include "ComfyStudioAccount.h"

#if WITH_DEV_AUTOMATION_TESTS && !UE_BUILD_SHIPPING

#include "Dom/JsonObject.h"
#include "Misc/AutomationTest.h"
#include "Serialization/JsonReader.h"
#include "Serialization/JsonSerializer.h"

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FComfyStudioAccountTest, "Comfy.Editor.Home.Account",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FComfyStudioAccountTest::RunTest(const FString& Parameters)
{
	TestTrue(TEXT("Cloud workspace"), FComfyStudioAccount::IsCloudUrl(TEXT("https://cloud.comfy.org/workflows/example")));
	TestFalse(TEXT("Unencrypted"), FComfyStudioAccount::IsCloudUrl(TEXT("http://cloud.comfy.org/")));
	TestFalse(TEXT("Lookalike"), FComfyStudioAccount::IsCloudUrl(TEXT("https://cloud.comfy.org.example/")));
	TestFalse(TEXT("Query on a local page"), FComfyStudioAccount::IsCloudUrl(TEXT("http://localhost/?next=https://cloud.comfy.org/")));
	TestFalse(TEXT("Unexpected port"), FComfyStudioAccount::IsCloudUrl(TEXT("https://cloud.comfy.org:1234/")));

	FComfyStudioAccount State;
	FComfyCloudAccount User;
	const auto Report = [&State, &User](const FString& Text)
	{
		TSharedPtr<FJsonObject> Object;
		return FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(Text), Object) && State.ReadReport(Object, User);
	};
	const FString Initial = TEXT(R"({"signedIn":true,"sessionReady":true,"workspaceId":"a","workspace":"Personal","credits":0,"canSignOut":true,"canSwitchWorkspace":true,"workspaces":[null,{},{"id":"a","name":"Personal"},{"id":"b","name":"Team"},{"id":"b","name":"Duplicate"}]})");
	Report(TEXT(R"({"signedIn":true,"canSignOut":true})"));
	TestFalse(TEXT("Unconfirmed session cannot authorize actions"), State.Allows(TEXT("")));
	TestTrue(TEXT("Accept signed-in account"), Report(Initial));
	TestEqual(TEXT("Valid unique memberships only"), State.Workspaces.Num(), 2);
	TestTrue(TEXT("Zero balance is known"), State.bHasCredits && User.Credits == 0);
	TestTrue(TEXT("Logout supported"), State.Allows(TEXT("")));
	TestTrue(TEXT("Team switch"), State.Allows(TEXT("b")));
	TestFalse(TEXT("Current workspace"), State.Allows(TEXT("a")));
	TestFalse(TEXT("Unavailable workspace"), State.Allows(TEXT("other")));
	TestFalse(TEXT("Missing state cannot fake logout"), Report(TEXT("{}")));
	TestTrue(TEXT("Previous session retained"), User.bSignedIn);
	State.bPending = true;
	State.PendingWorkspace = TEXT("b");
	Report(Initial);
	TestFalse(TEXT("Old report cannot unlock another action"), State.Allows(TEXT("")));
	Report(TEXT(R"({"signedIn":true,"sessionReady":false,"workspaceId":"","workspaces":[]})"));
	TestTrue(TEXT("Switch stays pending during reload"), State.bPending && !State.bSessionReady && State.bWaitingForSession);
	TestFalse(TEXT("Previous balance discarded"), State.bHasCredits);
	Report(TEXT(R"({"signedIn":true,"sessionReady":true,"workspaceId":"b","workspace":"Team","credits":-3,"canSignOut":true})"));
	TestFalse(TEXT("Confirmed new workspace"), State.bPending);
	TestTrue(TEXT("Negative balance is distinct from no balance"), State.bHasCredits && User.Credits == -3);
	State.bPending = true;
	Report(TEXT(R"({"signedIn":true,"sessionReady":true,"workspaceId":"b","actionError":"failed","canSignOut":true})"));
	TestTrue(TEXT("Rejection allows a retry"), State.Allows(TEXT("")));
	State.bPending = true;
	Report(TEXT(R"({"signedIn":false,"email":"stale","canSignOut":true,"credits":55,"workspaceId":"b"})"));
	TestTrue(TEXT("Confirmed logout clears prior state"), !State.bPending && !State.Allows(TEXT("")) &&
		State.WorkspaceId.IsEmpty() && State.Workspaces.IsEmpty() && !State.bHasCredits && User == FComfyCloudAccount());
	return true;
}

#endif
