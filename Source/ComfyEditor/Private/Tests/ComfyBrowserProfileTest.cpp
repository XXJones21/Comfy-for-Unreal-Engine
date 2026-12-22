// Copyright Comfy Org. All Rights Reserved.

#if WITH_DEV_AUTOMATION_TESTS && !UE_BUILD_SHIPPING

#include "Misc/AutomationTest.h"
#include "Misc/CommandLine.h"

#if PLATFORM_MAC && !WITH_CEF3
#include "ComfyGraphBridge.h"
#include "Framework/Application/SlateApplication.h"
#include "Mac/SComfyMacBrowser.h"
#include "Misc/Paths.h"
#include "UObject/StrongObjectPtr.h"
#include "Widgets/SWindow.h"
#else
#include "ComfyBrowserProfile.h"
#include "IWebBrowserSingleton.h"
#include "IWebBrowserWindow.h"
#include "WebBrowserModule.h"
#endif

// Run this test in two consecutive editor launches of the same scratch project with
// -ComfyBrowserProbe=Write then -ComfyBrowserProbe=Read. Requires a renderer.
// The page is supplied from memory on a reserved origin, without a Cloud login.
IMPLEMENT_COMPLEX_AUTOMATION_TEST(FComfyBrowserProfileTest, "Comfy.Editor.BrowserProfile",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

void FComfyBrowserProfileTest::GetTests(TArray<FString>& Names, TArray<FString>& Commands) const
{
	FString Stage;
	if (FParse::Value(FCommandLine::Get(), TEXT("ComfyBrowserProbe="), Stage) &&
		(Stage == TEXT("Write") || Stage == TEXT("Read")))
	{
		Names.Add(Stage);
		Commands.Add(Stage);
	}
}

static FString BrowserProbePage(const FString& Mode)
{
	return FString::Printf(TEXT(R"JS(<!doctype html><link rel='icon' href='data:,'><script>
		const mode = '%s', write = mode === 'Write', empty = mode === 'Empty';
		const fail = reason => document.title = 'failed-' + reason;
		window.onerror = () => fail('script');
		if (write) {
			document.cookie = 'probe=ok; Max-Age=900; Secure; Path=/; SameSite=Lax';
			localStorage.setItem('probe', 'ok');
		}
		const open = indexedDB.open('probe', 1);
		open.onupgradeneeded = () => open.result.createObjectStore('data');
		open.onerror = () => fail('open');
		open.onsuccess = () => {
			const tx = open.result.transaction('data', 'readwrite');
			const store = tx.objectStore('data');
			if (write) store.put('ok', 'probe');
			const read = store.get('probe');
			if (mode === 'Read') store.delete('probe');
			tx.onabort = () => fail('transaction');
			tx.oncomplete = () => {
				open.result.close();
				if (read.result !== (empty ? undefined : 'ok')) return fail('indexeddb');
				if (localStorage.getItem('probe') !== (empty ? null : 'ok')) return fail('localstorage');
				const cookie = document.cookie.split('; ').find(c => c.startsWith('probe='));
				if (cookie !== (empty ? undefined : 'probe=ok')) return fail('persistent-cookie');
				if (mode === 'Read') {
					document.cookie = 'probe=; Max-Age=0; Secure; Path=/';
					localStorage.removeItem('probe');
				}
				document.title = 'passed';
			};
		};
		</script>)JS"), *Mode);
}

bool FComfyBrowserProfileTest::RunTest(const FString& Parameters)
{
	FString Origin = TEXT("https://comfy-profile.invalid/");
#if PLATFORM_MAC && !WITH_CEF3
	// The documented two-launch command shares a fresh ID. A prior interrupted
	// probe on this same scratch project must not satisfy the subsequent Read.
	FString Run;
	FGuid RunId;
	if (FParse::Value(FCommandLine::Get(), TEXT("ComfyVaultProbe="), Run) &&
		FGuid::ParseExact(Run, EGuidFormats::Digits, RunId))
	{
		Origin = TEXT("https://comfy-") + RunId.ToString(EGuidFormats::Digits).ToLower() + TEXT(".invalid/");
	}
	// Same project filename in different directories catches stores keyed only by project name.
	const FString Root = FPaths::ConvertRelativePathToFull(FPaths::ProjectSavedDir()) / TEXT("Automation/BrowserProfile");
	const FString ProjectA = Root / TEXT("A/Probe.uproject");
	const FString ProjectB = Root / TEXT("B/Probe.uproject");
	const TSharedRef<SWindow> Host = SNew(SWindow).ClientSize(FVector2D(480, 320)).SupportsMaximize(false);
	FSlateApplication::Get().AddWindow(Host);

	auto QueuePage = [this, Host, Origin](FString Label, FString Project, bool bCloud, FString Mode)
	{
		TStrongObjectPtr<UComfyGraphBridge> Bridge(NewObject<UComfyGraphBridge>());
		struct FProbeResult { bool bReplied = false, bUnexpected = false; };
		const auto Probe = MakeShared<FProbeResult>();
		Bridge->OnReply = [Probe](const FString& Id, bool bOk, const FString& Result, const FString& Error)
		{
			if (Probe->bReplied || Id != TEXT("probe") || !bOk || Result != TEXT("{}") || !Error.IsEmpty())
				Probe->bUnexpected = true;
			Probe->bReplied = true;
		};
		Bridge->OnAccount = [Probe](const FString&) { Probe->bUnexpected = true; };
		auto TickPage = [this, Host, Origin, Label, Project, bCloud, Mode, Bridge, Probe,
			Widget = TSharedPtr<SComfyMacBrowser>(), Deadline = 0.0, CompleteAt = 0.0, bSent = false]() mutable
		{
			const double Now = FPlatformTime::Seconds();
			if (!Widget)
			{
				Host->SetContent(SAssignNew(Widget, SComfyMacBrowser)
					.InitialURL(Origin).ProjectPath(Project).Cloud(bCloud)
					.TestHTML(BrowserProbePage(Mode)).Bridge(Bridge.Get()));
				Deadline = Now + 30.0;
				return false;
			}
			const FString Title = Widget->GetTitle();
			if (!bSent && Title == TEXT("passed") && Widget->GetUrl() == Origin)
			{
				// Require both directions of Studio's bridge. A non-Cloud page must
				// not report an account or pass a number in place of a Boolean.
				bSent = true;
				Widget->ExecuteJavascript(TEXT("window.ue.comfyunreal.reportaccount('{}');")
					TEXT("window.ue.comfyunreal.reply('invalid',1,'{}','');")
					TEXT("window.ue.comfyunreal.reply('probe',true,'{}','');"));
			}
			if (Probe->bUnexpected) AddError(Label + TEXT(" accepted an unexpected message"));
			else if (Title == TEXT("passed") && bSent && Probe->bReplied)
			{
				// Keep the persistent writer alive briefly while WebKit commits its asynchronous writes.
				if (bCloud && Mode == TEXT("Write"))
				{
					if (CompleteAt == 0.0) CompleteAt = Now + 3.0;
					if (Now < CompleteAt) return false;
				}
				AddInfo(Label + TEXT(" passed"));
			}
			else if (Title.StartsWith(TEXT("failed-"))) AddError(Label + TEXT(" ") + Title);
			else if (Now > Deadline)
			{
				AddError(Label + (Title == TEXT("passed") ? TEXT(" missing bridge reply") : TEXT(" timed out")));
			}
			else return false;
			return true;
		};
		ADD_LATENT_AUTOMATION_COMMAND(FFunctionLatentCommand(MoveTemp(TickPage)));
	};

	// Check isolation while the Cloud marker exists, before Read consumes it.
	if (Parameters == TEXT("Write")) QueuePage(TEXT("Cloud write"), ProjectA, true, TEXT("Write"));
	QueuePage(TEXT("Other Cloud project"), ProjectB, true, TEXT("Empty"));
	QueuePage(TEXT("Private local browser"), ProjectA, false, TEXT("Empty"));
	if (Parameters == TEXT("Write"))
	{
		QueuePage(TEXT("Local write"), ProjectA, false, TEXT("Write"));
		QueuePage(TEXT("Reopened local browser"), ProjectA, false, TEXT("Empty"));
	}
	else QueuePage(TEXT("Cloud read after restart"), ProjectA, true, TEXT("Read"));
	ADD_LATENT_AUTOMATION_COMMAND(FFunctionLatentCommand([Host]() { Host->RequestDestroyWindow(); return true; }));
#else
	IWebBrowserModule& Module = IWebBrowserModule::Get();
	if (!TestTrue(TEXT("WebBrowser module available"), Module.IsWebModuleAvailable())) return false;
	IWebBrowserSingleton* Browser = Module.GetSingleton();
	if (!TestNotNull(TEXT("WebBrowser singleton"), Browser)) return false;
	FCreateBrowserWindowSettings Settings;
	Settings.InitialURL = Origin;
	Settings.Context = ComfyBrowserProfile::ForProject(*Browser, true);
#if PLATFORM_WINDOWS
	if (!TestFalse(TEXT("Using project browser profile"), Settings.Context.IsSet())) return false;
#else
	if (!TestTrue(TEXT("Persistent profile available"),
		Settings.Context.IsSet() && !Settings.Context->CookieStorageLocation.IsEmpty())) return false;
	Settings.Context->Id += TEXT("_Probe");
	Settings.Context->CookieStorageLocation += TEXT("_Probe");
#endif
	Settings.ContentsToLoad = BrowserProbePage(Parameters);
	const TSharedPtr<IWebBrowserWindow> Window = Browser->CreateBrowserWindow(Settings);
	if (!TestTrue(TEXT("Created browser"), Window.IsValid())) return false;
	const double Deadline = FPlatformTime::Seconds() + 30.0;
	auto TickProbe = [this, Window, Deadline, CompleteAt = 0.0]() mutable
	{
		const FString Title = Window->GetTitle();
		const double Now = FPlatformTime::Seconds();
		if (Title == TEXT("passed"))
		{
			// Let asynchronous cookie and DOM storage writes settle before exiting UE.
			if (CompleteAt == 0.0)
			{
#if PLATFORM_WINDOWS
				TestTrue(TEXT("Browser accepted cookie flush"), ComfyBrowserProfile::FlushCloud());
				CompleteAt = Now + 3.0;
#else
				// Dedicated profiles commit their own cookie writes on a 30 second timer.
				CompleteAt = Now + 35.0;
#endif
			}
			if (Now < CompleteAt) return false;
		}
		else if (Title.StartsWith(TEXT("failed-"))) AddError(Title);
		else if (Now > Deadline) AddError(TEXT("Browser profile probe timed out"));
		else return false;
		Window->CloseBrowser(true);
		return true;
	};
	ADD_LATENT_AUTOMATION_COMMAND(FFunctionLatentCommand(MoveTemp(TickProbe)));
#endif
	return true;
}

#endif
