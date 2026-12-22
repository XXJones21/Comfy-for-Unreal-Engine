// Copyright Comfy Org. All Rights Reserved.
#include "ComfyWebKitBridge.h"

#if PLATFORM_MAC && !WITH_CEF3
#include "ComfyGraphBridge.h"
#include "Apple/PreAppleSystemHeaders.h"
#include "Mac/MacSystemIncludes.h"
#import <WebKit/WKFrameInfo.h>
#import <WebKit/WKScriptMessage.h>
#include "Apple/PostAppleSystemHeaders.h"

namespace ComfyWebKitBridge
{
	NSString* Script()
	{
		// Leave page diagnostics in the page. Arbitrary script messages must not enter the editor log.
		return @"(() => {"
			"if (window !== top || !['http:', 'https:'].includes(location.protocol)) return;"
			"const channel = window.webkit.messageHandlers.comfyunreal;"
			"const bridge = { log() {} };"
			"for (const method of ['receivegraph','reporterror','reportaccount','reply','browserlogin'])"
			"  bridge[method] = (...args) => channel.postMessage([method, ...args]);"
			"(window.ue || (window.ue = {})).comfyunreal = Object.freeze(bridge);"
			"})();";
	}

	static NSString* HostName(NSString* Host)
	{
		// NSURL and WebKit may disagree about brackets around an IPv6 literal.
		if ([Host hasPrefix:@"["] && [Host hasSuffix:@"]"]) Host = [Host substringWithRange:NSMakeRange(1, Host.length - 2)];
		return Host.lowercaseString;
	}

	static bool MatchesComponents(NSURL* Initial, NSString* Scheme, NSString* Host, NSNumber* Port)
	{
		NSString* Expected = Initial.scheme.lowercaseString;
		const NSInteger Default = [Expected isEqualToString:@"https"] ? 443 : [Expected isEqualToString:@"http"] ? 80 : 0;
		const NSInteger Required = Initial.port ? Initial.port.integerValue : Default;
		return Default && !Initial.user && !Initial.password && [Expected isEqualToString:Scheme.lowercaseString]
			&& Host.length && [HostName(Initial.host) isEqualToString:HostName(Host)]
			&& Required > 0 && Required <= 65535 && Required == (Port ? Port.integerValue : Default);
	}

	bool MatchesOrigin(NSURL* Initial, NSURL* Current)
	{
		return !Current.user && !Current.password && MatchesComponents(Initial, Current.scheme, Current.host, Current.port);
	}

	TFunction<void(UComfyGraphBridge&)> Parse(WKScriptMessage* Message, WKWebView* View, NSURL* Initial, bool bCloud)
	{
		WKFrameInfo* Frame = Message.frameInfo;
		WKSecurityOrigin* Origin = Frame.securityOrigin;
		if (!View || Message.webView != View || !Frame.mainFrame || ![Message.name isEqualToString:@"comfyunreal"]
			|| !MatchesOrigin(Initial, View.URL) || !MatchesOrigin(Initial, Frame.request.URL)
			|| !MatchesComponents(Initial, Origin.protocol, Origin.host, Origin.port ? @(Origin.port) : nil)) return {};

		NSArray* Body = Message.body;
		if (![Body isKindOfClass:NSArray.class] || Body.count < 2 || Body.count > 5) return {};
		NSString* Method = Body[0];
		if (![Method isKindOfClass:NSString.class]) return {};
		const bool bReply = [Method isEqualToString:@"reply"];
		for (NSUInteger Index = 1; Index < Body.count; ++Index)
		{
			id Value = Body[Index];
			if (bReply && Index == 2)
			{
				if (![Value isKindOfClass:NSNumber.class] || CFGetTypeID((__bridge CFTypeRef)Value) != CFBooleanGetTypeID()) return {};
			}
			else if (![Value isKindOfClass:NSString.class]) return {};
		}

		auto Text = [Body](NSUInteger Index) { return FString((NSString*)Body[Index]); };
		if (bReply && Body.count == 5)
		{
			return [Id = Text(1), bOK = bool([Body[2] boolValue]), Result = Text(3), Error = Text(4)](UComfyGraphBridge& Bridge)
			{
				Bridge.Reply(Id, bOK, Result, Error);
			};
		}
		if ([Method isEqualToString:@"receivegraph"] && Body.count == 4)
		{
			return [Workflow = Text(1), Api = Text(2), Name = Text(3)](UComfyGraphBridge& Bridge)
			{
				Bridge.ReceiveGraph(Workflow, Api, Name);
			};
		}
		if ([Method isEqualToString:@"reporterror"] && Body.count == 2)
		{
			return [Error = Text(1)](UComfyGraphBridge& Bridge) { Bridge.ReportError(Error); };
		}
		if (!bCloud || !MatchesOrigin([NSURL URLWithString:@"https://cloud.comfy.org/"], Initial)) return {};
		if ([Method isEqualToString:@"reportaccount"] && Body.count == 2)
		{
			return [Account = Text(1)](UComfyGraphBridge& Bridge) { Bridge.ReportAccount(Account); };
		}
		if ([Method isEqualToString:@"browserlogin"] && Body.count == 4)
		{
			return [Page = Text(1), Phase = Text(2), Code = Text(3)](UComfyGraphBridge& Bridge)
			{
				Bridge.BrowserLogin(Page, Phase, Code);
			};
		}
		return {};
	}
}
#endif
