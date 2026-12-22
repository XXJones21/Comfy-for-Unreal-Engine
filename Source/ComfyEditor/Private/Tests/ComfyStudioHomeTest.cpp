// Copyright Comfy Org. All Rights Reserved.

#include "SComfyRunView.h"

#if WITH_DEV_AUTOMATION_TESTS && !UE_BUILD_SHIPPING

#include "ComfyEditorLibrary.h"
#include "ComfySubsystem.h"
#include "Misc/ScopeExit.h"
#include "ComfyWorkflow.h"
#include "Misc/AutomationTest.h"
#include "Widgets/Input/SButton.h"
#include "Widgets/Input/SSearchBox.h"
#include "Widgets/Text/STextBlock.h"

namespace ComfyHomeTest
{
	// Use only the active switcher slot, just as a user sees it.
	static TSharedPtr<SWidget> Find(const TSharedRef<SWidget>& Widget, FName Kind, const FText& Label = FText::GetEmpty(), bool bVisibleOnly = false)
	{
		if (bVisibleOnly && !Widget->GetVisibility().IsVisible()) return {};
		if (Widget->GetType() == Kind)
		{
			if (Label.IsEmpty()) return Widget;
			if (Kind == TEXT("STextBlock"))
			{
				if (StaticCastSharedRef<STextBlock>(Widget)->GetText().EqualTo(Label)) return Widget;
			}
			else if (Find(Widget, TEXT("STextBlock"), Label, bVisibleOnly)) return Widget;
		}
		FChildren* Children = Widget->GetChildren();
		for (int32 Index = 0; Children && Index < Children->Num(); ++Index)
		{
			if (TSharedPtr<SWidget> Result = Find(Children->GetChildAt(Index), Kind, Label, bVisibleOnly)) return Result;
		}
		return {};
	}
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FComfyStudioRouterTatamiTest, "Comfy.Editor.Home.RouterTatami",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FComfyStudioRouterTatamiTest::RunTest(const FString& Parameters)
{
	using namespace ComfyHomeTest;
	auto* Comfy = UComfySubsystem::Get();
	if (!Comfy) return false;
	const FName Original = Comfy->GetActiveBackend();
	ON_SCOPE_EXIT { Comfy->SetActiveBackend(Original, false); };
	FName Router, Desktop;
	for (const FName Backend : Comfy->GetBackendNames())
	{
		FComfyBackendProfile Profile;
		if (!Comfy->GetBackendProfile(Backend, Profile)) continue;
		if (Profile.Kind == EComfyBackendKind::Router) Router = Backend;
		if (Profile.Kind == EComfyBackendKind::Local) Desktop = Backend;
	}
	if (Router.IsNone() || Desktop.IsNone()) { AddWarning(TEXT("No Router or local fixture profile.")); return true; }
	Comfy->SetActiveBackend(Desktop, false);
	const TSharedRef<SComfyRunView> View = SNew(SComfyRunView);
	const auto Visible = [&View](const TCHAR* Name) {
		return Find(View, TEXT("STextBlock"), FText::FromString(Name), true).IsValid();
	};
	for (const bool bText : {true, false})
	{
		const auto Button = Find(View, TEXT("SButton"), FText::FromString(bText ? TEXT("Text to Material") : TEXT("Image to Material")));
		if (!TestTrue(TEXT("Tatami card"), Button.IsValid())) return false;
		StaticCastSharedPtr<SButton>(Button)->SimulateClick();
		Comfy->SetActiveBackend(Router, false);
		View->SlatePrepass(1.f);
		TestTrue(TEXT("Generator stays open"), View->IsTextureGenerator());
		TestFalse(TEXT("Router fixes the material maps"), Visible(TEXT("Base color")) || Visible(TEXT("Seamless")));
		TestFalse(TEXT("Router fixes the model and size"), Visible(TEXT("Model")) || Visible(TEXT("Resolution")));
		TestEqual(TEXT("Seed only applies to text"), Visible(TEXT("Seed")), bText);
		TestTrue(TEXT("Clear credit notice"), Visible(TEXT("Uses credits")));
		Comfy->SetActiveBackend(Desktop, false);
		View->SlatePrepass(1.f);
		TestTrue(TEXT("Workflow options return"), Visible(TEXT("Seamless")) && Visible(TEXT("Base color")));
		const auto Back = Find(View, TEXT("SButton"), FText::FromString(TEXT("All apps")));
		if (!Back) return false;
		StaticCastSharedPtr<SButton>(Back)->SimulateClick();
	}
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FComfyStudioHomeTest, "Comfy.Editor.Home.Navigation",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FComfyStudioHomeTest::RunTest(const FString& Parameters)
{
	using namespace ComfyHomeTest;
	bool bGraph = false;
	FString SelectedTemplate;
	const TSharedRef<SComfyRunView> View = SNew(SComfyRunView)
		.OnOpenTemplate_Lambda([&SelectedTemplate](const FString& Id) { SelectedTemplate = Id; })
		.OnShowGraph_Lambda([&bGraph]() { bGraph = true; });
	const UComfyWorkflow* Example = UComfyEditorLibrary::FindWorkflow(TEXT("texture_seamless"));
	if (!TestNotNull(TEXT("Starter workflow"), Example)) return false;
	const FText Name = FText::FromString(Example->GetDisplayNameString());
	const auto Click = [this, &View](const FText& Label)
	{
		const TSharedPtr<SWidget> Button = Find(View, TEXT("SButton"), Label);
		if (!TestTrue(FString(TEXT("Action exists: ")) + Label.ToString(), Button.IsValid())) return false;
		StaticCastSharedPtr<SButton>(Button)->SimulateClick();
		return true;
	};

	const TSharedPtr<SSearchBox> Search = StaticCastSharedPtr<SSearchBox>(Find(View, TEXT("SSearchBox")));
	if (!TestTrue(TEXT("Home search"), Search.IsValid())) return false;
	const FText FromImage = NSLOCTEXT("ComfyHome", "ImageToMaterial", "Image to Material");
	const FText FromText = NSLOCTEXT("ComfyHome", "TextToMaterial", "Text to Material");
	for (const bool bText : { false, true })
	{
		const FText Card = bText ? FromText : FromImage;
		const FString Id = bText ? TEXT("image_tatami_t2mat") : TEXT("image_tatami_i2mat");
		Search->SetText(Card);
		TestFalse(TEXT("Search filters the other Tatami card"), Find(View, TEXT("SButton"), bText ? FromImage : FromText).IsValid());
		if (!Click(NSLOCTEXT("ComfyHome", "OpenGraph", "Open in Graph"))) return false;
		TestEqual(TEXT("Graph action opens the original template"), SelectedTemplate, Id);
		TestTrue(TEXT("Graph action keeps the Run view on Home"), View->IsHome());
		if (!Click(Card)) return false;
		const UComfyWorkflow* Selected = View->GetSelectedWorkflow();
		if (!TestNotNull(TEXT("Tatami form selected"), Selected)) return false;
		TestFalse(TEXT("Native form visible"), View->IsHome());
		TestEqual(TEXT("Native template"), Selected->GetDisplayNameString(), Card.ToString());
		TestTrue(TEXT("Template retains the original Graph layout"), !Selected->UiGraphJson.IsEmpty());
		TestTrue(TEXT("Texture Generator shown"), View->IsTextureGenerator());
		for (const TCHAR* Field : { TEXT("Texture Generator"), TEXT("Seamless"), TEXT("Base color"), TEXT("Normal"), TEXT("Height"),
			TEXT("Roughness"), TEXT("Ambient occlusion"), TEXT("Make material"), TEXT("Examples") })
			TestTrue(Field, Find(View, TEXT("STextBlock"), FText::FromString(Field)).IsValid());
		TestEqual(TEXT("Prompt only shown for text"), Find(View, TEXT("SMultiLineEditableTextBox")).IsValid(), bText);
		TestEqual(TEXT("Drop target only for image"), Find(View, TEXT("SDropTarget")).IsValid(), !bText);
		if (!Click(FText::FromString(bText ? TEXT("Image") : TEXT("Text")))) return false;
		TestTrue(TEXT("Switching source changes the template"), View->GetSelectedWorkflow() != Selected);
		TestTrue(TEXT("Source switch stays in generator"), View->IsTextureGenerator());
		if (!Click(FText::FromString(TEXT("All apps")))) return false;
	}
	Search->SetText(FText::FromString(TEXT("____nonexistent____")));
	TestFalse(TEXT("Search hides non-matches"), Find(View, TEXT("SButton"), Name).IsValid());
	Search->SetText(Name);
	if (!Click(Name)) return false;
	TestTrue(TEXT("Card opens the chosen workflow"), View->GetSelectedWorkflow() == Example);
	if (!Click(NSLOCTEXT("ComfyRunView", "BackHome", "Back to home"))) return false;
	TestTrue(TEXT("Home clears search"), Search->GetText().IsEmpty());
	if (!Click(NSLOCTEXT("ComfyHome", "Recents", "Recents"))) return false;
	// A real project can have a result with the same title as a starter.
	TestFalse(TEXT("Recents omits template cards"), Find(View, TEXT("SButton"), NSLOCTEXT("ComfyHome", "OpenGraph", "Open in Graph")).IsValid());
	if (!Click(NSLOCTEXT("ComfyHome", "Templates", "Templates"))) return false;
	TestTrue(TEXT("Templates includes Tatami"), Find(View, TEXT("SButton"), FromImage).IsValid());
	TestTrue(TEXT("Templates retains the original starters"), Find(View, TEXT("SButton"), Name).IsValid());
	if (!Click(NSLOCTEXT("ComfyHome", "Create", "Create"))) return false;
	TestTrue(TEXT("Create opens Graph without running a job"), bGraph);
	return true;
}

#endif
