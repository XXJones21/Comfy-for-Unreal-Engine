// Copyright Comfy Org. All Rights Reserved.

#include "SComfyRunView.h"
#include "ComfyEditorStyle.h"
#include "ComfyPrivacy.h"
#include "ComfyStudioAccount.h"
#include "ComfySubsystem.h"
#include "Framework/Application/SlateApplication.h"
#include "Widgets/Images/SImage.h"
#include "Widgets/Input/SButton.h"
#include "Widgets/Input/SComboButton.h"
#include "Widgets/Layout/SBorder.h"
#include "Widgets/Layout/SBox.h"
#include "Widgets/Layout/SScrollBox.h"
#include "Widgets/SBoxPanel.h"
#include "Widgets/Text/STextBlock.h"

#define LOCTEXT_NAMESPACE "ComfyStudioAccount"

namespace ComfySidebar
{
	static const ISlateStyle& SidebarStyle() { return FComfyEditorStyle::Get(); }

	static TSharedRef<SWidget> SidebarIcon(FName Key, float Size = 17.f, FLinearColor Tint = FLinearColor::White)
	{
		return SNew(SBox).WidthOverride(Size).HeightOverride(Size)
			[SNew(SImage).Image(SidebarStyle().GetBrush(Key)).ColorAndOpacity(Tint)];
	}

	static FComfyCloudAccount Cloud()
	{
		const UComfySubsystem* Comfy = UComfySubsystem::Get();
		return Comfy ? Comfy->GetCloudAccount() : FComfyCloudAccount();
	}

	static FText Workspace()
	{
		if (ComfyPrivacy::Enabled()) return LOCTEXT("PrivateAccount", "Cloud account");
		const FString Name = Cloud().Workspace;
		return Name.IsEmpty() ? LOCTEXT("Cloud", "Comfy Cloud") : FText::FromString(Name);
	}

	static FName BackendIcon(FName Backend)
	{
		const UComfySubsystem* Comfy = UComfySubsystem::Get();
		FComfyBackendProfile Profile;
		return Comfy && Comfy->GetBackendProfile(Backend, Profile) && Profile.Kind == EComfyBackendKind::Local
			? TEXT("Comfy.Icon.Desktop") : TEXT("Comfy.Icon.Cloud");
	}

	static TSharedRef<SWidget> MenuRow(FName Symbol, const FText& Label, TFunction<void()> Action,
		bool bChecked = false, bool bEnabled = true)
	{
		return SNew(SButton).ButtonStyle(&SidebarStyle(), "Comfy.Home.Nav").ContentPadding(FMargin(9,8))
			.IsEnabled(bEnabled).ToolTipText(Label)
			.OnClicked_Lambda([Action]()
			{
				FSlateApplication::Get().DismissAllMenus();
				Action();
				return FReply::Handled();
			})
			[
				SNew(SHorizontalBox)
				+ SHorizontalBox::Slot().AutoWidth().VAlign(VAlign_Center)[SidebarIcon(Symbol)]
				+ SHorizontalBox::Slot().FillWidth(1).Padding(10,0).VAlign(VAlign_Center)
				[SNew(STextBlock).TextStyle(&SidebarStyle(),"Comfy.Home.NavText").Text(Label).OverflowPolicy(ETextOverflowPolicy::Ellipsis)]
				+ SHorizontalBox::Slot().AutoWidth().VAlign(VAlign_Center)
				[SNew(SBox).Visibility(bChecked ? EVisibility::Visible : EVisibility::Collapsed)[SidebarIcon("Comfy.Icon.Check",15)]]
			];
	}
}

TSharedRef<SWidget> SComfyRunView::BuildBackendSelector()
{
	using namespace ComfySidebar;
	const auto Expanded = [this]() { return bNarrow || bSidebarCollapsed ? EVisibility::Collapsed : EVisibility::Visible; };
	const auto Label = []()
	{
		const UComfySubsystem* Comfy = UComfySubsystem::Get();
		return Comfy && !Comfy->GetActiveBackend().IsNone() ? ComfyPrivacy::Backend(Comfy->GetActiveBackend()) : LOCTEXT("Pick", "Choose backend");
	};
	return SNew(SComboButton).ButtonStyle(&SidebarStyle(), "Comfy.Home.Nav")
		.HasDownArrow(false).ContentPadding(FMargin(10,8)).MenuPlacement(MenuPlacement_AboveAnchor)
		.ToolTipText_Lambda([Label]() { return FText::Format(LOCTEXT("BackendTip", "Change backend · {0}"), Label()); })
		.OnGetMenuContent(this, &SComfyRunView::BuildBackendMenu)
		.ButtonContent()
		[
			SNew(SHorizontalBox)
			+ SHorizontalBox::Slot().AutoWidth().VAlign(VAlign_Center)
			[SNew(SBox).WidthOverride(17).HeightOverride(17)[SNew(SImage).Image_Lambda([]() { return SidebarStyle().GetBrush(BackendIcon(NAME_None)); })]]
			+ SHorizontalBox::Slot().FillWidth(1).VAlign(VAlign_Center).Padding(10,0,0,0)
			[SNew(STextBlock).TextStyle(&SidebarStyle(),"Comfy.Home.NavText").Visibility_Lambda(Expanded).Text_Lambda(Label).OverflowPolicy(ETextOverflowPolicy::Ellipsis)]
			+ SHorizontalBox::Slot().AutoWidth().VAlign(VAlign_Center)
			[SNew(SBox).Visibility_Lambda(Expanded)[SidebarIcon("Comfy.Icon.Switch",15)]]
		];
}

TSharedRef<SWidget> SComfyRunView::BuildBackendMenu()
{
	using namespace ComfySidebar;
	const TSharedRef<SScrollBox> List = SNew(SScrollBox);
	if (const UComfySubsystem* Comfy = UComfySubsystem::Get())
	{
		for (const FName Name : Comfy->GetBackendNames())
		{
			List->AddSlot()[MenuRow(BackendIcon(Name), ComfyPrivacy::Backend(Name), [Name]()
			{
				if (UComfySubsystem* Current = UComfySubsystem::Get(); Current && Current->GetActiveBackend() != Name)
				{
					Current->SetActiveBackend(Name, true);
				}
			}, Name == Comfy->GetActiveBackend())];
		}
	}
	return SNew(SBox).WidthOverride(246)
	[
		SNew(SBorder).BorderImage(SidebarStyle().GetBrush("Comfy.Home.Surface")).Padding(8)
		[
			SNew(SVerticalBox)
			+ SVerticalBox::Slot().AutoHeight().Padding(9,6)
			[SNew(STextBlock).TextStyle(&SidebarStyle(), "Comfy.Home.Label").Text(LOCTEXT("Backend", "BACKEND"))]
			+ SVerticalBox::Slot().AutoHeight()[SNew(SBox).MaxDesiredHeight(280)[List]]
		]
	];
}

TSharedRef<SWidget> SComfyRunView::BuildAccountFooter()
{
	using namespace ComfySidebar;
	const auto Expanded = [this]() { return bNarrow || bSidebarCollapsed ? EVisibility::Collapsed : EVisibility::Visible; };
	const auto Credits = [State = Account]()
	{
		if (ComfyPrivacy::Enabled()) return LOCTEXT("PrivateCredits", "Hidden");
		const FComfyCloudAccount User = Cloud();
		return State->bHasCredits || User.Credits >= 0 ? FText::AsNumber(User.Credits) : LOCTEXT("UnknownCredits", "—");
	};
	return SNew(SVerticalBox)
		+ SVerticalBox::Slot().AutoHeight()
		[
			SNew(SBorder).BorderImage(SidebarStyle().GetBrush("Comfy.Home.Surface"))
			.Padding_Lambda([this]() { return bNarrow || bSidebarCollapsed ? FMargin(0) : FMargin(12); })
			.Visibility_Lambda([State = Account]() { return Cloud().bSignedIn || State->bPending ? EVisibility::Collapsed : EVisibility::Visible; })
			[
				SNew(SVerticalBox)
				+ SVerticalBox::Slot().AutoHeight()
				[
					SNew(SHorizontalBox).Visibility_Lambda(Expanded)
					+ SHorizontalBox::Slot().AutoWidth().VAlign(VAlign_Center)[SidebarIcon("ComfyUnreal.Icon",24)]
					+ SHorizontalBox::Slot().FillWidth(1).Padding(7,0,0,0).VAlign(VAlign_Center)
					[SNew(STextBlock).TextStyle(&SidebarStyle(),"Comfy.Text.Title").Text_Lambda([State = Account]() { return State->bWaitingForSession ? LOCTEXT("Opening","Comfy Cloud") : LOCTEXT("AccountTitle","Log in to Comfy"); })]
				]
				+ SVerticalBox::Slot().AutoHeight()
				[
					SNew(SBox).Padding(0,5,0,12).Visibility_Lambda(Expanded)
					[SNew(STextBlock).TextStyle(&SidebarStyle(),"Comfy.Text.Muted").Text_Lambda([State = Account]() { return State->bWaitingForSession ? LOCTEXT("Waiting","Waiting for your workspace") : LOCTEXT("Intro","Access your Cloud workspaces"); }).AutoWrapText(true)]
				]
				+ SVerticalBox::Slot().AutoHeight()
				[
					SNew(SButton).ButtonStyle(&SidebarStyle(),"Comfy.Home.Action").HAlign(HAlign_Center).ContentPadding(FMargin(0,9))
					.ToolTipText(LOCTEXT("LoginTip","Log in to Comfy Cloud here. Your current backend stays selected."))
					.OnClicked_Lambda([State = Account]() { State->OpenCloud.ExecuteIfBound(); return FReply::Handled(); })
					[
						SNew(SHorizontalBox)
						+ SHorizontalBox::Slot().AutoWidth().VAlign(VAlign_Center)[SidebarIcon("Comfy.Icon.Login",17,FLinearColor::Black)]
						+ SHorizontalBox::Slot().AutoWidth().VAlign(VAlign_Center)
						[
							SNew(SBox).Visibility_Lambda(Expanded).Padding(7,0,0,0)
							[SNew(STextBlock).TextStyle(&SidebarStyle(),"Comfy.Text.Title").ColorAndOpacity(FLinearColor::Black).Text_Lambda([State = Account]() { return State->bWaitingForSession ? LOCTEXT("ViewCloud","Open Cloud") : LOCTEXT("Login","Log in"); })]
						]
					]
				]
			]
		]
		+ SVerticalBox::Slot().AutoHeight()
		[
			SNew(SButton).ButtonStyle(&SidebarStyle(),"Comfy.Home.Nav").ContentPadding(FMargin(10,8))
			.Visibility_Lambda([State = Account]() { return Cloud().bSignedIn && !State->bPending ? EVisibility::Visible : EVisibility::Collapsed; })
			.ToolTipText_Lambda([Credits]() { return FText::Format(LOCTEXT("Refresh","{0} credits · Click to refresh"), Credits()); })
			.OnClicked_Lambda([]() { if (UComfySubsystem* Comfy = UComfySubsystem::Get()) Comfy->RefreshCloudAccount(); return FReply::Handled(); })
			[
				SNew(SHorizontalBox)
				+ SHorizontalBox::Slot().AutoWidth().VAlign(VAlign_Center)[SidebarIcon("Comfy.Icon.Credits")]
				+ SHorizontalBox::Slot().FillWidth(1).VAlign(VAlign_Center).Padding(10,0,0,0)
				[SNew(STextBlock).TextStyle(&SidebarStyle(),"Comfy.Home.NavText").Visibility_Lambda(Expanded).Text(LOCTEXT("Credits","Credits"))]
				+ SHorizontalBox::Slot().AutoWidth().VAlign(VAlign_Center)
				[SNew(STextBlock).TextStyle(&SidebarStyle(),"Comfy.Text.Title").Visibility_Lambda(Expanded).Text_Lambda(Credits)]
			]
		]
		+ SVerticalBox::Slot().AutoHeight()
		[
			SNew(SComboButton).ButtonStyle(&SidebarStyle(),"Comfy.Home.Tile").HasDownArrow(false)
			.MenuPlacement(MenuPlacement_AboveAnchor).ContentPadding(FMargin(7,11))
			.Visibility_Lambda([State = Account]() { return Cloud().bSignedIn || State->bPending ? EVisibility::Visible : EVisibility::Collapsed; })
			.IsEnabled_Lambda([State = Account]() { return !State->bPending; })
			.ToolTipText_Lambda([]() { return FText::Format(LOCTEXT("AccountTip","{0} · Account and workspaces"), Workspace()); })
			.OnGetMenuContent(this, &SComfyRunView::BuildAccountMenu)
			.ButtonContent()
			[
				SNew(SHorizontalBox)
				+ SHorizontalBox::Slot().AutoWidth().VAlign(VAlign_Center)
				[
					SNew(SBox).WidthOverride(24).HeightOverride(24)
					[
						SNew(SBorder).BorderImage(SidebarStyle().GetBrush("Comfy.Home.Selected")).Padding(0).HAlign(HAlign_Center).VAlign(VAlign_Center)
						[SNew(STextBlock).TextStyle(&SidebarStyle(),"Comfy.Text.Title").Text_Lambda([]() { return FText::FromString(Workspace().ToString().Left(1).ToUpper()); })]
					]
				]
				+ SHorizontalBox::Slot().FillWidth(1).VAlign(VAlign_Center).Padding(9,0,0,0)
				[
					SNew(STextBlock).TextStyle(&SidebarStyle(),"Comfy.Home.NavText").Visibility_Lambda(Expanded)
					.Text_Lambda([State = Account]() { return State->bPending ? LOCTEXT("Updating","Updating…") : Workspace(); })
					.OverflowPolicy(ETextOverflowPolicy::Ellipsis)
				]
				+ SHorizontalBox::Slot().AutoWidth().VAlign(VAlign_Center)
				[SNew(SBox).Visibility_Lambda(Expanded)[SidebarIcon("Comfy.Icon.More",16)]]
			]
		];
}

TSharedRef<SWidget> SComfyRunView::BuildAccountMenu()
{
	using namespace ComfySidebar;
	const FComfyCloudAccount User = Cloud();
	const TSharedRef<SVerticalBox> Menu = SNew(SVerticalBox);
	const bool bBusy = Account->HasCloudJobs();
	Menu->AddSlot().AutoHeight().Padding(9,6,9,10)
	[
		SNew(SVerticalBox)
		+ SVerticalBox::Slot().AutoHeight()
		[SNew(STextBlock).TextStyle(&SidebarStyle(),"Comfy.Text.Title")
			.Text(ComfyPrivacy::Mask(FText::FromString(User.DisplayName.IsEmpty() ? User.Email : User.DisplayName), LOCTEXT("SignedIn", "Signed in to Comfy Cloud")))
			.OverflowPolicy(ETextOverflowPolicy::Ellipsis)]
		+ SVerticalBox::Slot().AutoHeight()
		[
			SNew(STextBlock).TextStyle(&SidebarStyle(),"Comfy.Text.Muted").Text(ComfyPrivacy::Mask(FText::FromString(User.Email), LOCTEXT("PrivateWorkspace", "Workspaces hidden in Streamer Mode")))
			.Visibility(!ComfyPrivacy::Enabled() && (User.DisplayName.IsEmpty() || User.Email.IsEmpty()) ? EVisibility::Collapsed : EVisibility::Visible)
			.OverflowPolicy(ETextOverflowPolicy::Ellipsis)
		]
	];
	if (!ComfyPrivacy::Enabled() && !Account->Workspaces.IsEmpty())
	{
		Menu->AddSlot().AutoHeight().Padding(9,8,9,4)
		[SNew(STextBlock).TextStyle(&SidebarStyle(),"Comfy.Home.Label").Text(LOCTEXT("Workspace","WORKSPACE"))];
		const TSharedRef<SScrollBox> List = SNew(SScrollBox);
		for (const FComfyWorkspaceChoice& Choice : Account->Workspaces)
		{
			const bool bSelected = Account->WorkspaceId == Choice.Id;
			List->AddSlot()[MenuRow("Comfy.Icon.User", FText::FromString(Choice.Name), [State = Account, Id = Choice.Id]()
			{
				if (State->Allows(Id)) State->Action.ExecuteIfBound(Id);
			}, bSelected, bSelected || (!bBusy && Account->Allows(Choice.Id)))];
		}
		Menu->AddSlot().AutoHeight()[SNew(SBox).MaxDesiredHeight(205)[List]];
	}
	Menu->AddSlot().AutoHeight().Padding(9,8)
	[SNew(SBox).HeightOverride(1)[SNew(SImage).Image(SidebarStyle().GetBrush("Comfy.Divider"))]];
	Menu->AddSlot().AutoHeight()[MenuRow("Comfy.Icon.Cloud", LOCTEXT("OpenCloud","Open Comfy Cloud"),
		[State = Account]() { State->OpenCloud.ExecuteIfBound(); })];
	if (Account->bCanSignOut)
	{
		Menu->AddSlot().AutoHeight()[MenuRow("Comfy.Icon.Logout", LOCTEXT("Logout","Log out"),
			[State = Account]() { if (State->Allows(FString())) State->Action.ExecuteIfBound(FString()); }, false, !bBusy)];
	}
	const bool bFallback = !Account->bCanSignOut || (Account->Workspaces.Num() > 1 && !Account->bCanSwitchWorkspace);
	Menu->AddSlot().AutoHeight().Padding(9,6)
	[
		SNew(STextBlock).TextStyle(&SidebarStyle(),"Comfy.Text.Muted").WrapTextAt(250)
		.Text(bBusy ? LOCTEXT("Busy","Wait for Cloud jobs to finish before changing your account.")
			: bFallback ? LOCTEXT("Fallback","Open Comfy Cloud to manage your account.")
			: LOCTEXT("ApiKey","Save your Cloud graph before switching workspaces. API keys keep their own access."))
	];
	return SNew(SBox).WidthOverride(292)
	[SNew(SBorder).BorderImage(SidebarStyle().GetBrush("Comfy.Home.Surface")).Padding(8)[Menu]];
}

#undef LOCTEXT_NAMESPACE
