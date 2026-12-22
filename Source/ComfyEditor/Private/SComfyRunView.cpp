// Copyright Comfy Org. All Rights Reserved.

#include "SComfyRunView.h"
#include "ComfyStudioAccount.h"
#include "ComfyTextureState.h"
#include "ComfyEditorLibrary.h"
#include "ComfyEditorStyle.h"
#include "ComfyJob.h"
#include "ComfyRuntimeLibrary.h"
#include "ComfySettings.h"
#include "ComfySubsystem.h"
#include "ComfyTatamiRouter.h"
#include "ComfyWorkflow.h"
#include "ContentBrowserModule.h"
#include "DesktopPlatformModule.h"
#include "DragAndDrop/AssetDragDropOp.h"
#include "Input/DragAndDrop.h"
#include "Editor.h"
#include "Engine/Selection.h"
#include "Engine/StaticMesh.h"
#include "Engine/Texture2D.h"
#include "Components/AudioComponent.h"
#include "Components/MeshComponent.h"
#include "Components/StaticMeshComponent.h"
#include "Framework/Application/SlateApplication.h"
#include "Framework/Notifications/NotificationManager.h"
#include "HAL/PlatformProcess.h"
#include "ISettingsModule.h"
#include "IContentBrowserSingleton.h"
#include "Materials/MaterialInstanceConstant.h"
#include "Misc/Paths.h"
#include "SDropTarget.h"
#include "ScopedTransaction.h"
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
						return Workflow ? FText::FromString(FString::Printf(TEXT("%s  Â·  %s"), *TypeOf(Workflow), *OriginOf(Workflow))) : FText::Format(LOCTEXT("Available", "{0} available"), FText::AsNumber(Workflows.Num()));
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
					return FText::Format(LOCTEXT("RunsSummary", "{0} {0}|plural(one=run,other=runs)  Â·  last {1}"), FText::AsNumber(Jobs.Num()), RelativeTime(RunTime(Jobs.Last())));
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
		// The inputs it ran with, for the tooltip.
		FString Tooltip = Job->Title;
		for (const TPair<FString, FString>& Pair : Job->Inputs)
		{
			if (!Pair.Value.IsEmpty())
			{
				Tooltip += FString::Printf(TEXT("\n%s: %s"), *FName::NameToDisplayString(Pair.Key, false), *(Pair.Value.Len() > 80 ? Pair.Value.Left(77) + TEXT("...") : Pair.Value));
			}
		}
		if (!Job->ErrorMessage.IsEmpty())
		{
			Tooltip += TEXT("\n\n") + Job->ErrorMessage;
		}
		List->AddSlot().AutoHeight().Padding(4, 1)
		[
			SNew(SButton)
			.ButtonStyle(&Style(), "Comfy.Button.Ghost")
			.ContentPadding(FMargin(6, 4))
			.ToolTipText(FText::FromString(Tooltip))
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
									return FText::FromString(StaticEnum<EComfyOutputKind>()->GetNameStringByValue(int64(Shown->Outputs[0].Kind)).Left(5).ToUpper());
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
						SNew(STextBlock).TextStyle(&Style(), "Comfy.Text").OverflowPolicy(ETextOverflowPolicy::Ellipsis).Text(FText::FromString(Job->Title))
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
									? FText::Format(LOCTEXT("RunRunning", "{0}  Â·  {1}"), FText::FromString(Shown->GetStateText()), FText::AsPercent(Shown->Progress.Fraction))
									: FText::FromString(Shown->GetStateText());
							}
							const FText When = RelativeTime(RunTime(Shown));
							return Shown->Succeeded() ? When : FText::Format(LOCTEXT("RunEnded", "{0}  Â·  {1}"), When, FText::FromString(Shown->GetStateText()));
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
		// Back to what it ran with, so it can run again as is or with a change. Seeds stay as set:
		// a random one still gives a new result, and a fixed one is kept.
		for (const FComfyWorkflowInput& Input : Workflow->Inputs)
		{
			const FString* Value = Job->Inputs.Find(Input.Name);
			if (!Value || Value->IsEmpty() || Input.Type == EComfyInputType::Seed)
			{
				continue;
			}
			if (Input.Type == EComfyInputType::File && !FPaths::FileExists(*Value))
			{
				continue;
			}
			InputValues.Add(Input.Name, *Value);
		}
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
						SNew(STextBlock).TextStyle(&Style(), "Comfy.Text").AutoWrapText(true).Text(Text)
						.ToolTipText(Tooltip.IsEmpty() ? FText::GetEmpty() : FText::FromString(Tooltip))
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
							SNew(STextBlock).TextStyle(&Style(), "Comfy.Text.Title").Text(Title).AutoWrapText(true)
						]
						+ SVerticalBox::Slot().AutoHeight().Padding(0,4,0,0)
						[
							SNew(STextBlock).TextStyle(&Style(), "Comfy.Text.Muted").AutoWrapText(true).Text(Body).ToolTipText(BodyTooltip)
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
			if (Input.Type == EComfyInputType::Seed)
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
			SNew(STextBlock).TextStyle(&Style(), "Comfy.Text.Muted").AutoWrapText(true).Text(Workflow->Description)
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
				.ToolTipText(FText::FromString(FString::JoinBy(Preset.Values, TEXT("\n"), [](const TPair<FString, FString>& Pair) { return Pair.Key + TEXT(": ") + Pair.Value; })))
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
			SNew(STextBlock).TextStyle(&Style(), "Comfy.Text.Label").Text(FText::FromString(Label.ToUpper())).ToolTipText(FText::FromString(Tooltip))
		]
		+ SVerticalBox::Slot().AutoHeight()
		[
			MakeInputWidget(Input)
		]);
}

TSharedRef<SWidget> SComfyRunView::MakeInputWidget(const FComfyWorkflowInput& Input)
{
	const FString Name = Input.Name;
	auto Getter = [this, Name]() { const FString* Value = InputValues.Find(Name); return FText::FromString(Value ? *Value : FString()); };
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
						if (!Value || !Value->IsNumeric())
						{
							InputValues.Add(Name, LexToString(UComfyRuntimeLibrary::NewSeed()));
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
			.MinValue(TOptional<int32>())
			.MaxValue(TOptional<int32>())
			.Delta(1);

	case EComfyInputType::Float:
		return SNew(SSpinBox<float>)
			.Value_Lambda([this, Name]() { const FString* Value = InputValues.Find(Name); return Value ? FCString::Atof(**Value) : 0.f; })
			.OnValueChanged_Lambda([this, Name](float Value) { InputValues.Add(Name, FString::SanitizeFloat(Value)); })
			.MinValue(TOptional<float>())
			.MaxValue(TOptional<float>())
			.Delta(0.05f);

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
				.OnGenerateWidget_Lambda([](TSharedPtr<FString> Item) { return SNew(STextBlock).Text(FText::FromString(*Item)); })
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
					.Text(Download.Folder.IsEmpty()
						? FText::Format(LOCTEXT("ModelMissing", "Not found on this backend: {0}. Pick another file above."), FText::FromString(Wanted))
						: FText::Format(LOCTEXT("ModelMissingFolder", "Not found on this backend: {0} ({1}). It goes in ComfyUI/models/{2}."),
							FText::FromString(Wanted), FText::FromString(Download.Size), FText::FromString(Download.Folder)))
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
					if (Files.Num() > 0)
					{
						static const TSet<FString> ImageExtensions = {TEXT("png"), TEXT("jpg"), TEXT("jpeg"), TEXT("webp"), TEXT("bmp"), TEXT("tif"), TEXT("tiff")};
						static const TSet<FString> RouterExtensions = {TEXT("png"), TEXT("jpg"), TEXT("jpeg"), TEXT("webp")};
						if (IsTatamiForm() && !(UsingRouter() ? RouterExtensions : ImageExtensions).Contains(FPaths::GetExtension(Files[0]).ToLower()))
						{
							SetStatus(UsingRouter() ? LOCTEXT("RouterImageFile", "Drop a PNG, JPEG or WebP image.")
								: LOCTEXT("TatamiImageFile", "Drop a PNG, JPEG, WebP, BMP or TIFF image."), true);
							return FReply::Handled();
						}
						InputValues.Add(Name, Files[0]);
					}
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
					.Text_Lambda([this, Name]()
					{
						const FString* Value = InputValues.Find(Name);
						return Value && !Value->IsEmpty() ? FText::FromString(FPaths::GetCleanFilename(*Value)) : IsTatamiForm()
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
				Button(LOCTEXT("UseSelection", "Use selection"), FOnClicked::CreateLambda([this, Name]()
				{
					TArray<FAssetData> Selected;
					FModuleManager::LoadModuleChecked<FContentBrowserModule>("ContentBrowser").Get().GetSelectedAssets(Selected);
					if (IsTatamiForm())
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
						InputValues.Add(Name, Path);
					}
					return FReply::Handled();
				}), bViewport ? FName("Comfy.Button.Primary") : FName("Comfy.Button"))
			]
			+ SHorizontalBox::Slot().AutoWidth()
			[
				Button(LOCTEXT("Browse", "Browse..."), FOnClicked::CreateLambda([this, Name]()
				{
					TArray<FString> Files;
					IDesktopPlatform* Platform = FDesktopPlatformModule::Get();
					const void* Parent = FSlateApplication::Get().FindBestParentWindowHandleForDialogs(AsShared());
					const FString Filter = !IsTatamiForm() ? TEXT("All files (*.*)|*.*") : UsingRouter()
						? TEXT("Images|*.png;*.jpg;*.jpeg;*.webp") : TEXT("Images|*.png;*.jpg;*.jpeg;*.webp;*.bmp;*.tif;*.tiff");
					if (Platform && Platform->OpenFileDialog(Parent, TEXT("Choose input file"), FPaths::ProjectDir(), TEXT(""), Filter, EFileDialogFlags::None, Files) && Files.Num() > 0)
					{
						InputValues.Add(Name, FPaths::ConvertRelativePathToFull(Files[0]));
					}
					return FReply::Handled();
				}))
			]
		];
}

void SComfyRunView::SetFileFromAsset(const FString& Name, UObject* Asset)
{
	FString Error;
	if (IsTatamiForm() && !Cast<UTexture2D>(Asset))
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
	InputValues.Add(Name, Path);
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
			.Text_Lambda([this]() { return FText::FromString(DestinationFolder); })
			.OnTextCommitted_Lambda([this](const FText& Text, ETextCommit::Type) { DestinationFolder = Text.ToString(); })
		]);
}

TSharedRef<SWidget> SComfyRunView::BuildRunBar()
{
	return SNew(SVerticalBox)
		+ SVerticalBox::Slot().AutoHeight().Padding(0, 0, 0, 6)
		[
			SNew(STextBlock)
			.AutoWrapText(true)
			.Text_Lambda([this]() { return Status; })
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
		if (Input.Type != EComfyInputType::File || (Value && !Value->IsEmpty()))
		{
			continue;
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

	for (int32 Index = 0; Index < Count; ++Index)
	{
		WatchJob(Comfy->RunWorkflow(Workflow, Values, NAME_None), bGenerator);
	}
}

void SComfyRunView::WatchJob(UComfyJob* Job, bool bGenerator)
{
	if (!Job) return;
	if (bGenerator)
	{
		// Router already recorded the exact inputs. Local model and map choices do not apply.
		if (Job->BackendKind != EComfyBackendKind::Router)
		{
			Generator->Record(*Job);
			if (Job->IsFinished()) Job->SaveRecord();
		}
		Generator->Pending = Job;
		if (!Job->IsFinished() || Job->Succeeded()) Generator->AdvanceSeed();
		SelectJob(Job);
	}
	if (Job->IsFinished())
	{
		HandleJobFinished(Job);
		return;
	}
	TWeakPtr<SComfyRunView> WeakThis = SharedThis(this);
	Job->OnFinishedNative.AddLambda([WeakThis](UComfyJob* Finished)
	{
		if (const TSharedPtr<SComfyRunView> This = WeakThis.Pin())
		{
			This->HandleJobFinished(Finished);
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

TSharedRef<SWidget> SComfyRunView::BuildGallery()
{
	return SNew(SVerticalBox)
		+ SVerticalBox::Slot().AutoHeight()[BuildMapPicker()]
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
					// Sounds and meshes have no picture: play or open them instead.
					+ SVerticalBox::Slot().AutoHeight().HAlign(HAlign_Center).Padding(0, 12, 0, 0)
					[
						SNew(SButton)
						.ButtonStyle(&Style(), "Comfy.Button.Primary")
						.Visibility_Lambda([this]() { return GetPreviewAction().IsEmpty() ? EVisibility::Collapsed : EVisibility::Visible; })
						.OnClicked(this, &SComfyRunView::OnPreviewAction)
						[
							SNew(STextBlock).TextStyle(&Style(), "Comfy.Text").Text_Lambda([this]() { return GetPreviewAction(); })
						]
					]
				]
			]
		]
		+ SVerticalBox::Slot().AutoHeight().Padding(0, 10, 0, 10)
		[
			SNew(SWrapBox).UseAllottedSize(true).InnerSlotPadding(FVector2D(6, 6))
			.IsEnabled_Lambda([this]() { return SelectedJob.IsValid() && SelectedJob->Succeeded(); })
			+ SWrapBox::Slot()[Button(LOCTEXT("Import", "Import"), FOnClicked::CreateSP(this, &SComfyRunView::OnImport), "Comfy.Button.Primary")]
			+ SWrapBox::Slot()[Button(LOCTEXT("Replace", "Replace on selection"), FOnClicked::CreateSP(this, &SComfyRunView::OnReplace))]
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
		.ToolTipText_Lambda([WeakJob]() { return WeakJob.IsValid() ? FText::FromString(FString::Printf(TEXT("%s\n%s"), *WeakJob->Title, *WeakJob->GetStateText())) : FText::GetEmpty(); })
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
								const TArray<FComfyOutputFile>& Outputs = WeakJob->Outputs;
								return Outputs.Num() > 0 ? FText::FromString(StaticEnum<EComfyOutputKind>()->GetNameStringByValue(int64(Outputs[0].Kind))) : LOCTEXT("Done", "Done");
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
	if (Job->Outputs.Num() > 0)
	{
		return FText::Format(LOCTEXT("NonImage", "{0}\n{1}"), FText::FromString(StaticEnum<EComfyOutputKind>()->GetNameStringByValue(int64(Job->Outputs[0].Kind))), FText::FromString(Job->Outputs[0].FileName));
	}
	return FText::FromString(Job->GetStateText());
}

UObject* SComfyRunView::FindImported(const UComfyJob* Job, const UClass* Class) const
{
	const TArray<TWeakObjectPtr<UObject>>* Assets = Job ? ImportedAssets.Find(Job->JobId) : nullptr;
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
	return nullptr;
}

FText SComfyRunView::GetPreviewAction() const
{
	const UComfyJob* Job = SelectedJob.Get();
	if (!Job || !Job->Succeeded() || Job->Outputs.Num() == 0)
	{
		return FText::GetEmpty();
	}
	switch (Job->Outputs[0].Kind)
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
	const FComfyOutputFile& Output = Job->Outputs[0];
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

void SComfyRunView::HandleJobFinished(UComfyJob* Job)
{
	if (!Job)
	{
		return;
	}
	if (!Job->Succeeded())
	{
		if (IsTextureGenerator() && SelectedJob == Job) RefreshTextureResult();
		SetStatus(FText::Format(LOCTEXT("JobFailed", "{0} failed: {1}"), FText::FromString(Job->Title), FText::FromString(Job->ErrorMessage)), true);
		return;
	}
	if (SelectedJob == Job || !SelectedJob.IsValid())
	{
		SelectJob(Job);
	}
	if (bAutoImport)
	{
		const TArray<UObject*> Assets = ImportJob(Job);
		if (Assets.IsEmpty()) return;
		SetStatus(FText::Format(LOCTEXT("Imported", "{0}: {1} asset(s) in {2}"), FText::FromString(Job->Title), FText::AsNumber(Assets.Num()), FText::FromString(DestinationFolder)), false);
	}
}

TArray<UObject*> SComfyRunView::ImportJob(UComfyJob* Job)
{
	TArray<UObject*> Assets;
	if (!Job || !Job->Succeeded())
	{
		return Assets;
	}
	if (TArray<TWeakObjectPtr<UObject>>* Existing = ImportedAssets.Find(Job->JobId))
	{
		for (const TWeakObjectPtr<UObject>& Asset : *Existing)
		{
			if (Asset.IsValid())
			{
				Assets.Add(Asset.Get());
			}
		}
		if (Assets.Num() > 0)
		{
			if (!bCreateMaterial || !UComfyEditorLibrary::IsTatamiJob(Job) || FindImported(Job, UMaterialInstanceConstant::StaticClass())) return Assets;
			// A maps-only import can be followed by an explicit request for a material.
			Assets.Reset();
		}
	}
	if ((bCreateMaterial || Job->StudioInputs.Contains(TEXT("generator"))) && UComfyEditorLibrary::IsTatamiJob(Job))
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
			const bool bMaterial = bCreateMaterial && !(Requested.Num() == 1 && Requested.Contains(TEXT("height")));
			Assets = UComfyEditorLibrary::ImportTatamiSelection(Job, DestinationFolder, FString(), Requested, bMaterial ? &Options : nullptr, Error);
		}
		else
		{
			Assets = UComfyEditorLibrary::ImportTatamiMaterial(Job, DestinationFolder, FString(), Options, Error);
		}
		if (!Error.IsEmpty())
		{
			SetStatus(FText::FromString(Error), true);
			return Assets;
		}
		if (Assets.IsEmpty()) return Assets;
	}
	else if (bCreateMaterial && ComfyRunViewPrivate::IsImageJob(Job))
	{
		FComfyMaterialOptions Options;
		Options.bMakeTileable = bMakeTileable;
		Options.bDeriveNormalMap = bMakeTileable;
		if (UMaterialInstanceConstant* Material = UComfyEditorLibrary::CreateMaterialFromJob(Job, DestinationFolder, FString(), Options))
		{
			Assets.Add(Material);
		}
	}
	if (Assets.Num() == 0)
	{
		Assets = UComfyEditorLibrary::ImportJobOutputs(Job, DestinationFolder, true);
	}
	TArray<TWeakObjectPtr<UObject>>& Stored = ImportedAssets.FindOrAdd(Job->JobId);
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
		SetStatus(FText::Format(LOCTEXT("ImportedCount", "Imported {0} asset(s) to {1}"), FText::AsNumber(Assets.Num()), FText::FromString(DestinationFolder)), Assets.Num() == 0);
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

	const FScopedTransaction Transaction(LOCTEXT("ReplaceTransaction", "Replace with Comfy result"));
	FReplacement& Record = Replacements.FindOrAdd(Job->JobId);
	int32 Changed = 0;
	for (FSelectionIterator It(GEditor->GetSelectedActorIterator()); It; ++It)
	{
		AActor* Actor = Cast<AActor>(*It);
		if (!Actor)
		{
			continue;
		}
		TInlineComponentArray<UMeshComponent*> Components(Actor);
		for (UMeshComponent* Component : Components)
		{
			UStaticMeshComponent* StaticMeshComponent = Cast<UStaticMeshComponent>(Component);
			Component->Modify();
			if (Mesh && StaticMeshComponent)
			{
				Record.Meshes.Add({ StaticMeshComponent, StaticMeshComponent->GetStaticMesh() });
				StaticMeshComponent->SetStaticMesh(Mesh);
				++Changed;
			}
			else if (Material)
			{
				for (int32 Slot = 0; Slot < FMath::Max(1, Component->GetNumMaterials()); ++Slot)
				{
					Record.Materials.Add({ Component, Slot, Component->GetMaterial(Slot) });
					Component->SetMaterial(Slot, Material);
				}
				++Changed;
			}
		}
	}
	SetStatus(Changed > 0 ? FText::Format(LOCTEXT("Replaced", "Replaced on {0} component(s). Revert or Ctrl+Z undoes it."), FText::AsNumber(Changed))
		: LOCTEXT("SelectActors", "Select actors in the level first."), Changed == 0);
	return FReply::Handled();
}

FReply SComfyRunView::OnRevert()
{
	const UComfyJob* Job = SelectedJob.Get();
	FReplacement* Record = Job ? Replacements.Find(Job->JobId) : nullptr;
	if (!Record)
	{
		SetStatus(LOCTEXT("NothingToRevert", "Nothing to revert for this result."), true);
		return FReply::Handled();
	}
	const FScopedTransaction Transaction(LOCTEXT("RevertTransaction", "Revert Comfy result"));
	// Restore in reverse so a component replaced twice ends on its original.
	for (int32 Index = Record->Materials.Num() - 1; Index >= 0; --Index)
	{
		const FPreviousMaterial& Previous = Record->Materials[Index];
		if (UMeshComponent* Component = Previous.Component.Get())
		{
			Component->Modify();
			Component->SetMaterial(Previous.Slot, Previous.Material.Get());
		}
	}
	for (int32 Index = Record->Meshes.Num() - 1; Index >= 0; --Index)
	{
		const FPreviousMesh& Previous = Record->Meshes[Index];
		if (UStaticMeshComponent* Component = Previous.Component.Get())
		{
			Component->Modify();
			Component->SetStaticMesh(Previous.Mesh.Get());
		}
	}
	Replacements.Remove(Job->JobId);
	SetStatus(LOCTEXT("Reverted", "Reverted. The imported assets are kept."), false);
	return FReply::Handled();
}

FReply SComfyRunView::OnShowInContentBrowser()
{
	UComfyJob* Job = SelectedJob.Get();
	if (Job && GEditor)
	{
		TArray<UObject*> Assets = ImportJob(Job);
		if (Assets.Num() > 0)
		{
			GEditor->SyncBrowserToObjects(Assets);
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
