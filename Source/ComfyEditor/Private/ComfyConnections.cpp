// Copyright Comfy Org. All Rights Reserved.

#include "ComfyConnections.h"

#define LOCTEXT_NAMESPACE "ComfyConnections"

FComfyConnectionInfo FComfyConnectionInfo::Describe(const FComfyBackendProfile& Profile, const FComfyBackendStatus& Report,
	bool bChecked, bool bChecking, bool bCanUsePage, bool bSignedIn, EComfySavedApiKeyState Saved)
{
	const bool bNoKey = Report.KeySource == EComfyApiKeySource::None;
	const bool bViaPage = bCanUsePage && (bNoKey || Report.bApiKeyRefused);
	const bool bLocal = Profile.Kind == EComfyBackendKind::Local;
	const bool bUnavailable = Saved == EComfySavedApiKeyState::Unavailable || Saved == EComfySavedApiKeyState::LegacyPending;
	FText Source;
	switch (Report.KeySource)
	{
	case EComfyApiKeySource::Environment: Source = LOCTEXT("Env", "Environment key"); break;
	case EComfyApiKeySource::Session: Source = LOCTEXT("Session", "Session key"); break;
	case EComfyApiKeySource::EditorPreferences: Source = LOCTEXT("Saved", "Saved project key"); break;
	default:
		Source = bLocal ? LOCTEXT("Local", "No key in use")
			: bUnavailable ? LOCTEXT("Unavailable", "Saved key unavailable") : LOCTEXT("None", "No key");
		break;
	}
	if (bViaPage && bSignedIn)
	{
		Source = Report.bApiKeyRefused ? FText::Format(LOCTEXT("Fallback", "Cloud sign-in · {0} refused"), Source)
			: bUnavailable ? LOCTEXT("NoVault", "Cloud sign-in · saved key unavailable") : LOCTEXT("Browser", "Cloud sign-in");
	}
	if (bChecking) return { EState::Checking, LOCTEXT("Checking", "Checking…"), Source };
	if (Report.bApiKeyRefused && !(bViaPage && bSignedIn)) return { EState::Failed, LOCTEXT("Refused", "Key refused"), Source };
	if (bViaPage && !bSignedIn) return { EState::Action, LOCTEXT("SignIn", "Sign in"), Source };
	if (bNoKey && !bLocal && !bViaPage) return { EState::Action, LOCTEXT("Needed", "Key required"), Source };
	if (!bChecked) return { EState::Unknown, LOCTEXT("Unknown", "Not checked"), Source };
	if (!Report.bReachable) return { EState::Failed, LOCTEXT("Failed", "Not connected"), Source };
	return { EState::Ready, LOCTEXT("Ready", "Connected"), Source };
}

#undef LOCTEXT_NAMESPACE
