// Copyright Comfy Org. All Rights Reserved.
#include "ComfyCredits.h"
#include "ComfyJson.h"
#include "Dom/JsonObject.h"

namespace ComfyCreditPrivate
{
	// /estimate gives ranges in USD. Convert only those ranges. Exact quotes and
	// X-Comfy-Credits-Used are already in credits. See docs.comfy.org/development/comfy-router/billing.
	constexpr double CreditsPerDollar = 211.0;

	static bool Amount(const FString& Text, double& Value)
	{
		const FString Number = Text.TrimStartAndEnd();
		if (Number.IsEmpty() || Number.Len() > 64 || Number.StartsWith(TEXT(".")) || Number.EndsWith(TEXT("."))) return false;
		bool bDecimal = false;
		for (const TCHAR C : Number)
		{
			if (C == '.' && !bDecimal) bDecimal = true;
			else if (C < '0' || C > '9') return false;
		}
		return LexTryParseString(Value, *Number) && FMath::IsFinite(Value) && Value >= 0;
	}

	static bool ReadAmount(const FJsonObject& Object, const TCHAR* Name, double& Value)
	{
		if (Object.HasTypedField<EJson::Number>(Name))
			return Object.TryGetNumberField(Name, Value) && FMath::IsFinite(Value) && Value >= 0;
		FString Text;
		return Object.HasTypedField<EJson::String>(Name) && Object.TryGetStringField(Name, Text) && Amount(Text, Value);
	}

	static TSharedRef<FJsonObject> QuoteJson(const FComfyCreditQuote& Quote, int32 Count)
	{
		auto Value = MakeShared<FJsonObject>();
		const bool bValid = Quote.IsKnown() && Count > 0 && FMath::IsFinite(Quote.MaxCredits * Count);
		Value->SetStringField(TEXT("source"), bValid ? Quote.Source : FString(TEXT("unknown")));
		Value->SetNumberField(TEXT("count"), Count);
		if (bValid)
		{
			Value->SetNumberField(TEXT("min_credits"), Quote.MinCredits * Count);
			Value->SetNumberField(TEXT("max_credits"), Quote.MaxCredits * Count);
		}
		return Value;
	}
}

bool FComfyCreditQuote::IsKnown() const
{
	if (!FMath::IsFinite(MinCredits) || !FMath::IsFinite(MaxCredits) || MinCredits < 0 || MaxCredits < MinCredits) return false;
	return (Source == TEXT("exact") && MinCredits == MaxCredits) || Source == TEXT("estimated")
		|| (Source == TEXT("free") && MaxCredits == 0);
}

FComfyCreditQuote FComfyCreditQuote::Parse(const TSharedPtr<FJsonObject>& Estimate)
{
	using namespace ComfyCreditPrivate;
	FString Kind;
	if (!Estimate || !Estimate->TryGetStringField(TEXT("source"), Kind)) return {};
	FComfyCreditQuote Result;
	Result.Source = Kind;
	if (Kind.Equals(TEXT("exact"), ESearchCase::CaseSensitive))
	{
		if (!ReadAmount(*Estimate, TEXT("credits"), Result.MaxCredits)) return {};
		Result.MinCredits = Result.MaxCredits;
	}
	else if (Kind.Equals(TEXT("estimated"), ESearchCase::CaseSensitive))
	{
		FString Currency;
		if ((Estimate->TryGetStringField(TEXT("currency"), Currency) && Currency != TEXT("USD"))
			|| !ReadAmount(*Estimate, TEXT("min_amount"), Result.MinCredits)
			|| !ReadAmount(*Estimate, TEXT("max_amount"), Result.MaxCredits)) return {};
		Result.MinCredits *= CreditsPerDollar;
		Result.MaxCredits *= CreditsPerDollar;
	}
	else if (Kind.Equals(TEXT("free"), ESearchCase::CaseSensitive))
	{
		if (!ReadAmount(*Estimate, TEXT("amount"), Result.MaxCredits)) return {};
		Result.MinCredits = 0;
	}
	else return {};
	return Result.IsKnown() ? Result : FComfyCreditQuote{};
}

FString FComfyCreditQuote::Describe(int32 Count) const
{
	if (!IsKnown() || Count < 1 || !FMath::IsFinite(MaxCredits * Count)) return TEXT("Unknown credit cost");
	if (Source == TEXT("free")) return TEXT("Free (quoted)");
	if (Source == TEXT("exact")) return FString::Printf(TEXT("%s credits (exact quote)"), *FString::SanitizeFloat(MaxCredits * Count, 0));
	return FString::Printf(TEXT("%s to %s credits (estimated)"), *FString::SanitizeFloat(MinCredits * Count, 0),
		*FString::SanitizeFloat(MaxCredits * Count, 0));
}

FString FComfyCreditQuote::ToJson(int32 Count) const
{
	return ComfyJson::Write(ComfyCreditPrivate::QuoteJson(*this, Count));
}

FString FComfyJobCredits::Describe() const
{
	if (ReportedCredits >= 0) return FString::Printf(TEXT("%s credits reported"), *FString::SanitizeFloat(ReportedCredits, 0));
	if (bRejectedBeforeDispatch) return TEXT("Rejected before dispatch");
	return Quote.Describe();
}

void FComfyJobCredits::ReadReported(const FString& Header)
{
	double Amount = 0;
	if (ComfyCreditPrivate::Amount(Header, Amount)) ReportedCredits = Amount;
}

void FComfyJobCredits::Write(const TSharedRef<FJsonObject>& Record) const
{
	auto Value = ComfyCreditPrivate::QuoteJson(Quote, 1);
	Value->SetBoolField(TEXT("submitted"), bSubmitted);
	if (bRejectedBeforeDispatch) Value->SetBoolField(TEXT("rejected_before_dispatch"), true);
	if (ReportedCredits >= 0) Value->SetNumberField(TEXT("reported_credits"), ReportedCredits);
	Record->SetObjectField(TEXT("credits"), Value);
}

void FComfyJobCredits::Read(const TSharedPtr<FJsonObject>& Record)
{
	*this = {};
	const TSharedPtr<FJsonObject>* Value = nullptr;
	if (!Record || !Record->TryGetObjectField(TEXT("credits"), Value) || !Value || !*Value) return;
	const FJsonObject& Object = **Value;
	Object.TryGetBoolField(TEXT("submitted"), bSubmitted);
	Object.TryGetBoolField(TEXT("rejected_before_dispatch"), bRejectedBeforeDispatch);
	double Amount = -1;
	if (ComfyCreditPrivate::ReadAmount(Object, TEXT("reported_credits"), Amount)) ReportedCredits = Amount;
	if (!Object.TryGetStringField(TEXT("source"), Quote.Source)
		|| !ComfyCreditPrivate::ReadAmount(Object, TEXT("min_credits"), Quote.MinCredits)
		|| !ComfyCreditPrivate::ReadAmount(Object, TEXT("max_credits"), Quote.MaxCredits)
		|| !Quote.IsKnown()) Quote = {};
}
