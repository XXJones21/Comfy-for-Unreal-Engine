// Copyright Comfy Org. All Rights Reserved.

#if WITH_DEV_AUTOMATION_TESTS && !UE_BUILD_SHIPPING

#include "ComfyConnections.h"
#include "ComfyJob.h"
#include "ComfyPrivacy.h"
#include "Misc/AutomationTest.h"

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FComfyStreamerModeTest, "Comfy.Editor.Privacy.StreamerMode",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FComfyStreamerModeTest::RunTest(const FString& Parameters)
{
	auto* Settings = GetMutableDefault<UComfyUserSettings>();
	TGuardValue<bool> Restore(Settings->bStreamerMode, false);
	auto* Job = NewObject<UComfyJob>();
	Job->Title = TEXT("sensitive run");
	Job->Inputs.Add(TEXT("prompt"), TEXT("sensitive prompt"));
	Job->Inputs.Add(TEXT("image"), TEXT("/sensitive/folder/image.png"));
	Job->ErrorMessage = TEXT("https://sensitive.invalid/path?token=fixture");
	const FText Identity = FText::FromString(TEXT("sensitive@example.invalid"));
	const FText Generic = FText::FromString(TEXT("Cloud account"));
	TestTrue(TEXT("Unmasked labels remain available"), ComfyPrivacy::Mask(Identity, Generic).EqualTo(Identity));
	TestTrue(TEXT("Normal history can be inspected"), ComfyPrivacy::RunTooltip(Job).ToString().Contains(TEXT("sensitive prompt")));
	Settings->bStreamerMode = true;
	TestTrue(TEXT("Private account uses replacement"), ComfyPrivacy::Mask(Identity, Generic).EqualTo(Generic));
	TestFalse(TEXT("Private history hides prompts, paths and errors"),
		ComfyPrivacy::RunTooltip(Job).ToString().Contains(TEXT("sensitive")));
	TestFalse(TEXT("Server diagnostic not rendered"), ComfyPrivacy::Status(FText::FromString(Job->ErrorMessage), true).ToString().Contains(TEXT("sensitive")));
	TestFalse(TEXT("Path in success message not rendered"), ComfyPrivacy::Status(FText::FromString(Job->Inputs[TEXT("image")]), false).ToString().Contains(TEXT("sensitive")));
	TestTrue(TEXT("No spurious status message"), ComfyPrivacy::Status(FText::GetEmpty(), false).IsEmpty());
	TestFalse(TEXT("An unknown profile name is kept private"), ComfyPrivacy::Backend(TEXT("sensitive profile")).ToString().Contains(TEXT("sensitive")));
	TestEqual(TEXT("Model folders are hidden"), ComfyPrivacy::ModelFile(TEXT("/sensitive/model.safetensors")).ToString(), FString(TEXT("model.safetensors")));
	TestFalse(TEXT("Remote model links are hidden"), ComfyPrivacy::ModelFile(Job->ErrorMessage).ToString().Contains(TEXT("sensitive")));
	TestTrue(TEXT("Privacy does not destroy stored history"), Job->Inputs[TEXT("prompt")] == TEXT("sensitive prompt"));
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FComfyConnectionInfoTest, "Comfy.Editor.Privacy.Connections",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FComfyConnectionInfoTest::RunTest(const FString& Parameters)
{
	using EState = FComfyConnectionInfo::EState;
	using EKey = EComfySavedApiKeyState;
	FComfyBackendProfile Profile;
	FComfyBackendStatus Report;
	Profile.Name = TEXT("sensitive profile");
	Report.KeySourceName = TEXT("sensitive variable");
	Report.Summary = Report.Url = Report.Detail = TEXT("sensitive diagnostic");
	TestTrue(TEXT("Never-checked local profiles are not marked down"),
		FComfyConnectionInfo::Describe(Profile, Report, false, false, false, false, EKey::Empty).State == EState::Unknown);
	TestTrue(TEXT("Explicit probe is pending"),
		FComfyConnectionInfo::Describe(Profile, Report, false, true, false, false, EKey::Empty).State == EState::Checking);
	Profile.Kind = EComfyBackendKind::Router;
	const auto Router = FComfyConnectionInfo::Describe(Profile, Report, false, false, false, true, EKey::Empty);
	TestTrue(TEXT("Cloud login alone cannot authorize Router"), Router.State == EState::Action);
	const auto Locked = FComfyConnectionInfo::Describe(Profile, Report, false, false, false, true, EKey::Unavailable);
	TestFalse(TEXT("Unavailable store is distinct from a missing key"), Locked.Credential.EqualTo(Router.Credential));
	Report.KeySource = EComfyApiKeySource::Environment;
	Report.bApiKeyRefused = true;
	const auto Refused = FComfyConnectionInfo::Describe(Profile, Report, true, false, false, true, EKey::Saved);
	TestTrue(TEXT("Refused Router key is visible"), Refused.State == EState::Failed);
	Profile.Kind = EComfyBackendKind::Cloud;
	Report.bReachable = true;
	const auto Browser = FComfyConnectionInfo::Describe(Profile, Report, true, false, true, true, EKey::Saved);
	TestTrue(TEXT("Key refusal with confirmed browser fallback"), Browser.State == EState::Ready && !Browser.Credential.EqualTo(Refused.Credential));
	TestFalse(TEXT("Public indicators omit names, diagnostic payloads and variable names"),
		(Browser.Credential.ToString() + Browser.Status.ToString() + Refused.Credential.ToString()).Contains(TEXT("sensitive")));
	return true;
}

#endif
