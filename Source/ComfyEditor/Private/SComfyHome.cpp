// Copyright Comfy Org. All Rights Reserved.

#include "SComfyRunView.h"
#include "ComfyPrivacy.h"
#include "ComfyTextureState.h"
#include "ComfyEditorStyle.h"
#include "ComfyJob.h"
#include "ComfySubsystem.h"
#include "ComfyWorkflow.h"
#include "ContentBrowserModule.h"
#include "IContentBrowserSingleton.h"
#include "ISettingsModule.h"
#include "Interfaces/IPluginManager.h"
#include "Misc/FileHelper.h"
#include "Dom/JsonObject.h"
#include "Serialization/JsonSerializer.h"
#include "Widgets/Input/SComboButton.h"
#include "Widgets/Layout/SWrapBox.h"
#include "Rendering/DrawElements.h"
#include "Widgets/Images/SImage.h"
#include "Widgets/Input/SButton.h"
#include "Widgets/Input/SSearchBox.h"
#include "Widgets/Layout/SBorder.h"
#include "Widgets/Layout/SBox.h"
#include "Widgets/Layout/SScaleBox.h"
#include "Widgets/Layout/SScrollBox.h"
#include "Widgets/Layout/SWidgetSwitcher.h"
#include "Widgets/SBoxPanel.h"
#include "Widgets/SLeafWidget.h"
#include "Widgets/SOverlay.h"
#include "Widgets/Text/STextBlock.h"

#define LOCTEXT_NAMESPACE "ComfyHome"

namespace ComfyHome
{
	constexpr float Gap = 8.f;
	static const ISlateStyle& Theme() { return FComfyEditorStyle::Get(); }

	static TSharedRef<SWidget> Icon(const FName Key, float Side = 18.f, FLinearColor Tint = FLinearColor::White)
	{
		return SNew(SBox).WidthOverride(Side).HeightOverride(Side)
			[SNew(SImage).Image(Theme().GetBrush(Key)).ColorAndOpacity(Tint)];
	}

	// A separate gradient keeps the title readable on bright covers at every card size.
	class SCoverShade final : public SLeafWidget
	{
	public:
		SLATE_BEGIN_ARGS(SCoverShade) {}
		SLATE_END_ARGS()
		void Construct(const FArguments&) { SetVisibility(EVisibility::HitTestInvisible); }
		virtual FVector2D ComputeDesiredSize(float) const override { return FVector2D::ZeroVector; }
		virtual int32 OnPaint(const FPaintArgs&, const FGeometry& Geo, const FSlateRect&,
			FSlateWindowElementList& Out, int32 Layer, const FWidgetStyle&, bool) const override
		{
			const float Height = Geo.GetLocalSize().Y;
			TArray<FSlateGradientStop> Stops;
			Stops.Emplace(FVector2f(0,0), FLinearColor(0,0,0,.12f));
			Stops.Emplace(FVector2f(0,Height*.45f), FLinearColor::Transparent);
			Stops.Emplace(FVector2f(0,Height*.72f), FLinearColor(0,0,0,.20f));
			Stops.Emplace(FVector2f(0,Height*.89f), FLinearColor(0,0,0,.85f));
			Stops.Emplace(FVector2f(0,Height), FLinearColor(0,0,0,.92f));
			FSlateDrawElement::MakeGradient(Out, Layer, Geo.ToPaintGeometry(), MoveTemp(Stops),
				Orient_Horizontal, ESlateDrawEffect::None, FVector4f(12,12,12,12));
			return Layer;
		}
	};

	static FString CoverKey(const UComfyWorkflow* Workflow)
	{
		return Workflow->HasAnyFlags(RF_Transient) ? FPaths::GetBaseFilename(Workflow->SourceFile) : Workflow->GetName();
	}

	static int32 TemplateOrder(const UComfyWorkflow* Workflow)
	{
		static const TArray<FString> Order = { TEXT("texture_seamless"), TEXT("texture_restyle"), TEXT("texture_upscale"),
			TEXT("mesh_image_to_mesh"), TEXT("audio_music"), TEXT("audio_sound_effect") };
		const int32 Id = Order.IndexOfByKey(CoverKey(Workflow));
		return Id == INDEX_NONE ? Order.Num() : Id;
	}

	// Every row has the same width and gutters, even when the last row is incomplete.
	static TSharedRef<SWidget> Grid(const TArray<TSharedRef<SWidget>>& Items, int32 Columns)
	{
		TSharedRef<SVerticalBox> Rows = SNew(SVerticalBox);
		for (int32 First = 0; First < Items.Num(); First += Columns)
		{
			TSharedRef<SHorizontalBox> Row = SNew(SHorizontalBox);
			for (int32 Col = 0; Col < Columns; ++Col)
			{
				Row->AddSlot().FillWidth(1).Padding(Col > 0 ? Gap : 0, 0, 0, 0)
					[Items.IsValidIndex(First + Col) ? Items[First + Col] : SNullWidget::NullWidget];
			}
			Rows->AddSlot().AutoHeight().Padding(0, First > 0 ? Gap : 0, 0, 0)[Row];
		}
		return Rows;
	}
}

using namespace ComfyHome;

void SComfyRunView::Tick(const FGeometry& Geometry, const double CurrentTime, const float DeltaTime)
{
	SCompoundWidget::Tick(Geometry, CurrentTime, DeltaTime);
	if (MainSwitcher->GetActiveWidgetIndex() != 0) return;

	bNarrow = Geometry.GetLocalSize().X < 800.f;
	const float Width = HomeSections->GetCachedGeometry().GetLocalSize().X;
	if (Width < 1.f) return;
	// Six starters fit in one or two complete rows on desktop and laptop panels.
	const int32 Columns = Width >= 1000 ? 6 : Width >= 495 ? 3 : Width >= 322 ? 2 : 1;
	CoverHeight = FMath::Clamp(((Width - Gap * (Columns - 1)) / Columns) * 1.25f, 150.f, 432.f);
	if (Columns != HomeColumns)
	{
		HomeColumns = Columns;
		RebuildHome();
	}
}

void SComfyRunView::ShowHome(EHomePage Page)
{
	if (IsTextureGenerator() && !Generator->bText) Generator->Image = InputValues.FindRef(TEXT("image"));
	HomePage = Page;
	MainSwitcher->SetActiveWidgetIndex(0);
	HomeQuery.Reset();
	HomeSearch->SetText(FText::GetEmpty());
	HomeScroll->ScrollToStart();
	RebuildHome();
}

bool SComfyRunView::IsHome() const
{
	return MainSwitcher && MainSwitcher->GetActiveWidgetIndex() == 0;
}

TSharedRef<SWidget> SComfyRunView::BuildSidebar()
{
	const auto Expanded = [this]() { return bNarrow || bSidebarCollapsed ? EVisibility::Collapsed : EVisibility::Visible; };
	const auto Nav = [this, Expanded](FName Symbol, const FText& Label, TFunction<void()> Action, TOptional<EHomePage> Page = {})
	{
		return SNew(SBorder)
			.Padding(0)
			.BorderImage_Lambda([this, Page]() { return Page.IsSet() && Page.GetValue() == HomePage ? Theme().GetBrush("Comfy.Home.Selected") : FStyleDefaults::GetNoBrush(); })
			[
				SNew(SButton).ButtonStyle(&Theme(), "Comfy.Home.Nav")
				.ToolTipText(Label).ContentPadding(FMargin(10,8))
				.OnClicked_Lambda([Action]() { Action(); return FReply::Handled(); })
				[
					SNew(SHorizontalBox)
					+ SHorizontalBox::Slot().AutoWidth().VAlign(VAlign_Center)[Icon(Symbol,17)]
					+ SHorizontalBox::Slot().FillWidth(1).Padding(10,0,0,0).VAlign(VAlign_Center)
					[
						SNew(STextBlock).TextStyle(&Theme(), "Comfy.Home.NavText").Text(Label)
						.Visibility_Lambda(Expanded)
						.ColorAndOpacity_Lambda([this, Page]() { return Page.IsSet() && Page.GetValue() == HomePage
							? FLinearColor::White : FLinearColor(FColor(196,196,199)); })
					]
				]
			];
	};
	return SNew(SBox).WidthOverride_Lambda([this]() { return FOptionalSize(bNarrow || bSidebarCollapsed ? 62.f : 226.f); })
	[
		SNew(SBorder).BorderImage(Theme().GetBrush("Comfy.Home.Rail")).Padding(FMargin(12,16))
		[
			SNew(SVerticalBox)
			+ SVerticalBox::Slot().AutoHeight().Padding(2,0,2,16)
			[
				SNew(SHorizontalBox)
				+ SHorizontalBox::Slot().FillWidth(1).VAlign(VAlign_Center)
				[
					SNew(SHorizontalBox).Visibility_Lambda(Expanded)
					+ SHorizontalBox::Slot().AutoWidth().VAlign(VAlign_Center)[Icon("ComfyUnreal.Icon",28)]
					+ SHorizontalBox::Slot().AutoWidth().VAlign(VAlign_Center).Padding(7,0,0,0)
					[
						SNew(STextBlock).TextStyle(&Theme(),"Comfy.Text.Large").Text(LOCTEXT("Brand","Comfy Studio"))
					]
				]
				+ SHorizontalBox::Slot().AutoWidth().VAlign(VAlign_Center)
				[
					SNew(SButton).ButtonStyle(&Theme(),"Comfy.Home.Nav").ContentPadding(7)
					.Visibility_Lambda([this](){ return bNarrow ? EVisibility::Collapsed : EVisibility::Visible; })
					.ToolTipText(LOCTEXT("Toggle","Toggle sidebar"))
					.OnClicked_Lambda([this](){ bSidebarCollapsed = !bSidebarCollapsed; return FReply::Handled(); })
					[
						SNew(SBox).WidthOverride(17).HeightOverride(17)
						[SNew(SImage).Image_Lambda([this](){ return Theme().GetBrush(bSidebarCollapsed ? "Comfy.Icon.Expand" : "Comfy.Icon.Collapse"); })]
					]
				]
			]
			+ SVerticalBox::Slot().AutoHeight().Padding(0,0,0,12)
			[
				SNew(SButton).ButtonStyle(&Theme(),"Comfy.Home.Action").ContentPadding(FMargin(0,8)).HAlign(HAlign_Center)
				.ToolTipText(LOCTEXT("CreateTip","Open ComfyUI's graph editor to create a workflow"))
				.OnClicked_Lambda([this]() { OnShowGraph.ExecuteIfBound(); return FReply::Handled(); })
				[
					SNew(SHorizontalBox)
					+ SHorizontalBox::Slot().AutoWidth().VAlign(VAlign_Center)[Icon("Comfy.Icon.Plus",17,FLinearColor::Black)]
					+ SHorizontalBox::Slot().AutoWidth().VAlign(VAlign_Center)
					[
						SNew(SBox).Visibility_Lambda(Expanded).Padding(6,0,0,0)
						[SNew(STextBlock).TextStyle(&Theme(),"Comfy.Home.NavText").ColorAndOpacity(FLinearColor::Black).Text(LOCTEXT("Create","Create"))]
					]
				]
			]
			+ SVerticalBox::Slot().FillHeight(1)
			[
				SNew(SScrollBox).ScrollBarVisibility(EVisibility::Collapsed)
				+ SScrollBox::Slot()[Nav("Comfy.Icon.Home", LOCTEXT("Home","Home"), [this](){ ShowHome(EHomePage::Home); }, EHomePage::Home)]
				+ SScrollBox::Slot().Padding(0,3,0,0)[Nav("Comfy.Icon.Templates", LOCTEXT("Templates","Templates"), [this](){ ShowHome(EHomePage::Templates); }, EHomePage::Templates)]
				+ SScrollBox::Slot().Padding(10,28,0,10)
				[
					SNew(STextBlock).TextStyle(&Theme(),"Comfy.Home.Label").Visibility_Lambda(Expanded).Text(LOCTEXT("MyWork","MY WORK"))
				]
				+ SScrollBox::Slot()[Nav("Comfy.Icon.Workflows", LOCTEXT("Workflows","Workflows"), [this](){ ShowHome(EHomePage::Workflows); }, EHomePage::Workflows)]
				+ SScrollBox::Slot().Padding(0,3,0,0)[Nav("Comfy.Icon.Recents", LOCTEXT("Recents","Recents"), [this](){ ShowHome(EHomePage::Recents); }, EHomePage::Recents)]
				+ SScrollBox::Slot().Padding(0,3,0,0)[Nav("Comfy.Icon.Assets", LOCTEXT("Assets","Assets"), [this]()
				{
					auto& Browser = FModuleManager::LoadModuleChecked<FContentBrowserModule>("ContentBrowser").Get();
					Browser.SyncBrowserToFolders({DestinationFolder});
				})]
			]
			+ SVerticalBox::Slot().AutoHeight().Padding(0,8,0,3)[BuildBackendSelector()]
			+ SVerticalBox::Slot().AutoHeight()
			[
				Nav("Comfy.Icon.Settings",LOCTEXT("Settings","Settings"), []()
				{
					FModuleManager::LoadModuleChecked<ISettingsModule>("Settings").ShowViewer("Project", "Plugins", "ComfySettings");
				})
			]
			+ SVerticalBox::Slot().AutoHeight().Padding(0,3,0,0)[BuildAccountFooter()]
		]
	];
}

TSharedRef<SWidget> SComfyRunView::BuildHome()
{
	return SNew(SBorder).BorderImage(Theme().GetBrush("Comfy.Home.Black")).Padding(8)
	[
		SNew(SHorizontalBox)
		+ SHorizontalBox::Slot().AutoWidth().Padding(0,0,8,0)[BuildSidebar()]
		+ SHorizontalBox::Slot().FillWidth(1.f)
		[
			SNew(SBorder).BorderImage(Theme().GetBrush("Comfy.Home.Body")).Padding(0)
			[
				SAssignNew(HomeScroll, SScrollBox)
				+ SScrollBox::Slot().Padding(24,28,16,32)
				[
					SNew(SVerticalBox)
					+ SVerticalBox::Slot().AutoHeight()
					[
						SNew(SHorizontalBox)
						+ SHorizontalBox::Slot().FillWidth(1.f).VAlign(VAlign_Center)
						[
							SNew(STextBlock).TextStyle(&Theme(),"Comfy.Home.Title").AutoWrapText(true)
							.Text_Lambda([this]()
							{
								switch (HomePage)
								{
								case EHomePage::Templates: return LOCTEXT("Templates","Templates");
								case EHomePage::Workflows: return LOCTEXT("MyWorkflows","My workflows");
								case EHomePage::Recents: return LOCTEXT("Recents","Recents");
								default: return LOCTEXT("Welcome","Welcome. Let's create!");
								}
							})
						]
						+ SHorizontalBox::Slot().AutoWidth().VAlign(VAlign_Center)
						[
							SNew(SBox).WidthOverride_Lambda([this](){ return FOptionalSize(bNarrow ? 148.f : 235.f); }).HeightOverride(34.f)
							[
								SAssignNew(HomeSearch, SSearchBox)
								.HintText_Lambda([this](){ return HomePage == EHomePage::Recents ? LOCTEXT("SearchRuns","Search runs") : LOCTEXT("Search","Search workflows"); })
								.OnTextChanged_Lambda([this](const FText& Value)
								{
									HomeQuery = Value.ToString().TrimStartAndEnd();
									RebuildHome();
								})
							]
						]
					]
					+ SVerticalBox::Slot().AutoHeight()[SAssignNew(HomeSections, SVerticalBox)]
				]
			]
		]
	];
}


TSharedRef<SWidget> SComfyRunView::WorkflowCover(UComfyWorkflow* Workflow)
{
	const FText Name = FText::FromString(Workflow->GetDisplayNameString());
	const FString Kind = TypeOf(Workflow);
	const TWeakObjectPtr<UComfyWorkflow> Weak = Workflow;
	const FSlateBrush* Cover = Workflow->IsBuiltIn()
		? Theme().GetOptionalBrush(FName(*(TEXT("Comfy.Cover.") + CoverKey(Workflow))), nullptr, nullptr) : nullptr;
	const FName Glyph = Kind == TEXT("Music") ? "Comfy.Icon.Music" : Kind == TEXT("Sound") ? "Comfy.Icon.Sound" :
		Kind == TEXT("Mesh") ? "Comfy.Icon.Mesh" : Kind == TEXT("Other") ? "Comfy.Icon.Workflows" : "Comfy.Icon.Image";

	TSharedRef<SOverlay> Art = SNew(SOverlay);
	if (Cover)
	{
		Art->AddSlot()[SNew(SImage).Image(Cover)];
		Art->AddSlot()[SNew(SCoverShade)];
	}
	else
	{
		Art->AddSlot()[SNew(SBorder).BorderImage(Theme().GetBrush("Comfy.Home.Surface"))];
		Art->AddSlot().VAlign(VAlign_Center).HAlign(HAlign_Center)[Icon(Glyph,34.f,FLinearColor(FColor(172,175,184)))];
	}

	Art->AddSlot().VAlign(VAlign_Top).HAlign(HAlign_Left).Padding(11)
	[
		SNew(SBorder).BorderImage(Theme().GetBrush("Comfy.Home.Tag")).Padding(FMargin(7,4))
		[SNew(STextBlock).TextStyle(&Theme(),"Comfy.Home.Badge").Text(FText::FromString((Cover ? Kind : OriginOf(Workflow)).ToUpper()))]
	];
	Art->AddSlot().VAlign(VAlign_Bottom).Padding(13,0,10,15)
	[
		SNew(STextBlock).TextStyle(&Theme(),"Comfy.Text.Title").OverflowPolicy(ETextOverflowPolicy::Ellipsis).Text(Name)
	];
	return SNew(SBox).HeightOverride_Lambda([this,Cover]() { return FOptionalSize(Cover ? CoverHeight : 150.f); })
	[
		SNew(SButton).ButtonStyle(&Theme(),"Comfy.Home.Cover").ContentPadding(2)
		.HAlign(HAlign_Fill).VAlign(VAlign_Fill)
		.ToolTipText_Lambda([Name, Description = Workflow->Description]() {
			return ComfyPrivacy::Enabled() || Description.IsEmpty() ? Name : FText::Format(LOCTEXT("Description","{0}\n{1}"),Name,Description);
		})
		.OnClicked_Lambda([this,Weak]()
		{
			if (Weak.IsValid())
			{
				if (SelectedWorkflow == Weak && IsTatamiForm()) ShowGenerator();
				else if (SelectedWorkflow == Weak) MainSwitcher->SetActiveWidgetIndex(1);
				else SelectWorkflow(Weak.Get());
			}
			return FReply::Handled();
		})
		[Art]
	];
}

TSharedRef<SWidget> SComfyRunView::RunShortcut(UComfyJob* Job)
{
	const TWeakObjectPtr<UComfyJob> Weak = Job;
	const auto Title = [Weak]() {
		return !Weak.IsValid() || ComfyPrivacy::Enabled() ? LOCTEXT("PrivateRun", "Project run") : FText::FromString(Weak->Title);
	};
	return SNew(SButton).ButtonStyle(&Theme(),"Comfy.Home.Tile").ContentPadding(12)
		.HAlign(HAlign_Fill)
		.ToolTipText_Lambda(Title)
		.OnClicked_Lambda([this,Weak](){ OpenRun(Weak.Get()); return FReply::Handled(); })
		[
			SNew(SHorizontalBox)
			+ SHorizontalBox::Slot().AutoWidth().VAlign(VAlign_Center)
			[
				SNew(SBox).WidthOverride(52).HeightOverride(52).Clipping(EWidgetClipping::ClipToBounds)
				[
					SNew(SScaleBox).Stretch(EStretch::ScaleToFill)
					[
						SNew(SImage).Image_Lambda([this,Weak]()
						{
							if (const FSlateBrush* Preview = GetJobBrush(Weak.Get(), FString(), true)) return Preview;
							return Theme().GetBrush("Comfy.Icon.Recents");
						})
					]
				]
			]
			+ SHorizontalBox::Slot().FillWidth(1).VAlign(VAlign_Center).Padding(12,0,0,0)
			[
				SNew(SVerticalBox)
				+ SVerticalBox::Slot().AutoHeight()
				[SNew(STextBlock).TextStyle(&Theme(),"Comfy.Text.Title").OverflowPolicy(ETextOverflowPolicy::Ellipsis).Text_Lambda(Title)]
				+ SVerticalBox::Slot().AutoHeight().Padding(0,5,0,0)
				[
					SNew(STextBlock).TextStyle(&Theme(),"Comfy.Text.Muted").OverflowPolicy(ETextOverflowPolicy::Ellipsis)
					.Text_Lambda([Weak]()
					{
						const UComfyJob* Current = Weak.Get();
						if (!Current) return FText::GetEmpty();
						return FText::Format(LOCTEXT("RunMeta","{0}  /  {1}"), ComfyPrivacy::Backend(Current->Backend),
							Current->Succeeded() ? FText::AsDateTime(Current->CreatedAt, EDateTimeStyle::Short, EDateTimeStyle::Short)
							: FText::FromString(Current->GetStateText()));
					})
				]
			]
		];
}

namespace ComfyHome
{
	// The requirements come directly from each bundled graph. These are required files,
	// not a claim about what is installed on the selected backend.
	static TSharedRef<SWidget> ModelList(const FString& Id)
	{
		const auto Plugin = IPluginManager::Get().FindPlugin(TEXT("ComfyUnreal"));
		FString Text;
		TSharedPtr<FJsonObject> Document;
		const TArray<TSharedPtr<FJsonValue>>* Nodes = nullptr;
		TArray<FString> Paths;
		if (Plugin && FFileHelper::LoadFileToString(Text, *(Plugin->GetBaseDir() / TEXT("Resources/Templates") / (Id + TEXT(".json"))))
			&& FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(Text), Document)
			&& Document && Document->TryGetArrayField(TEXT("nodes"), Nodes))
		{
			for (const auto& Value : *Nodes)
			{
				const TSharedPtr<FJsonObject>* Node = nullptr;
				const TSharedPtr<FJsonObject>* Properties = nullptr;
				const TArray<TSharedPtr<FJsonValue>>* Models = nullptr;
				if (!Value->TryGetObject(Node) || !(*Node)->TryGetObjectField(TEXT("properties"), Properties)
					|| !(*Properties)->TryGetArrayField(TEXT("models"), Models)) continue;
				for (const auto& Model : *Models)
				{
					const TSharedPtr<FJsonObject>* Entry = nullptr;
					FString Folder, Name;
					if (Model->TryGetObject(Entry) && (*Entry)->TryGetStringField(TEXT("directory"), Folder)
						&& (*Entry)->TryGetStringField(TEXT("name"), Name))
					{
						Paths.AddUnique(Folder / Name);
					}
				}
			}
		}
		Paths.Sort();
		const TSharedRef<SScrollBox> Files = SNew(SScrollBox);
		for (const FString& Path : Paths)
		{
			Files->AddSlot().Padding(2,4)
			[SNew(STextBlock).TextStyle(&Theme(),"Comfy.Text").Text(ComfyPrivacy::ModelFile(Path)).ToolTipText(ComfyPrivacy::ModelFile(Path)).OverflowPolicy(ETextOverflowPolicy::Ellipsis)];
		}
		return SNew(SBox).WidthOverride(464)
		[
			SNew(SBorder).BorderImage(Theme().GetBrush("Comfy.Home.Surface")).Padding(14)
			[
				SNew(SVerticalBox)
				+ SVerticalBox::Slot().AutoHeight().Padding(2,0,0,8)
				[SNew(STextBlock).TextStyle(&Theme(),"Comfy.Text.Title").Text(Paths.IsEmpty()
					? LOCTEXT("NoList","Could not read the template")
					: FText::Format(LOCTEXT("ListTitle","Required models ({0})"), FText::AsNumber(Paths.Num())))]
				+ SVerticalBox::Slot().AutoHeight()[SNew(SBox).MaxDesiredHeight(320)[Files]]
				+ SVerticalBox::Slot().AutoHeight().Padding(2,8,0,0)
				[SNew(STextBlock).TextStyle(&Theme(),"Comfy.Text.Muted").Text(LOCTEXT("ModelPath","Paths are relative to the ComfyUI models folder."))]
			]
		];
	}
}

FString SComfyRunView::TatamiId(const UComfyWorkflow* Workflow)
{
	if (!Workflow || !Workflow->IsBuiltIn()) return {};
	const FString Key = CoverKey(Workflow);
	return Key == TEXT("image_tatami_t2mat") || Key == TEXT("image_tatami_i2mat") ? Key : FString();
}

bool SComfyRunView::IsTatamiForm() const
{
	return !TatamiId(SelectedWorkflow.Get()).IsEmpty();
}

bool SComfyRunView::AddMaterialTemplates()
{
	TArray<TSharedRef<SWidget>> Cards;
	const bool bCompact = HomeColumns < 3;
	const bool bWide = HomeColumns == 6;
	const float Preview = bCompact ? 88.f : bWide ? 180.f : 144.f;
	for (bool bText : { true, false })
	{
		const FString Id = bText ? TEXT("image_tatami_t2mat") : TEXT("image_tatami_i2mat");
		const FText Name = bText ? LOCTEXT("TextToMaterial","Text to Material") : LOCTEXT("ImageToMaterial","Image to Material");
		const FText Description = bText
			? LOCTEXT("TextDescription","Create a seamless texture and five PBR maps from a prompt.")
			: LOCTEXT("ImageDescription","Turn a top-down texture image into five PBR maps.");
		const FText Hint = LOCTEXT("TatamiMaps","Open Texture Generator for base color, normal, height, roughness and ambient occlusion.");
		if (!HomeQuery.IsEmpty() && !Name.ToString().Contains(HomeQuery) && !Description.ToString().Contains(HomeQuery)
			&& !Id.Contains(HomeQuery) && !FString(TEXT("Texture Generator Comfy Tatami PBR base color normal roughness height ambient occlusion")).Contains(HomeQuery)) continue;
		const auto* Match = Workflows.FindByPredicate([&Id](const TWeakObjectPtr<UComfyWorkflow>& Item) { return TatamiId(Item.Get()) == Id; });
		const TWeakObjectPtr<UComfyWorkflow> Native = Match ? *Match : nullptr;
		const auto Open = [this, Id]() { OnOpenTemplate.ExecuteIfBound(Id); return FReply::Handled(); };
		const auto Form = [this, Native, Open]()
		{
			if (!Native.IsValid()) return Open();
			if (SelectedWorkflow == Native) ShowGenerator();
			else SelectWorkflow(Native.Get());
			return FReply::Handled();
		};
		const FName Cover(*(TEXT("Comfy.Tatami.") + Id));
		Cards.Add(SNew(SBorder).BorderImage(Theme().GetBrush("Comfy.Home.Surface")).Padding(10)
		[
			SNew(SHorizontalBox)
			+ SHorizontalBox::Slot().AutoWidth().VAlign(VAlign_Center)
			[
				SNew(SBox).WidthOverride(Preview).HeightOverride(Preview)
				[
					SNew(SButton).ButtonStyle(&Theme(),"Comfy.Home.Cover").ContentPadding(2).ToolTipText(Hint)
					.HAlign(HAlign_Fill).VAlign(VAlign_Fill).OnClicked_Lambda(Form)
					[SNew(SImage).Image(Theme().GetBrush(Cover))]
				]
			]
			+ SHorizontalBox::Slot().FillWidth(1).Padding(bCompact ? 8 : 16,4,6,4).VAlign(VAlign_Center)
			[
				SNew(SVerticalBox)
				+ SVerticalBox::Slot().AutoHeight().HAlign(HAlign_Left)
				[
					SNew(SButton).ButtonStyle(&Theme(),"Comfy.Home.Nav").ContentPadding(0).ToolTipText(Hint).OnClicked_Lambda(Form)
					[SNew(STextBlock).TextStyle(&Theme(),bCompact ? "Comfy.Text.Title" : "Comfy.Text.Large").Text(Name).AutoWrapText(true)]
				]
				+ SVerticalBox::Slot().AutoHeight().Padding(0,6,0,0)
				[
					SNew(STextBlock).TextStyle(&Theme(),"Comfy.Text.Muted").Text(Description).AutoWrapText(true)
					.Visibility(bCompact ? EVisibility::Collapsed : EVisibility::Visible)
				]
				+ SVerticalBox::Slot().AutoHeight().Padding(0,bCompact ? 5 : 14,0,0)
				[
					SNew(SWrapBox).UseAllottedSize(true).InnerSlotPadding(FVector2D(6,4))
					+ SWrapBox::Slot()
					[
						SNew(SButton).ButtonStyle(&Theme(),"Comfy.Home.Action").ContentPadding(FMargin(10,7)).OnClicked_Lambda(Form)
						.Visibility(Native.IsValid() ? EVisibility::Visible : EVisibility::Collapsed).ToolTipText(Hint)
						[SNew(STextBlock).TextStyle(&Theme(),"Comfy.Text").ColorAndOpacity(FLinearColor::Black).Text(LOCTEXT("OpenRun","Open in Run"))]
					]
					+ SWrapBox::Slot()
					[
						SNew(SButton).ButtonStyle(&Theme(),"Comfy.Home.Nav").ContentPadding(FMargin(8,7)).OnClicked_Lambda(Open)
						.Visibility_Lambda([](){ return UsingRouter() ? EVisibility::Collapsed : EVisibility::Visible; })
						.ToolTipText(LOCTEXT("GraphHint","Open the original ComfyUI template in a new tab."))
						[SNew(STextBlock).TextStyle(&Theme(),"Comfy.Text").Text(LOCTEXT("OpenGraph","Open in Graph"))]
					]
					+ SWrapBox::Slot()
					[
						SNew(SComboButton).ButtonStyle(&Theme(),"Comfy.Home.Nav").ContentPadding(FMargin(8,7))
						.Visibility_Lambda([](){ return UsingRouter() ? EVisibility::Collapsed : EVisibility::Visible; })
						.OnGetMenuContent_Lambda([Id]() { return ComfyHome::ModelList(Id); })
						.ButtonContent()[SNew(STextBlock).TextStyle(&Theme(),"Comfy.Text").Text(LOCTEXT("Models","Models"))]
					]
				]
			]
		]);
	}
	if (Cards.IsEmpty()) return false;
	HomeSections->AddSlot().AutoHeight().Padding(2,26,0,10)
	[SNew(STextBlock).TextStyle(&Theme(),"Comfy.Home.Label").Text(LOCTEXT("Materials","COMFY TATAMI  /  PBR MATERIALS"))];
	HomeSections->AddSlot().AutoHeight()[Grid(Cards, bWide && Cards.Num() > 1 ? 2 : 1)];
	return true;
}

void SComfyRunView::RebuildHome()
{
	if (!HomeSections.IsValid()) return;
	HomeSections->ClearChildren();
	const bool bHome = HomePage == EHomePage::Home;
	const bool bSearching = !HomeQuery.IsEmpty();
	const int32 ShortColumns = HomeColumns == 6 ? 3 : HomeColumns == 3 ? 2 : 1;
	auto Heading = [this](const FText& Text, EHomePage Page)
	{
		HomeSections->AddSlot().AutoHeight().HAlign(HAlign_Left).Padding(0,26,0,8)
		[
			SNew(SButton).ButtonStyle(&Theme(),"Comfy.Home.Nav").ContentPadding(FMargin(2,4))
			.OnClicked_Lambda([this, Page]() { ShowHome(Page); return FReply::Handled(); })
			[
				SNew(SHorizontalBox)
				+ SHorizontalBox::Slot().AutoWidth().VAlign(VAlign_Center)
				[SNew(STextBlock).TextStyle(&Theme(),"Comfy.Home.Label").Text(Text)]
				+ SHorizontalBox::Slot().AutoWidth().VAlign(VAlign_Center).Padding(5,0,0,0)
				[Icon("Comfy.Icon.Arrow",12,FComfyEditorStyle::FPalette::TextMuted)]
			]
		];
	};
	bool bHasResults = (bHome || HomePage == EHomePage::Templates) && AddMaterialTemplates();
	for (const EHomePage Page : { EHomePage::Templates, EHomePage::Workflows })
	{
		if (!bHome && HomePage != Page) continue;
		const bool bTemplates = Page == EHomePage::Templates;
		TArray<UComfyWorkflow*> Matches;
		for (const TWeakObjectPtr<UComfyWorkflow>& Weak : Workflows)
		{
			UComfyWorkflow* Workflow = Weak.Get();
			if (!Workflow || Workflow->IsBuiltIn() != bTemplates || !TatamiId(Workflow).IsEmpty()) continue;
			if (bSearching && !Workflow->GetDisplayNameString().Contains(HomeQuery) && !TypeOf(Workflow).Contains(HomeQuery)
				&& !Workflow->Description.ToString().Contains(HomeQuery) && !OriginOf(Workflow).Contains(HomeQuery)) continue;
			Matches.Add(Workflow);
		}
		if (Matches.IsEmpty()) continue;
		if (bTemplates)
		{
			Matches.StableSort([](const UComfyWorkflow& A, const UComfyWorkflow& B) { return TemplateOrder(&A) < TemplateOrder(&B); });
		}
		if (bHome) Heading(bTemplates ? LOCTEXT("Featured","TEMPLATES") : LOCTEXT("Own","MY WORKFLOWS"), Page);
		TArray<TSharedRef<SWidget>> Cards;
		for (UComfyWorkflow* Workflow : Matches)
		{
			Cards.Add(WorkflowCover(Workflow));
			if (bHome && !bSearching && !bTemplates && Cards.Num() >= HomeColumns) break;
		}
		bHasResults = true;
		HomeSections->AddSlot().AutoHeight().Padding(0,bHome ? 0 : 24,0,0)[Grid(Cards,HomeColumns)];
	}

	if ((bHome && !bSearching) || HomePage == EHomePage::Recents)
	{
		const UComfySubsystem* Comfy = UComfySubsystem::Get();
		const TArray<UComfyJob*> Jobs = Comfy ? Comfy->GetJobs() : TArray<UComfyJob*>();
		TArray<TSharedRef<SWidget>> Cards;
		for (int32 Index = Jobs.Num()-1; Index >= 0; --Index)
		{
			UComfyJob* Job = Jobs[Index];
			if (!Job || (bSearching && !Job->Title.Contains(HomeQuery) && !Job->Backend.ToString().Contains(HomeQuery))) continue;
			Cards.Add(RunShortcut(Job));
			if (Cards.Num() >= (bHome ? ShortColumns : 50)) break;
		}
		if (!Cards.IsEmpty())
		{
			bHasResults = true;
			if (bHome) Heading(LOCTEXT("RecentSection","RECENTS"), EHomePage::Recents);
			HomeSections->AddSlot().AutoHeight().Padding(0,bHome ? 0 : 24,0,0)[Grid(Cards,ShortColumns)];
		}
	}

	if (!bHasResults)
	{
		const FText Hint = bSearching ? LOCTEXT("NoMatch","No matches. Try a different search.")
			: HomePage == EHomePage::Recents ? LOCTEXT("NoRuns","Your runs will appear here after you start a workflow.")
			: LOCTEXT("NoWorkflows","Save a workflow from Graph or import a ComfyUI workflow into the Content Browser.");
		HomeSections->AddSlot().AutoHeight().Padding(0,24,0,0)
		[SNew(STextBlock).TextStyle(&Theme(),"Comfy.Home.NavText").Text(Hint).AutoWrapText(true)];
	}
	if (!bHome || bSearching) return;

	// Retain offline recovery and API key errors below the library.
	if (const TSharedPtr<SWidget> Welcome = MakeWelcomeCard())
	{
		HomeSections->AddSlot().AutoHeight().Padding(0,24,0,0)[Welcome.ToSharedRef()];
	}
}

#undef LOCTEXT_NAMESPACE
