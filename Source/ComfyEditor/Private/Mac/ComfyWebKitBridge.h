// Copyright Comfy Org. All Rights Reserved.
#pragma once

#include "CoreMinimal.h"

#if PLATFORM_MAC && !WITH_CEF3 && defined(__OBJC__)
@class NSString, NSURL, WKScriptMessage, WKWebView;
class UComfyGraphBridge;

namespace ComfyWebKitBridge
{
	NSString* Script();
	bool MatchesOrigin(NSURL* Initial, NSURL* Current);

	/** Validate on the main thread. The returned call owns its arguments and runs on the game thread. */
	TFunction<void(UComfyGraphBridge&)> Parse(WKScriptMessage* Message, WKWebView* View, NSURL* Initial, bool bCloud);
}
#endif
