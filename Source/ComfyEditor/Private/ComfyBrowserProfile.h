// Copyright Comfy Org. All Rights Reserved.

#pragma once

#include "CoreMinimal.h"
#include "IWebBrowserSingleton.h"

namespace ComfyBrowserProfile
{
	/** An unset context selects UE's own project browser profile. Local graphs always get a private context. */
	TOptional<FBrowserContextSettings> Make(const FString& CachePath, const FString& Project, bool bCloud);
	TOptional<FBrowserContextSettings> ForProject(IWebBrowserSingleton& Browser, bool bCloud);
#if PLATFORM_WINDOWS
	/** Request a disk write from UE's CEF cookie store without reading or changing any cookies. */
	bool FlushCloud();
#endif
}
