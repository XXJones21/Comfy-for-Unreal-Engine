// Copyright Comfy Org. All Rights Reserved.

#include "SComfyStudio.h"
#include "SComfyJobs.h"
#include "Widgets/Input/SComboButton.h"
#include "ComfyEditorStyle.h"
#include "ComfyPrivacy.h"
#include "ComfyJob.h"
#include "ComfyStudioAccount.h"
#include "ComfySubsystem.h"
#include "Framework/Notifications/NotificationManager.h"
#include "ISettingsModule.h"
#include "SComfyGraph.h"
#include "SComfyRunView.h"
#include "Widgets/Images/SImage.h"
#include "Widgets/Input/SButton.h"
#include "Widgets/Input/SCheckBox.h"
#include "Widgets/Input/SComboBox.h"
#include "Widgets/Input/SSegmentedControl.h"
#include "Widgets/Layout/SBorder.h"
#include "Widgets/Layout/SBox.h"
#include "Widgets/Layout/SScrollBox.h"
#include "Widgets/Layout/SWidgetSwitcher.h"
#include "Widgets/Notifications/SNotificationList.h"
#include "Widgets/SBoxPanel.h"
#include "Widgets/Text/STextBlock.h"

#define LOCTEXT_NAMESPACE "ComfyStudio"

TWeakPtr<SComfyStudio> SComfyStudio::Instance;

void SComfyStudio::SetActiveView(const FString& View)
{
	if (const TSharedPtr<SComfyStudio> Studio = Instance.Pin())
	{
		Studio->ShowView(View);
	}
}

void SComfyStudio::ShowView(const FString& View)
{
	const bool bGraph = View.Equals(TEXT("Graph"), ESearchCase::IgnoreCase);
	bAccountView = false;
	const bool bCloud = bGraph && IsCloudActive();
	ViewSwitcher->SetActiveWidgetIndex(bGraph ? (bCloud ? 2 : 1) : 0);
	if (bGraph)
	{
		(bCloud ? CloudGraph : Graph)->Activate();
	}
}

void SComfyStudio::OpenCloudAccount()
{
	bAccountView = true;
	ViewSwitcher->SetActiveWidgetIndex(2);
	CloudGraph->Activate();
}

EVisibility SComfyStudio::GetToolbarVisibility() const
{
	return ViewSwitcher && ViewSwitcher->GetActiveWidgetIndex() == 0 && RunView && (RunView->IsHome() || RunView->IsTextureGenerator())
		? EVisibility::Collapsed : EVisibility::Visible;
}

void SComfyStudio::OpenInGraph(const UComfyWorkflow* Workflow)
{
	ShowView(TEXT("Graph"));
	if (ComfyPrivacy::Enabled()) return;
	(IsCloudActive() ? CloudGraph : Graph)->OpenWorkflow(Workflow);
}

void SComfyStudio::OpenTemplate(const FString& TemplateId)
{
	if (ComfyPrivacy::Enabled())
	{
		ShowView(TEXT("Graph"));
		return;
	}
	const UComfySubsystem* Comfy = UComfySubsystem::Get();
	FComfyBackendProfile Profile;
	if (!Comfy || !Comfy->GetBackendProfile(NAME_None, Profile) ||
		(Profile.Kind != EComfyBackendKind::Local && Profile.Kind != EComfyBackendKind::Cloud))
	{
		FSlateNotificationManager::Get().AddNotification(FNotificationInfo(
			LOCTEXT("TemplateBackend", "Choose a local ComfyUI or Comfy Cloud backend to open this template in Graph.")));
		return;
	}
	ShowView(TEXT("Graph"));
	(Profile.Kind == EComfyBackendKind::Cloud ? CloudGraph : Graph)->OpenTemplate(TemplateId);
}

void SComfyStudio::Construct(const FArguments& InArgs)
{
	const ISlateStyle& Style = FComfyEditorStyle::Get();
	const TSharedRef<FComfyStudioAccount> Account = MakeShared<FComfyStudioAccount>();
	Account->OpenCloud.BindSP(this, &SComfyStudio::OpenCloudAccount);
	ChildSlot
	[
		SNew(SBorder)
		.BorderImage(Style.GetBrush("Comfy.Panel"))
		.Padding(0)
		[
			SNew(SVerticalBox)
			+ SVerticalBox::Slot().AutoHeight()
			[
				SNew(SBox).Visibility_Lambda([this]() { return bAccountView && !ComfyPrivacy::Enabled() ? EVisibility::Collapsed : EVisibility::Visible; })
				[BuildStatusLine()]
			]
			+ SVerticalBox::Slot().AutoHeight()
			[
				SNew(SHorizontalBox).Visibility_Lambda([this]() { return bAccountView && !ComfyPrivacy::Enabled() ? EVisibility::Visible : EVisibility::Collapsed; })
				+ SHorizontalBox::Slot().AutoWidth().Padding(10,6)
				[
					SNew(SButton).ButtonStyle(&Style, "Comfy.Button")
					.Text(LOCTEXT("BackStudio", "Back to Studio"))
					.OnClicked_Lambda([this]() { ShowView(TEXT("Run")); return FReply::Handled(); })
				]
				+ SHorizontalBox::Slot().AutoWidth().VAlign(VAlign_Center)
				[
					SNew(STextBlock).TextStyle(&Style, "Comfy.Text").Text(LOCTEXT("AccountPage", "Comfy Cloud account"))
				]
			]
			+ SVerticalBox::Slot().AutoHeight()
			[
				SNew(SBox).HeightOverride(1.f)[SNew(SImage).Image(Style.GetBrush("Comfy.Divider"))]
			]
			+ SVerticalBox::Slot().FillHeight(1.f)
			[
				SAssignNew(ViewSwitcher, SWidgetSwitcher)
				+ SWidgetSwitcher::Slot()
				[
					SAssignNew(RunView, SComfyRunView)
					.Account(Account)
					.OnOpenInGraph_Lambda([this](const UComfyWorkflow* Workflow) { OpenInGraph(Workflow); })
					.OnOpenTemplate(this, &SComfyStudio::OpenTemplate)
					.OnShowGraph_Lambda([this]() { ShowView(TEXT("Graph")); })
					.OnCheckBackend_Lambda([this]() { CheckActiveBackend(); })
				]
				+ SWidgetSwitcher::Slot().Padding(8)
				[
					SAssignNew(Graph, SComfyGraph)
					.SelectedWorkflow_Lambda([this]() { return RunView->GetSelectedWorkflow(); })
					.OnWorkflowSaved_Lambda([this]() { RunView->RefreshWorkflows(); })
				]
				+ SWidgetSwitcher::Slot().Padding(8)
				[
					SAssignNew(CloudGraph, SComfyGraph)
					.ShowGraphTools_Lambda([this]() { return !bAccountView; })
					.Account(Account)
					.SelectedWorkflow_Lambda([this]() { return RunView->GetSelectedWorkflow(); })
					.OnWorkflowSaved_Lambda([this]() { RunView->RefreshWorkflows(); })
				]
			]
		]
	];
	Account->Action.BindSP(CloudGraph.ToSharedRef(), &SComfyGraph::AccountAction);

	if (UComfySubsystem* Comfy = UComfySubsystem::Get())
	{
		StatusHandle = Comfy->OnBackendStatus.AddSPLambda(this, [this](const FComfyBackendStatus& Status) { HandleBackendStatus(Status); });
		ActiveBackendHandle = Comfy->OnActiveBackendChanged.AddSP(this, &SComfyStudio::HandleActiveBackendChanged);
		ServerWorkflowsHandle = Comfy->OnServerWorkflowsChanged.AddSPLambda(this, [this]() { RunView->RefreshWorkflows(); });
		Comfy->RefreshServerWorkflows();
		Comfy->SendHeartbeat();
	}
	// While the panel is open, tell the Comfy for Unreal extension an editor is connected.
	HeartbeatHandle = FTSTicker::GetCoreTicker().AddTicker(FTickerDelegate::CreateLambda([](float)
	{
		if (UComfySubsystem* Comfy = UComfySubsystem::Get())
		{
			Comfy->SendHeartbeat();
		}
		return true;
	}), 15.f);

	RefreshBackends();
	CheckActiveBackend();
	if (FComfyStudioAccount::RestoreSession()) CloudGraph->Activate();
	else LoadCloudPageIfActive();
	Instance = SharedThis(this);
}

SComfyStudio::~SComfyStudio()
{
	FTSTicker::GetCoreTicker().RemoveTicker(HeartbeatHandle);
	if (UComfySubsystem* Comfy = UComfySubsystem::Get())
	{
		Comfy->OnBackendStatus.Remove(StatusHandle);
		Comfy->OnActiveBackendChanged.Remove(ActiveBackendHandle);
		Comfy->OnServerWorkflowsChanged.Remove(ServerWorkflowsHandle);
	}
}

TSharedRef<SWidget> SComfyStudio::BuildStatusLine()
{
	const ISlateStyle& Style = FComfyEditorStyle::Get();
	return SNew(SBox)
		.Padding(FMargin(10, 6))
		[
			SNew(SHorizontalBox)
			+ SHorizontalBox::Slot().AutoWidth().VAlign(VAlign_Center).Padding(0, 0, 12, 0)
			[
				SNew(SSegmentedControl<int32>)
				.Value_Lambda([this]() { return ViewSwitcher && ViewSwitcher->GetActiveWidgetIndex() != 0 ? 1 : 0; })
				.OnValueChanged_Lambda([this](int32 Index) { ShowView(Index == 1 ? TEXT("Graph") : TEXT("Run")); })
				+ SSegmentedControl<int32>::Slot(0).Text(LOCTEXT("RunView", "Run")).ToolTip(LOCTEXT("RunViewTooltip", "Run a workflow and bring the results into the project."))
				+ SSegmentedControl<int32>::Slot(1).Text(LOCTEXT("GraphView", "Graph")).ToolTip(LOCTEXT("GraphViewTooltip", "Edit graphs in ComfyUI on the active backend, and send them to Unreal."))
			]
			+ SHorizontalBox::Slot().AutoWidth().VAlign(VAlign_Center)
			[
				SNew(SBox).Visibility(this, &SComfyStudio::GetToolbarVisibility).MinDesiredWidth(150.f)
				[
					SAssignNew(BackendCombo, SComboBox<TSharedPtr<FName>>)
					.OptionsSource(&BackendOptions)
					.OnGenerateWidget_Lambda([](TSharedPtr<FName> Item) { return SNew(STextBlock).Text(ComfyPrivacy::Backend(Item.IsValid() ? *Item : NAME_None)); })
					.OnSelectionChanged_Lambda([this](TSharedPtr<FName> Item, ESelectInfo::Type Type)
					{
						if (Item.IsValid() && Type != ESelectInfo::Direct)
						{
							UComfySubsystem::Get()->SetActiveBackend(*Item, true);
						}
					})
					[
						SNew(STextBlock).Text_Lambda([]()
						{
							const UComfySubsystem* Comfy = UComfySubsystem::Get();
							return Comfy ? ComfyPrivacy::Backend(Comfy->GetActiveBackend()) : FText::GetEmpty();
						})
					]
				]
			]
			+ SHorizontalBox::Slot().AutoWidth().VAlign(VAlign_Center).Padding(12, 0, 6, 0)
			[
				SNew(STextBlock).Text(FText::FromString(TEXT("●"))).ColorAndOpacity(this, &SComfyStudio::GetStatusColor)
			]
			+ SHorizontalBox::Slot().FillWidth(1.f).VAlign(VAlign_Center)
			[
				SNew(STextBlock)
				.TextStyle(&Style, "Comfy.Text.Muted")
				.Text(this, &SComfyStudio::GetStatusText)
				.OverflowPolicy(ETextOverflowPolicy::Ellipsis)
				.ToolTipText_Lambda([this]()
				{
					// The whole line, which the panel may cut short, and the backend's own words.
					if (ComfyPrivacy::Enabled()) return GetStatusText();
					const UComfySubsystem* Comfy = UComfySubsystem::Get();
					const FString Detail = Comfy ? Comfy->GetLastStatus(Comfy->GetActiveBackend()).Detail : FString();
					return Detail.IsEmpty() ? GetStatusText() : FText::Format(LOCTEXT("StatusTooltip", "{0}\n\n{1}"), GetStatusText(), FText::FromString(Detail));
				})
			]
			+ SHorizontalBox::Slot().AutoWidth().VAlign(VAlign_Center).Padding(8, 0)
			[
				SNew(SCheckBox)
				.IsChecked_Lambda([]() { return ComfyPrivacy::Enabled() ? ECheckBoxState::Checked : ECheckBoxState::Unchecked; })
				.ToolTipText(LOCTEXT("PrivacyTip", "Hide account and workspace details, history inputs, paths, diagnostics and embedded web pages. Live prompts and previews stay visible."))
				.OnCheckStateChanged_Lambda([](ECheckBoxState State)
				{
					UComfyUserSettings* Settings = GetMutableDefault<UComfyUserSettings>();
					Settings->bStreamerMode = State == ECheckBoxState::Checked;
					Settings->SaveConfig();
				})
				[SNew(STextBlock).TextStyle(&Style, "Comfy.Text").Text(LOCTEXT("Privacy", "Streamer Mode"))]
			]
			+ SHorizontalBox::Slot().AutoWidth().VAlign(VAlign_Center)
			[
				SNew(SComboButton).ButtonStyle(&Style, "Comfy.Button")
				.ToolTipText(LOCTEXT("ConnectionsTip", "See each backend’s last check and credential source."))
				.OnGetMenuContent(this, &SComfyStudio::BuildConnections)
				.ButtonContent()[SNew(STextBlock).TextStyle(&Style, "Comfy.Text").Text(LOCTEXT("Connections", "Connections"))]
			]
			+ SHorizontalBox::Slot().AutoWidth().VAlign(VAlign_Center).Padding(8, 0)
			[
				SNew(SComboButton)
				.ButtonStyle(&Style, "Comfy.Button")
				.OnGetMenuContent_Lambda([](){ return SNew(SComfyJobs); })
				.ButtonContent()
				[SNew(STextBlock).TextStyle(&Style, "Comfy.Text").Text_Lambda([this]()
				{
					const int32 Count = GetActiveJobCount();
					return Count > 0 ? FText::Format(LOCTEXT("JobsRunning", "Jobs · {0} running"), FText::AsNumber(Count)) : LOCTEXT("Jobs", "Jobs");
				})]
			]
			+ SHorizontalBox::Slot().AutoWidth().Padding(4, 0)
			[
				SNew(SButton)
				.ButtonStyle(&Style, "Comfy.Button")
				.Visibility_Lambda([this]() { return Connection == EConnection::Connecting ? EVisibility::Collapsed : EVisibility::Visible; })
				.ToolTipText(LOCTEXT("RetryTooltip", "Check that the backend answers and accepts your key."))
				.OnClicked_Lambda([this]() { CheckActiveBackend(); return FReply::Handled(); })
				[
					SNew(STextBlock).TextStyle(&Style, "Comfy.Text")
					.Text_Lambda([this]() { return Connection == EConnection::Connected ? LOCTEXT("Check", "Check") : LOCTEXT("Retry", "Retry"); })
				]
			]
			+ SHorizontalBox::Slot().AutoWidth()
			[
				SNew(SButton)
				.ButtonStyle(&Style, "Comfy.Button.Ghost")
				.Visibility(this, &SComfyStudio::GetToolbarVisibility)
				.ToolTipText(LOCTEXT("SettingsTooltip", "Backends live in Project Settings > Plugins > Comfy. Your API key lives in Editor Preferences > Plugins > Comfy."))
				.OnClicked_Lambda([]()
				{
					FModuleManager::LoadModuleChecked<ISettingsModule>("Settings").ShowViewer("Project", "Plugins", "ComfySettings");
					return FReply::Handled();
				})
				[
					SNew(STextBlock).TextStyle(&Style, "Comfy.Text").Text(LOCTEXT("Settings", "Settings"))
				]
			]
		];
}

void SComfyStudio::UpdateConnection(FName Name, bool bChecking)
{
	const auto Row = ConnectionRows.FindRef(Name);
	const auto* Comfy = UComfySubsystem::Get();
	if (!Row || !Comfy) return;
	FComfyBackendProfile Profile;
	if (Name.IsNone() || !Comfy->GetBackendProfile(Name, Profile))
	{
		*Row = { FComfyConnectionInfo::EState::Invalid, LOCTEXT("Invalid", "Invalid profile"), LOCTEXT("Review", "Review Project Settings") };
		return;
	}
	FComfyBackendStatus Report = Comfy->GetLastStatus(Name);
	Report.KeySource = Comfy->GetApiKeySource(Profile, Report.KeySourceName);
	Report.bApiKeyRefused = Comfy->IsApiKeyRefused(Profile);
	*Row = FComfyConnectionInfo::Describe(Profile, Report, Comfy->HasStatus(Name), bChecking,
		Comfy->CanUseCloudPage(Profile), Comfy->GetCloudAccount().bSignedIn, UComfyUserSettings::GetSavedApiKeyState());
}

TSharedRef<SWidget> SComfyStudio::BuildConnections()
{
	const auto* Comfy = UComfySubsystem::Get();
	if (!Comfy) return SNullWidget::NullWidget;
	const ISlateStyle& Style = FComfyEditorStyle::Get();
	const auto List = SNew(SScrollBox);
	ConnectionRows.Reset();
	for (const FName Name : Comfy->GetBackendNames())
	{
		if (ConnectionRows.Contains(Name)) continue;
		const auto Row = MakeShared<FComfyConnectionInfo>();
		ConnectionRows.Add(Name, Row);
		const bool bActive = Comfy->GetActiveBackend() == Name;
		UpdateConnection(Name, bActive && Connection == EConnection::Connecting);
		List->AddSlot().Padding(0,2)
		[
			SNew(SBorder).BorderImage(Style.GetBrush("Comfy.Home.Surface")).Padding(10)
			[SNew(SHorizontalBox)
			+ SHorizontalBox::Slot().AutoWidth().VAlign(VAlign_Center).Padding(0,0,8,0)
			[SNew(STextBlock).Text(FText::FromString(TEXT("●"))).ColorAndOpacity_Lambda([Row]() -> FSlateColor
			{
				using EState = FComfyConnectionInfo::EState;
				if (Row->State == EState::Ready) return FComfyEditorStyle::FPalette::Success;
				if (Row->State == EState::Failed || Row->State == EState::Invalid) return FComfyEditorStyle::FPalette::Danger;
				if (Row->State == EState::Unknown) return FComfyEditorStyle::FPalette::TextMuted;
				return FComfyEditorStyle::FPalette::Accent;
			})]
			+ SHorizontalBox::Slot().FillWidth(1).VAlign(VAlign_Center)
			[SNew(SVerticalBox)
			+ SVerticalBox::Slot().AutoHeight()
			[SNew(STextBlock).TextStyle(&Style, "Comfy.Text.Title").OverflowPolicy(ETextOverflowPolicy::Ellipsis)
				.Text_Lambda([Name, bActive]()
				{
					const auto Label = ComfyPrivacy::Backend(Name);
					return bActive ? FText::Format(LOCTEXT("Active", "{0} · Active"), Label) : Label;
				})]
			+ SVerticalBox::Slot().AutoHeight().Padding(0,3,0,0)
			[SNew(STextBlock).TextStyle(&Style, "Comfy.Text.Muted").AutoWrapText(true)
				.Text_Lambda([Row]() { return FText::Format(LOCTEXT("ConnectionInfo", "{0} · {1}"), Row->Status, Row->Credential); })]]
			+ SHorizontalBox::Slot().AutoWidth().VAlign(VAlign_Center).Padding(8,0,0,0)
			[SNew(SButton).ButtonStyle(&Style, "Comfy.Button").Text(LOCTEXT("Check", "Check"))
				.ToolTipText(LOCTEXT("CheckOne", "Check this profile with its configured credentials without switching the active backend."))
				.IsEnabled_Lambda([Row]() {
					return Row->State != FComfyConnectionInfo::EState::Checking && Row->State != FComfyConnectionInfo::EState::Invalid;
				})
				.OnClicked_Lambda([Weak = TWeakPtr<SComfyStudio>(SharedThis(this)), Name]()
				{
					const auto Studio = Weak.Pin();
					auto* Current = UComfySubsystem::Get();
					if (Studio && Current)
					{
						if (Current->GetActiveBackend() == Name) Studio->CheckActiveBackend();
						else
						{
							Studio->UpdateConnection(Name, true);
							Current->ProbeBackend(Name, FComfyBackendStatusDelegate());
						}
					}
					return FReply::Handled();
				})]]
		];
	}
	return SNew(SBox).WidthOverride(390)
	[SNew(SBorder).BorderImage(Style.GetBrush("Comfy.Panel")).Padding(10)
	[SNew(SVerticalBox)
	+ SVerticalBox::Slot().AutoHeight().Padding(4,0,4,8)
	[SNew(STextBlock).TextStyle(&Style, "Comfy.Text.Muted").AutoWrapText(true)
		.Text(LOCTEXT("LastChecks", "Last known status. Choose Check to contact a backend."))]
	+ SVerticalBox::Slot().AutoHeight()[SNew(SBox).MaxDesiredHeight(350)[List]]]];
}

void SComfyStudio::RefreshBackends()
{
	BackendOptions.Reset();
	const UComfySubsystem* Comfy = UComfySubsystem::Get();
	if (!Comfy)
	{
		return;
	}
	TSharedPtr<FName> Active;
	for (const FName Name : Comfy->GetBackendNames())
	{
		TSharedPtr<FName> Option = MakeShared<FName>(Name);
		if (Name == Comfy->GetActiveBackend())
		{
			Active = Option;
		}
		BackendOptions.Add(Option);
	}
	if (BackendCombo.IsValid())
	{
		BackendCombo->RefreshOptions();
		BackendCombo->SetSelectedItem(Active);
	}
}

void SComfyStudio::HandleActiveBackendChanged()
{
	RefreshBackends();
	CheckActiveBackend();
	if (UComfySubsystem* Comfy = UComfySubsystem::Get())
	{
		Comfy->RefreshServerWorkflows();
	}
	if (!bAccountView && ViewSwitcher->GetActiveWidgetIndex() != 0)
	{
		ShowView(TEXT("Graph"));
	}
	LoadCloudPageIfActive();
}

bool SComfyStudio::IsCloudActive() const
{
	FComfyBackendProfile Profile;
	const UComfySubsystem* Comfy = UComfySubsystem::Get();
	return Comfy && Comfy->GetBackendProfile(NAME_None, Profile) && Profile.Kind == EComfyBackendKind::Cloud;
}

void SComfyStudio::LoadCloudPageIfActive()
{
	// Comfy Cloud's sign-in lives in the Graph view's page, so it loads in the background
	// to report the account and run jobs even while the Run view is showing.
	if (IsCloudActive())
	{
		CloudGraph->Activate();
	}
}

void SComfyStudio::CheckActiveBackend()
{
	if (UComfySubsystem* Comfy = UComfySubsystem::Get())
	{
		// Invalid and ambiguous profiles cannot start a probe or broadcast a result.
		FComfyBackendProfile Profile;
		if (!Comfy->GetBackendProfile(NAME_None, Profile))
		{
			Connection = EConnection::Invalid;
			UpdateConnection(Comfy->GetActiveBackend(), false);
			return;
		}
		Connection = EConnection::Connecting;
		UpdateConnection(Profile.Name, true);
		Comfy->ProbeBackend(Profile.Name, FComfyBackendStatusDelegate());
	}
}

void SComfyStudio::HandleBackendStatus(const FComfyBackendStatus& Status)
{
	UpdateConnection(Status.Backend, false);
	const UComfySubsystem* Comfy = UComfySubsystem::Get();
	if (Comfy && Status.Backend == Comfy->GetActiveBackend())
	{
		Connection = Status.bReachable ? EConnection::Connected : Status.bNeedsSignIn ? EConnection::SignIn : EConnection::Failed;
	}
	RunView->HandleBackendStatus(Status);
}

FText SComfyStudio::GetStatusText() const
{
	const UComfySubsystem* Comfy = UComfySubsystem::Get();
	if (!Comfy)
	{
		return FText::GetEmpty();
	}
	if (Connection == EConnection::Invalid) return LOCTEXT("InvalidActive", "Invalid profile. Check Project Settings.");
	if (ComfyPrivacy::Enabled())
	{
		switch (Connection)
		{
		case EConnection::Connected: return LOCTEXT("PrivateConnected", "Connected");
		case EConnection::Failed: return LOCTEXT("PrivateFailed", "Not connected");
		case EConnection::SignIn: return LOCTEXT("PrivateSignIn", "Sign in required");
		case EConnection::Connecting: return LOCTEXT("Connecting", "Connecting...");
		default: return LOCTEXT("Disconnected", "Disconnected");
		}
	}
	const FComfyBackendStatus Status = Comfy->GetLastStatus(Comfy->GetActiveBackend());
	switch (Connection)
	{
	case EConnection::Connecting:
		return LOCTEXT("Connecting", "Connecting...");
	case EConnection::Connected:
		return FText::Format(LOCTEXT("Connected", "Connected  ·  {0}"), FText::FromString(Status.Summary));
	case EConnection::Failed:
		return FText::Format(LOCTEXT("Failed", "Not connected  ·  {0}"), FText::FromString(Status.Summary));
	case EConnection::SignIn:
		return FText::FromString(Status.Summary);
	default:
		return LOCTEXT("Disconnected", "Disconnected");
	}
}

FSlateColor SComfyStudio::GetStatusColor() const
{
	switch (Connection)
	{
	case EConnection::Connected:
		return FComfyEditorStyle::FPalette::Success;
	case EConnection::Failed:
	case EConnection::Invalid:
		return FComfyEditorStyle::FPalette::Danger;
	case EConnection::Connecting:
	case EConnection::SignIn:
		return FComfyEditorStyle::FPalette::Accent;
	default:
		return FComfyEditorStyle::FPalette::TextMuted;
	}
}

int32 SComfyStudio::GetActiveJobCount() const
{
	int32 Count = 0;
	if (const UComfySubsystem* Comfy = UComfySubsystem::Get())
	{
		for (const UComfyJob* Job : Comfy->GetJobs())
		{
			Count += Job && !Job->IsFinished() ? 1 : 0;
		}
	}
	return Count;
}

#undef LOCTEXT_NAMESPACE
