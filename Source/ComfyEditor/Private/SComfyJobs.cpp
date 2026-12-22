// Copyright Comfy Org. All Rights Reserved.
#include "SComfyJobs.h"
#include "ComfyEditorStyle.h"
#include "ComfyPrivacy.h"
#include "ComfyJob.h"
#include "ComfySubsystem.h"
#include "Misc/MessageDialog.h"
#include "Widgets/Input/SButton.h"
#include "Widgets/Layout/SBorder.h"
#include "Widgets/Layout/SBox.h"
#include "Widgets/Layout/SScrollBox.h"
#include "Widgets/SBoxPanel.h"
#include "Widgets/Text/STextBlock.h"

#define LOCTEXT_NAMESPACE "ComfyJobs"

bool ComfyJobs::CancelWithConfirmation(UComfyJob* Job)
{
	if (!Job || Job->IsFinished() || FApp::IsUnattended()) return false;
	const TWeakObjectPtr<UComfyJob> Weak(Job);
	const uint32 Attempt = Job->RecoveryAttempt;
	const FText Message = Job->bGenerationCompleted
		? LOCTEXT("CancelTransfer", "Stop downloading files? This cannot undo a completed generation or its charges.")
		: Job->CanDetach()
			? LOCTEXT("CancelRemote", "Request cancellation? The provider may still charge for work already started. To keep this request running, choose No and use Jobs > Detach.")
			: LOCTEXT("CancelRun", "Cancel this run? If a provider already received the request, it may still finish and charge for it.");
	if (FMessageDialog::Open(EAppMsgType::YesNo, Message, LOCTEXT("CancelTitle", "Stop this job?")) != EAppReturnType::Yes
		|| !Weak.IsValid() || Job->IsFinished() || Job->RecoveryAttempt != Attempt) return false;
	Job->Cancel();
	return true;
}

bool ComfyJobs::ConfirmSpend(FName Backend, const FText& Action, const FString& Price)
{
	const auto* Comfy = UComfySubsystem::Get();
	if (!Comfy || FApp::IsUnattended() || Comfy->GetActiveBackend() != Backend) return false;
	FComfyBackendProfile Profile;
	if (!Comfy->GetBackendProfile(Backend, Profile)) return false;
	if (!Profile.bAllowCreditSpend)
	{
		FMessageDialog::Open(EAppMsgType::Ok, LOCTEXT("Blocked", "This backend does not allow credit spending. Check its profile in Project Settings."));
		return false;
	}
	FText Identity = Comfy->GetBillingIdentity(Backend);
	FString Variable;
	const bool bUsesBrowser = Profile.Kind == EComfyBackendKind::Cloud && Profile.ProjectId.IsEmpty() &&
		(Comfy->GetApiKeySource(Profile, Variable) == EComfyApiKeySource::None || Comfy->IsApiKeyRefused(Profile));
	const auto Account = Comfy->GetCloudAccount();
	if (bUsesBrowser && Account.bSignedIn && !Account.Workspace.IsEmpty())
		Identity = ComfyPrivacy::Mask(FText::FromString(Account.Workspace), Identity);
	else if (!Profile.ProjectId.IsEmpty() && Profile.UsesApiV2())
		Identity = ComfyPrivacy::Mask(FText::Format(LOCTEXT("Project", "{0} · Project {1}"), Identity, FText::FromString(Profile.ProjectId)), Identity);
	const FText Message = FText::Format(LOCTEXT("Confirm", "{0}\n\n{1}\n{2}\n{3}\n\nContinue with this billing source?"),
		Action, ComfyPrivacy::Backend(Backend), Identity, FText::FromString(Price));
	if (FMessageDialog::Open(EAppMsgType::YesNo, Message, LOCTEXT("Spend", "Confirm generation")) != EAppReturnType::Yes) return false;
	return Comfy->GetActiveBackend() == Backend && (!bUsesBrowser || Comfy->GetCloudAccount().WorkspaceId == Account.WorkspaceId);
}

void SComfyJobs::Construct(const FArguments& Args)
{
	auto* Comfy = UComfySubsystem::Get();
	const auto& Style = FComfyEditorStyle::Get();
	auto Rows = SNew(SScrollBox);
	auto Jobs = Comfy ? Comfy->GetJobs() : TArray<UComfyJob*>();
	// Actionable transfers and active runs before completed history, newest first.
	for (bool bActionable : {true, false})
	{
		for (int32 Index = Jobs.Num()-1; Index >= 0; --Index)
		{
			auto* Job = Jobs[Index];
			if (Job && bActionable == (!Job->IsFinished() || Job->CanResume()))
				Rows->AddSlot().Padding(0,0,0,4)[MakeRow(Job)];
		}
	}
	if (Jobs.IsEmpty()) Rows->AddSlot()[SNew(STextBlock).Text(LOCTEXT("Empty", "No runs in this project yet."))];
	ChildSlot
	[SNew(SBox).WidthOverride(480.f).MaxDesiredHeight(520.f).Padding(14)
		[SNew(SVerticalBox)
		+ SVerticalBox::Slot().AutoHeight()
		[SNew(STextBlock).TextStyle(&Style, "Comfy.Text.Title").Text(LOCTEXT("Jobs", "Project jobs"))]
		+ SVerticalBox::Slot().AutoHeight().Padding(0,6,0,12)
		[SNew(STextBlock).AutoWrapText(true).TextStyle(&Style, "Comfy.Text.Muted")
			.Text(LOCTEXT("Instructions","Detach leaves a remote request running and it may still cost credits. Resume checks the original request and retries missing files. It never submits another generation."))]
		+ SVerticalBox::Slot().AutoHeight()
		[SNew(SBox).MaxDesiredHeight(320.f)[Rows]]
		+ SVerticalBox::Slot().AutoHeight().Padding(0,8,0,0)
		[SNew(SHorizontalBox)
			+ SHorizontalBox::Slot().VAlign(VAlign_Center)
			[SNew(STextBlock).Text(LOCTEXT("Report","Export credit report"))]
			+ SHorizontalBox::Slot().AutoWidth()
			[SNew(SButton).OnClicked(this,&SComfyJobs::Export,true).Text(LOCTEXT("Csv","CSV"))]
			+ SHorizontalBox::Slot().AutoWidth().Padding(6,0,0,0)
			[SNew(SButton).OnClicked(this,&SComfyJobs::Export,false).Text(LOCTEXT("Json","JSON"))]]
		+ SVerticalBox::Slot().AutoHeight().Padding(0,6,0,0)
		[SNew(STextBlock).AutoWrapText(true).Text_Lambda([this](){ return ComfyPrivacy::Status(Notice,false); })]]];
}

FReply SComfyJobs::Export(bool bCsv)
{
	FString Path;
	auto* Comfy = UComfySubsystem::Get();
	Notice = Comfy && Comfy->ExportCreditReport(bCsv, Path)
		? ComfyPrivacy::Mask(FText::FromString(Path), LOCTEXT("Exported","Credit report saved."))
		: LOCTEXT("ExportFailed","Could not save the credit report.");
	return FReply::Handled();
}

TSharedRef<SWidget> SComfyJobs::MakeRow(UComfyJob* Job)
{
	const auto& Style = FComfyEditorStyle::Get();
	const TWeakObjectPtr<UComfyJob> Weak(Job);
	const auto Action = [this,Weak](const FText& Label, int32 Task)
	{
		return SNew(SButton).Text(Label)
			.Visibility_Lambda([Weak,Task]()
			{
				const auto* Current = Weak.Get();
				return Current && (Task == 0 ? Current->CanResume() : Task == 1 ? Current->CanDetach() : !Current->IsFinished())
					? EVisibility::Visible : EVisibility::Collapsed;
			})
			.OnClicked_Lambda([this,Weak,Task]()
			{
				auto* Current = Weak.Get();
				auto* Comfy = UComfySubsystem::Get();
				if (!Current || !Comfy) return FReply::Handled();
				FString Error;
				if (Task == 2)
				{
					const auto KeepAlive = SharedThis(this);
					if (!ComfyJobs::CancelWithConfirmation(Current)) return FReply::Handled();
					Notice = LOCTEXT("CancelRequest","Stopped local work. Remote cancellation and billing may still be pending.");
				}
				else if (Task == 0 ? Comfy->ResumeJob(Current, Error) : Comfy->DetachJob(Current, Error))
					Notice = Task == 0 ? LOCTEXT("Resumed","Checking the existing request.") : LOCTEXT("Detached","Detached. Use Resume to check again.");
				else Notice = FText::FromString(Error);
				return FReply::Handled();
			});
	};
	return SNew(SBorder).BorderImage(Style.GetBrush("Comfy.Home.Surface")).Padding(8)
	[SNew(SHorizontalBox)
	+ SHorizontalBox::Slot().VAlign(VAlign_Center)
	[SNew(SVerticalBox)
		+ SVerticalBox::Slot().AutoHeight()
		[SNew(STextBlock).TextStyle(&Style, "Comfy.Text.Title").OverflowPolicy(ETextOverflowPolicy::Ellipsis)
			.Text_Lambda([Weak](){
				const auto* Current = Weak.Get();
				if (!Current) return FText::GetEmpty();
				return FText::Format(LOCTEXT("Title","{0} · {1}"), FText::FromString(Current->JobId.Right(6)),
					ComfyPrivacy::Mask(FText::FromString(Current->Title), ComfyPrivacy::Backend(Current->Backend)));
			})]
		+ SVerticalBox::Slot().AutoHeight()
		[SNew(STextBlock).TextStyle(&Style,"Comfy.Text.Muted").AutoWrapText(true)
			.Text_Lambda([Weak](){
				const auto* Current = Weak.Get();
				if (!Current) return FText::GetEmpty();
				const FString State = Current->bCancellationPending ? TEXT("Cancellation unconfirmed") :
					Current->bTransferFailed ? TEXT("Generation complete · transfer failed") : Current->GetStateText();
				return FText::Format(LOCTEXT("Summary","{0} · {1} · {2}"), ComfyPrivacy::Backend(Current->Backend),
					FText::FromString(State), FText::FromString(Current->Credits.Describe()));
			})]]
	+ SHorizontalBox::Slot().VAlign(VAlign_Center).AutoWidth().Padding(4,0)[Action(LOCTEXT("Resume","Resume"),0)]
	+ SHorizontalBox::Slot().VAlign(VAlign_Center).AutoWidth().Padding(4,0)[Action(LOCTEXT("Detach","Detach"),1)]
	+ SHorizontalBox::Slot().VAlign(VAlign_Center).AutoWidth()[Action(LOCTEXT("Cancel","Cancel"),2)]];
}

#undef LOCTEXT_NAMESPACE
