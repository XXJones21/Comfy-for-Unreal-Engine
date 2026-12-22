// Copyright Comfy Org. All Rights Reserved.
#pragma once
#include "CoreMinimal.h"
#include "Widgets/SCompoundWidget.h"

class UComfyJob;

namespace ComfyJobs
{
	bool CancelWithConfirmation(UComfyJob* Job);
	bool ConfirmSpend(FName Backend, const FText& Action, const FString& Price);
}

/** Recovery and credit reporting. No action in this view submits a new generation. */
class SComfyJobs final : public SCompoundWidget
{
public:
	SLATE_BEGIN_ARGS(SComfyJobs) {}
	SLATE_END_ARGS()
	void Construct(const FArguments& Args);

private:
	TSharedRef<SWidget> MakeRow(class UComfyJob* Job);
	FReply Export(bool bCsv);
	FText Notice;
};
