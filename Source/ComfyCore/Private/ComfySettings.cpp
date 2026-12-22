// Copyright Comfy Org. All Rights Reserved.

#include "ComfySettings.h"

UComfySettings::UComfySettings()
{
	FComfyBackendProfile Desktop;
	Desktop.Name = TEXT("Desktop");
	Desktop.Kind = EComfyBackendKind::Local;
	Desktop.BaseUrl = TEXT("http://127.0.0.1:8188");
	Desktop.LocalProtocol = EComfyLocalProtocol::Native;
	Backends.Add(Desktop);

	FComfyBackendProfile Cloud;
	Cloud.Name = TEXT("Comfy Cloud");
	Cloud.Kind = EComfyBackendKind::Cloud;
	Cloud.BaseUrl = TEXT("https://cloud.comfy.org");
	Backends.Add(Cloud);

	FComfyBackendProfile Router;
	Router.Name = TEXT("Comfy Router");
	Router.Kind = EComfyBackendKind::Router;
	Router.BaseUrl = TEXT("https://api.comfy.org");
	Backends.Add(Router);

	DefaultBackend = Desktop.Name;
}

const FComfyBackendProfile* UComfySettings::FindBackend(FName Name) const
{
	if (Name.IsNone()) return nullptr;
	const FComfyBackendProfile* Match = nullptr;
	for (const auto& Profile : Backends)
	{
		if (Profile.Name != Name) continue;
		// FName matching ignores case. Never silently choose one payer over another.
		if (Match) return nullptr;
		Match = &Profile;
	}
	return Match;
}
