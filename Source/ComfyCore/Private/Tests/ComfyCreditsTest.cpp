// Copyright Comfy Org. All Rights Reserved.
#include "ComfyCredits.h"

#if WITH_DEV_AUTOMATION_TESTS

#include "ComfyCreditLedger.h"
#include "ComfyJob.h"
#include "ComfyJson.h"
#include "HAL/FileManager.h"
#include "Misc/AutomationTest.h"
#include "Misc/FileHelper.h"
#include "Misc/Paths.h"
#include "Misc/ScopeExit.h"

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FComfyCreditsTest, "Comfy.Router.Credits",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FComfyCreditsTest::RunTest(const FString& Parameters)
{
	auto Parse = [](const TCHAR* Text)
	{
		TSharedPtr<FJsonObject> Object;
		ComfyJson::Parse(Text, Object);
		return FComfyCreditQuote::Parse(Object);
	};
	const auto Exact = Parse(TEXT(R"({"source":"exact","amount":"0.1","credits":"21.1"})"));
	const auto Range = Parse(TEXT(R"({"source":"estimated","min_amount":"0.1","max_amount":0.2})"));
	const auto Free = Parse(TEXT(R"({"source":"free","amount":"0"})"));
	const auto Unknown = Parse(TEXT(R"({"source":"unknown","reason":"byok"})"));
	TestEqual(TEXT("Prefer supplied exact credits"), Exact.MaxCredits, 21.1);
	TestTrue(TEXT("Range USD converted to credits"), FMath::IsNearlyEqual(Range.MinCredits, 21.1) && FMath::IsNearlyEqual(Range.MaxCredits, 42.2));
	TestTrue(TEXT("Free distinct from absent"), Free.IsKnown() && Free.MaxCredits == 0 && !Unknown.IsKnown());
	TestFalse(TEXT("Never guess a new price type"), Parse(TEXT(R"({"source":"special","credits":4})")).IsKnown());
	TestFalse(TEXT("Reject negative credits"), Parse(TEXT(R"({"source":"exact","credits":-1})")).IsKnown());
	TestFalse(TEXT("Reject reversed ranges"), Parse(TEXT(R"({"source":"estimated","min_amount":2,"max_amount":1})")).IsKnown());
	TestFalse(TEXT("Reject malformed amounts"), Parse(TEXT(R"({"source":"free","amount":"0 credits"})")).IsKnown());
	TSharedPtr<FJsonObject> Json;
	if (!TestTrue(TEXT("Batch quote JSON"), ComfyJson::Parse(Range.ToJson(2), Json))) return false;
	TestTrue(TEXT("Batch includes both requests"), FMath::IsNearlyEqual(Json->GetNumberField(TEXT("max_credits")), 84.4));

	FComfyJobCredits Cost;
	Cost.Quote = Range;
	Cost.bSubmitted = true;
	Cost.ReadReported(TEXT(""));
	TestTrue(TEXT("Missing header means unavailable"), Cost.ReportedCredits < 0);
	Cost.ReadReported(TEXT("0"));
	TestEqual(TEXT("Zero is reported"), Cost.ReportedCredits, 0.);
	Cost.ReadReported(TEXT("9.25"));
	Cost.ReadReported(TEXT("9.25"));
	Cost.ReadReported(TEXT("9.25, 9.25"));
	Cost.ReadReported(TEXT("-1"));
	Cost.ReadReported(TEXT(""));
	TestEqual(TEXT("Replay and missing headers preserve one charge"), Cost.ReportedCredits, 9.25);
	auto* Job = NewObject<UComfyJob>();
	Job->JobId = TEXT("example");
	Job->RemoteId = TEXT("remote-id");
	Job->IdempotencyKey = TEXT("hidden-retry-key");
	Job->Backend = FName(TEXT("Router A"));
	Job->BackendKind = EComfyBackendKind::Router;
	Job->State = EComfyJobState::Succeeded;
	Job->Credits = Cost;
	Job->Inputs.Add(TEXT("prompt"), TEXT("private-description"));
	Job->ModelId = TEXT("demo/model");
	if (!TestTrue(TEXT("Agent job JSON"), ComfyJson::Parse(Job->ToJson(), Json))) return false;
	FComfyJobCredits Restored;
	Restored.Read(Json);
	TestEqual(TEXT("Reported cost restored"), Restored.ReportedCredits, 9.25);
	TestTrue(TEXT("Estimated range restored"), Restored.bSubmitted && FMath::IsNearlyEqual(Restored.Quote.MaxCredits, 42.2));

	auto* Replay = NewObject<UComfyJob>();
	Replay->BackendKind = EComfyBackendKind::Router;
	Replay->Backend = Job->Backend;
	Replay->State = EComfyJobState::Succeeded;
	Replay->JobId = TEXT("replay");
	Replay->RemoteId = TEXT("another-id");
	Replay->IdempotencyKey = Job->IdempotencyKey;
	Replay->Credits = Cost;
	auto* Cloud = NewObject<UComfyJob>();
	Cloud->BackendKind = EComfyBackendKind::Cloud;
	Cloud->Backend = FName(TEXT("=formula"));
	Cloud->JobId = TEXT("cloud");
	Cloud->RemoteId = TEXT("https://storage.example/asset?sig=private");
	Cloud->Credits = Cost;
	auto* Active = NewObject<UComfyJob>();
	Active->JobId = TEXT("active");
	Active->BackendKind = EComfyBackendKind::Router;
	Active->Backend = FName(TEXT("Router B"));
	Active->IdempotencyKey = Job->IdempotencyKey;
	Active->RemoteId = Job->RemoteId;
	Active->Credits.Quote = Exact;
	Active->Credits.bSubmitted = true;
	const FComfyCreditLedger Ledger({Job, Replay, Active, Cloud});
	const FString Csv = Ledger.Report(true);
	TestTrue(TEXT("Spreadsheet-safe profile"), Csv.Contains(TEXT("'=formula")));
	TestFalse(TEXT("No private CSV metadata"), Csv.Contains(TEXT("hidden-retry-key")) || Csv.Contains(TEXT("private")));
	const FString Report = Ledger.Report(false);
	TestFalse(TEXT("No private JSON metadata"), Report.Contains(TEXT("hidden-retry-key")) || Report.Contains(TEXT("private")));
	if (!TestTrue(TEXT("Ledger JSON"), ComfyJson::Parse(Report, Json))) return false;
	TestEqual(TEXT("Replay counted once, separate backend preserved"), Json->GetArrayField(TEXT("jobs")).Num(), 3);
	TestEqual(TEXT("Reported total excludes estimates and Cloud"), Json->GetNumberField(TEXT("router_reported_credits")), 9.25);
	TestEqual(TEXT("Cloud counted separately"), Json->GetNumberField(TEXT("cloud_workflow_runs")), 1.);
	TestEqual(TEXT("Missing receipts tracked"), Json->GetNumberField(TEXT("router_unreported_runs")), 1.);
	FString Error;
	TestFalse(TEXT("Unknown quote with cap"), Ledger.Allows(Unknown, 1, 50, 0, Error));
	TestTrue(TEXT("Unknown quote without cap"), Ledger.Allows(Unknown, 1, 0, 0, Error));
	TestFalse(TEXT("Reject zero count"), Ledger.Allows(Free, 0, 0, 0, Error));
	TestTrue(TEXT("Exact boundary, active + two times upper range"), Ledger.Allows(Range, 2, 105.5, 114.75, Error));
	TestFalse(TEXT("Earlier reported cost included in project cap"), Ledger.Allows(Range, 2, 0, 114.74, Error));
	TestFalse(TEXT("Active job included before new batch"), Ledger.Allows(Range, 2, 105.49, 0, Error));
	Active->State = EComfyJobState::Interrupted;
	TestFalse(TEXT("Detach preserves the active reservation"), FComfyCreditLedger({Active}).Allows(Exact, 1, 40, 0, Error));
	Active->bGenerationCompleted = true;
	TestTrue(TEXT("Detached download has no generation left"), FComfyCreditLedger({Active}).Allows(Exact, 1, 40, 0, Error));

	const FString Dir = FPaths::AutomationTransientDir() / FGuid::NewGuid().ToString();
	const FString Old = Dir / TEXT("older");
	if (!IFileManager::Get().MakeDirectory(*Old, true)) return false;
	ON_SCOPE_EXIT { IFileManager::Get().DeleteDirectory(*Dir, false, true); };
	auto Record = MakeShared<FJsonObject>();
	Record->SetStringField(TEXT("backend_kind"), TEXT("Router"));
	Record->SetStringField(TEXT("state"), TEXT("Failed"));
	Cost.Write(Record);
	if (!FFileHelper::SaveStringToFile(ComfyJson::Write(Record), *(Old / TEXT("job.json")))) return false;
	const FComfyCreditLedger History({}, Dir);
	TestFalse(TEXT("Disk history included beyond the recent list"), History.Allows(Exact, 1, 0, 30, Error));
	TestTrue(TEXT("Known zero for a new request"), History.Allows(Free, 1, 0, 9.25, Error));
	Record->SetStringField(TEXT("state"), TEXT("Interrupted"));
	if (!FFileHelper::SaveStringToFile(ComfyJson::Write(Record), *(Old / TEXT("job.json")))) return false;
	TestFalse(TEXT("Older detached job still reserves batch credits"), FComfyCreditLedger({}, Dir).Allows(Exact, 1, 30, 0, Error));
	Record->SetBoolField(TEXT("generation_completed"), true);
	if (!FFileHelper::SaveStringToFile(ComfyJson::Write(Record), *(Old / TEXT("job.json")))) return false;
	TestTrue(TEXT("Recovered result releases batch reservation"), FComfyCreditLedger({}, Dir).Allows(Exact, 1, 30, 0, Error));
	TestFalse(TEXT("Recovered result retained in project total"), FComfyCreditLedger({}, Dir).Allows(Exact, 1, 0, 30, Error));
	return true;
}
#endif
