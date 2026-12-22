// Copyright Comfy Org. All Rights Reserved.
#include "ComfyCreditLedger.h"
#include "ComfyJob.h"
#include "ComfyJson.h"
#include "ComfyPrivacyFilter.h"
#include "ComfySettings.h"
#include "ComfySubsystem.h"
#include "HAL/FileManager.h"
#include "Misc/FileHelper.h"
#include "Misc/Paths.h"

namespace ComfyLedgerPrivate
{
	static FString HistoryDirectory()
	{
		return FPaths::ProjectSavedDir() / TEXT("Comfy/Jobs");
	}

	static FString Label(FString Value)
	{
		// Remote identifiers and local profile names are untrusted. Don't export
		// URLs or control characters, or feed a formula to a spreadsheet reader.
		Value.TrimStartAndEndInline();
		if (Value.Contains(TEXT("://")) || Value.Contains(TEXT("?")) || Value.Len() > 512) return TEXT("[redacted]");
		for (const TCHAR C : Value) if (C < 32) return TEXT("[redacted]");
		return ComfyPrivacyFilter::SafeText(Value);
	}

	static FString CsvField(FString Value)
	{
		if (!Value.IsEmpty() && FCString::Strchr(TEXT("=+-@"), Value[0])) Value = TEXT("'") + Value;
		return TEXT("\"") + Value.Replace(TEXT("\""), TEXT("\"\"")) + TEXT("\"");
	}
}

FComfyCreditLedger::FComfyCreditLedger(const TArray<UComfyJob*>& Jobs, const FString& HistoryDirectory)
{
	TSet<FString> Loaded;
	TMap<FString, int32> ByKey, ByRemote;
	auto Add = [&](FRow Row, const FString& Idempotency)
	{
		if (Row.Kind != TEXT("Router")) { Rows.Add(MoveTemp(Row)); return; }
		const FString Prefix = Row.Backend.ToLower() + TEXT("\n");
		const int32* Existing = Idempotency.IsEmpty() ? nullptr : ByKey.Find(Prefix + Idempotency);
		if (!Existing && !Row.RemoteId.IsEmpty()) Existing = ByRemote.Find(Prefix + Row.RemoteId);
		const int32 Index = Existing ? *Existing : Rows.Num();
		if (!Idempotency.IsEmpty()) ByKey.Add(Prefix + Idempotency, Index);
		if (!Row.RemoteId.IsEmpty()) ByRemote.Add(Prefix + Row.RemoteId, Index);
		if (Index == Rows.Num()) { Rows.Add(MoveTemp(Row)); return; }

		// Queue status, result polling and replays all describe one billable run.
		FRow& Original = Rows[Index];
		if (Original.RemoteId.IsEmpty()) Original.RemoteId = Row.RemoteId;
		Original.bActive |= Row.bActive;
		Original.Credits.bSubmitted |= Row.Credits.bSubmitted;
		Original.Credits.bRejectedBeforeDispatch &= Row.Credits.bRejectedBeforeDispatch;
		if (Row.Credits.Quote.MaxCredits > Original.Credits.Quote.MaxCredits) Original.Credits.Quote = Row.Credits.Quote;
		Original.Credits.ReportedCredits = FMath::Max(Original.Credits.ReportedCredits, Row.Credits.ReportedCredits);
	};

	for (const UComfyJob* Job : Jobs)
	{
		if (!Job || Loaded.Contains(Job->JobId)) continue;
		Loaded.Add(Job->JobId);
		// A detached generation can continue on the server. Hold that reservation
		// until the result is known, even when the editor restarts during polling.
		const bool bActive = !Job->IsFinished() || (Job->State == EComfyJobState::Interrupted && !Job->bGenerationCompleted);
		Add({Job->JobId, Job->Backend.ToString(), StaticEnum<EComfyBackendKind>()->GetNameStringByValue(int64(Job->BackendKind)),
			Job->ModelId, Job->RemoteId, ComfyTypes::StateToString(Job->State), Job->CreatedAt.ToIso8601(),
			Job->Credits, bActive}, Job->IdempotencyKey);
	}
	if (HistoryDirectory.IsEmpty()) return;
	// The Studio list only holds recent jobs. Include older records and runs cleared
	// from that list without constructing UObjects or reading any generated media.
	TArray<FString> Directories;
	IFileManager::Get().FindFiles(Directories, *(HistoryDirectory / TEXT("*")), false, true);
	for (const FString& Directory : Directories)
	{
		if (Loaded.Contains(Directory)) continue;
		const FString Path = HistoryDirectory / Directory / TEXT("job.json");
		if (!FPaths::FileExists(Path)) continue;
		FString Text, Idempotency;
		TSharedPtr<FJsonObject> Json;
		FRow Row;
		Row.JobId = Directory;
		if (!FFileHelper::LoadFileToString(Text, *Path) || !ComfyJson::Parse(Text, Json)
			|| !Json->TryGetStringField(TEXT("backend_kind"), Row.Kind))
		{
			++Unreadable;
			continue;
		}
		Json->TryGetStringField(TEXT("backend"), Row.Backend);
		Json->TryGetStringField(TEXT("model_id"), Row.ModelId);
		Json->TryGetStringField(TEXT("remote_id"), Row.RemoteId);
		Json->TryGetStringField(TEXT("state"), Row.State);
		Json->TryGetStringField(TEXT("created_at"), Row.Created);
		Json->TryGetStringField(TEXT("idempotency_key"), Idempotency);
		Row.Credits.Read(Json);
		bool bCompleted = false;
		Json->TryGetBoolField(TEXT("generation_completed"), bCompleted);
		Row.bActive = !bCompleted && (Row.State == TEXT("Interrupted") || Row.State == TEXT("Queued")
			|| Row.State == TEXT("Running") || Row.State == TEXT("Pending") || Row.State == TEXT("Uploading"));
		Add(MoveTemp(Row), Idempotency);
	}
	Rows.Sort([](const FRow& A, const FRow& B) { return A.JobId < B.JobId; });
}

bool FComfyCreditLedger::Allows(const FComfyCreditQuote& Quote, int32 Count, double BatchLimit, double ProjectLimit, FString& Error) const
{
	Error.Reset();
	if (Count <= 0 || BatchLimit < 0 || ProjectLimit < 0 || !FMath::IsFinite(BatchLimit) || !FMath::IsFinite(ProjectLimit))
		Error = TEXT("Check the batch size and Router credit limits.");
	else if (BatchLimit == 0 && ProjectLimit == 0) return true;
	else if (!Quote.IsKnown() || !FMath::IsFinite(Quote.MaxCredits * Count))
		Error = TEXT("A Router credit limit is enabled and the price is unknown. No generation was submitted.");
	else if (ProjectLimit > 0 && Unreadable > 0)
		Error = TEXT("The Router project budget cannot be checked because a job record is unreadable.");
	if (!Error.IsEmpty()) return false;

	double Batch = Quote.MaxCredits * Count, Project = Batch;
	for (const FRow& Row : Rows)
	{
		const FComfyJobCredits& Value = Row.Credits;
		if (Row.Kind != TEXT("Router") || !Value.bSubmitted || (Value.bRejectedBeforeDispatch && Value.ReportedCredits < 0)) continue;
		if (ProjectLimit == 0 && !Row.bActive) continue;
		const double Cost = Value.ReportedCredits >= 0 ? Value.ReportedCredits : Value.Quote.MaxCredits;
		if (Cost < 0)
		{
			Error = TEXT("A previous Router request has no known cost or quote. Check its billing before continuing with a credit limit.");
			return false;
		}
		if (Row.bActive) Batch += Cost;
		Project += Cost;
	}
	// Do not reject an exact decimal boundary because of binary rounding.
	if (BatchLimit > 0 && Batch > BatchLimit + 1.e-9)
		Error = TEXT("This batch and other active Router runs exceed the batch credit limit.");
	else if (ProjectLimit > 0 && Project > ProjectLimit + 1.e-9)
		Error = TEXT("This request exceeds the project's Router credit limit, including reserved quotes.");
	return Error.IsEmpty();
}

FString FComfyCreditLedger::Report(bool bCsv) const
{
	using namespace ComfyLedgerPrivate;
	auto Root = MakeShared<FJsonObject>();
	TArray<TSharedPtr<FJsonValue>> Items;
	FString Csv = TEXT("job_id,created_at,backend_kind,backend,model_id,remote_id,state,quote_source,min_credits,max_credits,reported_credits\r\n");
	double Reported = 0;
	int32 Unknown = 0, Cloud = 0;
	for (const FRow& Row : Rows)
	{
		const bool bRouter = Row.Kind == TEXT("Router");
		const bool bKnown = bRouter && Row.Credits.Quote.IsKnown();
		const bool bReported = bRouter && Row.Credits.ReportedCredits >= 0;
		if (bReported) Reported += Row.Credits.ReportedCredits;
		else if (bRouter && !Row.Credits.bRejectedBeforeDispatch && (Row.Credits.bSubmitted || !Row.RemoteId.IsEmpty())) ++Unknown;
		if (Row.Kind == TEXT("Cloud")) ++Cloud;
		if (bCsv)
		{
			for (const FString* Field : {&Row.JobId, &Row.Created, &Row.Kind, &Row.Backend, &Row.ModelId, &Row.RemoteId, &Row.State})
				Csv += CsvField(Label(*Field)) + TEXT(",");
			Csv += bRouter ? Row.Credits.Quote.Source : FString();
			Csv += TEXT(",") + (bKnown ? ComfyJson::FloatString(Row.Credits.Quote.MinCredits) : FString());
			Csv += TEXT(",") + (bKnown ? ComfyJson::FloatString(Row.Credits.Quote.MaxCredits) : FString());
			Csv += TEXT(",") + (bReported ? ComfyJson::FloatString(Row.Credits.ReportedCredits) : FString()) + TEXT("\r\n");
			continue;
		}
		auto Item = MakeShared<FJsonObject>();
		Item->SetStringField(TEXT("job_id"), Label(Row.JobId));
		Item->SetStringField(TEXT("created_at"), Label(Row.Created));
		Item->SetStringField(TEXT("backend_kind"), Label(Row.Kind));
		Item->SetStringField(TEXT("backend"), Label(Row.Backend));
		Item->SetStringField(TEXT("model_id"), Label(Row.ModelId));
		Item->SetStringField(TEXT("remote_id"), Label(Row.RemoteId));
		Item->SetStringField(TEXT("state"), Label(Row.State));
		if (bRouter) Row.Credits.Write(Item);
		Items.Add(MakeShared<FJsonValueObject>(Item));
	}
	if (bCsv) return Csv;
	Root->SetNumberField(TEXT("router_reported_credits"), Reported);
	Root->SetNumberField(TEXT("router_unreported_runs"), Unknown);
	Root->SetNumberField(TEXT("cloud_workflow_runs"), Cloud);
	Root->SetNumberField(TEXT("unreadable_records"), Unreadable);
	Root->SetArrayField(TEXT("jobs"), MoveTemp(Items));
	return ComfyJson::Write(Root);
}

bool UComfySubsystem::CheckRouterBudget(const FComfyCreditQuote& Quote, int32 Count, FString& Error) const
{
	const auto* Settings = GetDefault<UComfySettings>();
	const double Batch = Settings->RouterBatchCreditLimit;
	const double Project = Settings->RouterProjectCreditLimit;
	if (Batch == 0 && Project == 0 && Count > 0) { Error.Reset(); return true; }
	return FComfyCreditLedger(GetJobs(), ComfyLedgerPrivate::HistoryDirectory())
		.Allows(Quote, Count, Batch, Project, Error);
}

FString UComfySubsystem::GetCreditReport(bool bCsv) const
{
	return FComfyCreditLedger(GetJobs(), ComfyLedgerPrivate::HistoryDirectory()).Report(bCsv);
}

bool UComfySubsystem::ExportCreditReport(bool bCsv, FString& OutPath) const
{
	OutPath.Reset();
	const FString Folder = FPaths::ConvertRelativePathToFull(FPaths::ProjectSavedDir() / TEXT("Comfy/Reports"));
	if (!IFileManager::Get().MakeDirectory(*Folder, true)) return false;
	const FString Path = Folder / (TEXT("credits-") + FGuid::NewGuid().ToString(EGuidFormats::Digits) + (bCsv ? TEXT(".csv") : TEXT(".json")));
	if (!FFileHelper::SaveStringToFile(GetCreditReport(bCsv), *Path, FFileHelper::EEncodingOptions::ForceUTF8WithoutBOM))
		return false;
	OutPath = Path;
	return true;
}
