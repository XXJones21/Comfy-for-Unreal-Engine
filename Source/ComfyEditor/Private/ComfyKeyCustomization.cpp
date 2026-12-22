// Copyright Comfy Org. All Rights Reserved.
#include "ComfyKeyCustomization.h"
#include "ComfySettings.h"
#include "ComfySubsystem.h"
#include "DetailCategoryBuilder.h"
#include "DetailLayoutBuilder.h"
#include "DetailWidgetRow.h"
#include "Widgets/Input/SButton.h"
#include "Widgets/Input/SEditableTextBox.h"
#include "Widgets/SBoxPanel.h"
#include "Widgets/Text/STextBlock.h"
#if WITH_DEV_AUTOMATION_TESTS
#include "Misc/AutomationTest.h"
#endif

#define LOCTEXT_NAMESPACE "ComfyKey"

namespace ComfyKeyCustomization
{
	// A write-only input. Never put a saved key in a Slate value, tooltip or property handle.
	class SKeyEntry final : public SCompoundWidget
	{
	public:
		SLATE_BEGIN_ARGS(SKeyEntry) {}
		SLATE_END_ARGS()

		void Construct(const FArguments&)
		{
			ChildSlot
			[
				SNew(SVerticalBox)
				+ SVerticalBox::Slot().AutoHeight()
				[
					SNew(SHorizontalBox)
					+ SHorizontalBox::Slot().FillWidth(1.f)
					[
						SAssignNew(Input, SEditableTextBox)
						.IsPassword(true)
						.HintText_Lambda([]()
						{
							return UComfyUserSettings::GetSavedApiKeyState() == EComfySavedApiKeyState::Saved
								? LOCTEXT("Replace", "Enter a replacement key") : LOCTEXT("Enter", "Enter a Comfy API key");
						})
						.OnTextChanged_Lambda([this](const FText&) { Error = FText::GetEmpty(); })
						.OnTextCommitted_Lambda([this](const FText&, ETextCommit::Type Reason)
						{
							if (Reason == ETextCommit::OnEnter && CanSave()) Save();
						})
					]
					+ SHorizontalBox::Slot().AutoWidth().Padding(5, 0, 0, 0)
					[
						SNew(SButton).Text(LOCTEXT("Save", "Save"))
						.IsEnabled(this, &SKeyEntry::CanSave)
						.OnClicked(this, &SKeyEntry::Save)
					]
					+ SHorizontalBox::Slot().AutoWidth().Padding(5, 0, 0, 0)
					[
						SNew(SButton).Text(LOCTEXT("Remove", "Remove"))
						.IsEnabled_Lambda([]()
						{
							const EComfySavedApiKeyState State = UComfyUserSettings::GetSavedApiKeyState();
							return State == EComfySavedApiKeyState::Saved || State == EComfySavedApiKeyState::LegacyPending;
						})
						.OnClicked(this, &SKeyEntry::Remove)
					]
				]
				+ SVerticalBox::Slot().AutoHeight().Padding(0, 4, 0, 0)
				[
					SNew(STextBlock).AutoWrapText(true).Text(this, &SKeyEntry::GetStatus)
				]
			];
		}

	private:
#if WITH_DEV_AUTOMATION_TESTS
		friend class FComfyMaskedKeyTest;
#endif
		TSharedPtr<SEditableTextBox> Input;
		FText Error;

		bool CanSave() const { return Input.IsValid() && !Input->GetText().IsEmptyOrWhitespace(); }

		FText GetStatus() const
		{
			if (!Error.IsEmpty()) return Error;
			switch (UComfyUserSettings::GetSavedApiKeyState())
			{
			case EComfySavedApiKeyState::Saved:
				return LOCTEXT("Saved", "Saved for you on this project. Environment and session keys take priority.");
			case EComfySavedApiKeyState::Unavailable:
				return LOCTEXT("Unavailable", "Secure storage is unavailable. Check access to your OS credential store.");
			case EComfySavedApiKeyState::LegacyPending:
				return LOCTEXT("Legacy", "An old key remains in your preferences file. Check write access, then save or remove it.");
			default:
				return LOCTEXT("Empty", "Click Save or press Enter. Only your OS account on this project uses this key.");
			}
		}

		FReply Changed()
		{
			Input->SetText(FText::GetEmpty());
			Error = FText::GetEmpty();
			if (UComfySubsystem* Comfy = UComfySubsystem::Get())
			{
				Comfy->ProbeBackend(Comfy->GetActiveBackend(), FComfyBackendStatusDelegate());
			}
			return FReply::Handled();
		}

		FReply Save()
		{
			if (UComfyUserSettings::SaveApiKey(Input->GetText().ToString())) return Changed();
			Error = LOCTEXT("SaveFailed", "Could not verify the saved key. Check the value and access to your OS credential store.");
			return FReply::Handled();
		}

		FReply Remove()
		{
			if (UComfyUserSettings::ClearSavedApiKey()) return Changed();
			Error = LOCTEXT("RemoveFailed", "Could not remove the key. Check access to your preferences file and OS credential store.");
			return FReply::Handled();
		}
	};

#if WITH_DEV_AUTOMATION_TESTS
	IMPLEMENT_SIMPLE_AUTOMATION_TEST(FComfyMaskedKeyTest, "Comfy.Editor.Settings.MaskedKey",
		EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

	bool FComfyMaskedKeyTest::RunTest(const FString& Parameters)
	{
		const TSharedRef<SKeyEntry> Entry = SNew(SKeyEntry);
		TestTrue(TEXT("Saved keys are never prefilled"), Entry->Input->GetText().IsEmpty() && !Entry->CanSave());
		TestTrue(TEXT("Input starts masked"), Entry->Input->IsPassword());
		Entry->Input->SetText(INVTEXT("masked-fixture"));
		TestTrue(TEXT("Replacement stays masked"), Entry->Input->IsPassword() && Entry->CanSave());
		TestFalse(TEXT("Status never shows the replacement"), Entry->GetStatus().ToString().Contains(TEXT("masked-fixture")));
		return true;
	}
#endif
}

TSharedRef<IDetailCustomization> FComfyKeyCustomization::MakeInstance()
{
	return MakeShared<FComfyKeyCustomization>();
}

void FComfyKeyCustomization::CustomizeDetails(IDetailLayoutBuilder& Builder)
{
	Builder.EditCategory("Comfy", FText::GetEmpty(), ECategoryPriority::Important)
		.AddCustomRow(LOCTEXT("Filter", "Comfy API Key Cloud Router"))
		.NameContent()[SNew(STextBlock).Text(LOCTEXT("Key", "API Key")).Font(IDetailLayoutBuilder::GetDetailFont())]
		.ValueContent().MinDesiredWidth(340.f)
		[SNew(ComfyKeyCustomization::SKeyEntry)];
}

#undef LOCTEXT_NAMESPACE
