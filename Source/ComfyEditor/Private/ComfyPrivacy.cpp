// Copyright Comfy Org. All Rights Reserved.

#include "ComfyPrivacy.h"
#include "ComfyJob.h"
#include "Misc/Paths.h"

#define LOCTEXT_NAMESPACE "ComfyPrivacy"

FText ComfyPrivacy::Backend(FName Name)
{
	if (!Enabled()) return FText::FromName(Name);
	const auto* Settings = GetDefault<UComfySettings>();
	const auto* Profile = Settings->FindBackend(Name);
	if (!Profile) return LOCTEXT("Profile", "Backend");
	FText Label;
	switch (Profile->Kind)
	{
	case EComfyBackendKind::Cloud: Label = LOCTEXT("Cloud", "Comfy Cloud"); break;
	case EComfyBackendKind::Router: Label = LOCTEXT("Router", "Comfy Router"); break;
	case EComfyBackendKind::Deployment: Label = LOCTEXT("Deployment", "Deployment"); break;
	default: Label = LOCTEXT("Local", "Desktop / Local"); break;
	}
	int32 Number = 0;
	for (const auto& Candidate : Settings->Backends)
	{
		if (Candidate.Kind == Profile->Kind) ++Number;
		if (Candidate.Name == Name) break;
	}
	return Number <= 1 ? Label : FText::Format(LOCTEXT("Numbered", "{0} {1}"), Label, FText::AsNumber(Number));
}

FText ComfyPrivacy::ModelFile(const FString& Value)
{
	if (!Enabled()) return FText::FromString(Value);
	if (Value.Contains(TEXT("://")) || Value.Contains(TEXT("?")) || Value.Contains(TEXT("#")))
		return LOCTEXT("PrivateModel", "Model link hidden");
	return FText::FromString(FPaths::GetCleanFilename(Value));
}

FText ComfyPrivacy::Status(const FText& Text, bool bError)
{
	if (Text.IsEmpty() || !Enabled()) return Text;
	return bError ? LOCTEXT("Error", "Action failed. Streamer Mode hides the details.")
		: LOCTEXT("Details", "Streamer Mode hides the details.");
}

FText ComfyPrivacy::RunTooltip(const UComfyJob* Job)
{
	if (!Job) return FText::GetEmpty();
	if (Enabled()) return LOCTEXT("PrivateHistory", "Streamer Mode hides saved prompts, files and run details.");
	FString Tooltip = Job->Title;
	for (const auto& Pair : Job->Inputs)
	{
		if (!Pair.Value.IsEmpty())
		{
			Tooltip += FString::Printf(TEXT("\n%s: %s"), *FName::NameToDisplayString(Pair.Key, false),
				*(Pair.Value.Len() > 80 ? Pair.Value.Left(77) + TEXT("...") : Pair.Value));
		}
	}
	if (!Job->ErrorMessage.IsEmpty()) Tooltip += TEXT("\n\n") + Job->ErrorMessage;
	return FText::FromString(Tooltip);
}

#undef LOCTEXT_NAMESPACE
