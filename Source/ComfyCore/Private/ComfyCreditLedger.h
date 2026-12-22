// Copyright Comfy Org. All Rights Reserved.
#pragma once

#include "ComfyCredits.h"

class UComfyJob;

/** A projection of the job records. Deliberately excludes the provider payload, inputs and output links. */
class FComfyCreditLedger
{
public:
	explicit FComfyCreditLedger(const TArray<UComfyJob*>& Jobs, const FString& HistoryDirectory = {});
	bool Allows(const FComfyCreditQuote& Quote, int32 Count, double BatchLimit, double ProjectLimit, FString& Error) const;
	FString Report(bool bCsv) const;

private:
	struct FRow
	{
		FString JobId, Backend, Kind, ModelId, RemoteId, State, Created;
		FComfyJobCredits Credits;
		bool bActive = false;
	};
	TArray<FRow> Rows;
	int32 Unreadable = 0;
};
