// Copyright Comfy Org. All Rights Reserved.

#include "SComfyRunView.h"
#include "ComfyPrivacy.h"
#include "ComfyStudioAccount.h"
#include "ComfyTextureState.h"
#include "ComfyEditorLibrary.h"
#include "ComfyImportHistory.h"
#include "ComfyOutputs.h"
#include "ComfyEditorStyle.h"
#include "ComfyJob.h"
#include "ComfyRuntimeLibrary.h"
#include "ComfyRunInputs.h"
#include "ComfySettings.h"
#include "ComfySubsystem.h"
#include "SComfyJobs.h"
#include "ComfyTatamiRouter.h"
#include "ComfyWorkflow.h"
#include "ContentBrowserModule.h"
#include "DesktopPlatformModule.h"
#include "DragAndDrop/AssetDragDropOp.h"
#include "Input/DragAndDrop.h"
#include "Editor.h"
#include "Engine/StaticMesh.h"
#include "Engine/Texture2D.h"
#include "Components/AudioComponent.h"
#include "Framework/Application/SlateApplication.h"
#include "Framework/Notifications/NotificationManager.h"
#include "HAL/PlatformProcess.h"
#include "ISettingsModule.h"
#include "IContentBrowserSingleton.h"
#include "Materials/MaterialInstanceConstant.h"
#include "Misc/Paths.h"
#include "SDropTarget.h"
#include "Sound/SoundBase.h"
#include "Subsystems/AssetEditorSubsystem.h"
#include "Widgets/Images/SImage.h"
#include "Widgets/Input/SButton.h"
#include "Widgets/Input/SCheckBox.h"
#include "Widgets/Input/SComboBox.h"
#include "Widgets/Input/SComboButton.h"
#include "Widgets/Input/SEditableTextBox.h"
#include "Widgets/Input/SMultiLineEditableTextBox.h"
#include "Widgets/Input/SSpinBox.h"
#include "Widgets/Layout/SBorder.h"
#include "Widgets/Layout/SBox.h"
#include "Widgets/Layout/SScaleBox.h"
#include "Widgets/Layout/SScrollBox.h"
#include "Widgets/Layout/SExpandableArea.h"
#include "Widgets/Layout/SWidgetSwitcher.h"
#include "Widgets/Layout/SWrapBox.h"
#include "Widgets/Notifications/SNotificationList.h"
#include "Widgets/Notifications/SProgressBar.h"
#include "Widgets/SBoxPanel.h"
#include "Widgets/SOverlay.h"
#include "Widgets/Text/STextBlock.h"

#define LOCTEXT_NAMESPACE "ComfyRunView"

namespace ComfyRunViewPrivate
{
	/** Workflow types in the order the library shows them (docs/MANIFEST.md). */
	static const TCHAR* TypeOrder[] = { TEXT("Material"), TEXT("Texture"), TEXT("Sound"), TEXT("Music"), TEXT("Mesh"), TEXT("Upscale"), TEXT("Other") };

	static const ISlateStyle& Style()
	{
		return FComfyEditorStyle::Get();
	}

	static TSharedRef<SWidget> Chip(const FText& Text)
	{
		return SNew(SBorder)
			.BorderImage(Style().GetBrush("Comfy.Chip"))
			.Padding(FMargin(8, 2))
			[
				SNew(STextBlock).TextStyle(&Style(), "Comfy.Text.Muted").Text(Text)
			];
	}

	static TSharedRef<SWidget> Card(const TSharedRef<SWidget>& Content, float Padding = 12.f)
	{
		return SNew(SBorder)
			.BorderImage(Style().GetBrush("Comfy.Card"))
			.Padding(Padding)
			[
				Content
			];
	}

	static TSharedRef<SButton> Button(const FText& Label, FOnClicked OnClicked, const FName StyleName = "Comfy.Button")
	{
		return SNew(SButton)
			.ButtonStyle(&Style(), StyleName)
			.OnClicked(OnClicked)
			[
				SNew(STextBlock).TextStyle(&Style(), "Comfy.Text").Text(Label)
			];
	}

	static bool IsImageJob(const UComfyJob* Job)
	{
		return Job && Job->GetOutputsOfKind(EComfyOutputKind::Image).Num() > 0;
	}
}

using namespace ComfyRunViewPrivate;

void SComfyRunView::Construct(const FArguments& InArgs)
{
	OnOpenInGraph = InArgs._OnOpenInGraph;
	OnOpenTemplate = InArgs._OnOpenTemplate;
	OnShowGraph = InArgs._OnShowGraph;
	OnCheckBackend = InArgs._OnCheckBackend;
	Account = InArgs._Account ? InArgs._Account : MakeShared<FComfyStudioAccount>();
	DestinationFolder = GetDefault<UComfySettings>()->DefaultImportFolder;

	ChildSlot
	[
		SNew(SBorder)
		.BorderImage(Style().GetBrush("Comfy.Panel"))
		.Padding(0)
		[
			SAssignNew(MainSwitcher, SWidgetSwitcher)
			+ SWidgetSwitcher::Slot()
			[
				BuildHome()
			]
			+ SWidgetSwitcher::Slot()
			[
				SNew(SHorizontalBox)
				// Left column: what to run.
				+ SHorizontalBox::Slot().AutoWidth()
				[
					SNew(SBox).WidthOverride(360.f)
					[
						SNew(SVerticalBox)
						+ SVerticalBox::Slot().AutoHeight().HAlign(HAlign_Left).Padding(12, 10, 0, 0)
						[
							Button(LOCTEXT("BackHome", "Back to home"), FOnClicked::CreateLambda([this]()
							{
								ShowHome(EHomePage::Home);
								return FReply::Handled();
							}), "Comfy.Button.Ghost")
						]
						+ SVerticalBox::Slot().AutoHeight().Padding(12, 6, 12, 8)
						[
							BuildPicker()
						]
						+ SVerticalBox::Slot().FillHeight(1.f).Padding(12, 0, 4, 0)
						[
							SNew(SScrollBox)
							+ SScrollBox::Slot().Padding(0, 0, 8, 0)
							[
								SAssignNew(FormBox, SVerticalBox)
							]
							+ SScrollBox::Slot().Padding(0, 0, 8, 8)
							[
								SNew(SBox)
								.Visibility_Lambda([this]() { return SelectedWorkflow.IsValid() ? EVisibility::Visible : EVisibility::Collapsed; })
								[
									BuildOptionsCard()
								]
							]
						]
						+ SVerticalBox::Slot().AutoHeight().Padding(12, 8, 12, 0)
						[
							SNew(SBox)
							.Visibility_Lambda([this]() { return SelectedWorkflow.IsValid() ? EVisibility::Visible : EVisibility::Collapsed; })
							[
								BuildRunBar()
							]
						]
						+ SVerticalBox::Slot().AutoHeight().Padding(12, 8, 12, 12)
						[
							BuildRunsPicker()
						]
					]
				]
				+ SHorizontalBox::Slot().AutoWidth()
				[
					SNew(SBox).WidthOverride(1.f)[SNew(SImage).Image(Style().GetBrush("Comfy.Divider"))]
				]
				// Main area: what came back.
				+ SHorizontalBox::Slot().FillWidth(1.f).Padding(12)
				[
					BuildGallery()
				]
			]
			+ SWidgetSwitcher::Slot()[SAssignNew(GeneratorHost, SBox)]
		]
	];

	if (UComfySubsystem* Comfy = UComfySubsystem::Get())
	{
		JobAddedHandle = Comfy->OnJobAdded.AddSPLambda(this, [this](UComfyJob* Job)
		{
			RebuildStrip();
			// NewJob broadcasts before it has assigned the workflow. Select our own
			// material jobs explicitly once they are initialized.
			if (!IsTextureGenerator()) SelectJob(Job);
			if (MainSwitcher->GetActiveWidgetIndex() == 0) RebuildHome();
		});
	}
	RefreshWorkflows();
	RebuildForm();
	RebuildStrip();
}

SComfyRunView::~SComfyRunView()
{
	if (UComfySubsystem* Comfy = UComfySubsystem::Get())
	{
		Comfy->OnJobAdded.Remove(JobAddedHandle);
	}
}

FString SComfyRunView::TypeOf(const UComfyWorkflow* Workflow)
{
	const FString Type = Workflow ? ComfyTypes::NormalizeCategory(Workflow->Category) : FString();
	for (const TCHAR* Known : TypeOrder)
	{
		if (Type.Equals(Known, ESearchCase::IgnoreCase))
		{
			return Known;
		}
	}
	return TEXT("Other");
}

FString SComfyRunView::OriginOf(const UComfyWorkflow* Workflow)
{
	if (Workflow && Workflow->SourceFile.Contains(TEXT("/comfy_unreal/workflows/")))
	{
		return TEXT("Server");
	}
	return Workflow && Workflow->IsBuiltIn() ? TEXT("Built-in") : TEXT("Project");
}

void SComfyRunView::SetStatus(const FText& Text, bool bError)
{
	Status = Text;
	bStatusIsError = bError;
}

// Workflow picker and library ----------------------------------------------------------------

void SComfyRunView::RefreshWorkflows()
{
	Workflows.Reset();
	for (UComfyWorkflow* Workflow : UComfyEditorLibrary::GetAllWorkflows())
	{
		Workflows.Add(Workflow);
	}
	if (SelectedWorkflow.IsValid() && !Workflows.Contains(SelectedWorkflow))
	{
		SelectWorkflow(nullptr);
	}
	RebuildHome();
}

TSharedRef<SWidget> SComfyRunView::BuildPicker()
{
	return SNew(SComboButton)
		.ButtonStyle(&Style(), "Comfy.Button")
		.HasDownArrow(true)
		.OnGetMenuContent(this, &SComfyRunView::BuildPickerMenu)
		.ButtonContent()
		[
			SNew(SHorizontalBox)
			+ SHorizontalBox::Slot().AutoWidth().VAlign(VAlign_Center).Padding(0, 0, 10, 0)
			[
				SNew(SImage).Image(Style().GetBrush("ComfyUnreal.Icon.Small"))
			]
			+ SHorizontalBox::Slot().FillWidth(1.f).VAlign(VAlign_Center)
			[
				SNew(SVerticalBox)
				+ SVerticalBox::Slot().AutoHeight()
				[
					SNew(STextBlock)
					.TextStyle(&Style(), "Comfy.Text.Title")
					.OverflowPolicy(ETextOverflowPolicy::Ellipsis)
					.Text_Lambda([this]()
					{
						const UComfyWorkflow* Workflow = SelectedWorkflow.Get();
						return Workflow ? FText::FromString(Workflow->GetDisplayNameString()) : LOCTEXT("PickWorkflow", "Choose a workflow");
					})
				]
				+ SVerticalBox::Slot().AutoHeight()
				[
					SNew(STextBlock)
					.TextStyle(&Style(), "Comfy.Text.Muted")
					.Text_Lambda([this]()
					{
						const UComfyWorkflow* Workflow = SelectedWorkflow.Get();
						return Workflow ? FText::FromString(FString::Printf(TEXT("%s  ·  %s"), *TypeOf(Workflow), *OriginOf(Workflow))) : FText::Format(LOCTEXT("Available", "{0} available"), FText::AsNumber(Workflows.Num()));
					})
				]
			]
		];
}

TSharedRef<SWidget> SComfyRunView::BuildPickerMenu()
{
	TSharedRef<SVerticalBox> List = SNew(SVerticalBox);
	for (const TCHAR* Origin : { TEXT("Project"), TEXT("Server"), TEXT("Built-in") })
	{
		bool bHeader = false;
		for (const TCHAR* Type : TypeOrder)
		{
			for (const TWeakObjectPtr<UComfyWorkflow>& Weak : Workflows)
			{
				UComfyWorkflow* Workflow = Weak.Get();
				if (!Workflow || OriginOf(Workflow) != Origin || TypeOf(Workflow) != Type)
				{
					continue;
				}
				if (!bHeader)
				{
					bHeader = true;
					List->AddSlot().AutoHeight().Padding(10, 10, 10, 4)
					[
						SNew(STextBlock).TextStyle(&Style(), "Comfy.Text.Label").Text(FText::FromString(FString(Origin).ToUpper()))
					];
				}
				TWeakObjectPtr<UComfyWorkflow> Captured = Workflow;
				List->AddSlot().AutoHeight().Padding(4, 1)
				[
					SNew(SButton)
					.ButtonStyle(&Style(), "Comfy.Button.Ghost")
					.OnClicked_Lambda([this, Captured]()
					{
						SelectWorkflow(Captured.Get());
						FSlateApplication::Get().DismissAllMenus();
						return FReply::Handled();
					})
					[
						SNew(SHorizontalBox)
						+ SHorizontalBox::Slot().FillWidth(1.f).VAlign(VAlign_Center)
						[
							SNew(STextBlock).TextStyle(&Style(), "Comfy.Text").Text(FText::FromString(Workflow->GetDisplayNameString()))
						]
						+ SHorizontalBox::Slot().AutoWidth().VAlign(VAlign_Center).Padding(8, 0, 0, 0)
						[
							Chip(FText::FromString(Type))
						]
					]
				];
			}
		}
	}
	return SNew(SBorder)
		.BorderImage(Style().GetBrush("Comfy.Panel"))
		.Padding(4)
		[
			SNew(SBox).WidthOverride(340.f).MaxDesiredHeight(520.f)
			[
				SNew(SScrollBox) + SScrollBox::Slot()[List]
			]
		];
}

namespace ComfyRunViewPrivate
{
	/** "just now", "12 min ago", "3 h ago", "2 days ago", then the date. */
	static FText RelativeTime(const FDateTime& Utc)
	{
		const FTimespan Age = FDateTime::UtcNow() - Utc;
		if (Utc.GetTicks() == 0)
		{
			return FText::GetEmpty();
		}
		if (Age.GetTotalMinutes() < 1.0)
		{
			return LOCTEXT("JustNow", "just now");
		}
		if (Age.GetTotalHours() < 1.0)
		{
			return FText::Format(LOCTEXT("MinutesAgo", "{0} min ago"), FText::AsNumber(FMath::FloorToInt(Age.GetTotalMinutes())));
		}
		if (Age.GetTotalDays() < 1.0)
		{
			return FText::Format(LOCTEXT("HoursAgo", "{0} h ago"), FText::AsNumber(FMath::FloorToInt(Age.GetTotalHours())));
		}
		if (Age.GetTotalDays() < 7.0)
		{
			const int32 Days = FMath::FloorToInt(Age.GetTotalDays());
			return Days == 1 ? LOCTEXT("Yesterday", "yesterday") : FText::Format(LOCTEXT("DaysAgo", "{0} days ago"), FText::AsNumber(Days));
		}
		return FText::AsDate(Utc, EDateTimeStyle::Medium);
	}

	/** When a run happened: when it finished, or started for one still going. */
	static FDateTime RunTime(const UComfyJob* Job)
	{
		return Job->FinishedAt.GetTicks() > 0 ? Job->FinishedAt : Job->CreatedAt;
	}
}

TSharedRef<SWidget> SComfyRunView::BuildRunsPicker()
{
	return SNew(SComboButton)
		.ButtonStyle(&Style(), "Comfy.Button")
		.HasDownArrow(true)
		.MenuPlacement(MenuPlacement_AboveAnchor)
		.ToolTipText(LOCTEXT("RunsTooltip", "This project's runs, kept in Saved/Comfy/Jobs. Open one to see its result and run it again."))
		.Visibility_Lambda([]()
		{
			const UComfySubsystem* Comfy = UComfySubsystem::Get();
			return Comfy && Comfy->GetJobs().Num() > 0 ? EVisibility::Visible : EVisibility::Collapsed;
		})
		.OnGetMenuContent(this, &SComfyRunView::BuildRunsMenu)
		.ButtonContent()
		[
			SNew(SVerticalBox)
			+ SVerticalBox::Slot().AutoHeight()
			[
				SNew(STextBlock).TextStyle(&Style(), "Comfy.Text.Title").Text(LOCTEXT("ProjectRuns", "Project runs"))
			]
			+ SVerticalBox::Slot().AutoHeight()
			[
				SNew(STextBlock)
				.TextStyle(&Style(), "Comfy.Text.Muted")
				.OverflowPolicy(ETextOverflowPolicy::Ellipsis)
				.Text_Lambda([]()
				{
					const UComfySubsystem* Comfy = UComfySubsystem::Get();
					const TArray<UComfyJob*> Jobs = Comfy ? Comfy->GetJobs() : TArray<UComfyJob*>();
					if (Jobs.Num() == 0 || !Jobs.Last())
					{
						return FText::GetEmpty();
					}
					return FText::Format(LOCTEXT("RunsSummary", "{0} {0}|plural(one=run,other=runs)  ·  last {1}"), FText::AsNumber(Jobs.Num()), RelativeTime(RunTime(Jobs.Last())));
				})
			]
		];
}

TSharedRef<SWidget> SComfyRunView::BuildRunsMenu()
{
	// Newest first. The menu is rebuilt each time it opens, so it's always current.
	static constexpr int32 MaxShown = 50;
	TSharedRef<SVerticalBox> List = SNew(SVerticalBox);
	const UComfySubsystem* Comfy = UComfySubsystem::Get();
	const TArray<UComfyJob*> Jobs = Comfy ? Comfy->GetJobs() : TArray<UComfyJob*>();
	List->AddSlot().AutoHeight().Padding(10, 10, 10, 4)
	[
		SNew(STextBlock).TextStyle(&Style(), "Comfy.Text.Label").Text(LOCTEXT("ProjectRunsHeader", "PROJECT RUNS"))
	];
	for (int32 Index = Jobs.Num() - 1; Index >= 0 && Jobs.Num() - Index <= MaxShown; --Index)
	{
		UComfyJob* Job = Jobs[Index];
		if (!Job)
		{
			continue;
		}
		const TWeakObjectPtr<UComfyJob> WeakJob = Job;
		List->AddSlot().AutoHeight().Padding(4, 1)
		[
			SNew(SButton)
			.ButtonStyle(&Style(), "Comfy.Button.Ghost")
			.ContentPadding(FMargin(6, 4))
			.ToolTipText_Lambda([WeakJob]() { return ComfyPrivacy::RunTooltip(WeakJob.Get()); })
			.OnClicked_Lambda([this, WeakJob]()
			{
				OpenRun(WeakJob.Get());
				FSlateApplication::Get().DismissAllMenus();
				return FReply::Handled();
			})
			[
				SNew(SHorizontalBox)
				+ SHorizontalBox::Slot().AutoWidth().VAlign(VAlign_Center).Padding(0, 0, 10, 0)
				[
					SNew(SBorder)
					.BorderImage(Style().GetBrush("Comfy.Card"))
					.Padding(0)
					[
						SNew(SBox).WidthOverride(40.f).HeightOverride(40.f)
						[
							SNew(SOverlay)
							+ SOverlay::Slot()
							[
								SNew(SScaleBox).Stretch(EStretch::ScaleToFill)
								[
									SNew(SImage).Image_Lambda([this, WeakJob]() { return GetJobBrush(WeakJob.Get(), FString(), true); })
								]
							]
							+ SOverlay::Slot().HAlign(HAlign_Center).VAlign(VAlign_Center)
							[
								SNew(STextBlock)
								.TextStyle(&Style(), "Comfy.Text.Label")
								.Visibility_Lambda([this, WeakJob]() { return GetJobBrush(WeakJob.Get(), FString(), true) ? EVisibility::Collapsed : EVisibility::HitTestInvisible; })
								.Text_Lambda([WeakJob]()
								{
									const UComfyJob* Shown = WeakJob.Get();
									if (!Shown || !Shown->Succeeded() || Shown->Outputs.Num() == 0)
									{
										return FText::GetEmpty();
									}
									return FText::FromString(StaticEnum<EComfyOutputKind>()->GetNameStringByValue(int64(ComfyOutputs::Primary(Shown)->Kind)).Left(5).ToUpper());
								})
							]
						]
					]
				]
				+ SHorizontalBox::Slot().FillWidth(1.f).VAlign(VAlign_Center)
				[
					SNew(SVerticalBox)
					+ SVerticalBox::Slot().AutoHeight()
					[
						SNew(STextBlock).TextStyle(&Style(), "Comfy.Text").OverflowPolicy(ETextOverflowPolicy::Ellipsis)
						.Text_Lambda([WeakJob]() { return !WeakJob.IsValid() || ComfyPrivacy::Enabled() ? LOCTEXT("PrivateHistory", "Project run") : FText::FromString(WeakJob->Title); })
					]
					+ SVerticalBox::Slot().AutoHeight()
					[
						SNew(STextBlock)
						.TextStyle(&Style(), "Comfy.Text.Muted")
						.OverflowPolicy(ETextOverflowPolicy::Ellipsis)
						.ColorAndOpacity_Lambda([WeakJob]()
						{
							const UComfyJob* Shown = WeakJob.Get();
							const bool bFailed = Shown && Shown->IsFinished() && !Shown->Succeeded();
							return FSlateColor(bFailed ? FComfyEditorStyle::FPalette::Danger : FComfyEditorStyle::FPalette::TextMuted);
						})
						.Text_Lambda([WeakJob]()
						{
							const UComfyJob* Shown = WeakJob.Get();
							if (!Shown)
							{
								return FText::GetEmpty();
							}
							if (!Shown->IsFinished())
							{
								return Shown->Progress.Fraction >= 0.f
									? FText::Format(LOCTEXT("RunRunning", "{0}  ·  {1}"), FText::FromString(Shown->GetStateText()), FText::AsPercent(Shown->Progress.Fraction))
									: FText::FromString(Shown->GetStateText());
							}
							const FText When = RelativeTime(RunTime(Shown));
							return Shown->Succeeded() ? When : FText::Format(LOCTEXT("RunEnded", "{0}  ·  {1}"), When, FText::FromString(Shown->GetStateText()));
						})
					]
				]
			]
		];
	}
	if (Jobs.Num() > MaxShown)
	{
		List->AddSlot().AutoHeight().Padding(10, 6, 10, 8)
		[
			SNew(STextBlock).TextStyle(&Style(), "Comfy.Text.Muted")
			.Text(FText::Format(LOCTEXT("OlderRuns", "{0} older runs are in Saved/Comfy/Jobs."), FText::AsNumber(Jobs.Num() - MaxShown)))
		];
	}
	return SNew(SBorder)
		.BorderImage(Style().GetBrush("Comfy.Panel"))
		.Padding(4)
		[
			SNew(SBox).WidthOverride(340.f).MaxDesiredHeight(480.f)
			[
				SNew(SScrollBox) + SScrollBox::Slot()[List]
			]
		];
}

UComfyWorkflow* SComfyRunView::FindWorkflowFor(const UComfyJob* Job) const
{
	if (!Job)
	{
		return nullptr;
	}
	if (Job->SourceWorkflow && Workflows.Contains(Job->SourceWorkflow.Get()))
	{
		return Job->SourceWorkflow;
	}
	// A run from the project's history: by asset path, then source file, then name.
	if (ComfyTatamiRouter::IsModel(Job->ModelId))
	{
		const FString Id = Job->ModelId == ComfyTatamiRouter::ModelId(true) ? TEXT("image_tatami_t2mat") : TEXT("image_tatami_i2mat");
		for (const auto& Weak : Workflows)
		{
			if (Weak.IsValid() && TatamiId(Weak.Get()) == Id) return Weak.Get();
		}
		return nullptr;
	}
	for (const TWeakObjectPtr<UComfyWorkflow>& Weak : Workflows)
	{
		const UComfyWorkflow* Workflow = Weak.Get();
		if (Workflow && !Job->WorkflowPath.IsEmpty() && !Workflow->HasAnyFlags(RF_Transient) && Workflow->GetPathName() == Job->WorkflowPath)
		{
			return Weak.Get();
		}
	}
	for (const TWeakObjectPtr<UComfyWorkflow>& Weak : Workflows)
	{
		const UComfyWorkflow* Workflow = Weak.Get();
		if (Workflow && !Job->WorkflowSource.IsEmpty() && Workflow->SourceFile == Job->WorkflowSource)
		{
			return Weak.Get();
		}
	}
	for (const TWeakObjectPtr<UComfyWorkflow>& Weak : Workflows)
	{
		const UComfyWorkflow* Workflow = Weak.Get();
		if (Workflow && !Job->WorkflowName.IsEmpty() && Workflow->GetDisplayNameString() == Job->WorkflowName)
		{
			return Weak.Get();
		}
	}
	return nullptr;
}

void SComfyRunView::OpenRun(UComfyJob* Job)
{
	if (!Job)
	{
		return;
	}
	if (UComfyWorkflow* Workflow = FindWorkflowFor(Job))
	{
		SelectWorkflow(Workflow);
		ComfyRunInputs::Restore(Workflow->Inputs, *Job, ComfyPrivacy::Enabled(), InputValues, RandomSeeds);
		if (IsTatamiForm())
		{
			RestoreTextureInputs(*Job);
			SelectJob(Job);
			return;
		}
		RebuildForm();
	}
	SelectJob(Job);
	MainSwitcher->SetActiveWidgetIndex(1);
}

TSharedPtr<SWidget> SComfyRunView::MakeWelcomeCard() const
{
	UComfySubsystem* Comfy = UComfySubsystem::Get();
	FComfyBackendProfile Profile;
	if (!Comfy || !ActiveStatus.IsSet() || ActiveStatus->Backend != Comfy->GetActiveBackend() || !Comfy->GetBackendProfile(NAME_None, Profile))
	{
		return nullptr;
	}
	const FComfyBackendStatus& Active = ActiveStatus.GetValue();
	if (Active.bReachable && !Active.bApiKeyRefused)
	{
		return nullptr;
	}

	// The first backend of each kind, for "use ... instead".
	FName CloudName, LocalName;
	for (const FName Name : Comfy->GetBackendNames())
	{
		FComfyBackendProfile Other;
		if (Name != Profile.Name && Comfy->GetBackendProfile(Name, Other))
		{
			if (Other.Kind == EComfyBackendKind::Cloud && CloudName.IsNone())
			{
				CloudName = Name;
			}
			if (Other.Kind == EComfyBackendKind::Local && LocalName.IsNone())
			{
				LocalName = Name;
			}
		}
	}

	TSharedRef<SWrapBox> Buttons = SNew(SWrapBox).UseAllottedSize(true).InnerSlotPadding(FVector2D(8.f, 8.f));
	auto AddButton = [&Buttons](const FText& Label, TFunction<void()> OnClick, FName StyleName)
	{
		Buttons->AddSlot()[Button(Label, FOnClicked::CreateLambda([OnClick]() { OnClick(); return FReply::Handled(); }), StyleName)];
	};
	auto UseBackend = [](FName Name) { return [Name]() { UComfySubsystem::Get()->SetActiveBackend(Name, true); }; };
	auto ShowSettings = [](FName Container, FName Section) { return [Container, Section]() { FModuleManager::LoadModuleChecked<ISettingsModule>("Settings").ShowViewer(Container, "Plugins", Section); }; };
	const FSimpleDelegate CheckBackend = OnCheckBackend;
	const FSimpleDelegate ShowGraph = OnShowGraph;
	auto RemoveSavedKey = [CheckBackend]()
	{
		if (!UComfyUserSettings::ClearSavedApiKey())
		{
			FNotificationInfo Info(LOCTEXT("ClearKeyFailed", "Could not remove this project's saved Comfy API key. Check Editor Preferences."));
			FSlateNotificationManager::Get().AddNotification(Info);
			return;
		}
		CheckBackend.ExecuteIfBound();
	};
	const bool bKeyFromEnvironment = Active.KeySource == EComfyApiKeySource::Environment;
	const bool bKeyFromPreferences = Active.KeySource == EComfyApiKeySource::EditorPreferences;

	// One line, not a card: a notice beside the library, or an error that has no first-run story.
	auto Banner = [&Buttons](const FText& Text, const FString& Tooltip, bool bError) -> TSharedPtr<SWidget>
	{
		return SNew(SBox)
			.MaxDesiredWidth(760.f)
			.HAlign(HAlign_Left)
			[
				SNew(SBorder)
				.BorderImage(Style().GetBrush(bError ? "Comfy.Banner.Error" : "Comfy.Banner"))
				.Padding(FMargin(12, 8))
				[
					SNew(SHorizontalBox)
					+ SHorizontalBox::Slot().FillWidth(1.f).VAlign(VAlign_Center)
					[
						SNew(STextBlock).TextStyle(&Style(), "Comfy.Text").AutoWrapText(true)
						.Text_Lambda([Text, bError]() { return ComfyPrivacy::Mask(Text, bError ? LOCTEXT("PrivateDisconnect", "Not connected. Check Connections.") :
							LOCTEXT("PrivateRefused", "Key refused. Using Cloud sign-in.")); })
						.ToolTipText_Lambda([Tooltip]() { return ComfyPrivacy::Enabled() ? FText::GetEmpty() : FText::FromString(Tooltip); })
					]
					+ SHorizontalBox::Slot().AutoWidth().VAlign(VAlign_Center).Padding(12, 0, 0, 0)
					[
						Buttons
					]
				]
			];
	};

	if (Active.bReachable)
	{
		// Running with the sign-in because the key was refused: say so without getting in the way.
		if (bKeyFromPreferences)
		{
			AddButton(LOCTEXT("RemoveKey", "Remove key"), RemoveSavedKey, "Comfy.Button.Ghost");
		}
		return Banner(bKeyFromEnvironment
			? FText::Format(LOCTEXT("RefusedSignedInEnv", "Running with your Comfy sign-in. Comfy Cloud refused the API key in {0}, so it isn't used."), FText::FromString(Active.KeySourceName))
			: LOCTEXT("RefusedSignedIn", "Running with your Comfy sign-in. Comfy Cloud refused your saved API key, so it isn't used."),
			Active.Detail, false);
	}

	FText Title;
	FText Body;
	FText BodyTooltip;
	if (Profile.Kind == EComfyBackendKind::Local)
	{
		Title = FText::Format(LOCTEXT("WelcomeLocalTitle", "{0} is offline"), FText::FromName(Profile.Name));
		switch (Active.DesktopInstall)
		{
		case EComfyDesktopInstall::NoLocal:
			Body = LOCTEXT("WelcomeNoLocal", "Comfy Desktop is installed, but it only has Comfy Cloud. Add a local ComfyUI in Comfy Desktop to run on your own GPU, or use Comfy Cloud here.");
			break;
		case EComfyDesktopInstall::HasLocal:
			Body = LOCTEXT("WelcomeNotRunning", "Start ComfyUI in Comfy Desktop, then choose Retry.");
			break;
		default:
			Body = LOCTEXT("WelcomeNothing", "Run workflows on your own GPU with Comfy Desktop, or on Comfy Cloud from any computer.");
			break;
		}
		BodyTooltip = FText::FromString(Active.Summary);
		if (!CloudName.IsNone())
		{
			AddButton(LOCTEXT("UseCloud", "Use Comfy Cloud"), UseBackend(CloudName), "Comfy.Button.Primary");
		}
		if (Active.DesktopInstall != EComfyDesktopInstall::HasLocal)
		{
			AddButton(LOCTEXT("GetDesktop", "Get Comfy Desktop"), []() { FPlatformProcess::LaunchURL(TEXT("https://www.comfy.org/download"), nullptr, nullptr); }, "Comfy.Button");
		}
		AddButton(LOCTEXT("ConnectUrl", "Connect to a URL..."), ShowSettings("Project", "ComfySettings"), "Comfy.Button.Ghost");
	}
	else if (Profile.Kind == EComfyBackendKind::Router && (Active.bApiKeyRefused || Active.KeySource == EComfyApiKeySource::None))
	{
		Title = LOCTEXT("RouterKeyTitle", "Connect Comfy Router");
		Body = bKeyFromEnvironment
			? LOCTEXT("RouterEnvRefused", "Router refused the environment key. Replace or remove it and restart Unreal.")
			: Active.KeySource == EComfyApiKeySource::Session
			? LOCTEXT("RouterSessionRefused", "Router refused this session's key. Clear or replace the session key first.")
			: LOCTEXT("RouterKeyBody", "Add a valid API key for this project to run Tatami on Router. Cloud sign-in is separate.");
		AddButton(LOCTEXT("RouterKeySettings", "API key settings"), ShowSettings("Editor", "ComfyUserSettings"), "Comfy.Button.Primary");
	}
	else if (Active.bNeedsSignIn && Active.bApiKeyRefused)
	{
		Title = LOCTEXT("RefusedTitle", "Comfy Cloud refused your API key");
		if (bKeyFromEnvironment)
		{
			Body = FText::Format(LOCTEXT("RefusedEnv", "The key comes from the {0} environment variable, which may hold an old or revoked key. Sign in with your Comfy account instead, or change or remove {0} and restart Unreal."),
				FText::FromString(Active.KeySourceName));
		}
		else if (bKeyFromPreferences)
		{
			Body = LOCTEXT("RefusedPrefs", "The key saved in Editor Preferences may be old, revoked or mistyped. Sign in with your Comfy account instead, or replace the key.");
		}
		else
		{
			Body = LOCTEXT("RefusedSession", "The key set for this session was refused. Sign in with your Comfy account instead.");
		}
		BodyTooltip = FText::FromString(Active.Detail);
		AddButton(LOCTEXT("SignInInstead", "Sign in instead"), [ShowGraph]() { ShowGraph.ExecuteIfBound(); }, "Comfy.Button.Primary");
		if (bKeyFromPreferences)
		{
			AddButton(LOCTEXT("ReplaceKey", "Replace key"), ShowSettings("Editor", "ComfyUserSettings"), "Comfy.Button");
			AddButton(LOCTEXT("RemoveKey", "Remove key"), RemoveSavedKey, "Comfy.Button.Ghost");
		}
		else
		{
			AddButton(LOCTEXT("GetKey", "Get a new key"), []() { FPlatformProcess::LaunchURL(TEXT("https://platform.comfy.org/profile/api-keys"), nullptr, nullptr); }, "Comfy.Button");
		}
	}
	else if (Active.bNeedsSignIn)
	{
		Title = LOCTEXT("WelcomeSignInTitle", "Sign in to Comfy Cloud");
		Body = LOCTEXT("WelcomeSignIn", "Run workflows on Comfy Cloud with your Comfy account. No GPU needed, and new accounts get free runs.");
		AddButton(LOCTEXT("SignIn", "Sign in"), [ShowGraph]() { ShowGraph.ExecuteIfBound(); }, "Comfy.Button.Primary");
		AddButton(LOCTEXT("UseKey", "Use an API key instead"), ShowSettings("Editor", "ComfyUserSettings"), "Comfy.Button");
		if (!LocalName.IsNone())
		{
			AddButton(LOCTEXT("UseDesktop", "Use Comfy Desktop instead"), UseBackend(LocalName), "Comfy.Button.Ghost");
		}
	}
	else
	{
		// Retry lives in the status line above.
		AddButton(LOCTEXT("Settings", "Settings"), ShowSettings("Project", "ComfySettings"), "Comfy.Button.Ghost");
		return Banner(FText::Format(LOCTEXT("OtherNotConnected", "Can't reach {0}. {1}"), FText::FromName(Profile.Name), FText::FromString(Active.Summary)), Active.Detail, true);
	}

	// Wrap the actions onto a second line when the tab is docked in a narrow pane.
	return SNew(SBorder)
		.BorderImage(Style().GetBrush("Comfy.Home.Surface")).Padding(FMargin(18, 16))
		[
			SNew(SWrapBox).UseAllottedSize(true).InnerSlotPadding(FVector2D(16, 12))
			+ SWrapBox::Slot().VAlign(VAlign_Center)
			[
				SNew(SBox).MaxDesiredWidth(430.f)
				[
					SNew(SHorizontalBox)
					+ SHorizontalBox::Slot().AutoWidth().VAlign(VAlign_Center).Padding(2,0,16,0)
					[
						SNew(SBox).WidthOverride(30).HeightOverride(30)
						[
							SNew(SImage).Image(Style().GetBrush(Profile.Kind == EComfyBackendKind::Local ? "Comfy.Icon.Desktop" : "Comfy.Icon.Cloud"))
							.ColorAndOpacity(FLinearColor(FColor(169,174,221)))
						]
					]
					+ SHorizontalBox::Slot().FillWidth(1).VAlign(VAlign_Center)
					[
						SNew(SVerticalBox)
						+ SVerticalBox::Slot().AutoHeight()
						[
							SNew(STextBlock).TextStyle(&Style(), "Comfy.Text.Title").AutoWrapText(true)
							.Text_Lambda([Title, Kind = Profile.Kind]() { return ComfyPrivacy::Enabled() && Kind == EComfyBackendKind::Local
								? LOCTEXT("PrivateOffline", "Local backend offline") : Title; })
						]
						+ SVerticalBox::Slot().AutoHeight().Padding(0,4,0,0)
						[
							SNew(STextBlock).TextStyle(&Style(), "Comfy.Text.Muted").AutoWrapText(true)
							.Text_Lambda([Body, bKeyFromEnvironment, bRefused = Active.bApiKeyRefused]() {
								return ComfyPrivacy::Enabled() && bKeyFromEnvironment && bRefused
									? LOCTEXT("PrivateEnv", "The environment key was refused. Change it and restart Unreal.") : Body;
							})
							.ToolTipText_Lambda([BodyTooltip]() { return ComfyPrivacy::Mask(BodyTooltip, FText::GetEmpty()); })
						]
					]
				]
			]
			+ SWrapBox::Slot().VAlign(VAlign_Center).FillEmptySpace(true)
			[
				Buttons
			]
		];
}

void SComfyRunView::SelectWorkflow(UComfyWorkflow* Workflow)
{
	if (Workflow != SelectedWorkflow.Get() && (IsTatamiForm() || !TatamiId(Workflow).IsEmpty()))
	{
		SelectJob(nullptr);
		SetStatus(FText::GetEmpty(), false);
	}
	SelectedWorkflow = Workflow;
	InputValues.Reset();
	RandomSeeds.Reset();
	if (Workflow)
	{
		const UComfySubsystem* Comfy = UComfySubsystem::Get();
		for (const FComfyWorkflowInput& Input : Workflow->Inputs)
		{
			if (ComfyRunInputs::CanVary(Input))
			{
				RandomSeeds.Add(Input.Name);
			}
			if (!Input.bLinked && Input.Type != EComfyInputType::File)
				InputValues.Add(Input.Name, Comfy ? Comfy->GetDefaultInputValue(NAME_None, Workflow, Input.Name) : Input.DefaultValue);
		}
	}
	if (IsTatamiForm())
	{
		ShowGenerator();
		return;
	}
	RebuildForm();
	MainSwitcher->SetActiveWidgetIndex(Workflow ? 1 : 0);
}

void SComfyRunView::HandleBackendStatus(const FComfyBackendStatus& BackendStatus)
{
	const UComfySubsystem* Comfy = UComfySubsystem::Get();
	if (Comfy && BackendStatus.Backend == Comfy->GetActiveBackend())
	{
		ActiveStatus = BackendStatus;
		const FString Key = BackendStatus.bReachable && !BackendStatus.bApiKeyRefused ? FString() : FString::Printf(TEXT("%s|%d|%d|%d|%d|%d|%s"), *BackendStatus.Backend.ToString(),
			BackendStatus.bReachable ? 1 : 0, int32(BackendStatus.DesktopInstall), BackendStatus.bNeedsSignIn ? 1 : 0, BackendStatus.bApiKeyRefused ? 1 : 0, int32(BackendStatus.KeySource),
			BackendStatus.bReachable ? TEXT("") : *BackendStatus.Summary);
		if (Key != WelcomeKey)
		{
			WelcomeKey = Key;
			RebuildHome();
		}
	}
	const UComfyWorkflow* Workflow = SelectedWorkflow.Get();
	if (!Comfy || !Workflow || IsTatamiForm() || BackendStatus.Backend != Comfy->GetActiveBackend())
	{
		return;
	}
	// New model lists: keep a choice the backend has, otherwise take its best match. Rebuild the form
	// only when a list changed, so status updates (such as credits after a run) don't reset what's being typed.
	FString Signature = BackendStatus.Backend.ToString();
	bool bValueChanged = false;
	for (const FComfyWorkflowInput& Input : Workflow->Inputs)
	{
		if (Input.Type != EComfyInputType::Model && Input.Type != EComfyInputType::Enum)
		{
			continue;
		}
		const TArray<FString> Options = Comfy->GetInputOptions(NAME_None, Workflow, Input.Name);
		// A known empty list is different from an unavailable catalog. Also catch same-size replacements.
		uint32 OptionsHash = 0;
		for (const FString& Option : Options) OptionsHash = HashCombine(OptionsHash, GetTypeHash(Option));
		const bool bKnown = BackendStatus.InputOptions.Contains(Workflow->GetNodeClass(Input.NodeId) + TEXT(".") + Input.InputName);
		Signature += FString::Printf(TEXT("|%s:%d:%u"), *Input.Name, bKnown ? Options.Num() : -1, OptionsHash);
		if (Input.Type != EComfyInputType::Model)
		{
			continue;
		}
		const FString* Current = InputValues.Find(Input.Name);
		if (!Current || !Options.Contains(*Current))
		{
			const FString Default = Comfy->GetDefaultInputValue(NAME_None, Workflow, Input.Name);
			bValueChanged |= !Current || *Current != Default;
			InputValues.Add(Input.Name, Default);
		}
	}
	if (bValueChanged || Signature != FormOptionsSignature)
	{
		FormOptionsSignature = Signature;
		RebuildForm();
	}
}

// Input cards --------------------------------------------------------------------------------

void SComfyRunView::RebuildForm()
{
	FormBox->ClearChildren();
	OptionLists.Reset();
	MissingModelNames.Reset();
	const UComfyWorkflow* Workflow = SelectedWorkflow.Get();
	if (!Workflow)
	{
		FormBox->AddSlot().AutoHeight().Padding(2, 4, 0, 0)
		[
			SNew(STextBlock).TextStyle(&Style(), "Comfy.Text.Muted").AutoWrapText(true)
			.Text(LOCTEXT("NoWorkflow", "Choose a workflow above or from the library. Its inputs appear here."))
		];
		return;
	}
	if (!Workflow->Description.IsEmpty())
	{
		FormBox->AddSlot().AutoHeight().Padding(0, 0, 0, 10)
		[
			SNew(STextBlock).TextStyle(&Style(), "Comfy.Text.Muted").AutoWrapText(true)
				.Visibility_Lambda([bBuiltIn = Workflow->IsBuiltIn()]() { return !bBuiltIn && ComfyPrivacy::Enabled() ? EVisibility::Collapsed : EVisibility::Visible; })
				.Text(Workflow->Description)
		];
	}
	if (Workflow->Presets.Num() > 0)
	{
		TSharedRef<SWrapBox> Presets = SNew(SWrapBox).UseAllottedSize(true).InnerSlotPadding(FVector2D(6.f, 6.f));
		for (const FComfyWorkflowPreset& Preset : Workflow->Presets)
		{
			Presets->AddSlot()
			[
				SNew(SButton)
				.ButtonStyle(&Style(), "Comfy.Button")
				.ToolTipText_Lambda([Values = Preset.Values]() {
					return ComfyPrivacy::Enabled() ? FText::GetEmpty() : FText::FromString(FString::JoinBy(Values, TEXT("\n"),
						[](const TPair<FString, FString>& Pair) { return Pair.Key + TEXT(": ") + Pair.Value; }));
				})
				.OnClicked_Lambda([this, Name = Preset.Name]()
				{
					TMap<FString, FString> Values;
					FString Error;
					if (!SelectedWorkflow.IsValid() || !SelectedWorkflow->GetPresetValues(Name, Values, Error))
					{
						SetStatus(FText::FromString(Error), true);
						return FReply::Handled();
					}
					for (const auto& Pair : Values) RandomSeeds.Remove(Pair.Key);
					InputValues.Append(Values);
					RebuildForm();
					return FReply::Handled();
				})
				[
					SNew(STextBlock).TextStyle(&Style(), "Comfy.Text.Muted").Text(FText::FromString(Preset.Name))
				]
			];
		}
		FormBox->AddSlot().AutoHeight().Padding(0, 0, 0, 10)
		[
			SNew(SVerticalBox)
			+ SVerticalBox::Slot().AutoHeight().Padding(0, 0, 0, 6)
			[
				SNew(STextBlock).TextStyle(&Style(), "Comfy.Text.Label").Text(LOCTEXT("Presets", "START FROM"))
			]
			+ SVerticalBox::Slot().AutoHeight()[Presets]
		];
	}
	if (Workflow->Inputs.Num() == 0)
	{
		FormBox->AddSlot().AutoHeight()
		[
			Card(SNew(STextBlock).TextStyle(&Style(), "Comfy.Text.Muted").AutoWrapText(true)
				.Text(LOCTEXT("NoInputs", "This workflow has no exposed inputs; it runs exactly as saved. Expose inputs with the Comfy for Unreal extension in the Graph view.")))
		];
		return;
	}
	if (Workflow->Inputs.ContainsByPredicate(ComfyRunInputs::CanVary))
	{
		FormBox->AddSlot().AutoHeight().HAlign(HAlign_Left).Padding(0, 0, 0, 8)
		[
			SNew(SButton)
			.ButtonStyle(&Style(), "Comfy.Button")
			.Text(LOCTEXT("NewVariation", "New variation"))
			.ToolTipText(LOCTEXT("NewVariationHelp", "Choose fresh fixed seeds and keep all other inputs. Press Run when ready."))
			.OnClicked_Lambda([this]()
			{
				if (SelectedWorkflow.IsValid()) ComfyRunInputs::NewVariation(SelectedWorkflow->Inputs, InputValues, RandomSeeds);
				return FReply::Handled();
			})
		];
	}
	if (const UComfySubsystem* Comfy = UComfySubsystem::Get())
	{
		for (const auto& Missing : Comfy->GetMissingModels(NAME_None, Workflow, InputValues))
			MissingModelNames.Add(Missing.Name);
	}
	for (const FComfyWorkflowInput& Input : Workflow->Inputs)
	{
		FormBox->AddSlot().AutoHeight().Padding(0, 0, 0, 8)[MakeInputCard(Input)];
	}
}

TSharedRef<SWidget> SComfyRunView::MakeInputCard(const FComfyWorkflowInput& Input)
{
	const FString Label = Input.Label.IsEmpty() ? FName::NameToDisplayString(Input.Name, false) : Input.Label;
	const FString Tooltip = Input.Tooltip.IsEmpty() ? FString::Printf(TEXT("%s on node %s"), *Input.InputName, *Input.NodeId) : Input.Tooltip;
	return Card(
		SNew(SVerticalBox)
		+ SVerticalBox::Slot().AutoHeight().Padding(0, 0, 0, 6)
		[
			SNew(STextBlock).TextStyle(&Style(), "Comfy.Text.Label").AutoWrapText(true)
			.Text_Lambda([Title = FText::FromString(Label.ToUpper()), bText = Input.Type == EComfyInputType::Text || Input.Type == EComfyInputType::String]() {
				return ComfyPrivacy::Enabled() && bText ? FText::Format(LOCTEXT("LiveInput", "{0} · visible on stream"), Title) : Title;
			})
			.ToolTipText_Lambda([Tooltip]() { return ComfyPrivacy::Enabled() ? FText::GetEmpty() : FText::FromString(Tooltip); })
		]
		+ SVerticalBox::Slot().AutoHeight()
		[
			MakeInputWidget(Input)
		]);
}

TSharedRef<SWidget> SComfyRunView::MakeInputWidget(const FComfyWorkflowInput& Input)
{
	const FString Name = Input.Name;
	if (Input.bLinked)
		return SNew(STextBlock).TextStyle(&Style(), "Comfy.Text.Muted").Text(LOCTEXT("ConnectedInput", "Supplied by the graph"));
	auto Getter = [this, Name, bModel = Input.Type == EComfyInputType::Model]() {
		const FString* Value = InputValues.Find(Name);
		if (!Value) return FText::GetEmpty();
		return bModel ? ComfyPrivacy::ModelFile(*Value) : FText::FromString(*Value);
	};
	auto Setter = [this, Name](const FText& Text) { InputValues.Add(Name, Text.ToString()); };

	switch (Input.Type)
	{
	case EComfyInputType::Text:
	{
		// The main prompt gets room, like App mode's prompt box.
		const bool bPrompt = Input.Source.Equals(TEXT("Prompt"), ESearchCase::IgnoreCase) || Input.Name.Contains(TEXT("prompt"));
		return SNew(SBox).MinDesiredHeight(bPrompt ? 120.f : 56.f).MaxDesiredHeight(240.f)
			[
				SNew(SMultiLineEditableTextBox)
				.AutoWrapText(true)
				.HintText(LOCTEXT("PromptHint", "Describe what you want"))
				.Text_Lambda(Getter)
				.OnTextChanged_Lambda(Setter)
			];
	}

	case EComfyInputType::Seed:
		return SNew(SHorizontalBox)
			+ SHorizontalBox::Slot().FillWidth(1.f)
			[
				SNew(SEditableTextBox)
				.IsEnabled_Lambda([this, Name]() { return !RandomSeeds.Contains(Name); })
				.Text_Lambda([this, Name, Getter]() { return RandomSeeds.Contains(Name) ? LOCTEXT("RandomSeed", "New seed every run") : Getter(); })
				.OnTextChanged_Lambda(Setter)
			]
			+ SHorizontalBox::Slot().AutoWidth().VAlign(VAlign_Center).Padding(10, 0, 0, 0)
			[
				SNew(SCheckBox)
				.IsChecked_Lambda([this, Name]() { return RandomSeeds.Contains(Name) ? ECheckBoxState::Checked : ECheckBoxState::Unchecked; })
				.OnCheckStateChanged_Lambda([this, Name](ECheckBoxState State)
				{
					if (State == ECheckBoxState::Checked)
					{
						RandomSeeds.Add(Name);
					}
					else
					{
						RandomSeeds.Remove(Name);
						const FString* Value = InputValues.Find(Name);
						if (!Value || !Value->IsNumeric() || Value->StartsWith(TEXT("-")))
						{
							FComfyWorkflowInput Seed;
							if (SelectedWorkflow.IsValid() && SelectedWorkflow->FindInput(Name, Seed))
								InputValues.Add(Name, ComfyWorkflowInputs::NewSeed(Seed));
						}
					}
				})
				[
					SNew(STextBlock).TextStyle(&Style(), "Comfy.Text").Text(LOCTEXT("Randomize", "Randomize"))
				]
			];

	case EComfyInputType::Int:
		return SNew(SSpinBox<int32>)
			.Value_Lambda([this, Name]() { const FString* Value = InputValues.Find(Name); return Value ? FCString::Atoi(**Value) : 0; })
			.OnValueChanged_Lambda([this, Name](int32 Value) { InputValues.Add(Name, LexToString(Value)); })
			.MinValue(Input.bHasMin ? TOptional<int32>(FMath::CeilToInt32(FMath::Clamp(Input.Min, double(MIN_int32), double(MAX_int32)))) : TOptional<int32>())
			.MaxValue(Input.bHasMax ? TOptional<int32>(FMath::FloorToInt32(FMath::Clamp(Input.Max, double(MIN_int32), double(MAX_int32)))) : TOptional<int32>())
			.Delta(Input.Step >= 1 && Input.Step <= MAX_int32 ? int32(Input.Step) : 1);

	case EComfyInputType::Float:
		return SNew(SSpinBox<float>)
			.Value_Lambda([this, Name]() { const FString* Value = InputValues.Find(Name); return Value ? FCString::Atof(**Value) : 0.f; })
			.OnValueChanged_Lambda([this, Name](float Value) { InputValues.Add(Name, FString::SanitizeFloat(Value)); })
			.MinValue(Input.bHasMin ? TOptional<float>(float(Input.Min)) : TOptional<float>())
			.MaxValue(Input.bHasMax ? TOptional<float>(float(Input.Max)) : TOptional<float>())
			.Delta(Input.Step > 0 ? float(Input.Step) : .05f);

	case EComfyInputType::Bool:
		return SNew(SCheckBox)
			.IsChecked_Lambda([this, Name]() { const FString* Value = InputValues.Find(Name); return Value && Value->ToBool() ? ECheckBoxState::Checked : ECheckBoxState::Unchecked; })
			.OnCheckStateChanged_Lambda([this, Name](ECheckBoxState State) { InputValues.Add(Name, State == ECheckBoxState::Checked ? TEXT("true") : TEXT("false")); });

	case EComfyInputType::File:
		return MakeFileInput(Input);

	case EComfyInputType::Model:
	case EComfyInputType::Enum:
	{
		const TArray<FString> Choices = Input.Type == EComfyInputType::Model
			? UComfySubsystem::Get()->GetInputOptions(NAME_None, SelectedWorkflow.Get(), Input.Name)
			: Input.Options;
		if (!Choices.IsEmpty() || MissingModelNames.Contains(Name))
		{
			TSharedPtr<TArray<TSharedPtr<FString>>> Options = MakeShared<TArray<TSharedPtr<FString>>>();
			for (const FString& Choice : Choices)
			{
				Options->Add(MakeShared<FString>(Choice));
			}
			OptionLists.Add(Options);
			TSharedRef<SWidget> Combo = SNew(SComboBox<TSharedPtr<FString>>)
				.OptionsSource(Options.Get())
				.IsEnabled(!Choices.IsEmpty())
				.OnGenerateWidget_Lambda([bModel = Input.Type == EComfyInputType::Model](TSharedPtr<FString> Item) {
					return SNew(STextBlock).Text(bModel ? ComfyPrivacy::ModelFile(*Item) : FText::FromString(*Item));
				})
				.OnSelectionChanged_Lambda([this, Name](TSharedPtr<FString> Item, ESelectInfo::Type)
				{
					if (!Item.IsValid()) return;
					InputValues.Add(Name, *Item);
					MissingModelNames.Remove(Name);
				})
				[
					SNew(STextBlock).Text_Lambda(Getter)
				];
			if (Input.Type != EComfyInputType::Model)
			{
				return Combo;
			}
			// The backend lacks the file this workflow was made for: say which one and where to get it.
			const FComfyModelDownload Download = Input.Download;
			const FString Wanted = !Download.File.IsEmpty() ? Download.File : Input.Prefer.Num() > 0 ? Input.Prefer[0] : FString();
			auto IsMissing = [this, Name]() { return MissingModelNames.Contains(Name); };
			return SNew(SVerticalBox)
				+ SVerticalBox::Slot().AutoHeight()[Combo]
				+ SVerticalBox::Slot().AutoHeight().Padding(0, 6, 0, 0)
				[
					SNew(STextBlock)
					.TextStyle(&Style(), "Comfy.Text.Error")
					.AutoWrapText(true)
					.Visibility_Lambda([IsMissing]() { return IsMissing() ? EVisibility::Visible : EVisibility::Collapsed; })
					.Text_Lambda([Download, Wanted]() {
						if (ComfyPrivacy::Enabled()) return LOCTEXT("PrivateMissing", "Required model missing. Choose an available file.");
						return Download.Folder.IsEmpty()
							? FText::Format(LOCTEXT("ModelMissing", "Not found on this backend: {0}. Pick another file above."), FText::FromString(Wanted))
							: FText::Format(LOCTEXT("ModelMissingFolder", "Not found on this backend: {0} ({1}). It goes in ComfyUI/models/{2}."),
								FText::FromString(Wanted), FText::FromString(Download.Size), FText::FromString(Download.Folder));
					})
				]
				+ SVerticalBox::Slot().AutoHeight().Padding(0, 6, 0, 0).HAlign(HAlign_Left)
				[
					SNew(SBox)
					.Visibility_Lambda([IsMissing, Url = Download.Url]() { return IsMissing() && Url.StartsWith(TEXT("https://")) ? EVisibility::Visible : EVisibility::Collapsed; })
					[
						Button(LOCTEXT("DownloadModel", "Download"), FOnClicked::CreateLambda([Url = Download.Url]()
						{
							FPlatformProcess::LaunchURL(*Url, nullptr, nullptr);
							return FReply::Handled();
						}))
					]
				];
		}
		if (Input.Type == EComfyInputType::Model)
		{
			// No list yet (backend not checked) or an empty folder.
			return SNew(STextBlock).TextStyle(&Style(), "Comfy.Text.Muted").AutoWrapText(true).Text_Lambda([Getter]()
			{
				const FText Value = Getter();
				return Value.IsEmpty() ? LOCTEXT("ModelUnknown", "Connect a backend to list its model files.") : Value;
			});
		}
		break;
	}

	default:
		break;
	}
	return SNew(SEditableTextBox).Text_Lambda(Getter).OnTextChanged_Lambda(Setter);
}

TSharedRef<SWidget> SComfyRunView::MakeFileInput(const FComfyWorkflowInput& Input)
{
	const FString Name = Input.Name;
	const bool bViewport = Input.Source.Equals(TEXT("ViewportCapture"), ESearchCase::IgnoreCase);
	const bool bImage = ComfyWorkflowInputs::IsImage(Input);
	return SNew(SVerticalBox)
		+ SVerticalBox::Slot().AutoHeight()
		[
			SNew(SDropTarget)
			.OnAllowDrop_Lambda([](TSharedPtr<FDragDropOperation> Operation)
			{
				return Operation.IsValid() && (Operation->IsOfType<FAssetDragDropOp>() || Operation->IsOfType<FExternalDragOperation>());
			})
			.OnIsRecognized_Lambda([](TSharedPtr<FDragDropOperation> Operation)
			{
				return Operation.IsValid() && (Operation->IsOfType<FAssetDragDropOp>() || Operation->IsOfType<FExternalDragOperation>());
			})
			.OnDropped_Lambda([this, Name](const FGeometry&, const FDragDropEvent& Event)
			{
				const TSharedPtr<FDragDropOperation> Operation = Event.GetOperation();
				if (Operation.IsValid() && Operation->IsOfType<FExternalDragOperation>())
				{
					const TArray<FString>& Files = StaticCastSharedPtr<FExternalDragOperation>(Operation)->GetFiles();
					if (Files.Num() > 0) SetFileInputPath(Name, Files[0]);
				}
				else if (Operation.IsValid() && Operation->IsOfType<FAssetDragDropOp>())
				{
					const TArray<FAssetData>& Assets = StaticCastSharedPtr<FAssetDragDropOp>(Operation)->GetAssets();
					if (Assets.Num() > 0)
					{
						SetFileFromAsset(Name, Assets[0].GetAsset());
					}
				}
				return FReply::Handled();
			})
			[
				SNew(SBorder)
				.BorderImage(Style().GetBrush("Comfy.DropZone"))
				.Padding(FMargin(12, 18))
				.HAlign(HAlign_Center)
				[
					SNew(STextBlock)
					.TextStyle(&Style(), "Comfy.Text.Muted")
					.Justification(ETextJustify::Center)
					.AutoWrapText(true)
					.Text_Lambda([this, Name, bImage]()
					{
						const FString* Value = InputValues.Find(Name);
						if (Value && !Value->IsEmpty() && ComfyPrivacy::Enabled()) return LOCTEXT("PrivateFile", "File selected");
						return Value && !Value->IsEmpty() ? FText::FromString(FPaths::GetCleanFilename(*Value)) : bImage
							? LOCTEXT("TatamiDropHere", "Drop a texture or image file here")
							: LOCTEXT("DropHere", "Drop a texture, mesh or file here");
					})
				]
			]
		]
		+ SVerticalBox::Slot().AutoHeight().Padding(0, 6, 0, 0)
		[
			SNew(SHorizontalBox)
			+ SHorizontalBox::Slot().AutoWidth().Padding(0, 0, 6, 0)
			[
				Button(LOCTEXT("UseSelection", "Use selection"), FOnClicked::CreateLambda([this, Name, bImage]()
				{
					TArray<FAssetData> Selected;
					FModuleManager::LoadModuleChecked<FContentBrowserModule>("ContentBrowser").Get().GetSelectedAssets(Selected);
					if (bImage)
					{
						const auto* Texture = Selected.FindByPredicate([](const FAssetData& Data) { return Data.IsInstanceOf(UTexture2D::StaticClass()); });
						SetFileFromAsset(Name, Texture ? Texture->GetAsset() : nullptr);
					}
					else if (Selected.Num() > 0)
					{
						SetFileFromAsset(Name, Selected[0].GetAsset());
					}
					else
					{
						SetStatus(LOCTEXT("NoSelection", "Select a texture or mesh in the Content Browser first."), true);
					}
					return FReply::Handled();
				}))
			]
			+ SHorizontalBox::Slot().AutoWidth().Padding(0, 0, 6, 0)
			[
				Button(LOCTEXT("Viewport", "Viewport"), FOnClicked::CreateLambda([this, Name]()
				{
					FString Error;
					const FString Path = UComfyEditorLibrary::CaptureActiveViewport(Error);
					if (Path.IsEmpty())
					{
						SetStatus(FText::FromString(Error), true);
					}
					else
					{
						SetFileInputPath(Name, Path);
					}
					return FReply::Handled();
				}), bViewport ? FName("Comfy.Button.Primary") : FName("Comfy.Button"))
			]
			+ SHorizontalBox::Slot().AutoWidth()
			[
				Button(LOCTEXT("Browse", "Browse..."), FOnClicked::CreateLambda([this, Name, bImage]()
				{
					TArray<FString> Files;
					IDesktopPlatform* Platform = FDesktopPlatformModule::Get();
					const void* Parent = FSlateApplication::Get().FindBestParentWindowHandleForDialogs(AsShared());
					const FString Filter = !bImage ? TEXT("All files (*.*)|*.*")
						: !IsTatamiForm() ? TEXT("Images|*.png;*.jpg;*.jpeg;*.webp;*.bmp;*.tif;*.tiff;*.gif") : UsingRouter()
						? TEXT("Images|*.png;*.jpg;*.jpeg;*.webp") : TEXT("Images|*.png;*.jpg;*.jpeg;*.webp;*.bmp;*.tif;*.tiff");
					if (Platform && Platform->OpenFileDialog(Parent, TEXT("Choose input file"), FPaths::ProjectDir(), TEXT(""), Filter, EFileDialogFlags::None, Files) && Files.Num() > 0)
					{
						SetFileInputPath(Name, FPaths::ConvertRelativePathToFull(Files[0]));
					}
					return FReply::Handled();
				}))
			]
		];
}

void SComfyRunView::SetFileInputPath(const FString& Name, const FString& Path)
{
	FComfyWorkflowInput Input;
	if (!SelectedWorkflow.IsValid() || !SelectedWorkflow->FindInput(Name, Input)) return;
	if (IsTatamiForm())
	{
		static const TSet<FString> RouterImages = {TEXT("png"), TEXT("jpg"), TEXT("jpeg"), TEXT("webp")};
		const FString Ext = FPaths::GetExtension(Path).ToLower();
		if (Ext == TEXT("gif") || (UsingRouter() && !RouterImages.Contains(Ext)))
		{
			SetStatus(UsingRouter() ? LOCTEXT("RouterImageFile", "Drop a PNG, JPEG or WebP image.")
				: LOCTEXT("TatamiImageFile", "Drop a PNG, JPEG, WebP, BMP or TIFF image."), true);
			return;
		}
	}
	FString Error;
	if (!ComfyWorkflowInputs::ValidateFile(Input, Path, Error))
	{
		SetStatus(FText::FromString(Error), true);
		return;
	}
	InputValues.Add(Name, Path);
	SetStatus(FText::GetEmpty(), false);
}

void SComfyRunView::SetFileFromAsset(const FString& Name, UObject* Asset)
{
	FString Error;
	FComfyWorkflowInput Input;
	if (!SelectedWorkflow.IsValid() || !SelectedWorkflow->FindInput(Name, Input)) return;
	if (ComfyWorkflowInputs::IsImage(Input) && !Cast<UTexture2D>(Asset))
	{
		SetStatus(LOCTEXT("TatamiSource", "Choose a 2D texture in the Content Browser or drop an image file."), true);
		return;
	}
	const FString Path = UComfyEditorLibrary::ExportAssetForInput(Asset, Error);
	if (Path.IsEmpty())
	{
		SetStatus(FText::FromString(Error), true);
		return;
	}
	SetFileInputPath(Name, Path);
}

TSharedRef<SWidget> SComfyRunView::BuildOptionsCard()
{
	auto Check = [this](const FText& Label, bool* Value)
	{
		return SNew(SCheckBox)
			.IsChecked_Lambda([Value]() { return *Value ? ECheckBoxState::Checked : ECheckBoxState::Unchecked; })
			.OnCheckStateChanged_Lambda([Value](ECheckBoxState State) { *Value = State == ECheckBoxState::Checked; })
			[
				SNew(STextBlock).TextStyle(&Style(), "Comfy.Text").Text(Label)
			];
	};
	return Card(
		SNew(SVerticalBox)
		+ SVerticalBox::Slot().AutoHeight().Padding(0, 0, 0, 6)
		[
			SNew(STextBlock).TextStyle(&Style(), "Comfy.Text.Label").Text(LOCTEXT("UnrealOptions", "IN UNREAL"))
		]
		+ SVerticalBox::Slot().AutoHeight().Padding(0, 2)[Check(LOCTEXT("AutoImport", "Import results when they finish"), &bAutoImport)]
		+ SVerticalBox::Slot().AutoHeight().Padding(0, 2)
		[
			SNew(SCheckBox)
			.IsChecked_Lambda([this]() { return bCreateMaterial ? ECheckBoxState::Checked : ECheckBoxState::Unchecked; })
			.OnCheckStateChanged_Lambda([this](ECheckBoxState State) { bCreateMaterial = State == ECheckBoxState::Checked; })
			[SNew(STextBlock).TextStyle(&Style(), "Comfy.Text").Text_Lambda([this]() { return IsTatamiForm()
				? LOCTEXT("TatamiMaterial", "Create a PBR material from selected maps")
				: LOCTEXT("MakeMaterial", "Make a material from images"); })]
		]
		+ SVerticalBox::Slot().AutoHeight().Padding(0, 2)
		[
			SNew(SBox).Visibility_Lambda([this]() { return IsTatamiForm() ? EVisibility::Collapsed : EVisibility::Visible; })
			[Check(LOCTEXT("Tileable", "Tileable, with a derived normal map"), &bMakeTileable)]
		]
		+ SVerticalBox::Slot().AutoHeight().Padding(0, 6, 0, 0)
		[
			SNew(SEditableTextBox)
			.ToolTipText(LOCTEXT("SaveToTooltip", "Content folder for imported assets"))
			.IsReadOnly_Lambda([]() { return ComfyPrivacy::Enabled(); })
			.Text_Lambda([this]() { return ComfyPrivacy::Enabled() ? LOCTEXT("PrivateFolder", "Import folder hidden") : FText::FromString(DestinationFolder); })
			.OnTextCommitted_Lambda([this](const FText& Text, ETextCommit::Type) { if (!ComfyPrivacy::Enabled()) DestinationFolder = Text.ToString(); })
		]);
}

TSharedRef<SWidget> SComfyRunView::BuildRunBar()
{
	return SNew(SVerticalBox)
		+ SVerticalBox::Slot().AutoHeight().Padding(0, 0, 0, 6)
		[
			SNew(STextBlock)
			.AutoWrapText(true)
			.Text_Lambda([this]() { return ComfyPrivacy::Status(Status, bStatusIsError); })
			.ColorAndOpacity_Lambda([this]() { return FSlateColor(bStatusIsError ? FComfyEditorStyle::FPalette::Danger : FComfyEditorStyle::FPalette::TextMuted); })
			.Visibility_Lambda([this]() { return Status.IsEmpty() ? EVisibility::Collapsed : EVisibility::Visible; })
		]
		+ SVerticalBox::Slot().AutoHeight()
		[
			SNew(SHorizontalBox)
			+ SHorizontalBox::Slot().AutoWidth().VAlign(VAlign_Center).Padding(0, 0, 6, 0)
			[
				SNew(STextBlock).TextStyle(&Style(), "Comfy.Text.Muted").Text(LOCTEXT("Batch", "Batch"))
			]
			+ SHorizontalBox::Slot().AutoWidth().Padding(0, 0, 8, 0)
			[
				SNew(SBox).WidthOverride(56.f).HeightOverride(40.f).ToolTipText(LOCTEXT("BatchTooltip", "How many runs to queue, each with its own seed when the seed is random"))
				[
					SNew(SSpinBox<int32>)
					.MinValue(1).MaxValue(16).MinSliderValue(1).MaxSliderValue(16)
					.Value_Lambda([this]() { return BatchCount; })
					.OnValueChanged_Lambda([this](int32 Value) { BatchCount = FMath::Clamp(Value, 1, 16); })
				]
			]
			+ SHorizontalBox::Slot().FillWidth(1.f)
			[
				SNew(SBox).HeightOverride(40.f)
				[
					SNew(SButton)
					.ButtonStyle(&Style(), "Comfy.Button.Primary")
					.HAlign(HAlign_Center).VAlign(VAlign_Center)
					.IsEnabled(this, &SComfyRunView::CanRun)
					.ToolTipText_Lambda([this]() {
						if (UsingRouter()) return LOCTEXT("RouterWorkflow", "Router runs Tatami in Texture Generator. Choose a workflow backend to run this graph.");
						return CanRun() ? FText::GetEmpty() : LOCTEXT("RunDisabled", "Connect a backend first. The status line at the top says what's wrong.");
					})
					.OnClicked(this, &SComfyRunView::OnRun)
					[
						SNew(STextBlock).TextStyle(&Style(), "Comfy.Text.Title").Text(LOCTEXT("Run", "Run"))
					]
				]
			]
		];
}

bool SComfyRunView::UsingRouter()
{
	FComfyBackendProfile Profile;
	const auto* Comfy = UComfySubsystem::Get();
	return Comfy && Comfy->GetBackendProfile(NAME_None, Profile) && Profile.Kind == EComfyBackendKind::Router;
}

bool SComfyRunView::CanRun() const
{
	// Not while the active backend is known to be unreachable: the run would only fail.
	const auto* Comfy = UComfySubsystem::Get();
	FComfyBackendProfile Profile;
	if (!SelectedWorkflow.IsValid() || !Comfy || !Comfy->GetBackendProfile(NAME_None, Profile)) return false;
	if (Profile.Kind == EComfyBackendKind::Router && !IsTextureGenerator()) return false;
	return !ActiveStatus.IsSet() || ActiveStatus->Backend != Profile.Name || ActiveStatus->bReachable;
}

FReply SComfyRunView::OnRun()
{
	UComfySubsystem* Comfy = UComfySubsystem::Get();
	UComfyWorkflow* Workflow = SelectedWorkflow.Get();
	if (!Comfy || !Workflow)
	{
		return FReply::Handled();
	}
	TMap<FString, FString> Values = InputValues;
	for (const FString& Seed : RandomSeeds) Values.Add(Seed, TEXT("random"));
	SubmitWorkflow(Workflow, MoveTemp(Values), BatchCount);
	return FReply::Handled();
}

void SComfyRunView::SubmitWorkflow(UComfyWorkflow* Workflow, TMap<FString, FString> Values, int32 Count)
{
	UComfySubsystem* Comfy = UComfySubsystem::Get();
	if (!Comfy || !Workflow) return;
	const bool bGenerator = IsTextureGenerator();
	SetStatus(FText::GetEmpty(), false);

	// Catch what would only fail on the backend: missing models and empty file inputs.
	const TArray<FComfyWorkflowInput> MissingModels = Comfy->GetMissingModels(NAME_None, Workflow, Values);
	if (MissingModels.Num() > 0)
	{
		SetStatus(FText::FromString(UComfySubsystem::DescribeMissingModels(Comfy->GetActiveBackend(), MissingModels)), true);
		return;
	}
	for (const FComfyWorkflowInput& Input : Workflow->Inputs)
	{
		const FString* Value = Values.Find(Input.Name);
		if (Input.bLinked || Input.Type != EComfyInputType::File) continue;
		if (Value && !Value->IsEmpty())
		{
			if (FPaths::FileExists(*Value)) continue;
			SetStatus(LOCTEXT("SourceMissing", "The selected file is no longer available. Choose it again before running."), true);
			return;
		}
		// An empty texture or mesh input takes the Content Browser selection, as its source says.
		const bool bTextures = Input.Source.Equals(TEXT("SelectedTextures"), ESearchCase::IgnoreCase);
		const bool bMeshes = Input.Source.Equals(TEXT("SelectedMeshes"), ESearchCase::IgnoreCase);
		if (bTextures || bMeshes)
		{
			TArray<FAssetData> Selected;
			FModuleManager::LoadModuleChecked<FContentBrowserModule>("ContentBrowser").Get().GetSelectedAssets(Selected);
			const UClass* Wanted = bTextures ? UTexture2D::StaticClass() : UStaticMesh::StaticClass();
			const FAssetData* Match = Selected.FindByPredicate([Wanted](const FAssetData& Asset) { return Asset.IsInstanceOf(Wanted); });
			if (Match)
			{
				SetFileFromAsset(Input.Name, Match->GetAsset());
				Value = InputValues.Find(Input.Name);
				if (Value) Values.Add(Input.Name, *Value);
			}
		}
		if (!Value || Value->IsEmpty())
		{
			const FString Label = Input.Label.IsEmpty() ? Input.Name : Input.Label;
			SetStatus(bTextures
				? FText::Format(LOCTEXT("NeedTexture", "{0}: select a texture in the Content Browser, or drop an image file on it."), FText::FromString(Label))
				: FText::Format(LOCTEXT("NeedFile", "{0}: drop a file on it, or choose one with Browse."), FText::FromString(Label)), true);
			return;
		}
	}

	// Report invalid values in the form before creating any jobs in a batch.
	FString ValidationError;
	if (!Workflow->BuildGraph(Values, {}, ValidationError))
	{
		SetStatus(FText::FromString(ValidationError), true);
		return;
	}
	const FName Payer = Comfy->GetActiveBackend();
	if (Comfy->SpendsCredits(Payer, Workflow))
	{
		const int32 Limit = FMath::Clamp(GetDefault<UComfySettings>()->PaidWorkflowBatchLimit, 1, 16);
		if (Count > Limit)
		{
			SetStatus(FText::Format(LOCTEXT("BatchLimit","The paid workflow batch limit for this project is {0}."), FText::AsNumber(Limit)), true);
			return;
		}
		if (!ComfyJobs::ConfirmSpend(Payer, FText::Format(LOCTEXT("PaidWorkflow","Submit {0} workflow run(s)"), FText::AsNumber(Count)),
			TEXT("Workflow cost unknown · may use credits or free runs"))) return;
	}
	for (int32 Index = 0; Index < Count; ++Index)
	{
		WatchJob(Comfy->RunWorkflow(Workflow, Values, Payer), bGenerator);
	}
}

SComfyRunView::FImportPlan SComfyRunView::CaptureImportPlan() const
{
	FString Folder = DestinationFolder.TrimStartAndEnd();
	if (Folder.IsEmpty()) Folder = GetDefault<UComfySettings>()->DefaultImportFolder;
	return {MoveTemp(Folder), bAutoImport, bCreateMaterial, bMakeTileable};
}

void SComfyRunView::WatchJob(UComfyJob* Job, bool bGenerator)
{
	if (!Job) return;
	// Edits to the next run's destination or material options must not redirect an in-flight job.
	const FImportPlan Plan = CaptureImportPlan();
	Job->StudioInputs.Add(TEXT("import_destination"), Plan.Folder);
	if (bGenerator)
	{
		if (Generator->bText) Job->StudioInputs.Add(TEXT("seed_mode"), Generator->SeedMode);
		// Router already recorded the exact inputs. Local model and map choices do not apply.
		if (Job->BackendKind != EComfyBackendKind::Router)
		{
			Generator->Record(*Job);
		}
		Generator->Pending = Job;
		if (!Job->IsFinished() || Job->Succeeded()) Generator->AdvanceSeed();
		SelectJob(Job);
	}
	if (Job->IsFinished())
	{
		Job->SaveRecord();
		HandleJobFinished(Job, Plan);
		return;
	}
	TWeakPtr<SComfyRunView> WeakThis = SharedThis(this);
	Job->OnFinishedNative.AddLambda([WeakThis, Plan](UComfyJob* Finished)
	{
		if (const TSharedPtr<SComfyRunView> This = WeakThis.Pin())
		{
			This->HandleJobFinished(Finished, Plan);
		}
	});
}

// Gallery ------------------------------------------------------------------------------------

TSharedRef<SWidget> SComfyRunView::BuildMapPicker()
{
	const TSharedRef<SWrapBox> Tabs = SNew(SWrapBox).UseAllottedSize(true).InnerSlotPadding(FVector2D(4,4));
	const auto Add = [this,&Tabs](const FString& Name, const FText& Label)
	{
		Tabs->AddSlot()
		[
			SNew(SBorder).Padding(0)
			.Visibility_Lambda([this, Name]()
			{
				const UComfyJob* Job = SelectedJob.Get();
				return Job && Job->Outputs.ContainsByPredicate([&Name](const FComfyOutputFile& File) { return File.Name == Name; })
					? EVisibility::Visible : EVisibility::Collapsed;
			})
			.BorderImage_Lambda([this, Name]() { return SelectedMap == Name ? Style().GetBrush("Comfy.Home.Selected") : FStyleDefaults::GetNoBrush(); })
			[
				SNew(SButton).ButtonStyle(&Style(),"Comfy.Home.Nav").ContentPadding(FMargin(9,6))
				.OnClicked_Lambda([this,Name]() { SelectedMap = Name; return FReply::Handled(); })
				[SNew(STextBlock).TextStyle(&Style(),"Comfy.Text").Text(Label)]
			]
		];
	};
	Add(TEXT("basecolor"), LOCTEXT("BaseColor","Base color"));
	Add(TEXT("normal"), LOCTEXT("Normal","Normal"));
	Add(TEXT("roughness"), LOCTEXT("Roughness","Roughness"));
	Add(TEXT("ao"), LOCTEXT("Occlusion","Ambient occlusion"));
	Add(TEXT("height"), LOCTEXT("Height","Height"));
	Add(TEXT("texture"), LOCTEXT("TextureImage","Source texture"));
	return SNew(SBox).Padding(0,0,0,8)
		.Visibility_Lambda([this]() { const UComfyJob* Job = SelectedJob.Get(); return Job && Job->Succeeded()
			&& UComfyEditorLibrary::IsTatamiJob(Job) ? EVisibility::Visible : EVisibility::Collapsed; })
		[Tabs];
}

namespace ComfyRunViewPrivate
{
	static FText OutputLabel(const UComfyJob& Job, const FComfyOutputFile& File)
	{
		const FText Kind = File.Kind == EComfyOutputKind::Mesh ? LOCTEXT("MeshOutput", "Mesh") : LOCTEXT("AudioOutput", "Audio");
		const FString Format = FPaths::GetExtension(File.FileName).ToUpper();
		// Jobs may contain several assets in one format, including old .bin
		// downloads. Number them without exposing user filenames on screen.
		int32 Count = 0, Index = 1;
		for (const auto& Other : Job.Outputs)
		{
			if (Other.Kind != File.Kind || !FPaths::GetExtension(Other.FileName).Equals(Format, ESearchCase::IgnoreCase)) continue;
			++Count;
			if (Other.FileName.Compare(File.FileName, ESearchCase::CaseSensitive) < 0) ++Index;
		}
		FText Ext = FText::FromString(Format);
		if (Count > 1) Ext = FText::Format(LOCTEXT("NumberedOutput", "{0} #{1}"), Ext, FText::AsNumber(Index));
		return FText::Format(ComfyOutputs::SupportsImport(File) ? LOCTEXT("Format", "{0} · {1}")
			: LOCTEXT("FormatDownloadOnly", "{0} · {1} · Download only"), Kind, Ext);
	}
}

bool SComfyRunView::CanImportPrimary() const
{
	const auto* Main = ComfyOutputs::Primary(SelectedJob.Get());
	return Main && (!ComfyOutputs::IsDeliverable(*Main) || ComfyOutputs::SupportsImport(*Main));
}

TSharedRef<SWidget> SComfyRunView::BuildOutputPicker()
{
	// Keep the action outside the image overlay. Cover art must not hide Play or Open mesh.
	return SNew(SBox).Padding(0, 0, 0, 8)
		.Visibility_Lambda([this]()
		{
			const auto* Job = SelectedJob.Get();
			const auto* Main = ComfyOutputs::Primary(Job);
			return Main && Job->Succeeded() && ComfyOutputs::IsDeliverable(*Main) ? EVisibility::Visible : EVisibility::Collapsed;
		})
		[SNew(SVerticalBox)
		+ SVerticalBox::Slot().AutoHeight()
		[SNew(SWrapBox).UseAllottedSize(true).InnerSlotPadding(FVector2D(8, 6))
			+ SWrapBox::Slot().VAlign(VAlign_Center)
			[SNew(STextBlock).TextStyle(&Style(),"Comfy.Text.Label").Text(LOCTEXT("PrimaryOutput", "PRIMARY OUTPUT"))]
			+ SWrapBox::Slot()
			[SNew(SComboButton).ButtonStyle(&Style(), "Comfy.Button")
				.OnGetMenuContent(this, &SComfyRunView::BuildOutputMenu)
				.ButtonContent()[SNew(STextBlock).TextStyle(&Style(), "Comfy.Text").Text_Lambda([this]()
				{
					const auto* Main = ComfyOutputs::Primary(SelectedJob.Get());
					return Main ? OutputLabel(*SelectedJob.Get(), *Main) : FText::GetEmpty();
				})]]
			+ SWrapBox::Slot()
			[SNew(SButton).ButtonStyle(&Style(), "Comfy.Button.Primary").OnClicked(this, &SComfyRunView::OnPreviewAction)
				[SNew(STextBlock).TextStyle(&Style(), "Comfy.Text").Text(this, &SComfyRunView::GetPreviewAction)]]
			+ SWrapBox::Slot().VAlign(VAlign_Center)
			[SNew(STextBlock).TextStyle(&Style(), "Comfy.Text.Muted").Text_Lambda([this]()
			{
				if (!SelectedJob.IsValid()) return FText::GetEmpty();
				const auto* Image = SelectedJob->Outputs.FindByPredicate([](const auto& File)
				{
					return File.Kind == EComfyOutputKind::Image && (File.Role.IsEmpty() || File.Role == TEXT("preview"));
				});
				return Image ? FText::Format(LOCTEXT("PreviewArt", "Preview · {0}"), FText::FromString(FPaths::GetExtension(Image->FileName).ToUpper())) : FText::GetEmpty();
			})]]
		+ SVerticalBox::Slot().AutoHeight()
		[SNew(STextBlock).TextStyle(&Style(), "Comfy.Text.Error").AutoWrapText(true).Text_Lambda([this]()
		{
			if (!SelectedJob.IsValid() || SelectedJob->ErrorMessage.IsEmpty()) return FText::GetEmpty();
			return ComfyPrivacy::Status(FText::FromString(SelectedJob->ErrorMessage), true);
		})]];
}

TSharedRef<SWidget> SComfyRunView::BuildOutputMenu()
{
	auto List = SNew(SVerticalBox);
	UComfyJob* Job = SelectedJob.Get();
	if (!Job || !Job->Succeeded()) return List;
	const auto* Main = ComfyOutputs::Primary(Job);
	for (const auto& File : Job->Outputs)
	{
		if (!ComfyOutputs::IsDeliverable(File)) continue;
		const bool bPresent = FPaths::FileExists(File.LocalPath);
		const bool bSelected = &File == Main;
		const bool bFetch = Job->BackendKind == EComfyBackendKind::Router && !Job->RemoteId.IsEmpty();
		const FText Action = bPresent ? (bSelected ? LOCTEXT("CurrentOutput", "Selected") : LOCTEXT("UseOutput", "Select"))
			: (bFetch ? LOCTEXT("FetchOutput", "Download and select") : LOCTEXT("UnavailableOutput", "Missing file"));
		List->AddSlot().AutoHeight().Padding(2)
			[SNew(SButton).ButtonStyle(&Style(), "Comfy.Button.Ghost").ContentPadding(FMargin(10, 7))
			.IsEnabled(bPresent ? !bSelected : bFetch)
			.OnClicked_Lambda([this, Weak = SelectedJob, FileName = File.FileName]()
			{
				return SelectedJob == Weak ? ChooseOutput(FileName) : FReply::Handled();
			})
			[SNew(SHorizontalBox)
				+ SHorizontalBox::Slot().VAlign(VAlign_Center).Padding(0, 0, 18, 0)
				[SNew(STextBlock).TextStyle(&Style(), "Comfy.Text").Text(OutputLabel(*Job, File))]
				+ SHorizontalBox::Slot().AutoWidth().VAlign(VAlign_Center)
				[SNew(STextBlock).TextStyle(&Style(), "Comfy.Text.Muted").Text(Action)]]];
	}
	return SNew(SBox).MinDesiredWidth(300).MaxDesiredHeight(360)[SNew(SScrollBox) + SScrollBox::Slot()[List]];
}

FReply SComfyRunView::ChooseOutput(const FString& FileName)
{
	auto* Job = SelectedJob.Get();
	if (!Job || !Job->Succeeded()) return FReply::Handled();
	const auto* Choice = Job->Outputs.FindByPredicate([&](const auto& File)
	{
		return ComfyOutputs::IsDeliverable(File) && File.FileName == FileName;
	});
	if (!Choice) return FReply::Handled();
	if (PlayingJob == Job && GEditor)
	{
		if (auto* Player = GEditor->GetPreviewAudioComponent()) Player->Stop();
		PlayingJob.Reset();
	}
	const FString Previous = ComfyOutputs::Primary(Job)->FileName;
	Job->StudioInputs.Add(TEXT("primary_output"), Choice->FileName);
	SetStatus(FText::GetEmpty(), false);
	if (FPaths::FileExists(Choice->LocalPath))
	{
		ComfyOutputs::Prioritize(Job);
		Job->ErrorMessage.Reset();
		if (!Job->SaveRecord()) SetStatus(LOCTEXT("OutputSaveFailed", "Could not save the output selection."), true);
	}
	else
	{
		Job->StudioInputs.Add(TEXT("previous_primary"), Previous);
		auto* Comfy = UComfySubsystem::Get();
		FString Error;
		if (!Comfy || !Comfy->ResumeJob(Job, Error, true))
		{
			Job->StudioInputs.Remove(TEXT("previous_primary"));
			Job->StudioInputs.Add(TEXT("primary_output"), Previous);
			SetStatus(Error.IsEmpty() ? LOCTEXT("FetchFailed", "Unable to retrieve this format.") : FText::FromString(Error), true);
			FNotificationInfo Info(ComfyPrivacy::Status(Status, true));
			FSlateNotificationManager::Get().AddNotification(Info);
		}
	}
	FSlateApplication::Get().DismissAllMenus();
	return FReply::Handled();
}

TSharedRef<SWidget> SComfyRunView::BuildGallery()
{
	return SNew(SVerticalBox)
		+ SVerticalBox::Slot().AutoHeight()[BuildMapPicker()]
		+ SVerticalBox::Slot().AutoHeight()[BuildOutputPicker()]
		+ SVerticalBox::Slot().FillHeight(1.f)
		[
			SNew(SBorder)
			.BorderImage(Style().GetBrush("Comfy.Preview"))
			.Padding(8)
			[
				SNew(SOverlay)
				+ SOverlay::Slot().VAlign(VAlign_Center).HAlign(HAlign_Center)
				[
					SNew(SVerticalBox).Visibility_Lambda([this]() { return IsTatamiForm() && !SelectedJob.IsValid() ? EVisibility::HitTestInvisible : EVisibility::Collapsed; })
					+ SVerticalBox::Slot().AutoHeight().HAlign(HAlign_Center)
					[
						SNew(SBox).WidthOverride(340).HeightOverride(340)
						[
							SNew(SScaleBox).Stretch(EStretch::ScaleToFit)
							[SNew(SImage).Image_Lambda([this]()
							{
								const FString Id = TatamiId(SelectedWorkflow.Get());
								return Id.IsEmpty() ? FStyleDefaults::GetNoBrush() : Style().GetBrush(FName(*(TEXT("Comfy.Tatami.") + Id)));
							})]
						]
					]
					+ SVerticalBox::Slot().AutoHeight().Padding(0,12,0,0).HAlign(HAlign_Center)
					[SNew(STextBlock).TextStyle(&Style(),"Comfy.Text.Muted").Text(LOCTEXT("Example","Example material"))]
				]
				+ SOverlay::Slot()
				[
					SNew(SScaleBox)
					.Stretch(EStretch::ScaleToFit)
					[
						SNew(SImage).Image_Lambda([this]() { return GetJobBrush(SelectedJob.Get(), SelectedMap); })
					]
				]
				+ SOverlay::Slot().HAlign(HAlign_Center).VAlign(VAlign_Center)
				[
					SNew(SVerticalBox)
					.Visibility_Lambda([this]() { return (!SelectedJob.IsValid() && IsTatamiForm()) || GetJobBrush(SelectedJob.Get(), SelectedMap) ? EVisibility::Collapsed : EVisibility::SelfHitTestInvisible; })
					+ SVerticalBox::Slot().AutoHeight()
					[
						SNew(STextBlock)
						.TextStyle(&Style(), "Comfy.Text.Muted")
						.Justification(ETextJustify::Center)
						.AutoWrapText(true)
						.Text(this, &SComfyRunView::GetPreviewText)
					]
				]
			]
		]
		+ SVerticalBox::Slot().AutoHeight().Padding(0, 10, 0, 10)
		[
			SNew(SWrapBox).UseAllottedSize(true).InnerSlotPadding(FVector2D(6, 6))
			.IsEnabled_Lambda([this]() { return SelectedJob.IsValid() && SelectedJob->Succeeded(); })
			+ SWrapBox::Slot()[SNew(SBox).IsEnabled(this, &SComfyRunView::CanImportPrimary)
				[Button(LOCTEXT("Import", "Import"), FOnClicked::CreateSP(this, &SComfyRunView::OnImport), "Comfy.Button.Primary")]]
			+ SWrapBox::Slot()[SNew(SBox).IsEnabled(this, &SComfyRunView::CanImportPrimary)
				[Button(LOCTEXT("Replace", "Replace on selection"), FOnClicked::CreateSP(this, &SComfyRunView::OnReplace))]]
			+ SWrapBox::Slot()[Button(LOCTEXT("Revert", "Revert"), FOnClicked::CreateSP(this, &SComfyRunView::OnRevert))]
			+ SWrapBox::Slot()[Button(LOCTEXT("ShowInBrowser", "Show in Content Browser"), FOnClicked::CreateSP(this, &SComfyRunView::OnShowInContentBrowser))]
			+ SWrapBox::Slot()[Button(LOCTEXT("OpenInGraph", "Open in Graph"), FOnClicked::CreateSP(this, &SComfyRunView::OnOpenInGraphClicked), "Comfy.Button.Ghost")]
		]
		+ SVerticalBox::Slot().AutoHeight()
		[
			SNew(SBox).HeightOverride(100.f)
			[
				SNew(SScrollBox)
				.Orientation(Orient_Horizontal)
				+ SScrollBox::Slot()
				[
					SAssignNew(Strip, SHorizontalBox)
				]
			]
		];
}

void SComfyRunView::RebuildStrip()
{
	Strip->ClearChildren();
	const UComfySubsystem* Comfy = UComfySubsystem::Get();
	if (!Comfy)
	{
		return;
	}
	TArray<UComfyJob*> Jobs = Comfy->GetJobs();
	for (int32 Index = Jobs.Num() - 1; Index >= 0; --Index)
	{
		Strip->AddSlot().AutoWidth().Padding(0, 0, 8, 0)[MakeJobTile(Jobs[Index])];
	}
}

TSharedRef<SWidget> SComfyRunView::MakeJobTile(UComfyJob* Job)
{
	const TWeakObjectPtr<UComfyJob> WeakJob = Job;
	return SNew(SButton)
		.ButtonStyle(&Style(), "Comfy.Button.Ghost")
		.ContentPadding(0)
		.ToolTipText_Lambda([WeakJob]() { return !WeakJob.IsValid() ? FText::GetEmpty() : ComfyPrivacy::Enabled()
			? FText::FromString(WeakJob->GetStateText()) : FText::FromString(WeakJob->Title + TEXT("\n") + WeakJob->GetStateText()); })
		.OnClicked_Lambda([this, WeakJob]() { SelectJob(WeakJob.Get()); return FReply::Handled(); })
		[
			SNew(SBorder)
			.BorderImage_Lambda([this, WeakJob]() { return Style().GetBrush(SelectedJob == WeakJob ? "Comfy.Card.Selected" : "Comfy.Card"); })
			.Padding(3)
			[
				SNew(SBox).WidthOverride(88.f).HeightOverride(88.f)
				[
					SNew(SOverlay)
					+ SOverlay::Slot()
					[
						SNew(SScaleBox).Stretch(EStretch::ScaleToFill)
						[
							SNew(SImage).Image_Lambda([this, WeakJob]() { return GetJobBrush(WeakJob.Get(), FString(), true); })
						]
					]
					+ SOverlay::Slot().HAlign(HAlign_Center).VAlign(VAlign_Center)
					[
						SNew(STextBlock)
						.TextStyle(&Style(), "Comfy.Text.Muted")
						.Visibility_Lambda([this, WeakJob]() { return GetJobBrush(WeakJob.Get(), FString(), true) ? EVisibility::Collapsed : EVisibility::HitTestInvisible; })
						.Text_Lambda([WeakJob]()
						{
							if (!WeakJob.IsValid())
							{
								return FText::GetEmpty();
							}
							if (WeakJob->Succeeded())
							{
								const auto* Main = ComfyOutputs::Primary(WeakJob.Get());
								return Main ? FText::FromString(StaticEnum<EComfyOutputKind>()->GetNameStringByValue(int64(Main->Kind))) : LOCTEXT("Done", "Done");
							}
							return FText::FromString(WeakJob->GetStateText());
						})
					]
					+ SOverlay::Slot().VAlign(VAlign_Bottom).Padding(4)
					[
						SNew(SProgressBar)
						.Visibility_Lambda([WeakJob]() { return WeakJob.IsValid() && !WeakJob->IsFinished() ? EVisibility::Visible : EVisibility::Collapsed; })
						.Percent_Lambda([WeakJob]() -> TOptional<float>
						{
							return WeakJob.IsValid() && WeakJob->Progress.Fraction >= 0.f ? TOptional<float>(WeakJob->Progress.Fraction) : TOptional<float>();
						})
					]
				]
			]
		];
}

void SComfyRunView::SelectJob(UComfyJob* Job)
{
	SelectedJob = Job;
	SelectedMap = Job && UComfyEditorLibrary::IsTatamiJob(Job) ? TEXT("basecolor") : TEXT("");
	if (IsTextureGenerator()) RefreshTextureResult();
}

const FSlateBrush* SComfyRunView::GetJobBrush(const UComfyJob* Job, const FString& MapName, bool bThumbnail)
{
	if (!Job || !Job->Succeeded())
	{
		return nullptr;
	}
	const TArray<FComfyOutputFile> Images = Job->GetOutputsOfKind(EComfyOutputKind::Image);
	if (Images.Num() == 0)
	{
		return nullptr;
	}
	const FComfyOutputFile* Map = MapName.IsEmpty() ? nullptr :
		Images.FindByPredicate([&MapName](const FComfyOutputFile& File) { return File.Name == MapName; });
	if (!Map) Map = Images.FindByPredicate([](const auto& File){ return File.Role == TEXT("preview"); });
	if (!Map && ComfyOutputs::IsMixed(Job))
	{
		Map = Images.FindByPredicate([](const auto& File){ return File.Role.IsEmpty(); });
		if (!Map) return nullptr;
	}
	const FString& Path = Map ? Map->LocalPath : Images[0].LocalPath;
	const FString CacheKey = bThumbnail ? TEXT("thumb:") + Path : Path;
	if (const FPreview* Found = Previews.Find(CacheKey))
	{
		return Found->Brush.Get();
	}
	// Load once; a missing file is cached as no image so it isn't retried every frame.
	FPreview& Preview = Previews.Add(CacheKey);
	if (UTexture2D* Texture = bThumbnail ? FComfyTextureRecipe::LoadThumbnail(Path) : UComfyRuntimeLibrary::LoadTextureFromFile(Path, true))
	{
		Preview.Texture.Reset(Texture);
		Preview.Brush = MakeShared<FSlateBrush>();
		Preview.Brush->SetResourceObject(Texture);
		Preview.Brush->ImageSize = FVector2D(Texture->GetSizeX(), Texture->GetSizeY());
		Preview.Brush->DrawAs = ESlateBrushDrawType::Image;
	}
	return Preview.Brush.Get();
}

FText SComfyRunView::GetPreviewText() const
{
	const UComfyJob* Job = SelectedJob.Get();
	if (!Job)
	{
		return LOCTEXT("NoResult", "Results appear here.\nPress Run.");
	}
	if (ComfyPrivacy::Enabled()) return FText::FromString(Job->GetStateText());
	if (!Job->ErrorMessage.IsEmpty())
	{
		return FText::FromString(Job->ErrorMessage);
	}
	if (!Job->IsFinished())
	{
		const FString Detail = Job->Progress.Message.IsEmpty() ? Job->GetStateText() : Job->Progress.Message;
		return Job->Progress.Fraction >= 0.f
			? FText::Format(LOCTEXT("Progress", "{0}\n{1}"), FText::AsPercent(Job->Progress.Fraction), FText::FromString(Detail))
			: FText::FromString(Detail);
	}
	if (const auto* Main = ComfyOutputs::Primary(Job))
	{
		return FText::Format(LOCTEXT("NonImage", "{0}\n{1}"), FText::FromString(StaticEnum<EComfyOutputKind>()->GetNameStringByValue(int64(Main->Kind))), FText::FromString(Main->FileName));
	}
	return FText::FromString(Job->GetStateText());
}

UObject* SComfyRunView::FindImported(const UComfyJob* Job, const UClass* Class) const
{
	const TArray<TWeakObjectPtr<UObject>>* Assets = Job ? ImportedAssets.Find(ComfyImportHistory::CacheKey(Job)) : nullptr;
	if (Assets)
	{
		for (const TWeakObjectPtr<UObject>& Asset : *Assets)
		{
			if (Asset.IsValid() && Asset->IsA(Class))
			{
				return Asset.Get();
			}
		}
	}
	for (UObject* Asset : ComfyImportHistory::Load(Job))
	{
		if (Asset->IsA(Class)) return Asset;
	}
	return nullptr;
}

FText SComfyRunView::GetPreviewAction() const
{
	const UComfyJob* Job = SelectedJob.Get();
	if (!Job || !Job->Succeeded() || Job->Outputs.Num() == 0)
	{
		return FText::GetEmpty();
	}
	const auto* Main = ComfyOutputs::Primary(Job);
	if (!ComfyOutputs::SupportsImport(*Main)) return LOCTEXT("RevealOutput", "Show file");
	switch (Main->Kind)
	{
	case EComfyOutputKind::Audio:
	{
		const UAudioComponent* Preview = GEditor ? GEditor->GetPreviewAudioComponent() : nullptr;
		return PlayingJob == Job && Preview && Preview->IsPlaying() ? LOCTEXT("StopSound", "Stop") : LOCTEXT("PlaySound", "Play");
	}
	case EComfyOutputKind::Mesh:
		return LOCTEXT("OpenMesh", "Open mesh");
	default:
		return FText::GetEmpty();
	}
}

FReply SComfyRunView::OnPreviewAction()
{
	UComfyJob* Job = SelectedJob.Get();
	if (!Job || Job->Outputs.Num() == 0 || !GEditor)
	{
		return FReply::Handled();
	}
	const FComfyOutputFile& Output = *ComfyOutputs::Primary(Job);
	if (!ComfyOutputs::SupportsImport(Output))
	{
		if (FPaths::FileExists(Output.LocalPath)) FPlatformProcess::ExploreFolder(*Output.LocalPath);
		else SetStatus(LOCTEXT("MissingOutput", "Choose the missing format in the output menu to download it again."), true);
		return FReply::Handled();
	}
	if (Output.Kind == EComfyOutputKind::Audio)
	{
		UAudioComponent* Preview = GEditor->GetPreviewAudioComponent();
		if (PlayingJob == Job && Preview && Preview->IsPlaying())
		{
			Preview->Stop();
			PlayingJob.Reset();
			return FReply::Handled();
		}
		if (USoundBase* Sound = Cast<USoundBase>(FindImported(Job, USoundBase::StaticClass())))
		{
			GEditor->PlayPreviewSound(Sound);
			PlayingJob = Job;
			return FReply::Handled();
		}
	}
	else if (Output.Kind == EComfyOutputKind::Mesh)
	{
		if (UObject* Mesh = FindImported(Job, UStaticMesh::StaticClass()))
		{
			GEditor->GetEditorSubsystem<UAssetEditorSubsystem>()->OpenEditorForAsset(Mesh);
			return FReply::Handled();
		}
	}
	// Not imported yet: open the file in the system's player or 3D viewer.
	if (FPaths::FileExists(Output.LocalPath))
	{
		FPlatformProcess::LaunchFileInDefaultExternalApplication(*Output.LocalPath);
	}
	else
	{
		SetStatus(LOCTEXT("NoLocalFile", "The result file isn't on disk any more. Run the workflow again."), true);
	}
	return FReply::Handled();
}

// Result actions -----------------------------------------------------------------------------

void SComfyRunView::HandleJobFinished(UComfyJob* Job, const FImportPlan& Plan)
{
	if (!Job)
	{
		return;
	}
	if (!Job->Succeeded())
	{
		if (IsTextureGenerator() && SelectedJob == Job) RefreshTextureResult();
		if (Job->CanResume())
		{
			SetStatus(LOCTEXT("JobRecoverable", "Use Jobs > Resume to check this request and recover missing downloads."), false);
			return;
		}
		if (Job->State == EComfyJobState::Canceled)
		{
			SetStatus(LOCTEXT("JobCanceled", "Stopped locally. The service may still process a request already submitted."), false);
			return;
		}
		SetStatus(FText::Format(LOCTEXT("JobFailed", "{0} failed: {1}"), FText::FromString(Job->Title), FText::FromString(Job->ErrorMessage)), true);
		return;
	}
	if (SelectedJob == Job || !SelectedJob.IsValid())
	{
		SelectJob(Job);
	}
	if (Plan.bAutomatic)
	{
		const TArray<UObject*> Assets = ImportJob(Job, Plan);
		if (Assets.IsEmpty()) return;
		SetStatus(FText::Format(LOCTEXT("Imported", "{0} asset(s) available in the Content Browser."), FText::AsNumber(Assets.Num())), false);
	}
}

TArray<UObject*> SComfyRunView::ImportJob(UComfyJob* Job, const FImportPlan& Plan)
{
	TArray<UObject*> Assets;
	if (!Job || !Job->Succeeded())
	{
		return Assets;
	}
	const FString Key = ComfyImportHistory::CacheKey(Job);
	if (const auto* Existing = ImportedAssets.Find(Key))
	{
		for (const TWeakObjectPtr<UObject>& Asset : *Existing)
		{
			if (Asset.IsValid())
			{
				Assets.Add(Asset.Get());
			}
		}
	}
	if (Assets.IsEmpty()) Assets = ComfyImportHistory::Load(Job);
	if (!Assets.IsEmpty())
	{
		if (!Plan.bMaterial || !UComfyEditorLibrary::IsTatamiJob(Job)
			|| Assets.ContainsByPredicate([](const UObject* Asset) { return Asset->IsA<UMaterialInstanceConstant>(); })) return Assets;
		// A maps-only import can be followed by an explicit request for a material.
		Assets.Reset();
	}
	if (Plan.Folder.IsEmpty())
	{
		SetStatus(LOCTEXT("NoImportFolder", "Choose an import folder first."), true);
		return {};
	}
	if ((Plan.bMaterial || Job->StudioInputs.Contains(TEXT("generator"))) && UComfyEditorLibrary::IsTatamiJob(Job))
	{
		FComfyMaterialOptions Options;
		Options.bMakeTileable = false;
		Options.bDeriveNormalMap = false;
		FString Error;
		if (Job->StudioInputs.Contains(TEXT("generator")))
		{
			// A failed download must never be mistaken for a deliberately deselected map.
			TSet<FString> Requested;
			if (Job->Workflow)
			{
				for (const auto& Output : Job->Workflow->Outputs) Requested.Add(Output.Name);
			}
			else
			{
				TArray<FString> Names;
				Job->StudioInputs.FindRef(TEXT("maps")).ParseIntoArray(Names, TEXT(","), true);
				Requested.Append(Names);
				if (Job->StudioInputs.Contains(TEXT("model"))) Requested.Add(TEXT("texture"));
			}
			const bool bMaterial = Plan.bMaterial && !(Requested.Num() == 1 && Requested.Contains(TEXT("height")));
			Assets = UComfyEditorLibrary::ImportTatamiSelection(Job, Plan.Folder, FString(), Requested, bMaterial ? &Options : nullptr, Error);
		}
		else
		{
			Assets = UComfyEditorLibrary::ImportTatamiMaterial(Job, Plan.Folder, FString(), Options, Error);
		}
		if (!Error.IsEmpty())
		{
			SetStatus(FText::FromString(Error), true);
			return Assets;
		}
		if (Assets.IsEmpty()) return Assets;
	}
	else if (Plan.bMaterial && !ComfyOutputs::IsMixed(Job) && ComfyRunViewPrivate::IsImageJob(Job))
	{
		FComfyMaterialOptions Options;
		Options.bMakeTileable = Plan.bTileable;
		Options.bDeriveNormalMap = Plan.bTileable;
		if (UMaterialInstanceConstant* Material = UComfyEditorLibrary::CreateMaterialFromJob(Job, Plan.Folder, FString(), Options))
		{
			Assets.Add(Material);
		}
	}
	if (Assets.Num() == 0)
	{
		Assets = UComfyEditorLibrary::ImportJobOutputs(Job, Plan.Folder, true);
	}
	TArray<TWeakObjectPtr<UObject>>& Stored = ImportedAssets.FindOrAdd(Key);
	Stored.Reset();
	for (UObject* Asset : Assets)
	{
		Stored.Add(Asset);
	}
	return Assets;
}

FReply SComfyRunView::OnImport()
{
	if (UComfyJob* Job = SelectedJob.Get())
	{
		const TArray<UObject*> Assets = ImportJob(Job);
		if (Assets.IsEmpty() && bCreateMaterial && UComfyEditorLibrary::IsTatamiJob(Job)) return FReply::Handled();
		if (!Assets.IsEmpty())
			SetStatus(FText::Format(LOCTEXT("Imported", "{0} asset(s) available in the Content Browser."), FText::AsNumber(Assets.Num())), false);
		else if (!DestinationFolder.IsEmpty())
			SetStatus(LOCTEXT("NoImports", "No assets imported. Check that the selected output is supported and downloaded."), true);
	}
	return FReply::Handled();
}

FReply SComfyRunView::OnReplace()
{
	UComfyJob* Job = SelectedJob.Get();
	if (!Job || !GEditor)
	{
		return FReply::Handled();
	}
	const FComfyReplacement Targets = FComfyReplacement::Capture();
	if (Targets.IsEmpty())
	{
		SetStatus(LOCTEXT("SelectActors", "Select an editable mesh component or actor in the level first."), true);
		return FReply::Handled();
	}
	const FString ReceiptKey = ComfyImportHistory::CacheKey(Job);
	const TArray<UObject*> Assets = ImportJob(Job);
	if (Assets.IsEmpty() && bCreateMaterial && UComfyEditorLibrary::IsTatamiJob(Job)) return FReply::Handled();
	UMaterialInterface* Material = nullptr;
	UStaticMesh* Mesh = nullptr;
	for (UObject* Asset : Assets)
	{
		Material = Material ? Material : Cast<UMaterialInterface>(Asset);
		Mesh = Mesh ? Mesh : Cast<UStaticMesh>(Asset);
	}
	if (!Material && !Mesh)
	{
		SetStatus(LOCTEXT("NothingToReplace", "Replace works with materials and static meshes. Turn on \"Make a material from images\" for textures."), true);
		return FReply::Handled();
	}

	FComfyReplacement& Record = Replacements.FindOrAdd(ReceiptKey);
	const auto Result = Targets.Apply(Material, Mesh, &Record);
	if (Record.IsEmpty()) Replacements.Remove(ReceiptKey);
	SetStatus(Result.Message, Result.Components == 0 || Result.Skipped > 0);
	return FReply::Handled();
}

FReply SComfyRunView::OnRevert()
{
	const UComfyJob* Job = SelectedJob.Get();
	const FString ReceiptKey = ComfyImportHistory::CacheKey(Job);
	FComfyReplacement* Record = Job ? Replacements.Find(ReceiptKey) : nullptr;
	if (!Record)
	{
		SetStatus(LOCTEXT("NothingToRevert", "Nothing to revert for this result."), true);
		return FReply::Handled();
	}
	const auto Result = Record->Revert();
	Replacements.Remove(ReceiptKey);
	SetStatus(Result.Message, Result.Skipped > 0);
	return FReply::Handled();
}

FReply SComfyRunView::OnShowInContentBrowser()
{
	const UComfyJob* Job = SelectedJob.Get();
	if (Job && GEditor)
	{
		TArray<FAssetData> Assets = ComfyImportHistory::Resolve(Job);
		if (const auto* Cached = ImportedAssets.Find(ComfyImportHistory::CacheKey(Job)))
		{
			for (const auto& Asset : *Cached)
			{
				if (Asset.IsValid() && Asset->IsAsset()) Assets.AddUnique(FAssetData(Asset.Get()));
			}
		}
		if (!Assets.IsEmpty())
		{
			GEditor->SyncBrowserToObjects(Assets);
		}
		else
		{
			SetStatus(LOCTEXT("NothingImported", "No imported assets found for this result. Choose Import to create new assets."), true);
		}
	}
	return FReply::Handled();
}

FReply SComfyRunView::OnOpenInGraphClicked()
{
	const UComfyJob* Job = SelectedJob.Get();
	const UComfyWorkflow* Workflow = Job && Job->Workflow ? Job->Workflow.Get() : SelectedWorkflow.Get();
	const FString Template = TatamiId(Workflow);
	if (!Template.IsEmpty()) OnOpenTemplate.ExecuteIfBound(Template);
	else OnOpenInGraph.ExecuteIfBound(Workflow);
	return FReply::Handled();
}

#undef LOCTEXT_NAMESPACE
