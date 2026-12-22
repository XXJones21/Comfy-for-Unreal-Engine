// Copyright Comfy Org. All Rights Reserved.
#include "SComfyMacBrowser.h"

#if PLATFORM_MAC && !WITH_CEF3
#include "ComfyGraphBridge.h"
#include "ComfyPrivacy.h"
#include "Async/Async.h"
#include "Framework/Application/SlateApplication.h"
#include "Mac/CocoaThread.h"
#include "Mac/MacApplication.h"
#include "Misc/Paths.h"
#include "Rendering/DrawElements.h"
#include "Widgets/SWindow.h"
#include "Apple/PreAppleSystemHeaders.h"
#import <WebKit/WebKit.h>
#include "Apple/PostAppleSystemHeaders.h"
#include "ComfyWebKitBridge.h"

@class ComfyWebDelegate;

// Only the game thread accesses the callbacks and UObject. WebKit owns its UI on
// Cocoa's main thread. Queued callbacks expire with the Slate widget.
struct FComfyMacPage
{
	ComfyWebDelegate* Delegate = nil;
	TWeakObjectPtr<UComfyGraphBridge> Bridge;
	FSimpleDelegate Started, Completed, Failed;
	FString Url;
};

@interface ComfyWebDelegate : NSObject <WKNavigationDelegate, WKScriptMessageHandler>
{
@public
	TWeakPtr<FComfyMacPage> Page;
	WKWebView* View;
	NSURL* Initial;
	bool Cloud;
}
@end

@implementation ComfyWebDelegate
- (void)webView:(WKWebView*)webView decidePolicyForNavigationAction:(WKNavigationAction*)action
	decisionHandler:(void (^)(WKNavigationActionPolicy))decide
{
	// The embedded page may contain third-party frames, but never move the main
	// frame (or its bridge) off the configured backend. Logins use the system browser.
	const bool Allowed = action.targetFrame && (!action.targetFrame.mainFrame ||
		ComfyWebKitBridge::MatchesOrigin(Initial, action.request.URL));
	decide(Allowed ? WKNavigationActionPolicyAllow : WKNavigationActionPolicyCancel);
}

- (void)webView:(WKWebView*)webView decidePolicyForNavigationResponse:(WKNavigationResponse*)response
	decisionHandler:(void (^)(WKNavigationResponsePolicy))decide
{
	// Validate the final URL after redirects, before committing a new document.
	const bool Allowed = !response.forMainFrame || ComfyWebKitBridge::MatchesOrigin(Initial, response.response.URL);
	decide(Allowed ? WKNavigationResponsePolicyAllow : WKNavigationResponsePolicyCancel);
	if (!Allowed) [self loadFailed];
}

- (void)webView:(WKWebView*)webView didStartProvisionalNavigation:(WKNavigation*)navigation
{
	AsyncTask(ENamedThreads::GameThread, [Weak = Page]()
	{
		if (const auto State = Weak.Pin())
		{
			State->Url.Reset();
			State->Started.ExecuteIfBound();
		}
	});
}

- (void)webView:(WKWebView*)webView didFinishNavigation:(WKNavigation*)navigation
{
	const bool Valid = ComfyWebKitBridge::MatchesOrigin(Initial, webView.URL);
	AsyncTask(ENamedThreads::GameThread, [Weak = Page, Url = Valid ? FString(webView.URL.absoluteString) : FString()]()
	{
		if (const auto State = Weak.Pin())
		{
			State->Url = Url;
			(Url.IsEmpty() ? State->Failed : State->Completed).ExecuteIfBound();
		}
	});
}

- (void)loadFailed
{
	AsyncTask(ENamedThreads::GameThread, [Weak = Page]()
	{
		if (const auto State = Weak.Pin())
		{
			State->Url.Reset();
			State->Failed.ExecuteIfBound();
		}
	});
}

- (void)webView:(WKWebView*)webView didFailNavigation:(WKNavigation*)navigation withError:(NSError*)error
{
	if (error.code != NSURLErrorCancelled) [self loadFailed];
}

- (void)webView:(WKWebView*)webView didFailProvisionalNavigation:(WKNavigation*)navigation withError:(NSError*)error
{
	[self webView:webView didFailNavigation:navigation withError:error];
}

- (void)webViewWebContentProcessDidTerminate:(WKWebView*)webView
{
	[self loadFailed];
}

- (void)userContentController:(WKUserContentController*)controller didReceiveScriptMessage:(WKScriptMessage*)message
{
	auto Call = ComfyWebKitBridge::Parse(message, View, Initial, Cloud);
	if (!Call) return;
	AsyncTask(ENamedThreads::GameThread, [Weak = Page, Call = MoveTemp(Call)]()
	{
		if (const auto State = Weak.Pin())
		{
			if (UComfyGraphBridge* Target = State->Bridge.Get()) Call(*Target);
		}
	});
}
@end

void SComfyMacBrowser::Construct(const FArguments& Args)
{
	Page = MakeShared<FComfyMacPage>();
	Page->Bridge = Args._Bridge;
	Page->Started = Args._OnLoadStarted;
	Page->Completed = Args._OnLoadCompleted;
	Page->Failed = Args._OnLoadFailed;
	FString Project = FPaths::ConvertRelativePathToFull(Args._ProjectPath);
	FPaths::NormalizeFilename(Project);
	FPaths::CollapseRelativeDirectories(Project);
	const FString Id = FGuid::NewDeterministicGuid(TEXT("ComfyCloud/") + Project).ToString(EGuidFormats::DigitsWithHyphens);
	const TWeakPtr<FComfyMacPage> Weak = Page;
	Page->Delegate = MainThreadReturn<ComfyWebDelegate*>(^{
		WKWebsiteDataStore* Store = nil;
		if (Args._Cloud)
		{
			if (@available(macOS 14.0, *))
			{
				if (!Args._ProjectPath.IsEmpty())
				{
					NSUUID* Key = [[[NSUUID alloc] initWithUUIDString:Id.GetNSString()] autorelease];
					Store = [WKWebsiteDataStore dataStoreForIdentifier:Key];
				}
			}
		}
		else Store = [WKWebsiteDataStore nonPersistentDataStore];
		NSURL* URL = [NSURL URLWithString:Args._InitialURL.GetNSString()];
		if (!Store || !ComfyWebKitBridge::MatchesOrigin(URL, URL)) return (ComfyWebDelegate*)nil;

		ComfyWebDelegate* Owner = [[ComfyWebDelegate alloc] init];
		Owner->Page = Weak;
		Owner->Initial = [URL retain];
		Owner->Cloud = Args._Cloud;
		WKWebViewConfiguration* Config = [[[WKWebViewConfiguration alloc] init] autorelease];
		Config.websiteDataStore = Store;
		WKUserScript* Shim = [[[WKUserScript alloc] initWithSource:ComfyWebKitBridge::Script()
			injectionTime:WKUserScriptInjectionTimeAtDocumentStart forMainFrameOnly:YES] autorelease];
		[Config.userContentController addUserScript:Shim];
		[Config.userContentController addScriptMessageHandler:Owner name:@"comfyunreal"];
		Owner->View = [[WKWebView alloc] initWithFrame:NSMakeRect(0, 0, 640, 480) configuration:Config];
		Owner->View.navigationDelegate = Owner;
#if WITH_DEV_AUTOMATION_TESTS
		if (!Args._TestHTML.IsEmpty()) [Owner->View loadHTMLString:Args._TestHTML.GetNSString() baseURL:URL];
		else
#endif
			[Owner->View loadRequest:[NSURLRequest requestWithURL:URL]];
		return Owner;
	});
	if (!Page->Delegate)
	{
		AsyncTask(ENamedThreads::GameThread, [Weak]() { if (const auto State = Weak.Pin()) State->Failed.ExecuteIfBound(); });
		return;
	}
	ForceVolatile(true);
	FSlateApplication::Get().OnPostTick().AddSP(this, &SComfyMacBrowser::Present);
}

SComfyMacBrowser::~SComfyMacBrowser()
{
	if (FSlateApplication::IsInitialized()) FSlateApplication::Get().OnPostTick().RemoveAll(this);
	ComfyWebDelegate* Owner = Page ? Page->Delegate : nil;
	Page.Reset();
	if (Owner) MainThreadCall(^{
		Owner->View.navigationDelegate = nil;
		[Owner->View.configuration.userContentController removeScriptMessageHandlerForName:@"comfyunreal"];
		[Owner->View stopLoading];
		[Owner->View removeFromSuperview];
		[Owner->View release];
		Owner->View = nil;
		[Owner->Initial release];
		Owner->Initial = nil;
		[Owner release];
	});
}

FString SComfyMacBrowser::GetUrl() const { return Page->Url; }

#if WITH_DEV_AUTOMATION_TESTS
FString SComfyMacBrowser::GetTitle() const
{
	ComfyWebDelegate* Owner = Page->Delegate;
	return MainThreadReturn<FString>(^{ return Owner && Owner->View.title ? FString(Owner->View.title) : FString(); });
}
#endif

void SComfyMacBrowser::ExecuteJavascript(const FString& Script)
{
	ComfyWebDelegate* Owner = Page->Delegate;
	if (!Owner || Page->Url.IsEmpty()) return;
	NSString* Source = Script.GetNSString();
	dispatch_async(dispatch_get_main_queue(), ^{
		if (ComfyWebKitBridge::MatchesOrigin(Owner->Initial, Owner->View.URL))
			[Owner->View evaluateJavaScript:Source completionHandler:nil];
	});
}

void SComfyMacBrowser::Reload()
{
	ComfyWebDelegate* Owner = Page->Delegate;
	if (Owner) dispatch_async(dispatch_get_main_queue(), ^{
		if (ComfyWebKitBridge::MatchesOrigin(Owner->Initial, Owner->View.URL)) [Owner->View reload];
		else if (Owner->Initial) [Owner->View loadRequest:[NSURLRequest requestWithURL:Owner->Initial]];
	});
}

int32 SComfyMacBrowser::OnPaint(const FPaintArgs&, const FGeometry& Geometry, const FSlateRect& Clip,
	FSlateWindowElementList& Elements, int32 LayerId, const FWidgetStyle&, bool) const
{
	if (SWindow* Window = Elements.GetPaintWindow())
	{
		PaintedRect = Geometry.GetRenderBoundingRect().IntersectionWith(Clip);
		if (!PaintedRect.IsEmpty()) PaintedWindow = Window->GetNativeWindow();
	}
	return LayerId;
}

void SComfyMacBrowser::Present(float)
{
	// A native subview is outside Slate's clipping and visibility hierarchy.
	// Detach on hidden tabs, Streamer Mode or reparenting without unloading the page.
	if (FSlateApplication::Get().IsSlateAsleep() && !ComfyPrivacy::Enabled()) return;
	if (ComfyPrivacy::Enabled()) PaintedWindow.Reset();
	const auto Window = MoveTemp(PaintedWindow);
	const bool bMoved = LastWindow.Pin() != Window;
	if (!bMoved && (!Window || LastRect == PaintedRect)) return;
	LastRect = PaintedRect;
	LastWindow = Window;
	ComfyWebDelegate* Owner = Page->Delegate;
	NSWindow* Host = Window ? (NSWindow*)Window->GetOSWindowHandle() : nil;
	const FSlateRect Rect = PaintedRect;
	dispatch_async(dispatch_get_main_queue(), ^{
		WKWebView* View = Owner->View;
		if (!View) return;
		NSView* Parent = Host.contentView;
		if (View.superview != Parent) [View removeFromSuperview];
		if (!Parent) return;
		const CGFloat Scale = Host.backingScaleFactor;
		const CGFloat Top = Parent.isFlipped ? Rect.Top / Scale : NSHeight(Parent.bounds) - Rect.Bottom / Scale;
		View.frame = NSMakeRect(Rect.Left / Scale, Top, Rect.GetSize().X / Scale, Rect.GetSize().Y / Scale);
		if (!View.superview) [Parent addSubview:View];
	});
	if (Host && bMoved) FSlateApplication::Get().SetKeyboardFocus(SharedThis(this));
}

FReply SComfyMacBrowser::OnKeyDown(const FGeometry&, const FKeyEvent& Event)
{
	if (Event.IsCommandDown())
	{
		SEL Action = Event.GetKey() == EKeys::C ? @selector(copy:) :
			Event.GetKey() == EKeys::V ? @selector(paste:) : Event.GetKey() == EKeys::X ? @selector(cut:) : nullptr;
		if (Action)
		{
			dispatch_async(dispatch_get_main_queue(), ^{ [NSApp sendAction:Action to:nil from:nil]; });
			return FReply::Handled();
		}
	}
	return OnKeyUp(FGeometry(), Event);
}

FReply SComfyMacBrowser::OnKeyUp(const FGeometry&, const FKeyEvent&)
{
	const auto App = FSlateApplication::Get().GetPlatformApplication();
	if (!App) return FReply::Unhandled();
	static_cast<FMacApplication*>(App.Get())->ResendLastEvent();
	return FReply::Handled();
}
#endif
