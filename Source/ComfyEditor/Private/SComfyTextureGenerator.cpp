// Copyright Comfy Org. All Rights Reserved.

#include "SComfyRunView.h"
#include "Algo/AllOf.h"
#include "ComfyEditorLibrary.h"
#include "ComfyEditorStyle.h"
#include "ComfyPrivacy.h"
#include "ComfyRuntimeLibrary.h"
#include "ComfySubsystem.h"
#include "SComfyJobs.h"
#include "ComfyTatamiRouter.h"
#include "ComfyTextureEnhance.h"
#include "ComfyTextureState.h"
#include "SComfyMaterialPreview.h"
#include "DesktopPlatformModule.h"
#include "FileUtilities/ZipArchiveWriter.h"
#include "Framework/Application/SlateApplication.h"
#include "HAL/PlatformFileManager.h"
#include "Misc/FileHelper.h"
#include "Misc/MessageDialog.h"
#include "Dom/JsonObject.h"
#include "Serialization/JsonSerializer.h"
#include "Misc/Paths.h"
#include "Widgets/Images/SImage.h"
#include "Widgets/Input/SButton.h"
#include "Widgets/Input/SComboButton.h"
#include "Widgets/Input/SEditableTextBox.h"
#include "Widgets/Input/SMultiLineEditableTextBox.h"
#include "Widgets/Input/SSearchBox.h"
#include "Widgets/Input/SSlider.h"
#include "Widgets/Input/SSpinBox.h"
#include "Widgets/Layout/SBorder.h"
#include "Widgets/Layout/SBox.h"
#include "Widgets/Layout/SExpandableArea.h"
#include "Widgets/Layout/SScaleBox.h"
#include "Widgets/Layout/SScrollBox.h"
#include "Widgets/Layout/SWidgetSwitcher.h"
#include "Widgets/Layout/SWrapBox.h"
#include "Widgets/SBoxPanel.h"
#include "Widgets/SOverlay.h"
#include "Widgets/Text/STextBlock.h"

#define LOCTEXT_NAMESPACE "ComfyTextureGenerator"

namespace ComfyTextureUI
{
	struct FRole { FString Name; FText Label; };
	static const TArray<FRole>& Roles()
	{
		static const TArray<FRole> Items = {
			{TEXT("basecolor"), LOCTEXT("Base","Base color")}, {TEXT("normal"), LOCTEXT("Normal","Normal")},
			{TEXT("height"), LOCTEXT("Height","Height")}, {TEXT("roughness"), LOCTEXT("Rough","Roughness")},
			{TEXT("ao"), LOCTEXT("AO","Ambient occlusion")}, {TEXT("texture"), LOCTEXT("Texture","Texture")}
		};
		return Items;
	}

	static const ISlateStyle& Theme() { return FComfyEditorStyle::Get(); }
	static const FSlateBrush* Brush(FName Key) { return Theme().GetBrush(Key); }
	static TSharedRef<STextBlock> Label(const FText& Text, FName Style = "Comfy.Text")
	{
		return SNew(STextBlock).TextStyle(&Theme(), Style).Text(Text);
	}

	static TSharedRef<SButton> Action(const FText& Text, TFunction<void()> Click, FName Style = "Comfy.Home.Tile")
	{
		return SNew(SButton).ButtonStyle(&Theme(), Style).HAlign(HAlign_Center).VAlign(VAlign_Center).ContentPadding(FMargin(12,7))
			.OnClicked_Lambda([Click](){ Click(); return FReply::Handled(); })[Label(Text)];
	}

	static TSharedRef<SWidget> Segments(const FText& First, const FText& Second, TFunction<bool()> IsFirst, TFunction<void(bool)> Select)
	{
		const auto Segment = [=](const FText& Text, bool bFirst)
		{
			return SNew(SButton).ButtonStyle(&Theme(),"Comfy.Home.Nav").ContentPadding(0)
				.OnClicked_Lambda([=](){ if (IsFirst() != bFirst) Select(bFirst); return FReply::Handled(); })
				[SNew(SBorder).Padding(6).HAlign(HAlign_Center)
				.BorderImage_Lambda([=](){ return IsFirst() == bFirst ? Brush("Comfy.Home.Selected") : FStyleDefaults::GetNoBrush(); })
				[Label(Text,"Comfy.Home.NavText")]];
		};
		return SNew(SBorder).BorderImage(Brush("Comfy.Home.Surface")).Padding(2)
			[SNew(SHorizontalBox)
			+ SHorizontalBox::Slot()[Segment(First,true)]
			+ SHorizontalBox::Slot()[Segment(Second,false)]];
	}

	static TSharedRef<SButton> Toggle(const FText& Text, TFunction<bool()> Value, TFunction<void(bool)> Changed)
	{
		return SNew(SButton).ButtonStyle(&Theme(),"Comfy.Home.Nav").ContentPadding(FMargin(0,5))
			.OnClicked_Lambda([=](){ Changed(!Value()); return FReply::Handled(); })
			[SNew(SHorizontalBox)
			+ SHorizontalBox::Slot().VAlign(VAlign_Center)[Label(Text,"Comfy.Home.NavText")]
			+ SHorizontalBox::Slot().AutoWidth()
			[SNew(SBox).WidthOverride(36).HeightOverride(20)
			[SNew(SBorder).Padding_Lambda([Value](){ return Value() ? FMargin(18,2,2,2) : FMargin(2,2,18,2); })
			.BorderImage_Lambda([Value](){ return Brush(Value() ? "Comfy.Switch.On" : "Comfy.Switch.Off"); })
			[SNew(SImage).Image_Lambda([Value](){ return Brush(Value() ? "Comfy.Switch.Dot" : "Comfy.Switch.On"); })]]]];
	}

	static TSharedRef<SWidget> Choices(const TArray<FString>& Items, TFunction<FString()> Value, TFunction<void(const FString&)> Select)
	{
		return SNew(SComboButton).ButtonStyle(&Theme(),"Comfy.Home.Tile").ContentPadding(FMargin(10,7))
			.ButtonContent()[SNew(STextBlock).TextStyle(&Theme(),"Comfy.Text").Text_Lambda([Value](){ return FText::FromString(Value()); })]
			.OnGetMenuContent_Lambda([Items,Select]() -> TSharedRef<SWidget>
			{
				auto List = SNew(SVerticalBox);
				for (const FString& Item : Items)
					List->AddSlot().AutoHeight()[Action(FText::FromString(Item),[Select,Item]()
					{
						FSlateApplication::Get().DismissAllMenus();
						Select(Item);
					},"Comfy.Home.Nav")];
				return List;
			});
	}

	static bool Hosted()
	{
		FComfyBackendProfile Profile;
		const auto* Comfy = UComfySubsystem::Get();
		return Comfy && Comfy->GetBackendProfile(NAME_None, Profile) && Profile.Kind != EComfyBackendKind::Local;
	}

	static EVisibility WorkflowControls()
	{
		return SComfyRunView::UsingRouter() ? EVisibility::Collapsed : EVisibility::Visible;
	}

	static FText Cost(const FComfyTextureState& State)
	{
		if (SComfyRunView::UsingRouter()) return LOCTEXT("RouterCost","Uses credits");
		if (State.IsPartner()) return LOCTEXT("PartnerCost","Uses partner credits");
		if (!Hosted()) return {};
		FComfyBackendProfile Profile;
		if (!UComfySubsystem::Get()->GetBackendProfile(NAME_None, Profile) || Profile.Kind != EComfyBackendKind::Cloud
			|| !Profile.BaseUrl.Equals(TEXT("https://cloud.comfy.org"), ESearchCase::IgnoreCase)) return LOCTEXT("HostedCost","Uses credits");
		// Desktop's rough compute estimate, not a quote or a balance check.
		const int32 Estimate = FMath::RoundToInt(.39f * ((State.bText ? 25 : 0) + 9 * State.Draft.Maps.Num()));
		return FText::Format(LOCTEXT("Estimate","~{0} credits"), FText::AsNumber(Estimate));
	}
}

using namespace ComfyTextureUI;

bool SComfyRunView::IsTextureGenerator() const
{
	return MainSwitcher && MainSwitcher->GetActiveWidgetIndex() == 2;
}

void SComfyRunView::ShowGenerator()
{
	if (!Generator) Generator = MakeShared<FComfyTextureState>();
	Generator->bText = TatamiId(SelectedWorkflow.Get()).EndsWith(TEXT("t2mat"));
	Generator->bExamples = false;
	if (!Generator->bText && !Generator->Image.IsEmpty()) InputValues.Add(TEXT("image"),Generator->Image);
	if (SelectedJob.IsValid() && !UComfyEditorLibrary::IsTatamiJob(SelectedJob.Get())) SelectedJob.Reset();
	GeneratorHost->SetContent(
		SNew(SBorder).BorderImage(Brush("Comfy.Home.Black")).Padding(8)
		[SNew(SHorizontalBox)
		+ SHorizontalBox::Slot().AutoWidth().Padding(0,0,8,0)
		[SNew(SBox).WidthOverride(360)[TextureControls()]]
		+ SHorizontalBox::Slot().FillWidth(1)[TextureStage()]]);
	MainSwitcher->SetActiveWidgetIndex(2);
	RefreshTextureResult();
}

void SComfyRunView::SwitchTextureMode(bool bText)
{
	const FString Id = bText ? TEXT("image_tatami_t2mat") : TEXT("image_tatami_i2mat");
	for (const auto& Item : Workflows)
	{
		if (TatamiId(Item.Get()) != Id) continue;
		if (!Generator->bText) Generator->Image = InputValues.FindRef(TEXT("image"));
		SelectedWorkflow = Item;
		InputValues.Reset();
		SetStatus({}, false);
		ShowGenerator();
		return;
	}
	SetStatus(LOCTEXT("MissingForm","The built-in Tatami template is missing."), true);
}

static void RestoreTextureDraft(FComfyTextureState& G, const UComfyJob& Job, bool bPrivate)
{
	const auto& Fields = Job.StudioInputs;
	if (Fields.FindRef(TEXT("generator")) == TEXT("1"))
	{
		G.Draft.Maps.Reset();
		TArray<FString> Maps;
		Fields.FindRef(TEXT("maps")).ParseIntoArray(Maps,TEXT(","),true);
		for (const auto& Role : Roles())
			if (Role.Name != TEXT("texture") && Maps.Contains(Role.Name)) G.Draft.Maps.Add(Role.Name);
		G.Draft.bSeamless = Fields.FindRef(TEXT("seamless")) == TEXT("1");
		if (G.bText)
		{
			G.Draft.ModelId = Fields.FindRef(TEXT("model"));
			G.Draft.b4K = Fields.FindRef(TEXT("size")) == TEXT("4k");
			G.Draft.Prompt = bPrivate ? FString() : Fields.FindRef(TEXT("prompt"));
			G.Seed = Fields.FindRef(TEXT("seed"));
			G.SeedMode = TEXT("Fixed");
		}
	}
	else if (G.bText)
	{
		G.Draft = FComfyTextureRecipe();
		G.Draft.Prompt = bPrivate ? FString() : Job.Inputs.FindRef(TEXT("prompt"));
		G.Seed = Job.Inputs.FindRef(TEXT("seed"));
		G.SeedMode = G.Seed.IsEmpty() ? TEXT("Random") : TEXT("Fixed");
	}
	if (!G.bText)
	{
		const FString File = bPrivate ? FString() : Job.Inputs.FindRef(TEXT("image"));
		G.Image = !File.IsEmpty() && FPaths::FileExists(File) ? File : FString();
	}
}

void SComfyRunView::RestoreTextureInputs(const UComfyJob& Job)
{
	const bool bPrivate = ComfyPrivacy::Enabled();
	RestoreTextureDraft(*Generator, Job, bPrivate);
	if (bPrivate)
	{
		Generator->Draft.Prompt.Reset();
		Generator->Image.Reset();
		InputValues.Remove(TEXT("prompt"));
		InputValues.Remove(TEXT("image"));
	}
	if (!Generator->bText) InputValues.Add(TEXT("image"),Generator->Image);
}

void SComfyRunView::OpenTextureGraph()
{
	if (ComfyPrivacy::Enabled()) return;
	const UComfyJob* Job = SelectedJob.Get();
	if (Job && ComfyTatamiRouter::IsModel(Job->ModelId)) return;
	UComfyWorkflow* Base = FindWorkflowFor(Job);
	const auto* Comfy = UComfySubsystem::Get();
	if (!Job || !Comfy || !Base) return;
	FComfyBackendProfile Profile;
	if (!Comfy->GetBackendProfile(NAME_None, Profile) || (Profile.Kind != EComfyBackendKind::Local && Profile.Kind != EComfyBackendKind::Cloud))
	{
		SetStatus(LOCTEXT("GraphBackend","Choose Desktop or Comfy Cloud to open the graph."),true);
		return;
	}
	// Use the selected result, even if the user has edited the form or switched modes.
	FComfyTextureState Saved;
	Saved.bText = TatamiId(Base).EndsWith(TEXT("t2mat"));
	RestoreTextureDraft(Saved, *Job, false);
	LexTryParseString(Saved.Draft.Seed,*Saved.Seed);
	FString Error;
	UComfyWorkflow* Original = Job->Workflow.Get();
	if (!Original && Job->StudioInputs.Contains(TEXT("generator"))) Original = Saved.Draft.Build(Base,Error);
	if (!Original && !Job->StudioInputs.Contains(TEXT("generator"))) Original = Base;
	if (!Original) { SetStatus(FText::FromString(Error),true); return; }

	TMap<FString, FString> Values;
	TMap<FString, TSharedPtr<FJsonValue>> Refs;
	for (const auto& Input : Original->Inputs)
	{
		if (Input.Type == EComfyInputType::File)
		{
			const FString Uploaded = Job->Backend == Comfy->GetActiveBackend() && Job->ProjectId == Profile.ProjectId
				? Job->StudioInputs.FindRef(TEXT("uploaded_image")) : FString();
			if (Uploaded.IsEmpty() && FMessageDialog::Open(EAppMsgType::OkCancel,
				LOCTEXT("Reselect","Choose the source image again in Load Image after opening the graph. The original upload is unavailable on this backend. Continue?")) != EAppReturnType::Ok) return;
			Refs.Add(Input.Name, MakeShared<FJsonValueString>(Uploaded));
		}
		else if (const FString* Value = Job->Inputs.Find(Input.Name)) Values.Add(Input.Name,*Value);
	}
	const auto Bound = Original->BuildGraph(Values, Refs, Error);
	if (!Bound) { SetStatus(FText::FromString(Error),true); return; }
	Generator->Graph.Reset(DuplicateObject<UComfyWorkflow>(Original,GetTransientPackage()));
	Generator->Graph->UiGraphJson.Reset();
	Generator->Graph->ApiGraphJson.Reset();
	FJsonSerializer::Serialize(Bound.ToSharedRef(),TJsonWriterFactory<>::Create(&Generator->Graph->ApiGraphJson));
	OnOpenInGraph.ExecuteIfBound(Generator->Graph.Get());
}

void SComfyRunView::RunTexture()
{
	FComfyTextureState& G = *Generator;
	if (G.Busy()) return;
	const bool bRouter = UsingRouter();
	if (!bRouter && G.bText && (G.Draft.Prompt.Len() > 2000 || G.Draft.Prompt.TrimStartAndEnd().IsEmpty()))
	{
		SetStatus(LOCTEXT("PromptLimit","Enter a surface description of up to 2,000 characters."), true);
		return;
	}
	if (G.bText && !G.Seed.IsEmpty() && (G.Seed.Len() > 16 || !Algo::AllOf(G.Seed, [](TCHAR C){ return FChar::IsDigit(C); }) || !LexTryParseString(G.Draft.Seed, *G.Seed) || G.Draft.Seed < 0 || G.Draft.Seed > G.MaxSeed))
	{
		SetStatus(LOCTEXT("SeedRange","Use a whole number from 0 to 9007199254740991."), true);
		return;
	}
	if (G.Seed.IsEmpty()) G.Draft.Seed = UComfyRuntimeLibrary::NewSeed();
	if (bRouter)
	{
		auto* Comfy = UComfySubsystem::Get();
		if (!Comfy) return;
		SetStatus({}, false);
		if (!G.bText) G.Image = InputValues.FindRef(TEXT("image"));
		const FName Router = Comfy->GetActiveBackend();
		WatchJob(Comfy->RunTatamiRouterWithQuote(G.bText, G.Draft.Prompt, G.Draft.Seed, G.Image, Router, true,
			[Router, bText = G.bText, Owner = TWeakPtr<SComfyRunView>(SharedThis(this))](const FComfyCreditQuote& Quote)
			{
				if (!Owner.IsValid()) return false;
				return ComfyJobs::ConfirmSpend(Router, bText ? LOCTEXT("QuoteText", "Tatami · Text to Material")
					: LOCTEXT("QuoteImage", "Tatami · Image to Material"), Quote.Describe());
			}), true);
		return;
	}
	FString Error;
	FComfyTextureRecipe Recipe = G.Draft;
	Recipe.b4K &= G.bText && G.Model() && G.Model()->bBig;
	Recipe.bSeamless &= G.CanSeam();
	G.Graph.Reset(Recipe.Build(SelectedWorkflow.Get(), Error));
	if (!G.Graph.IsValid()) { SetStatus(FText::FromString(Error), true); return; }
	TMap<FString,FString> Values;
	if (!G.bText) Values.Add(TEXT("image"), InputValues.FindRef(TEXT("image")));
	SubmitWorkflow(G.Graph.Get(), MoveTemp(Values), 1);
	if (!G.bText) G.Image = InputValues.FindRef(TEXT("image"));
}

void SComfyRunView::EnhanceTexturePrompt()
{
	auto* Comfy = UComfySubsystem::Get();
	if (!Comfy || Generator->Busy()) return;
	FString Error;
	const FString Original = Generator->Draft.Prompt;
	UComfyWorkflow* Workflow = ComfyTextureEnhance::Build(Original, Error);
	if (!Workflow) { SetStatus(FText::FromString(Error),true); return; }
	const FName Payer = Comfy->GetActiveBackend();
	if (Comfy->SpendsCredits(Payer, Workflow) &&
		!ComfyJobs::ConfirmSpend(Payer, LOCTEXT("ConfirmEnhance", "Enhance prompt"), TEXT("Workflow cost unknown"))) return;
	UComfyJob* Job = Comfy->RunWorkflow(Workflow, {}, Payer);
	if (!Job) return;
	Generator->Enhancing = Job;
	SetStatus(LOCTEXT("Enhancing","Enhancing prompt…"),false);
	const auto Done = [Weak = SharedThis(this).ToWeakPtr(),Original](UComfyJob* Finished)
	{
		if (auto Self = Weak.Pin())
		{
			FString Failure;
			const FString Text = ComfyTextureEnhance::ReadResult(Finished,Failure);
			if (Text.IsEmpty()) Self->SetStatus(FText::FromString(Failure),true);
			else if (Self->Generator->Draft.Prompt == Original)
			{
				Self->Generator->Draft.Prompt = Text;
				Self->SetStatus(LOCTEXT("Enhanced","Prompt enhanced. Review before generating."),false);
			}
			else Self->SetStatus(LOCTEXT("Changed","Kept your edits. See project history for the enhanced prompt."),false);
		}
	};
	if (Job->IsFinished()) Done(Job);
	else Job->OnFinishedNative.AddLambda(Done);
}

TSharedRef<SWidget> SComfyRunView::TextureModelMenu()
{
	auto List = SNew(SScrollBox);
	const auto Populate = [this,List](const FText& Query)
	{
		List->ClearChildren();
		for (bool bPaid : {false,true})
		{
			bool bGroup = false;
			for (const auto& Model : FComfyTextureRecipe::Models())
			{
				if (Model.bPartner != bPaid || (!Query.IsEmpty() && !(Model.Maker + TEXT(" ") + Model.Name).Contains(Query.ToString()))) continue;
				if (!bGroup)
				{
					List->AddSlot().Padding(10,10,0,4)[Label(bPaid ? LOCTEXT("Partners","Partner models · uses credits") : LOCTEXT("Open","Open models"),"Comfy.Home.Label")];
					bGroup = true;
				}
				List->AddSlot()[SNew(SButton).ButtonStyle(&Theme(),"Comfy.Home.Nav").ContentPadding(9)
					.OnClicked_Lambda([this,Id=Model.Id]()
					{
						Generator->Draft.ModelId = Id;
						FSlateApplication::Get().DismissAllMenus();
						return FReply::Handled();
					})
					[SNew(SHorizontalBox)
					+ SHorizontalBox::Slot()[Label(FText::FromString(Model.Name))]
					+ SHorizontalBox::Slot().AutoWidth()[Label(FText::FromString(Model.Maker),"Comfy.Text.Muted")]]];
			}
		}
	};
	Populate({});
	return SNew(SBox).WidthOverride(330).MaxDesiredHeight(440)
		[SNew(SVerticalBox)
		+ SVerticalBox::Slot().AutoHeight().Padding(6)[SNew(SSearchBox).HintText(LOCTEXT("FindModel","Search models")).OnTextChanged_Lambda(Populate)]
		+ SVerticalBox::Slot()[List]];
}

TSharedRef<SWidget> SComfyRunView::TextureControls()
{
	auto Form = SNew(SVerticalBox);
	const auto Heading = [&Form](const FText& Text, bool bWorkflowOnly = false)
	{
		Form->AddSlot().AutoHeight()[SNew(SBox).Padding(0,18,0,8)
			.Visibility_Lambda([bWorkflowOnly](){ return bWorkflowOnly ? WorkflowControls() : EVisibility::Visible; })
			[Label(Text,"Comfy.Text.Title")]];
	};
	Heading(LOCTEXT("From","From"));
	Form->AddSlot().AutoHeight()[Segments(LOCTEXT("Text","Text"), LOCTEXT("Image","Image"),
		[this](){ return Generator->bText; }, [this](bool bText){ SwitchTextureMode(bText); })];
	Form->AddSlot().AutoHeight()
	[SNew(SBox).Padding(0,14,0,0).Visibility_Lambda([](){ return UsingRouter() ? EVisibility::Visible : EVisibility::Collapsed; })
		[SNew(STextBlock).AutoWrapText(true).TextStyle(&Theme(),"Comfy.Text.Muted")
		.Text_Lambda([this](){ return Generator->bText
			? LOCTEXT("RouterText","Tatami on Router chooses the model and resolution. You get the source texture and five seamless maps.")
			: LOCTEXT("RouterImage","Router uploads your image to Comfy and returns five seamless maps. Choose a PNG, JPEG or WebP up to 25 MiB and 32 megapixels."); })]];

	if (Generator->bText)
	{
		Heading(LOCTEXT("Model","Model"), true);
		Form->AddSlot().AutoHeight()
		[SNew(SComboButton).Visibility_Static(&WorkflowControls).ButtonStyle(&Theme(),"Comfy.Home.Tile").ContentPadding(FMargin(14,11))
			.OnGetMenuContent(this,&SComfyRunView::TextureModelMenu)
			.ButtonContent()[SNew(STextBlock).TextStyle(&Theme(),"Comfy.Text.Title")
			.Text_Lambda([this]()
			{
				const auto* Model = Generator->Model();
				return Model ? FText::FromString(Model->Name) : LOCTEXT("NoModel","Choose a model");
			})]];
		Form->AddSlot().AutoHeight().Padding(0,14,0,6)
		[SNew(SHorizontalBox)
		+ SHorizontalBox::Slot().VAlign(VAlign_Center)
		[SNew(STextBlock).TextStyle(&Theme(),"Comfy.Text.Title").AutoWrapText(true)
			.Text_Lambda([](){ return ComfyPrivacy::Enabled() ? LOCTEXT("LivePrompt","Prompt · visible on stream") : LOCTEXT("Prompt","Prompt"); })]
		+ SHorizontalBox::Slot().AutoWidth()
		[SNew(SButton).Visibility_Static(&WorkflowControls).ButtonStyle(&Theme(),"Comfy.Home.Nav").ContentPadding(FMargin(8,5))
			.ToolTipText(LOCTEXT("EnhanceTip","Rewrite the description with Qwen 3.5 on the selected backend. Cloud uses credits."))
			.IsEnabled_Lambda([this](){ return CanRun() && !Generator->Busy() && !Generator->Draft.Prompt.TrimStartAndEnd().IsEmpty() && Generator->Draft.Prompt.Len() <= 2000; })
			.OnClicked_Lambda([this](){ EnhanceTexturePrompt(); return FReply::Handled(); })
			[SNew(STextBlock).TextStyle(&Theme(),"Comfy.Text.Muted").Text_Lambda([](){ return Hosted() ? LOCTEXT("EnhanceCloud","Enhance · uses credits") : LOCTEXT("Enhance","Enhance"); })]]];
		Form->AddSlot().AutoHeight()
		[SNew(SBox).HeightOverride(120)
		[SNew(SMultiLineEditableTextBox).AutoWrapText(true).Padding(10)
			.HintText(LOCTEXT("PromptHint","Describe the surface, its colors and fine details. For example, warm cognac leather with fine pebbled grain and light wear."))
			.Text_Lambda([this](){ return FText::FromString(Generator->Draft.Prompt); })
			.OnTextChanged_Lambda([this](const FText& Text){ Generator->Draft.Prompt = Text.ToString(); })]];
		Form->AddSlot().AutoHeight()[SNew(STextBlock).TextStyle(&Theme(),"Comfy.Text.Error")
			.AutoWrapText(true).Text_Lambda([this]()
			{
				const auto& Prompt = Generator->Draft.Prompt;
				if (!UsingRouter()) return Prompt.Len() > 2000 ? LOCTEXT("TooLong","Shorten your prompt to 2,000 characters.") : FText::GetEmpty();
				FString Error;
				if (!Prompt.IsEmpty()) ComfyTatamiRouter::ValidatePrompt(Prompt, Error);
				return FText::FromString(Error);
			})];
		Form->AddSlot().AutoHeight()
		[SNew(SVerticalBox).Visibility_Lambda([this](){ return !UsingRouter() && Generator->Model() && Generator->Model()->bBig ? EVisibility::Visible : EVisibility::Collapsed; })
			+ SVerticalBox::Slot().AutoHeight().Padding(0,16,0,8)[Label(LOCTEXT("Resolution","Resolution"),"Comfy.Text.Title")]
			+ SVerticalBox::Slot().AutoHeight()[Segments(LOCTEXT("TwoK","2K"),LOCTEXT("FourK","4K"),
				[this](){ return !Generator->Draft.b4K; }, [this](bool b2K){ Generator->Draft.b4K = !b2K; })]];
		Heading(LOCTEXT("Seed","Seed"));
		Form->AddSlot().AutoHeight()
		[SNew(SHorizontalBox)
		+ SHorizontalBox::Slot().AutoWidth().Padding(0,0,8,0)
		[Choices({TEXT("Random"),TEXT("Fixed"),TEXT("Increment"),TEXT("Decrement")},
			[this](){ return Generator->SeedMode; }, [this](const FString& Mode)
			{
				Generator->SeedMode = Mode;
				if (Mode == TEXT("Random")) Generator->Seed.Reset();
			})]
		+ SHorizontalBox::Slot()
		[SNew(SEditableTextBox).HintText(LOCTEXT("Random","Random"))
			.Text_Lambda([this](){ return FText::FromString(Generator->Seed); })

			.OnTextChanged_Lambda([this](const FText& Text){ Generator->Seed = Text.ToString(); })]];
	}
	else
	{
		Heading(LOCTEXT("Source","Image"));
		for (const auto& Input : SelectedWorkflow->Inputs)
		{
			if (Input.Type == EComfyInputType::File) Form->AddSlot().AutoHeight()[MakeFileInput(Input)];
		}
		Form->AddSlot().AutoHeight()[SNew(SBox).Visibility_Static(&WorkflowControls).Padding(0,6,0,0)
			[Label(LOCTEXT("SourceSize","Uses the source image dimensions."),"Comfy.Text.Muted")]];
	}

	auto Seam = Toggle(LOCTEXT("Seamless","Seamless"),
		[this](){ return Generator->CanSeam() && Generator->Draft.bSeamless; },[this](bool b){ Generator->Draft.bSeamless = b; });
	Seam->SetEnabled(TAttribute<bool>::CreateLambda([this](){ return Generator->CanSeam(); }));
	Seam->SetToolTipText(LOCTEXT("SeamlessTip","Wrap the texture at its edges for tiling. Available for compatible models."));
	Form->AddSlot().AutoHeight()[SNew(SBox).Visibility_Static(&WorkflowControls).Padding(0,14,0,4)[Seam]];
	Heading(LOCTEXT("MaterialMaps","Material maps"), true);
	for (const auto& Role : Roles())
	{
		if (Role.Name == TEXT("texture")) continue;
		Form->AddSlot().AutoHeight()[SNew(SBox).Visibility_Static(&WorkflowControls)[Toggle(Role.Label,
			[this,Name=Role.Name](){ return Generator->Draft.Maps.Contains(Name); },
			[this,Name=Role.Name](bool b){ if (b) Generator->Draft.Maps.Add(Name); else Generator->Draft.Maps.Remove(Name); })]];
	}
	Form->AddSlot().AutoHeight()
	[SNew(STextBlock).TextStyle(&Theme(),"Comfy.Text.Muted")
		.Visibility_Lambda([this](){ return !UsingRouter() && Generator->Draft.Maps.IsEmpty() ? EVisibility::Visible : EVisibility::Collapsed; })
		.Text_Lambda([this](){ return Generator->bText ? LOCTEXT("SourceOnly","Only the source texture will be saved.") : LOCTEXT("NeedMap","Select at least one material map."); })];
	Form->AddSlot().AutoHeight().Padding(0,18,0,6)
	[SNew(SExpandableArea).InitiallyCollapsed(true).Padding(0)
		.HeaderContent()[Label(LOCTEXT("ImportOptions","Unreal import options"))]
		.BodyContent()[BuildOptionsCard()]];

	return SNew(SBorder).BorderImage(Brush("Comfy.Home.Rail")).Padding(FMargin(20,15))
	[SNew(SVerticalBox)
	+ SVerticalBox::Slot().AutoHeight()
	[SNew(SHorizontalBox)
	+ SHorizontalBox::Slot().AutoWidth()
	[Action(LOCTEXT("AllApps","All apps"), [this](){ ShowHome(EHomePage::Home); },"Comfy.Home.Nav")]
	+ SHorizontalBox::Slot().HAlign(HAlign_Right).VAlign(VAlign_Center)[Label(LOCTEXT("Title","Texture Generator"),"Comfy.Text.Title")]]
	+ SVerticalBox::Slot().FillHeight(1)
	[SNew(SScrollBox).ScrollBarVisibility(EVisibility::Collapsed)
		+ SScrollBox::Slot()[Form]]
	+ SVerticalBox::Slot().AutoHeight().Padding(0,8)
	[SNew(SBox).MaxDesiredHeight(90).Visibility_Lambda([this](){ return Status.IsEmpty() ? EVisibility::Collapsed : EVisibility::Visible; })
		[SNew(SScrollBox)+ SScrollBox::Slot()[SNew(STextBlock).TextStyle(&Theme(),"Comfy.Text.Muted")
			.AutoWrapText(true).ColorAndOpacity_Lambda([this](){ return bStatusIsError ? FSlateColor(FLinearColor(1,.38f,.24f)) : FSlateColor::UseForeground(); })
			.Text_Lambda([this](){ return ComfyPrivacy::Status(Status,bStatusIsError); })
			.ToolTipText_Lambda([this](){ return ComfyPrivacy::Status(Status,bStatusIsError); })]]]
	+ SVerticalBox::Slot().AutoHeight()
	[SNew(STextBlock).TextStyle(&Theme(),"Comfy.Text.Muted").AutoWrapText(true)
		.Text_Lambda([this]()
		{
			const auto* Comfy = UComfySubsystem::Get();
			if (!Comfy || !ActiveStatus.IsSet() || ActiveStatus->Backend != Comfy->GetActiveBackend()) return FText::GetEmpty();
			if (!ActiveStatus->bReachable) return ComfyPrivacy::Mask(FText::FromString(ActiveStatus->Summary), LOCTEXT("Offline", "Not connected. Check Connections."));
			if (ActiveStatus->bApiKeyRefused) return LOCTEXT("BrowserFallback","Using Cloud sign-in because the key was refused");
			switch (ActiveStatus->KeySource)
			{
			case EComfyApiKeySource::Environment: return LOCTEXT("Environment","Using environment key");
			case EComfyApiKeySource::Session: return LOCTEXT("Session","Using session key");
			case EComfyApiKeySource::EditorPreferences: return LOCTEXT("Project","Using saved project key");
			default: return FText::GetEmpty();
			}
		})]
	+ SVerticalBox::Slot().AutoHeight().Padding(0,0,0,8)
	[SNew(SComboButton).ButtonStyle(&Theme(),"Comfy.Home.Tile").MenuPlacement(MenuPlacement_AboveAnchor)
		.ContentPadding(FMargin(14,10)).OnGetMenuContent(this,&SComfyRunView::BuildBackendMenu)
		.ButtonContent()[SNew(SHorizontalBox)
		+ SHorizontalBox::Slot().AutoWidth().VAlign(VAlign_Center)
		[SNew(SBox).WidthOverride(16).HeightOverride(16)[SNew(SImage).Image_Lambda([](){ return Brush(Hosted() ? "Comfy.Icon.Cloud" : "Comfy.Icon.Desktop"); })]]
		+ SHorizontalBox::Slot().Padding(10,0)
		[SNew(STextBlock).TextStyle(&Theme(),"Comfy.Home.NavText").Text_Lambda([]()
		{
			auto* Comfy = UComfySubsystem::Get();
			if (!Comfy) return FText::GetEmpty();
			const FText BackendName = ComfyPrivacy::Backend(Comfy->GetActiveBackend());
			return Hosted() ? FText::Format(LOCTEXT("UsingCredits","{0} · uses credits"), BackendName) : BackendName;
		})]]]
	+ SVerticalBox::Slot().AutoHeight()
	[SNew(SButton).ButtonStyle(&Theme(),"Comfy.Home.Action").HAlign(HAlign_Center).ContentPadding(FMargin(8,12))
		.IsEnabled_Lambda([this]()
		{
			if (Generator->Busy()) return true;
			if (!CanRun()) return false;
			if (UsingRouter())
			{
				FString Error;
				return Generator->bText ? ComfyTatamiRouter::ValidatePrompt(Generator->Draft.Prompt, Error) : !InputValues.FindRef(TEXT("image")).IsEmpty();
			}
			return Generator->bText
				? Generator->Model() && !Generator->Draft.Prompt.TrimStartAndEnd().IsEmpty() && Generator->Draft.Prompt.Len() <= 2000
				: !Generator->Draft.Maps.IsEmpty();
		})
		.OnClicked_Lambda([this]()
		{
			if (auto* Job = Generator->Busy()) ComfyJobs::CancelWithConfirmation(Job);
			else RunTexture();
			return FReply::Handled();
		})
		[SNew(SHorizontalBox)
		+ SHorizontalBox::Slot().AutoWidth()
		[SNew(STextBlock).TextStyle(&Theme(),"Comfy.Text.Title").ColorAndOpacity(FLinearColor::Black).Text_Lambda([this]()
		{
			if (Generator->Busy()) return LOCTEXT("Cancel","Cancel");
			return !UsingRouter() && Generator->bText && Generator->Draft.Maps.IsEmpty() ? LOCTEXT("MakeTexture","Make texture") : LOCTEXT("Make","Make material");
		})]
		+ SHorizontalBox::Slot().AutoWidth().VAlign(VAlign_Center).Padding(10,0,0,0)
		[SNew(STextBlock).TextStyle(&Theme(),"Comfy.Text").ColorAndOpacity(FLinearColor(.055f,.055f,.055f))
			.Text_Lambda([this](){ return Generator->Busy() ? FText::GetEmpty() : Cost(*Generator); })]]]];
}

TSharedRef<SWidget> SComfyRunView::TextureExamples()
{
	const auto Example = [this](const FText& Title, const FString& Prompt)
	{
		return SNew(SButton).ButtonStyle(&Theme(),"Comfy.Home.Tile").ContentPadding(18)
		.OnClicked_Lambda([this,Prompt]()
		{
			Generator->Draft.Prompt = Prompt;
			Generator->bExamples = false;
			if (!Generator->bText) SwitchTextureMode(true);
			return FReply::Handled();
		})
		[SNew(SVerticalBox)
		+ SVerticalBox::Slot().AutoHeight()[Label(Title,"Comfy.Text.Title")]
		+ SVerticalBox::Slot().AutoHeight().Padding(0,8,0,0)
		[SNew(STextBlock).TextStyle(&Theme(),"Comfy.Home.NavText").Text(FText::FromString(Prompt)).AutoWrapText(true)]];
	};
	return SNew(SScrollBox)
		+ SScrollBox::Slot().Padding(22,22,22,10)[Label(LOCTEXT("TryPrompt","Choose a surface prompt"),"Comfy.Home.Title")]
		+ SScrollBox::Slot().Padding(22,6)[Example(LOCTEXT("Leather","Cognac leather"),
			TEXT("Supple cognac leather with a waxed sheen, tightly pebbled grain and fine branching creases. Warm amber on the ridges fades into deep chestnut in the folds."))]
		+ SScrollBox::Slot().Padding(22,6)[Example(LOCTEXT("Brick","Brick and ivy"),
			TEXT("Weathered red clay bricks in a running bond with uneven pale mortar. Small veins of dark green ivy trail from the joints, with chipped corners and gritty specks of lichen."))]
		+ SScrollBox::Slot().Padding(22,6)[Example(LOCTEXT("Stone","Forest stone"),
			TEXT("Dark, pitted basalt with a network of hairline cracks, patches of cushion moss and pale mineral flecks. A few tiny fern leaves overlap the rough stone."))];
}

TSharedRef<SWidget> SComfyRunView::TextureStage()
{
	const auto HasResult = [this](){ return !Generator->Files.IsEmpty(); };
	const auto VisibilityFor = [this](int32 Panel)
	{
		const int32 Current = Generator->bExamples ? 3 : Generator->Files.IsEmpty() ? 0 : Generator->bDetails ? 2 : 1;
		return Current == Panel ? EVisibility::Visible : EVisibility::Collapsed;
	};
	return SNew(SBorder).BorderImage(Brush("Comfy.Home.Surface")).Padding(FMargin(18,14))
	[SNew(SVerticalBox)
	+ SVerticalBox::Slot().AutoHeight().Padding(0,0,0,14)
	[SNew(SHorizontalBox)
	+ SHorizontalBox::Slot().AutoWidth()[SNew(SBox).WidthOverride(176)
		[Segments(LOCTEXT("Create","Create"),LOCTEXT("Examples","Examples"),
			[this](){ return !Generator->bExamples; },[this](bool bCreate){ Generator->bExamples = !bCreate; })]]
	+ SHorizontalBox::Slot().AutoWidth().Padding(5,0)
	[SNew(SComboButton).ButtonStyle(&Theme(),"Comfy.Home.Nav").HasDownArrow(false).ContentPadding(FMargin(10,5))
		.ButtonContent()[Label(LOCTEXT("Help","?"),"Comfy.Text.Title")]
		.MenuContent()[SNew(SBox).WidthOverride(320).Padding(16)
			[SNew(STextBlock).AutoWrapText(true).TextStyle(&Theme(),"Comfy.Home.NavText")
			.Text(LOCTEXT("Instructions","Choose Text to create a source texture or Image to supply your own. Only enabled maps are generated.\n\nDrag the preview to orbit, scroll to zoom and double-click to reset. Preview settings do not change exported files.\n\nCloud and partner models use credits. Local runs require the selected models in ComfyUI."))]]]
	+ SHorizontalBox::Slot().HAlign(HAlign_Right)
	[SNew(SBox).Visibility_Static(&WorkflowControls)[Action(LOCTEXT("OpenOriginal","Original template"),[this](){ OnOpenTemplate.ExecuteIfBound(TatamiId(SelectedWorkflow.Get())); },"Comfy.Home.Nav")]]]
	+ SVerticalBox::Slot().FillHeight(1)
	[SNew(SBorder).BorderImage(Brush("Comfy.Home.Rail")).Padding(8)
		[SNew(SVerticalBox)
		+ SVerticalBox::Slot().FillHeight(1)
		[SNew(SOverlay)
		+ SOverlay::Slot()
		[SNew(SVerticalBox).Visibility_Lambda([VisibilityFor](){ return VisibilityFor(0); })
			+ SVerticalBox::Slot().FillHeight(1).Padding(20)
			[SNew(SScaleBox).Stretch(EStretch::ScaleToFit)
				[SNew(SImage).Image_Lambda([this](){ return Brush(Generator->bText ? "Comfy.Tatami.image_tatami_t2mat" : "Comfy.Tatami.image_tatami_i2mat"); })]]
			+ SVerticalBox::Slot().AutoHeight().HAlign(HAlign_Center).Padding(10,2,10,22)
			[SNew(STextBlock).TextStyle(&Theme(),"Comfy.Home.NavText").AutoWrapText(true).Justification(ETextJustify::Center)
				.Text_Lambda([this]()
				{
					if (SelectedJob.IsValid() && !SelectedJob->Succeeded()) return GetPreviewText();
					if (SelectedJob.IsValid()) return LOCTEXT("NoFiles","The saved image files could not be found.");
					return LOCTEXT("ExampleLabel","Example material · Generate a material or choose a recent result below.");
				})]]
		+ SOverlay::Slot()
		[SAssignNew(Generator->Preview,SComfyMaterialPreview).Visibility_Lambda([VisibilityFor](){ return VisibilityFor(1); })]
		+ SOverlay::Slot()
		[SNew(SScaleBox).Stretch(EStretch::ScaleToFit).Visibility_Lambda([VisibilityFor](){ return VisibilityFor(2); })
			[SNew(SImage).Image_Lambda([this]() -> const FSlateBrush*
			{
				return Generator->bDetails ? GetJobBrush(SelectedJob.Get(),SelectedMap) : FStyleDefaults::GetNoBrush();
			})]]
		+ SOverlay::Slot()
		[SNew(SBox).Visibility_Lambda([VisibilityFor](){ return VisibilityFor(3); })[TextureExamples()]]]
		+ SVerticalBox::Slot().AutoHeight().HAlign(HAlign_Center)
		[SAssignNew(Generator->Tools,SBox).Visibility_Lambda([this,HasResult](){ return HasResult() && !Generator->bExamples ? EVisibility::Visible : EVisibility::Collapsed; })]
		]]
	+ SVerticalBox::Slot().AutoHeight().Padding(0,10,0,0)
	[SNew(SHorizontalBox)
	+ SHorizontalBox::Slot().FillWidth(1)[SNew(SScrollBox).Orientation(Orient_Horizontal)
		+ SScrollBox::Slot()[SAssignNew(Generator->History, SHorizontalBox)]]
	+ SHorizontalBox::Slot().AutoWidth().VAlign(VAlign_Center)
	[SNew(SHorizontalBox).Visibility_Lambda([HasResult](){ return HasResult() ? EVisibility::Visible : EVisibility::Collapsed; })
	+ SHorizontalBox::Slot().AutoWidth()[Action(LOCTEXT("Import","Import"), [this](){ OnImport(); },"Comfy.Home.Nav")]
	+ SHorizontalBox::Slot().AutoWidth()[Action(LOCTEXT("Apply","Apply to selection"), [this](){ OnReplace(); },"Comfy.Home.Nav")]
	+ SHorizontalBox::Slot().AutoWidth()[SNew(SBox).Visibility_Lambda([this](){ return SelectedJob.IsValid() && Replacements.Contains(SelectedJob->JobId) ? EVisibility::Visible : EVisibility::Collapsed; })
		[Action(LOCTEXT("Revert","Revert"), [this](){ OnRevert(); },"Comfy.Home.Nav")]]
	+ SHorizontalBox::Slot().AutoWidth()[Action(LOCTEXT("Browse","Show assets"), [this](){ OnShowInContentBrowser(); },"Comfy.Home.Nav")]]]];
}

void SComfyRunView::RefreshTextureResult()
{
	FComfyTextureState& G = *Generator;
	G.Files.Reset();
	G.Hidden.Reset();
	G.bDetails = false;
	const UComfyJob* Job = SelectedJob.Get();
	if (Job && Job->Succeeded() && UComfyEditorLibrary::IsTatamiJob(Job))
	{
		for (const auto& Output : Job->Outputs)
			if (Output.Kind == EComfyOutputKind::Image && FPaths::FileExists(Output.LocalPath))
				G.Files.Add(Output.Name, Output.LocalPath);
	}
	for (const auto& Role : Roles())
		if (G.Files.Contains(Role.Name)) { SelectedMap = Role.Name; break; }
	G.Preview->SetMesh(G.Mesh);
	G.Preview->SetRepeat(G.Repeat);
	for (const auto& Pair : G.Strengths) G.Preview->SetStrength(Pair.Key,Pair.Value);
	G.Preview->SetMaps(G.Files);
	if (G.Files.IsEmpty()) G.Tools->SetContent(SNullWidget::NullWidget);
	else G.Tools->SetContent(TextureTools());

	G.History->ClearChildren();
	auto* Comfy = UComfySubsystem::Get();
	if (!Comfy) return;
	const auto Jobs = Comfy->GetJobs();
	for (int32 I = Jobs.Num() - 1; I >= 0; --I)
	{
		UComfyJob* Recent = Jobs[I];
		if (!Recent || !Recent->Succeeded() || !UComfyEditorLibrary::IsTatamiJob(Recent) || !FindWorkflowFor(Recent)) continue;
		const TWeakObjectPtr<UComfyJob> Weak(Recent);
		G.History->AddSlot().AutoWidth().Padding(0,0,6,0)
		[SNew(SButton).ButtonStyle(&Theme(),Job == Recent ? "Comfy.Home.Action" : "Comfy.Home.Nav").ContentPadding(2)
			.ToolTipText_Lambda([Weak]() {
				return ComfyPrivacy::Enabled() || !Weak.IsValid() ? LOCTEXT("HistoryPrivate","Material preview") :
					FText::FromString(Weak->Title + TEXT(" · ") + Weak->CreatedAt.ToString());
			})
			.OnClicked_Lambda([this,Weak](){ if (Weak.IsValid()) OpenRun(Weak.Get()); return FReply::Handled(); })
			[SNew(SBox).WidthOverride(52).HeightOverride(52)
			[SNew(SImage).Image_Lambda([this,Weak](){ return GetJobBrush(Weak.Get(),TEXT("basecolor"),true); })]]];
	}
}

TSharedRef<SWidget> SComfyRunView::TextureTools()
{
	auto Maps = SNew(SHorizontalBox);
	for (const auto& Role : Roles())
	{
		const FString Key = Role.Name;
		if (!Generator->Files.Contains(Key)) continue;
		Maps->AddSlot().AutoWidth().Padding(3,0)
		[SNew(SBox).WidthOverride(64)
		[SNew(SVerticalBox)
			+ SVerticalBox::Slot().AutoHeight()
			[SNew(SButton).ButtonStyle(&Theme(),"Comfy.Home.Nav").ContentPadding(0)
				.OnClicked_Lambda([this,Key](){ SelectedMap = Key; return FReply::Handled(); })
				[SNew(SBox).HeightOverride(64)
				[SNew(SBorder).Padding(3).BorderImage_Lambda([this,Key](){ return SelectedMap == Key ? Brush("Comfy.Switch.On") : FStyleDefaults::GetNoBrush(); })
				[SNew(SImage).Image_Lambda([this,Key](){ return GetJobBrush(SelectedJob.Get(),Key,true); })]]]]
			+ SVerticalBox::Slot().AutoHeight().Padding(0,3,0,0)
			[SNew(STextBlock).TextStyle(&Theme(),"Comfy.Text.Muted").Text(Role.Label).WrapTextAt(66).Justification(ETextJustify::Center)]]];
	}
	const auto Mesh = Choices({TEXT("Cube"),TEXT("Cylinder"),TEXT("Plane"),TEXT("Sphere")},
		[this](){ return Generator->Mesh; }, [this](const FString& Name){ Generator->Mesh = Name; Generator->Preview->SetMesh(Name); });
	auto Look = SNew(SVerticalBox)
		+ SVerticalBox::Slot().AutoHeight()
		[SNew(SHorizontalBox)
			+ SHorizontalBox::Slot().AutoWidth().VAlign(VAlign_Center)[SNew(SBox).WidthOverride(56)[Label(LOCTEXT("Mesh","Mesh"))]]
			+ SHorizontalBox::Slot().FillWidth(1)[Mesh]]
		+ SVerticalBox::Slot().AutoHeight().Padding(0,7,0,0)
		[SNew(SHorizontalBox)
			+ SHorizontalBox::Slot().AutoWidth().VAlign(VAlign_Center)[SNew(SBox).WidthOverride(56)[Label(LOCTEXT("Repeat","Repeat"))]]
			+ SHorizontalBox::Slot().VAlign(VAlign_Center)
			[SNew(SSlider).MinValue(0.f).MaxValue(3.f).StepSize(1.f).MouseUsesStep(true)
				.Value_Lambda([this](){ return float(FMath::FloorLog2(Generator->Repeat)); })
				.OnValueChanged_Lambda([this](float V){ Generator->Repeat = 1 << FMath::Clamp(FMath::RoundToInt(V),0,3); Generator->Preview->SetRepeat(Generator->Repeat); })]
			+ SHorizontalBox::Slot().AutoWidth().Padding(8,0).VAlign(VAlign_Center)
			[SNew(STextBlock).TextStyle(&Theme(),"Comfy.Text").Text_Lambda([this](){ return FText::FromString(LexToString(Generator->Repeat) + TEXT("×")); })]];
	auto Actions = SNew(SVerticalBox)
		+ SVerticalBox::Slot().AutoHeight()
		[SNew(SBox).Visibility_Lambda([this](){
			return ComfyPrivacy::Enabled() || (SelectedJob.IsValid() && ComfyTatamiRouter::IsModel(SelectedJob->ModelId)) ? EVisibility::Collapsed : WorkflowControls();
		})[Action(LOCTEXT("OpenGraph","Open in ComfyUI"),[this]()
		{
			OpenTextureGraph();
		})]]
		+ SVerticalBox::Slot().AutoHeight().Padding(0,6,0,0)
		[SNew(SComboButton).ButtonStyle(&Theme(),"Comfy.Home.Tile").MenuPlacement(MenuPlacement_AboveAnchor).ContentPadding(FMargin(12,7))
			.ButtonContent()[Label(LOCTEXT("Export","Export"))].OnGetMenuContent(this,&SComfyRunView::TextureExportMenu)];

	const auto AsPercent = [this](){ return SelectedMap == TEXT("height") ? 1250.f : 100.f; };
	return SNew(SVerticalBox)
		+ SVerticalBox::Slot().AutoHeight()
		[SNew(SBorder).BorderImage(Brush("Comfy.Home.Tag")).Padding(8)
		[SNew(SScrollBox).Orientation(Orient_Horizontal)
			+ SScrollBox::Slot()[Maps]
			+ SScrollBox::Slot().Padding(18,6,12,0)[SNew(SBox).WidthOverride(190)[Look]]
			+ SScrollBox::Slot().Padding(0,6,0,0)[SNew(SBox).WidthOverride(150)[Actions]]]]
		+ SVerticalBox::Slot().AutoHeight().HAlign(HAlign_Center).Padding(0,5)
		[SNew(SHorizontalBox)
		+ SHorizontalBox::Slot().AutoWidth().VAlign(VAlign_Center)
		[SNew(SBox).WidthOverride(100).Padding(0,0,8,0)
			.Visibility_Lambda([this](){ return !Generator->bDetails && SelectedMap != TEXT("texture") ? EVisibility::Visible : EVisibility::Collapsed; })
			[Toggle(LOCTEXT("Visible","Visible"),[this](){ return !Generator->Hidden.Contains(SelectedMap); },[this](bool b)
			{
				if (b) Generator->Hidden.Remove(SelectedMap);
				else Generator->Hidden.Add(SelectedMap);
				auto Visible = Generator->Files;
				for (const FString& Name : Generator->Hidden) Visible.Remove(Name);
				if (Generator->Hidden.Contains(TEXT("basecolor"))) Visible.Remove(TEXT("texture"));
				Generator->Preview->SetMaps(Visible);
			})]]
		+ SHorizontalBox::Slot().AutoWidth().VAlign(VAlign_Center).Padding(12,0)
		[SNew(SHorizontalBox).Visibility_Lambda([this](){ return !Generator->bDetails && Generator->Strengths.Contains(SelectedMap) ? EVisibility::Visible : EVisibility::Collapsed; })
			+ SHorizontalBox::Slot().AutoWidth().VAlign(VAlign_Center).Padding(0,0,6,0)
			[SNew(STextBlock).TextStyle(&Theme(),"Comfy.Text").Text_Lambda([this]()
			{
				return SelectedMap == TEXT("height") ? LOCTEXT("Displacement","Displacement %") :
					SelectedMap == TEXT("roughness") ? LOCTEXT("RoughPct","Roughness %") : LOCTEXT("Strength","Strength %");
			})]
			+ SHorizontalBox::Slot().AutoWidth()[SNew(SBox).WidthOverride(104)
			[SNew(SSpinBox<float>).MinValue(0.f).Delta(1.f)
				.MaxValue_Lambda([this](){ return TOptional<float>(SelectedMap == TEXT("normal") || SelectedMap == TEXT("roughness") ? 200.f : 100.f); })
				.Value_Lambda([this,AsPercent](){ return Generator->Strengths.FindRef(SelectedMap) * AsPercent(); })
				.OnValueChanged_Lambda([this,AsPercent](float V)
				{
					if (float* Value = Generator->Strengths.Find(SelectedMap))
					{
						*Value = V / AsPercent();
						Generator->Preview->SetStrength(SelectedMap,*Value);
					}
				})]]]
		+ SHorizontalBox::Slot().AutoWidth()[SNew(SButton).ButtonStyle(&Theme(),"Comfy.Home.Tile").ContentPadding(FMargin(12,6))
			.OnClicked_Lambda([this](){ Generator->bDetails = !Generator->bDetails; return FReply::Handled(); })
			[SNew(STextBlock).TextStyle(&Theme(),"Comfy.Text").Text_Lambda([this](){ return Generator->bDetails ? LOCTEXT("Back3D","3D preview") : LOCTEXT("Details","Details"); })]]];
}

TSharedRef<SWidget> SComfyRunView::TextureExportMenu()
{
	auto List = SNew(SVerticalBox);
	List->AddSlot().AutoHeight()[Action(LOCTEXT("AllMaps","All maps (.zip)"),[this](){ ExportTexture({}); })];
	for (const auto& Role : Roles())
		if (Generator->Files.Contains(Role.Name))
			List->AddSlot().AutoHeight()[Action(Role.Label,[this,Name=Role.Name](){ ExportTexture(Name); },"Comfy.Home.Nav")];
	return List;
}

void SComfyRunView::ExportTexture(const FString& Role)
{
	FSlateApplication::Get().DismissAllMenus();
	IDesktopPlatform* Desktop = FDesktopPlatformModule::Get();
	if (!Desktop || Generator->Files.IsEmpty()) return;
	const bool bZip = Role.IsEmpty();
	const FString Source = Generator->Files.FindRef(Role);
	const FString Ext = bZip ? TEXT("zip") : FPaths::GetExtension(Source);
	const FString Filter = bZip ? TEXT("ZIP archive|*.zip") : TEXT("Image|*.") + Ext;
	const FString DefaultName = bZip ? TEXT("material-maps.zip") : TEXT("material-") + Role + TEXT(".") + Ext;
	TArray<FString> Files;
	if (!Desktop->SaveFileDialog(FSlateApplication::Get().FindBestParentWindowHandleForDialogs(AsShared()),
		TEXT("Export material"), FPaths::ProjectDir(), DefaultName, Filter, EFileDialogFlags::None, Files) || Files.IsEmpty()) return;
	const FString Target = FPaths::SetExtension(Files[0],Ext);
	bool bSuccess = false;
	if (bZip)
	{
		// Read the entire set before opening the destination, so a missing source cannot leave a partial archive.
		TMap<FString,TArray<uint8>> Contents;
		for (const auto& Map : Roles())
		{
			const FString* File = Generator->Files.Find(Map.Name);
			if (!File) continue;
			if (!FFileHelper::LoadFileToArray(Contents.Add(TEXT("material-") + Map.Name + TEXT(".") + FPaths::GetExtension(*File)), **File))
			{
				SetStatus(LOCTEXT("ReadError","Could not read all the material files."),true);
				return;
			}
		}
		if (IFileHandle* Handle = FPlatformFileManager::Get().GetPlatformFile().OpenWrite(*Target))
		{
			FZipArchiveWriter Archive(Handle);
			for (const auto& Pair : Contents) Archive.AddFile(Pair.Key,Pair.Value,FDateTime::Now());
			bSuccess = true;
		}
	}
	else if (!Source.IsEmpty()) bSuccess = IFileManager::Get().Copy(*Target,*Source) == COPY_OK;
	SetStatus(FText::FromString((bSuccess ? TEXT("Exported ") : TEXT("Could not export ")) + Target),!bSuccess);
}

#undef LOCTEXT_NAMESPACE
