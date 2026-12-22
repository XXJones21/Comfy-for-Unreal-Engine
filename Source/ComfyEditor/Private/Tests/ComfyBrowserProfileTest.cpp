// Copyright Comfy Org. All Rights Reserved.

#if WITH_DEV_AUTOMATION_TESTS && !UE_BUILD_SHIPPING

#include "ComfyBrowserProfile.h"
#include "IWebBrowserSingleton.h"
#include "IWebBrowserWindow.h"
#include "Misc/AutomationTest.h"
#include "Misc/CommandLine.h"
#include "WebBrowserModule.h"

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

bool FComfyBrowserProfileTest::RunTest(const FString& Parameters)
{
	IWebBrowserModule& Module = IWebBrowserModule::Get();
	if (!TestTrue(TEXT("WebBrowser module available"), Module.IsWebModuleAvailable())) return false;
	IWebBrowserSingleton* Browser = Module.GetSingleton();
	if (!TestNotNull(TEXT("WebBrowser singleton"), Browser)) return false;
	FCreateBrowserWindowSettings Settings;
	Settings.InitialURL = TEXT("https://comfy-profile.invalid/");
	Settings.Context = ComfyBrowserProfile::ForProject(*Browser, true);
#if PLATFORM_WINDOWS
	if (!TestFalse(TEXT("Using project browser profile"), Settings.Context.IsSet())) return false;
#else
	if (!TestTrue(TEXT("Persistent profile available"),
		Settings.Context.IsSet() && !Settings.Context->CookieStorageLocation.IsEmpty())) return false;
	Settings.Context->Id += TEXT("_Probe");
	Settings.Context->CookieStorageLocation += TEXT("_Probe");
#endif
	Settings.ContentsToLoad = FString(TEXT("<!doctype html><link rel='icon' href='data:,'><script>const write=")) +
		(Parameters == TEXT("Write") ? TEXT("true") : TEXT("false")) + TEXT(R"JS(;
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
			if (!write) store.delete('probe');
			tx.onabort = () => fail('transaction');
			tx.oncomplete = () => {
				open.result.close();
				if (read.result !== 'ok') return fail('indexeddb');
				if (localStorage.getItem('probe') !== 'ok') return fail('localstorage');
				if (!document.cookie.split('; ').includes('probe=ok')) return fail('persistent-cookie');
				if (!write) {
					document.cookie = 'probe=; Max-Age=0; Secure; Path=/';
					localStorage.removeItem('probe');
				}
				document.title = 'passed';
			};
		};
		</script>)JS");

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
	return true;
}

#endif
