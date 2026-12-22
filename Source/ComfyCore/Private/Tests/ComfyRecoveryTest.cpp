// Copyright Comfy Org. All Rights Reserved.

#include "ComfySubsystem.h"

#if WITH_DEV_AUTOMATION_TESTS

#include "ComfyJob.h"
#include "ComfyPageChannel.h"
#include "ComfySettings.h"
#include "ComfyWorkflow.h"
#include "Engine/Engine.h"
#include "HAL/FileManager.h"
#include "Misc/AutomationTest.h"
#include "Misc/FileHelper.h"
#include "Misc/Guid.h"
#include "Misc/Paths.h"
#include "Misc/ScopeExit.h"

namespace ComfyRecoveryTest
{
	// No real HTTP requests or credentials. Simulate a server that finished a
	// two-map generation but lost the second transfer on the first attempt.
	class FPage final : public IComfyPageChannel
	{
	public:
		int32 Submissions = 0, Cancels = 0, Polls = 0, First = 0, Second = 0;
		FReply Delayed;
		virtual bool IsReady() const override { return true; }
		virtual void Call(const FString& Method, const FString& Args, FReply Reply, float) override
		{
			if (Method == TEXT("queue"))
			{
				++Submissions;
				Reply(true, TEXT(R"({"prompt_id":"remote-fixture"})"), {});
			}
			else if (Method == TEXT("status") && Args.Contains(TEXT("remote-fixture")))
			{
				if (++Polls <= 3) Delayed = MoveTemp(Reply);
				else if (Polls == 4) Reply(true, TEXT(R"({"status":"undocumented_state"})"), {});
				else Reply(true, TEXT(R"({"status":"completed","outputs":{
					"3":{"images":[{"filename":"a.png"},{"filename":"b.png"}]}}})"), {});
			}
			else if (Method == TEXT("fetch"))
			{
				if (Args.Contains(TEXT("a.png"))) ++First;
				else if (++Second == 1)
				{
					Reply(false, {}, TEXT("https://storage.invalid/b.png?sig=fixture-secret"));
					return;
				}
				Reply(true, TEXT(R"({"data":"YWJj"})"), {});
			}
			else
			{
				if (Method == TEXT("cancel")) ++Cancels;
				Reply(false, {}, TEXT("Unexpected request."));
			}
		}
	};
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FComfyRecoveryTest, "Comfy.Backend.Recovery.Cloud",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FComfyRecoveryTest::RunTest(const FString& Parameters)
{
	auto* Comfy = NewObject<UComfySubsystem>(GEngine);
	auto Page = MakeShared<ComfyRecoveryTest::FPage>();
	Comfy->PageChannel = Page;
	Comfy->CloudAccount.bSignedIn = true;
	Comfy->CloudAccount.WorkspaceId = TEXT("workspace-fixture");
	FComfyBackendProfile Profile;
	Profile.Kind = EComfyBackendKind::Cloud;
	Profile.BaseUrl = TEXT("https://cloud.comfy.org");
	Profile.ApiKeyEnvironmentVariable = TEXT("COMFY_UNUSED_") + FGuid::NewGuid().ToString(EGuidFormats::Digits);
	Profile.Name = FName(*Profile.ApiKeyEnvironmentVariable);
	if (!TestTrue(TEXT("Only test the in-memory page"), Comfy->ResolveApiKey(Profile).IsEmpty())) return false;
	UComfySettings* Settings = GetMutableDefault<UComfySettings>();
	Settings->Backends.Add(Profile);
	ON_SCOPE_EXIT { Settings->Backends.RemoveAll([&Profile](const auto& Item) { return Item.Name == Profile.Name; }); };

	const FString Bundle = TEXT(R"({
		"comfy_interface":{"version":1,
			"inputs":[{"name":"seed","type":"Seed","node_id":"2","input":"seed"}],
			"outputs":[{"name":"color","kind":"Image","node_id":"3","role":"base_color"}]},
		"prompt":{"2":{"class_type":"Sampler","inputs":{"seed":12}},
			"3":{"class_type":"SaveImage","inputs":{"images":["2",0]}}}
	})");
	FString Error;
	auto* Workflow = NewObject<UComfyWorkflow>();
	if (!TestTrue(TEXT("Read workflow"), Workflow->SetGraphFromJson(Bundle, true, Error))) return false;
	auto* Original = Comfy->RunWorkflow(Workflow, {{TEXT("seed"), TEXT("123")}}, Profile.Name);
	const FString Folder = Original->GetOutputDirectory();
	ON_SCOPE_EXIT
	{
		for (const TCHAR* File : {TEXT("a.png"), TEXT("b.png"), TEXT("job.json"), TEXT(".comfy-recoverable")})
			IFileManager::Get().Delete(*(Folder / File), false, false, true);
		IFileManager::Get().DeleteDirectory(*Folder);
	};
	if (!TestTrue(TEXT("Server acknowledged"), Original->CanDetach() && bool(Page->Delayed))) return false;
	// Load while the original status read is pending, as after a process crash.
	auto* Reloaded = UComfyJob::LoadRecord(Comfy, Folder);
	if (!TestTrue(TEXT("Recoverable before any terminal callback"), Reloaded && Reloaded->CanResume())) return false;
	TestEqual(TEXT("Original request id"), Reloaded->RemoteId, FString(TEXT("remote-fixture")));
	TestEqual(TEXT("Frozen seed"), Reloaded->Inputs.FindRef(TEXT("seed")), FString(TEXT("123")));
	TestTrue(TEXT("Detach keeps request alive"), Comfy->DetachJob(Original, Error));
	auto FirstReply = MoveTemp(Page->Delayed);
	if (!TestTrue(TEXT("Reattach during the session"), Comfy->ResumeJob(Original, Error) && bool(Page->Delayed))) return false;
	FirstReply(true, TEXT(R"({"status":"failed"})"), {});
	TestTrue(TEXT("Earlier attempt cannot affect the current poll"), Original->CanDetach());
	Comfy->Deinitialize();
	Page->Delayed(true, TEXT(R"({"status":"failed"})"), {});
	TestTrue(TEXT("Editor shutdown only detached"), Original->CanResume() && Page->Cancels == 0);
	Comfy = NewObject<UComfySubsystem>(GEngine);
	Comfy->PageChannel = Page;
	Comfy->CloudAccount.bSignedIn = true;
	Reloaded = UComfyJob::LoadRecord(Comfy, Folder);
	if (!TestTrue(TEXT("Interrupted request survives shutdown"), Reloaded && Reloaded->CanResume())) return false;
	Comfy->Jobs = {Reloaded};
	Comfy->CloudAccount.WorkspaceId = TEXT("another-workspace");
	TestFalse(TEXT("Never resume on another workspace"), Comfy->ResumeJob(Reloaded, Error));
	TestEqual(TEXT("No request on mismatched workspace"), Page->Polls, 2);
	Comfy->CloudAccount.WorkspaceId = TEXT("workspace-fixture");
	if (!TestTrue(TEXT("First resume by request ID"), Comfy->ResumeJob(Reloaded, Error) && Reloaded->CanDetach())) return false;
	Reloaded->Cancel();
	TestTrue(TEXT("Unconfirmed cancel keeps the paid request recoverable"), Page->Cancels == 1
		&& Reloaded->bCancellationPending && Reloaded->CanResume() && Reloaded->State == EComfyJobState::Interrupted);
	Reloaded = UComfyJob::LoadRecord(Comfy, Folder);
	if (!TestTrue(TEXT("Cancellation pending survives restart"), Reloaded && Reloaded->bCancellationPending && Reloaded->CanResume())) return false;
	Comfy->Jobs = {Reloaded};
	TestTrue(TEXT("Unknown status preserves the request"), Comfy->ResumeJob(Reloaded, Error)
		&& Reloaded->CanResume() && Reloaded->bCancellationPending);
	TestTrue(TEXT("A server may finish while cancellation is pending"), Comfy->ResumeJob(Reloaded, Error));
	TestTrue(TEXT("Generation succeeded and only transfer failed"),
		Reloaded->CanResume() && !Reloaded->bCancellationPending && Reloaded->bGenerationCompleted && Reloaded->bTransferFailed);
	FString Record;
	TestTrue(TEXT("No signed URL on disk"), FFileHelper::LoadFileToString(Record, *(Folder / TEXT("job.json")))
		&& !Record.Contains(TEXT("fixture-secret")) && !Record.Contains(TEXT("workspace-fixture")));
	auto* Retry = UComfyJob::LoadRecord(Comfy, Folder);
	if (!TestTrue(TEXT("Transfer failure survives restart"), Retry && Retry->CanResume())) return false;
	Comfy->Jobs = {Retry};
	TestTrue(TEXT("Recover missing map"), Comfy->ResumeJob(Retry, Error) && Retry->Succeeded());
	TestTrue(TEXT("Named output bindings survive restart"), Retry->Outputs.Num() == 2
		&& Retry->Outputs[0].Role == TEXT("base_color") && Retry->Outputs[1].Name == TEXT("color"));
	TestEqual(TEXT("One paid request"), Page->Submissions, 1);
	TestEqual(TEXT("One explicit cancel, never replayed"), Page->Cancels, 1);
	TestEqual(TEXT("Retained completed transfer"), Page->First, 1);
	TestEqual(TEXT("Only missing transfer retried"), Page->Second, 2);
	TestFalse(TEXT("No generation replay on success"), Comfy->ResumeJob(Retry, Error));
	auto* Canceled = NewObject<UComfyJob>();
	Canceled->bCancellationPending = true;
	Canceled->ConfirmCanceled(TEXT("Canceled by the server."));
	TestTrue(TEXT("Confirmed cancellation is final"), Canceled->State == EComfyJobState::Canceled
		&& !Canceled->bCancellationPending && !Canceled->CanResume());
	return true;
}

#endif
