// Copyright Comfy Org. All Rights Reserved.
#pragma once

#include "CoreMinimal.h"

class FJsonObject;

/** Comfy Router list price for one request. Unknown and a known zero are distinct. */
struct COMFYCORE_API FComfyCreditQuote
{
	FString Source = TEXT("unknown");
	double MinCredits = -1;
	double MaxCredits = -1;

	bool IsKnown() const;
	FString Describe(int32 Count = 1) const;
	FString ToJson(int32 Count = 1) const;
	static FComfyCreditQuote Parse(const TSharedPtr<FJsonObject>& Estimate);
};

/** A result header can arrive twice (status and result). It belongs to the request, never the poll. */
struct COMFYCORE_API FComfyJobCredits
{
	FComfyCreditQuote Quote;
	double ReportedCredits = -1;
	bool bSubmitted = false;
	bool bRejectedBeforeDispatch = false;

	FString Describe() const;
	void ReadReported(const FString& Header);
	void Write(const TSharedRef<FJsonObject>& Record) const;
	void Read(const TSharedPtr<FJsonObject>& Record);
};
