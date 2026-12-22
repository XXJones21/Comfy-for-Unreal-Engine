// Copyright Comfy Org. All Rights Reserved.

#include "ComfySubsystem.h"

#if WITH_DEV_AUTOMATION_TESTS

#include "ComfyJob.h"
#include "ComfySettings.h"
#include "ComfyWorkflow.h"
#include "HAL/PlatformTime.h"
#include "Misc/AutomationTest.h"
#include "Misc/CommandLine.h"
#include "Misc/FileHelper.h"
#include "Misc/Parse.h"
#include "Misc/Paths.h"

// Registered only by tools/test_comfy_backends.py, which supplies the loopback servers and a dummy key.
IMPLEMENT_COMPLEX_AUTOMATION_TEST(FComfyLoopbackTest, "Comfy.Backend.Loopback",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

void FComfyLoopbackTest::GetTests(TArray<FString>& Names, TArray<FString>& Commands) const
{
	int32 Port;
	if (FParse::Value(FCommandLine::Get(), TEXT("ComfyLoopbackTestPort="), Port) && Port > 0 && Port <= 65535)
	{
		Names.Add(TEXT("Workflow"));
		Commands.Add(LexToString(Port));
	}
}

bool FComfyLoopbackTest::RunTest(const FString& Parameters)
{
	UComfySubsystem* Comfy = UComfySubsystem::Get();
	if (!TestNotNull(TEXT("Subsystem loaded"), Comfy)) return false;
	UComfyWorkflow* Workflow = NewObject<UComfyWorkflow>();
	FString Error;
	const FString Bundle = TEXT(R"({
		"comfy_interface":{"version":1,
			"inputs":[{"name":"source","node_id":"1","input":"image","type":"File"}],
			"outputs":[{"name":"caption","node_id":"9","kind":"Text","role":"description"}]},
		"prompt":{"1":{"class_type":"LoadImage","inputs":{"image":""}},
			"9":{"class_type":"Caption","inputs":{"image":["1",0],"seed":9007199254740993,"B":3,"b":1,"gain":8.0}}}
	})");
	if (!Workflow->SetGraphFromJson(Bundle, true, Error))
	{
		AddError(Error);
		return false;
	}
	const FString Input = FPaths::ConvertRelativePathToFull(FPaths::ProjectSavedDir() / TEXT("Automation") / (TEXT("comfy-") + Parameters + TEXT(".png")));
	if (!TestTrue(TEXT("Fixture present"), FPaths::FileExists(Input))) return false;

	const FString Base = TEXT("http://127.0.0.1:") + Parameters;
	FComfyBackendProfile Native;
	Native.Name = FName(*(TEXT("MockNative") + Parameters));
	Native.BaseUrl = Base + TEXT("/native");
	Native.bFindLocalComfy = false;
	FComfyBackendProfile Denied = Native;
	Denied.Name = FName(*(TEXT("MockDenied") + Parameters));
	Denied.BaseUrl = Base + TEXT("/denied");
	FComfyBackendProfile V2 = Native;
	V2.Name = FName(*(TEXT("MockV2") + Parameters));
	V2.BaseUrl = Base + TEXT("/mounted");
	V2.Kind = EComfyBackendKind::Deployment;
	V2.ProjectId = TEXT("p-fixture");
	V2.ApiKeyEnvironmentVariable = TEXT("COMFY_UNREAL_MOCK_KEY");
	if (!TestTrue(TEXT("Use only fixture credentials"), Comfy->ResolveApiKey(V2) == TEXT("fixture-only") && Comfy->ResolveApiKey(Native).IsEmpty())) return false;

	FComfyBackendProfile Router = V2;
	Router.Name = FName(*(TEXT("MockRouter") + Parameters));
	Router.Kind = EComfyBackendKind::Router;
	Router.BaseUrl = Base + TEXT("/router");
	Router.ProjectId.Reset();
	FComfyBackendProfile NoSpend = Router;
	NoSpend.Name = FName(*(TEXT("MockNoSpend") + Parameters));
	NoSpend.bAllowCreditSpend = false;

	auto Settings = GetMutableDefault<UComfySettings>();
	const TArray<FName> Names = {Native.Name, Denied.Name, V2.Name, Router.Name, NoSpend.Name};
	for (FName Name : Names)
	{
		if (!TestNull(TEXT("No existing profile collision"), Settings->FindBackend(Name))) return false;
	}
	Settings->Backends.Append({Native, Denied, V2, Router, NoSpend});
	const double OldBatchLimit = Settings->RouterBatchCreditLimit;
	const double OldProjectLimit = Settings->RouterProjectCreditLimit;
	Settings->RouterBatchCreditLimit = Settings->RouterProjectCreditLimit = 0;
	const TMap<FString, FString> Values = {{TEXT("source"), Input}};
	auto Free = Comfy->RunWorkflowChecked(Workflow, Values, Native.Name, false);
	auto Refused = Comfy->RunWorkflowChecked(Workflow, Values, Denied.Name, false);
	auto Paid = Comfy->RunWorkflowChecked(Workflow, Values, V2.Name, true);
	const FString Request = TEXT(R"({"prompt":"fixture","seed":9007199254740993})");
	auto* Routed = Comfy->RunRouterModel(TEXT("provider/model"), Request, Router.Name);
	auto* Mixed = Comfy->RunRouterModel(TEXT("provider/mixed"), Request, Router.Name);
	auto* Ambiguous = Comfy->RunRouterModel(TEXT("provider/failed"), Request, Router.Name);
	// Both credit switches must be checked before uploading the selected image.
	auto* BlockedCall = Comfy->RunTatamiRouter(false, {}, 0, Input, Router.Name, false);
	auto* BlockedProfile = Comfy->RunTatamiRouter(false, {}, 0, Input, NoSpend.Name, true);
	for (const auto* Blocked : {BlockedCall, BlockedProfile})
	{
		TestTrue(TEXT("Refused Tatami request before submission"), Blocked && Blocked->State == EComfyJobState::Failed && Blocked->RemoteId.IsEmpty());
	}
	auto* FromText = Comfy->RunTatamiRouterWithQuote(true, TEXT("Weathered red brick"), 9007199254740991LL, {}, Router.Name, true,
		[](const FComfyCreditQuote& Quote) { return Quote.Source == TEXT("exact") && FMath::IsNearlyEqual(Quote.MaxCredits, 19.22); });
	auto* FromImage = Comfy->RunTatamiRouter(false, {}, 0, Input, Router.Name, true);
	// An artist changing the asset while uploads run should not change this job.
	Workflow->Outputs[0].Name = TEXT("after_submit");
	const double Deadline = FPlatformTime::Seconds() + 40.;
	ADD_LATENT_AUTOMATION_COMMAND(FFunctionLatentCommand([this, Comfy, Names, Free, Refused, Paid, Routed, Ambiguous, FromText,
		FromImage, Input, Settings, Deadline, OldBatchLimit, OldProjectLimit, Router, Request, Mixed, Phase = 0, Capped = (UComfyJob*)nullptr]() mutable
	{
		for (const auto* Job : {Free, Refused, Paid, Routed, Ambiguous, FromText, FromImage, Mixed, Capped})
			if (Job && !Job->IsFinished() && FPlatformTime::Seconds() < Deadline) return false;
		FString RecoveryError;
		if (Phase == 0 && FPlatformTime::Seconds() < Deadline)
		{
			// Throw away all in-memory state before recovery, including cached control links.
			const auto Reload = [this, Comfy](UComfyJob*& Current)
			{
				auto* Disk = UComfyJob::LoadRecord(Comfy, Current->GetOutputDirectory());
				if (!TestNotNull(TEXT("Read checkpoint"), Disk)) return;
				TestEqual(TEXT("Same request"), Disk->RemoteId, Current->RemoteId);
				TestEqual(TEXT("Same idempotency key"), Disk->IdempotencyKey, Current->IdempotencyKey);
				Comfy->Jobs.Remove(Current);
				Comfy->Jobs.Add(Disk);
				Current = Disk;
			};
			Reload(Paid);
			Reload(FromText);
			for (auto* Broken : {Paid, FromText})
			{
				TestTrue(TEXT("Only the transfer failed"), Broken->bGenerationCompleted && Broken->bTransferFailed && Broken->CanResume());
				TestTrue(TEXT("Resume without another paid POST"), Comfy->ResumeJob(Broken, RecoveryError));
			}
			Reload(Mixed);
			TestTrue(TEXT("Mesh chosen over thumbnail, alternatives deferred"), Mixed->Succeeded() && Mixed->Outputs.Num() == 4
				&& Mixed->Outputs[0].FileName == TEXT("output.glb") && FPaths::FileExists(Mixed->Outputs[0].LocalPath)
				&& !FPaths::FileExists(Mixed->GetOutputDirectory() / TEXT("output.stl")));
			Mixed->StudioInputs.Add(TEXT("previous_primary"), TEXT("output.glb"));
			Mixed->StudioInputs.Add(TEXT("primary_output"), TEXT("output.fbx"));
			TestTrue(TEXT("Try optional format"), Comfy->ResumeJob(Mixed, RecoveryError, true));
			++Phase;
			return false;
		}
		if (Phase == 1 && FPlatformTime::Seconds() < Deadline)
		{
			TestTrue(TEXT("Failed optional file retains primary"), Mixed->Succeeded() && Mixed->Outputs.Num() == 4
				&& Mixed->Outputs[0].FileName == TEXT("output.glb") && Mixed->StudioInputs.FindRef(TEXT("primary_output")) == TEXT("output.glb"));
			Mixed->StudioInputs.Add(TEXT("previous_primary"), TEXT("output.glb"));
			Mixed->StudioInputs.Add(TEXT("primary_output"), TEXT("output.stl"));
			TestTrue(TEXT("Collect optional format"), Comfy->ResumeJob(Mixed, RecoveryError, true));
			++Phase;
			return false;
		}
		if (Phase == 2 && FPlatformTime::Seconds() < Deadline)
		{
			TestTrue(TEXT("Collected download-only mesh"), Mixed->Succeeded() && Mixed->Outputs.Num() == 4
				&& Mixed->Outputs[0].FileName == TEXT("output.stl") && Mixed->Outputs[0].Role == TEXT("primary")
				&& Mixed->Outputs[0].ImportRule == EComfyImportRule::None && FPaths::FileExists(Mixed->Outputs[0].LocalPath));
			for (const TCHAR* File : {TEXT("job.json"), TEXT("result.json")})
			{
				FString Record;
				TestTrue(TEXT("No signed links in mixed history"), FFileHelper::LoadFileToString(Record, *(Mixed->GetOutputDirectory() / File))
					&& !Record.Contains(TEXT("sig=hidden-")));
			}
			Settings->RouterBatchCreditLimit = 19.22;
			TestTrue(TEXT("Exact quote fits"), Comfy->CheckRouterBudget(FromText->Credits.Quote, 1, RecoveryError));
			TestFalse(TEXT("Over-budget batch blocked"), Comfy->CheckRouterBudget(FromText->Credits.Quote, 2, RecoveryError));
			Settings->RouterBatchCreditLimit = 19;
			Capped = Comfy->RunRouterModel(TEXT("provider/capped"), Request, Router.Name);
			++Phase;
			return false;
		}
		Settings->RouterBatchCreditLimit = OldBatchLimit;
		Settings->RouterProjectCreditLimit = OldProjectLimit;
		Settings->Backends.RemoveAll([&Names](const FComfyBackendProfile& Profile) { return Names.Contains(Profile.Name); });
		TestTrue(TEXT("Quote blocked before dispatch"), Capped && Capped->State == EComfyJobState::Failed
			&& Capped->Credits.Quote.IsKnown() && !Capped->Credits.bSubmitted && Capped->RemoteId.IsEmpty());
		FString Restored;
		TestTrue(TEXT("API v2 restored the missing file"), FFileHelper::LoadFileToString(Restored, *(Paid->GetOutputDirectory() / TEXT("second.txt")))
			&& Restored == TEXT("restored"));
		TestTrue(TEXT("Deny unknown spend before upload"), Refused->State == EComfyJobState::Failed && Refused->RemoteId.IsEmpty());
		TestTrue(TEXT("Router job succeeded via trusted fallback links: ") + Routed->ErrorMessage, Routed->Succeeded());
		FComfyOutputFile Image;
		TestTrue(TEXT("Router image by name"), Routed->GetOutput(TEXT("image"), Image) && FPaths::FileExists(Image.LocalPath));
		TestTrue(TEXT("Ambiguous paid failure retains key"), Ambiguous->State == EComfyJobState::Failed && !Ambiguous->IdempotencyKey.IsEmpty());
		auto* FailedRecord = UComfyJob::LoadRecord(GetTransientPackage(), Ambiguous->GetOutputDirectory());
		TestTrue(TEXT("Replay key survives reload"), FailedRecord && FailedRecord->IdempotencyKey == Ambiguous->IdempotencyKey);
		TestEqual(TEXT("Job project"), Paid->ProjectId, FString(TEXT("p-fixture")));
		TestFalse(TEXT("Remember submission key"), Paid->IdempotencyKey.IsEmpty());
		for (UComfyJob* Job : {FromText, FromImage})
		{
			if (!TestNotNull(TEXT("Tatami job"), Job) || !TestTrue(TEXT("Tatami completed. ") + Job->ErrorMessage, Job->Succeeded())) continue;
			const bool bText = Job == FromText;
			const FString Folder = Job->GetOutputDirectory();
			auto* Saved = UComfyJob::LoadRecord(GetTransientPackage(), Folder);
			if (!TestNotNull(TEXT("Read Tatami history"), Saved)) continue;
			TestTrue(TEXT("Repeated billing headers represent one charge"), Saved->Credits.bSubmitted
				&& FMath::IsNearlyEqual(Saved->Credits.ReportedCredits, 19.22));
			if (bText) TestTrue(TEXT("Original quote survived recovery"), Saved->Credits.Quote.Source == TEXT("exact")
				&& FMath::IsNearlyEqual(Saved->Credits.Quote.MaxCredits, 19.22));
			TestEqual(TEXT("Tatami backend"), Saved->BackendKind, EComfyBackendKind::Router);
			TestEqual(TEXT("Tatami queue id"), Saved->RemoteId, FString(bText ? TEXT("queue-text") : TEXT("queue-image")));
			TestEqual(TEXT("Tatami model"), Saved->ModelId,
				FString(bText ? TEXT("comfy-cloud/comfy-tatami-text-to-material") : TEXT("comfy-cloud/comfy-tatami-image-to-material")));
			TestEqual(TEXT("Tatami workflow"), FPaths::GetBaseFilename(Saved->WorkflowSource),
				FString(bText ? TEXT("image_tatami_t2mat") : TEXT("image_tatami_i2mat")));
			TestTrue(TEXT("Tatami digest survived reload"), !Job->GraphSha256.IsEmpty() && Saved->GraphSha256 == Job->GraphSha256);
			if (bText)
			{
				TestEqual(TEXT("Tatami prompt"), Saved->Inputs.FindRef(TEXT("prompt")), FString(TEXT("Weathered red brick")));
				TestEqual(TEXT("Tatami exact seed"), Saved->Inputs.FindRef(TEXT("seed")), FString(TEXT("9007199254740991")));
			}
			else
			{
				TestTrue(TEXT("Tatami source stays local in history"), FPaths::IsSamePath(Saved->Inputs.FindRef(TEXT("image")), Input));
			}
			for (const TCHAR* File : {TEXT("job.json"), TEXT("result.json")})
			{
				FString Record;
				if (!FPaths::FileExists(Folder / File)) continue;
				TestTrue(TEXT("Read saved Tatami data"), FFileHelper::LoadFileToString(Record, *(Folder / File)));
				TestFalse(TEXT("No signed URLs or credentials in Tatami history"), Record.Contains(TEXT("sig=tatami-")) || Record.Contains(TEXT("fixture-only")));
			}
			TestEqual(TEXT("Full set of Tatami outputs"), Saved->Outputs.Num(), bText ? 6 : 5);
			for (const TCHAR* Key : {TEXT("basecolor"), TEXT("normal"), TEXT("roughness"), TEXT("ao"), TEXT("height"), TEXT("texture")})
			{
				const FString Name(Key);
				if (!bText && Name == TEXT("texture")) continue;
				FComfyOutputFile Map;
				if (!TestTrue(TEXT("Downloaded ") + Name, Saved->GetOutput(Name, Map))) continue;
				FString Role = Name;
				if (Name == TEXT("basecolor")) Role = TEXT("base_color");
				if (Name == TEXT("ao")) Role = TEXT("ambient_occlusion");
				TestEqual(TEXT("Portable role for ") + Name, Map.Role, Role);
				TestEqual(TEXT("Image kind for ") + Name, Map.Kind, EComfyOutputKind::Image);
				TestEqual(TEXT("PNG extension for ") + Name, FPaths::GetExtension(Map.LocalPath), FString(TEXT("png")));
				TArray<uint8> Bytes;
				// PNG IHDR stores bit depth directly after width and height.
				TestTrue(TEXT("PNG bit depth for ") + Name, FFileHelper::LoadFileToArray(Bytes, *Map.LocalPath)
					&& Bytes.Num() >= 26 && Bytes[0] == 0x89 && Bytes[24] == (Name == TEXT("height") ? 16 : 8));
			}
		}
		for (UComfyJob* Job : {Free, Paid})
		{
			if (!TestTrue(Job->Backend.ToString() + TEXT(" completed. ") + Job->ErrorMessage, Job->Succeeded())) continue;
			TestEqual(TEXT("Digest of wire graph"), Job->GraphSha256, Job->RemoteId);
			UComfyJob* Saved = UComfyJob::LoadRecord(GetTransientPackage(), Job->GetOutputDirectory());
			if (!TestNotNull(TEXT("Read job record"), Saved)) continue;
			TestEqual(TEXT("Durable graph digest"), Saved->GraphSha256, Job->RemoteId);
			FComfyOutputFile Output;
			if (!TestTrue(TEXT("Named output from snapshot"), Saved->GetOutput(TEXT("caption"), Output))) continue;
			TestEqual(TEXT("Role survives reload"), Output.Role, FString(TEXT("description")));
			FString Text;
			TestTrue(TEXT("Read result"), FFileHelper::LoadFileToString(Text, *Output.LocalPath));
			TestEqual(TEXT("Downloaded result"), Text, FString(TEXT("caption bytes")));
		}
		return true;
	}));
	return true;
}

#endif
