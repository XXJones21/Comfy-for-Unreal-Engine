// Copyright Comfy Org. All Rights Reserved.

#include "SComfyGraph.h"
#include "ComfyBrowserProfile.h"
#include "ComfyPrivacy.h"
#include "ComfyCoreModule.h"
#include "ComfyStudioAccount.h"
#include "Framework/Notifications/NotificationManager.h"
#include "Widgets/Notifications/SNotificationList.h"
#include "ComfyEditorLibrary.h"
#include "ComfyGraphBridge.h"
#include "ComfyPageChannel.h"
#include "ComfySubsystem.h"
#include "ComfyWorkflow.h"
#include "Framework/Application/SlateApplication.h"
#include "HAL/PlatformProcess.h"
#include "HAL/PlatformTime.h"
#include "IWebBrowserPopupFeatures.h"
#include "IWebBrowserSingleton.h"
#include "IWebBrowserWindow.h"
#include "Containers/Ticker.h"
#include "Dom/JsonObject.h"
#include "Interfaces/IPluginManager.h"
#include "Misc/Base64.h"
#include "Misc/FileHelper.h"
#include "Serialization/JsonReader.h"
#include "Serialization/JsonSerializer.h"
#include "Misc/Paths.h"
#include "Modules/ModuleManager.h"
#include "SWebBrowser.h"
#include "Styling/AppStyle.h"
#include "WebBrowserModule.h"
#include "Widgets/Input/SButton.h"
#include "Widgets/Layout/SBorder.h"
#include "Widgets/Layout/SBox.h"
#include "Widgets/SBoxPanel.h"
#include "Widgets/SOverlay.h"
#include "Widgets/SWindow.h"
#include "Widgets/Text/STextBlock.h"

#if PLATFORM_MAC
#include "Mac/ComfyMacLogin.h"
#if !WITH_CEF3
#include "Mac/SComfyMacBrowser.h"
#endif
#endif

#define LOCTEXT_NAMESPACE "ComfyGraph"

namespace ComfyGraphPrivate
{
	/** The page's ComfyUI app object, or a reported error. Newer frontends keep window.app for extensions. */
	static const TCHAR* FindApp = TEXT(
		"const bridge = window.ue && window.ue.comfyunreal;"
		"const app = window.app || (window.comfyAPI && window.comfyAPI.app && window.comfyAPI.app.app);"
		"if (!bridge) { return; }"
		"if (!app || typeof app.graphToPrompt !== 'function') { bridge.reporterror('This page is not the ComfyUI graph editor, or it has not finished loading.'); return; }");

	static const TCHAR* SendScript = TEXT(
		"const wf = (app.extensionManager && app.extensionManager.workflow && app.extensionManager.workflow.activeWorkflow) || (app.workflowManager && app.workflowManager.activeWorkflow);"
		"const name = (wf && (wf.filename || wf.path)) || 'Graph';"
		"const request = window.__comfySendRequest = Symbol();"
		"try { const p = await app.graphToPrompt(); if (request === window.__comfySendRequest) bridge.receivegraph(JSON.stringify(p.workflow), JSON.stringify(p.output), String(name)); }"
		"catch (e) { if (request === window.__comfySendRequest) bridge.reporterror('Reading the graph failed: ' + (e && e.message ? e.message : String(e))); }");

	static FString Wrap(const FString& Body)
	{
		return FString::Printf(TEXT("(async () => { %s %s })();"), FindApp, *Body);
	}

	static FString JsString(const FString& Text)
	{
		return TEXT("\"") + Text.Replace(TEXT("\\"), TEXT("\\\\")).Replace(TEXT("\""), TEXT("\\\"")).Replace(TEXT("\n"), TEXT("\\n")).Replace(TEXT("\r"), TEXT("")) + TEXT("\"");
	}
}

/**
 * Runs Comfy Core's calls in the Graph view's page through window.__comfyUnreal.call, and matches the
 * page's replies to them. Ready once the page bridge reports a signed-in Comfy Cloud account.
 */
class FComfyGraphPageChannel : public IComfyPageChannel, public TSharedFromThis<FComfyGraphPageChannel>
{
public:
	/** Runs script in the page; false when there's no page. */
	TFunction<bool(const FString& Script)> Execute;
	bool bSignedIn = false;

	virtual bool IsReady() const override
	{
		return bSignedIn;
	}

	virtual void Call(const FString& Method, const FString& ArgsJson, FReply Reply, float TimeoutSeconds) override
	{
		Dispatch(Method, MoveTemp(Reply), TimeoutSeconds, [this, &Method, &ArgsJson](const FString& Id)
		{
			const FString Script = FString::Printf(
				TEXT("window.__comfyUnreal ? window.__comfyUnreal.call(\"%s\", \"%s\", %s) : window.ue.comfyunreal.reply(\"%s\", false, \"\", \"The page bridge isn't running yet.\");"),
				*Id, *Method, ArgsJson.IsEmpty() ? TEXT("{}") : *ArgsJson, *Id);
			return Execute && Execute(Script);
		});
	}

	/** Local editor actions and Cloud calls share reply tracking, navigation cancellation and timeouts. */
	void Dispatch(const FString& Method, FReply Reply, float TimeoutSeconds, TFunctionRef<bool(const FString&)> Send)
	{
		const FString Id = FString::Printf(TEXT("c%d"), ++NextId);
		Pending.Add(Id, MoveTemp(Reply));
		if (!Send(Id))
		{
			Finish(Id, false, FString(), TEXT("The Comfy page in Comfy Studio isn't open."));
			return;
		}
		TWeakPtr<FComfyGraphPageChannel> WeakThis = AsShared();
		FTSTicker::GetCoreTicker().AddTicker(FTickerDelegate::CreateLambda([WeakThis, Id, Method, TimeoutSeconds](float)
		{
			if (const TSharedPtr<FComfyGraphPageChannel> This = WeakThis.Pin())
			{
				This->Finish(Id, false, FString(), FString::Printf(TEXT("The Comfy page didn't answer %s within %.0f seconds."), *Method, TimeoutSeconds));
			}
			return false;
		}), TimeoutSeconds);
	}

	void Finish(const FString& Id, bool bOk, const FString& ResultJson, const FString& Error)
	{
		FReply Reply;
		if (Pending.RemoveAndCopyValue(Id, Reply) && Reply)
		{
			Reply(bOk, ResultJson, Error);
		}
	}

	/** The page went away (navigation, reload, Comfy Studio closed): nothing pending will be answered. */
	void Reset(const FString& Why)
	{
		bSignedIn = false;
		TMap<FString, FReply> Failed = MoveTemp(Pending);
		Pending.Reset();
		for (TPair<FString, FReply>& Pair : Failed)
		{
			if (Pair.Value)
			{
				Pair.Value(false, FString(), Why);
			}
		}
	}

private:
	TMap<FString, FReply> Pending;
	int32 NextId = 0;
};

void SComfyGraph::Construct(const FArguments& InArgs)
{
	Controls = InArgs._Account;
	SelectedWorkflow = InArgs._SelectedWorkflow;
	OnWorkflowSaved = InArgs._OnWorkflowSaved;

	Bridge.Reset(NewObject<UComfyGraphBridge>());
	TWeakPtr<SComfyGraph> WeakThis = SharedThis(this);
#if PLATFORM_MAC
	if (Controls)
	{
		Bridge->OnBrowserLogin = [WeakThis](const FString& PageId, const FString& Phase, const FString& Code)
		{
			if (const auto Self = WeakThis.Pin()) Self->HandleBrowserLogin(PageId, Phase, Code);
		};
	}
#endif
	Bridge->OnGraph = [WeakThis](const FString& WorkflowJson, const FString& ApiJson, const FString& Name)
	{
		if (const TSharedPtr<SComfyGraph> This = WeakThis.Pin())
		{
			// Only an explicit Send to Unreal can create or replace a workflow asset.
			if (This->SendDeadline <= FPlatformTime::Seconds()) return;
			This->SendDeadline = 0.0;
			This->HandleGraph(WorkflowJson, ApiJson, Name);
		}
	};
	Bridge->OnError = [WeakThis](const FString& Text)
	{
		if (const TSharedPtr<SComfyGraph> This = WeakThis.Pin())
		{
			This->SendDeadline = 0.0;
			This->SetMessage(FText::FromString(Text), true);
		}
	};
	Bridge->OnAccount = [WeakThis](const FString& AccountJson)
	{
		if (const TSharedPtr<SComfyGraph> This = WeakThis.Pin())
		{
			This->HandleAccount(AccountJson);
		}
	};
	Bridge->OnReply = [WeakThis](const FString& CallId, bool bOk, const FString& ResultJson, const FString& Error)
	{
		if (const TSharedPtr<SComfyGraph> This = WeakThis.Pin())
		{
			This->Channel->Finish(CallId, bOk, ResultJson, Error);
		}
	};

	Channel = MakeShared<FComfyGraphPageChannel>();
	Channel->Execute = [WeakThis](const FString& Script)
	{
		const TSharedPtr<SComfyGraph> This = WeakThis.Pin();
		if (!This.IsValid() || !This->IsCloudPage() || This->bPageLoading)
		{
			return false;
		}
		This->Browser->ExecuteJavascript(Script);
		return true;
	};
	if (UComfySubsystem* Comfy = UComfySubsystem::Get(); Comfy && Controls)
	{
		Comfy->SetPageChannel(Channel);
		RefreshAccountHandle = Comfy->OnCloudAccountRefreshRequested.AddLambda([WeakThis]()
		{
			const TSharedPtr<SComfyGraph> This = WeakThis.Pin();
			if (This.IsValid() && This->IsCloudPage())
			{
				// The page answers by reporting the account again.
				This->Channel->Call(TEXT("account"), TEXT("{}"), [](bool, const FString&, const FString&) {}, 30.f);
			}
		});
	}

	auto Button = [](const FText& Label, const FText& Tooltip, FOnClicked OnClicked, TAttribute<bool> Enabled)
	{
		return SNew(SButton).Text(Label).ToolTipText(Tooltip).OnClicked(OnClicked).IsEnabled(Enabled);
	};
	const TAttribute<bool> BrowserReady = TAttribute<bool>::CreateLambda([this]()
	{
		return HasBrowser() && !bPageLoading && SendDeadline == 0.0;
	});

	ChildSlot
	[
		SNew(SVerticalBox)
		+ SVerticalBox::Slot().AutoHeight().Padding(0, 0, 0, 4)
		[
			SNew(SHorizontalBox).Visibility_Lambda([]() { return ComfyPrivacy::Enabled() ? EVisibility::Collapsed : EVisibility::Visible; })
			+ SHorizontalBox::Slot().AutoWidth().Padding(0, 0, 4, 0)
			[
				SNew(SBox).Visibility_Lambda([Show = InArgs._ShowGraphTools]() { return Show.Get() ? EVisibility::Visible : EVisibility::Collapsed; })
				[
					Button(LOCTEXT("Send", "Send to Unreal"), LOCTEXT("SendTooltip", "Save the graph open in ComfyUI as a Comfy Workflow asset in /Game/Comfy/Workflows, ready to run from the Run view, Blueprints and agents."),
						FOnClicked::CreateSP(this, &SComfyGraph::OnSendToUnreal), BrowserReady)
				]
			]
			+ SHorizontalBox::Slot().AutoWidth().Padding(0, 0, 4, 0)
			[
				SNew(SBox).Visibility_Lambda([Show = InArgs._ShowGraphTools]() { return Show.Get() ? EVisibility::Visible : EVisibility::Collapsed; })
				[
					Button(LOCTEXT("OpenSelected", "Open in Graph"), LOCTEXT("OpenSelectedTooltip", "Load the workflow selected in the Run view into ComfyUI."),
						FOnClicked::CreateSP(this, &SComfyGraph::OnOpenSelected),
						TAttribute<bool>::CreateLambda([this]() { return HasBrowser() && SelectedWorkflow.Get() != nullptr; }))
				]
			]
			+ SHorizontalBox::Slot().AutoWidth().Padding(0, 0, 4, 0)
			[
				Button(LOCTEXT("Reload", "Reload"), FText::GetEmpty(), FOnClicked::CreateSP(this, &SComfyGraph::OnReload), true)
			]
#if PLATFORM_MAC
			+ SHorizontalBox::Slot().AutoWidth()
			[
				SNew(SBox).Padding(0, 0, 8, 0)
				.Visibility_Lambda([this]() {
					return Controls && !Controls->bSessionReady && !Controls->bWaitingForSession
						? EVisibility::Visible : EVisibility::Collapsed;
				})
				[
					SNew(SButton)
					.Text_Lambda([this]() { return bLoginPending ? LOCTEXT("CancelLogin", "Cancel sign-in") : LOCTEXT("BrowserLogin", "Sign in with browser"); })
					.ToolTipText(LOCTEXT("BrowserLoginTip", "Sign in with Google or GitHub in your default browser and approve the connection to Studio."))
					.IsEnabled_Lambda([this]() { return bLoginReady && !bLoginFinishing && !bPageLoading && IsCloudPage(); })
					.OnClicked_Lambda([this]() {
						if (IsCloudPage() && bLoginReady && !bLoginFinishing)
						{
							Browser->ExecuteJavascript(bLoginPending ? TEXT("window.__comfyMacLogin?.cancel()") : TEXT("window.__comfyMacLogin?.start()"));
						}
						return FReply::Handled();
					})
				]
			]
#endif
			+ SHorizontalBox::Slot().AutoWidth().Padding(0, 0, 8, 0)
			[
				Button(LOCTEXT("OpenInBrowser", "Open in browser"), LOCTEXT("OpenInBrowserTooltip", "Open this ComfyUI in your web browser."),
					FOnClicked::CreateSP(this, &SComfyGraph::OnOpenInBrowser), TAttribute<bool>::CreateLambda([this]() { return !LoadedUrl.IsEmpty(); }))
			]
			+ SHorizontalBox::Slot().FillWidth(1.f).VAlign(VAlign_Center)
			[
				SNew(STextBlock)
				.Text_Lambda([this]() { return Message; })
				.ColorAndOpacity_Lambda([this]() { return bMessageIsError ? FSlateColor(FLinearColor(0.9f, 0.35f, 0.3f)) : FSlateColor::UseSubduedForeground(); })
				.OverflowPolicy(ETextOverflowPolicy::Ellipsis)
			]
		]
		+ SVerticalBox::Slot().FillHeight(1.f)
		[
			SNew(SOverlay)
			+ SOverlay::Slot()
			[SAssignNew(BrowserHost, SBox).Visibility_Lambda([]() { return ComfyPrivacy::Enabled() ? EVisibility::Hidden : EVisibility::Visible; })]
			+ SOverlay::Slot().VAlign(VAlign_Center).HAlign(HAlign_Center).Padding(20)
			[SNew(STextBlock).WrapTextAt(430).Justification(ETextJustify::Center)
				.Visibility_Lambda([]() { return ComfyPrivacy::Enabled() ? EVisibility::Visible : EVisibility::Collapsed; })
				.Text(LOCTEXT("WebShield", "Streamer Mode hides embedded web pages.\nReturn to Run or turn off Streamer Mode to see the page and its account details."))]
		]
	];
}

SComfyGraph::~SComfyGraph()
{
	Channel->Execute = nullptr;
	Channel->Reset(TEXT("Comfy Studio was closed."));
	if (UComfySubsystem* Comfy = UComfySubsystem::Get())
	{
		Comfy->OnCloudAccountRefreshRequested.Remove(RefreshAccountHandle);
		if (Comfy->GetPageChannel() == Channel)
		{
			Comfy->SetPageChannel(nullptr);
			Comfy->SetCloudAccount(FComfyCloudAccount());
		}
	}
}

bool SComfyGraph::IsCloudPage() const
{
	return Controls && Browser && FComfyStudioAccount::IsCloudUrl(Browser->GetUrl());
}

const FString& SComfyGraph::GetBridgeScript()
{
	if (BridgeScript.IsEmpty())
	{
		const TSharedPtr<IPlugin> Plugin = IPluginManager::Get().FindPlugin(TEXT("ComfyUnreal"));
		const FString Path = Plugin.IsValid() ? Plugin->GetBaseDir() / TEXT("Resources/Bridge/comfy_unreal_page.js") : FString();
		if (Path.IsEmpty() || !FFileHelper::LoadFileToString(BridgeScript, *Path))
		{
			UE_LOG(LogComfy, Warning, TEXT("Couldn't read the page bridge script at %s; Comfy Cloud sign-in won't reach Unreal."), *Path);
		}
	}
	return BridgeScript;
}

void SComfyGraph::HandleAccount(const FString& AccountJson)
{
	UComfySubsystem* Comfy = UComfySubsystem::Get();
	TSharedPtr<FJsonObject> Json;
	if (!Comfy || bPageLoading || !IsCloudPage() || Comfy->GetPageChannel() != Channel || !FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(AccountJson), Json) || !Json.IsValid())
	{
		return;
	}
	FComfyCloudAccount Account;
	if (!Controls->ReadReport(Json, Account)) return;
	if (Json->HasField(TEXT("actionError")))
	{
		FSlateNotificationManager::Get().AddNotification(FNotificationInfo(
			LOCTEXT("AccountError", "Comfy Cloud couldn't complete that change. Check your account in Cloud and try again.")));
	}
	// Ready before the subsystem hears of it, so the Cloud check it starts can use the page.
	Channel->bSignedIn = Controls->bSessionReady && !Controls->bPending;
	// A signed-in page may still be loading the workspace. Remember to open it
	// next time, but never enable jobs until that workspace has been confirmed.
	if (!Controls->bPending && (Account.bSignedIn || !Controls->bWaitingForSession))
	{
		Controls->SetRestoreSession(Account.bSignedIn);
	}
#if PLATFORM_WINDOWS
	// Chromium batches cookie writes. Request a flush on confirmed transitions,
	// even if the editor is closed before the next scheduled commit.
	if (!Controls->bPending && !Controls->bWaitingForSession &&
		(bConfirmedLogin != Account.bSignedIn || ConfirmedWorkspace != Controls->WorkspaceId))
	{
		bConfirmedLogin = Account.bSignedIn;
		ConfirmedWorkspace = Controls->WorkspaceId;
		ComfyBrowserProfile::FlushCloud();
	}
#endif
	// Send an empty account through reloads. The confirmed session will trigger a fresh Cloud probe.
	Comfy->SetCloudAccount(Channel->bSignedIn ? Account : FComfyCloudAccount());
}

void SComfyGraph::AccountAction(const FString& Target)
{
	if (!IsCloudPage() || bPageLoading || !Channel->IsReady() || !Controls->Allows(Target) || Controls->HasCloudJobs()) return;

	// The page owns authentication. Only forward a choice offered by this signed-in session.
	if (Target.IsEmpty()) Controls->SetRestoreSession(false);
	Controls->bPending = true;
	Controls->PendingWorkspace = Target;
	Channel->bSignedIn = false;
	const uint32 Serial = ++ActionSerial;
	const FString Script = FString::Printf(
		TEXT("if (location.origin === 'https://cloud.comfy.org' && window.__comfyUnreal) window.__comfyUnreal.accountAction('%s', %s);"),
		Target.IsEmpty() ? TEXT("signOut") : TEXT("switchWorkspace"), *ComfyGraphPrivate::JsString(Target));
	Browser->ExecuteJavascript(Script);
	TWeakPtr<SComfyGraph> WeakThis = SharedThis(this);
	FTSTicker::GetCoreTicker().AddTicker(FTickerDelegate::CreateLambda([WeakThis, Serial](float)
	{
		const TSharedPtr<SComfyGraph> Self = WeakThis.Pin();
		if (Self && Self->ActionSerial == Serial && Self->Controls->bPending)
		{
			Self->Controls->bPending = false;
			Self->Controls->PendingWorkspace.Reset();
			// Require a fresh account report before accepting another page-backed job.
			Self->Channel->Call(TEXT("account"), TEXT("{}"), [](bool, const FString&, const FString&) {}, 30.f);
			FSlateNotificationManager::Get().AddNotification(FNotificationInfo(
				LOCTEXT("AccountTimeout", "Comfy Cloud hasn't confirmed the change. Open Cloud to check your account.")));
		}
		return false;
	}), 45.f);
}

bool SComfyGraph::HasBrowser() const
{
	return Browser.IsValid();
}

void SComfyGraph::SetMessage(const FText& Text, bool bError)
{
	Message = Text;
	bMessageIsError = bError;
}

FString SComfyGraph::GetFrontendUrl(FText& OutWhyNot) const
{
	if (Controls) return TEXT("https://cloud.comfy.org/");
	const UComfySubsystem* Comfy = UComfySubsystem::Get();
	FComfyBackendProfile Profile;
	if (!Comfy || !Comfy->GetBackendProfile(NAME_None, Profile))
	{
		OutWhyNot = LOCTEXT("NoBackend", "No active backend. Pick one in the Run view.");
		return FString();
	}
	switch (Profile.Kind)
	{
	case EComfyBackendKind::Local:
	{
		FString Url = Profile.BaseUrl;
		Url.RemoveFromEnd(TEXT("/"));
		return Url + TEXT("/");
	}
	case EComfyBackendKind::Cloud:
		return TEXT("https://cloud.comfy.org/");
	case EComfyBackendKind::Deployment:
		OutWhyNot = LOCTEXT("Deployment", "A Comfy API deployment has no graph editor. Switch to Desktop or Comfy Cloud to edit graphs.");
		return FString();
	case EComfyBackendKind::Router:
		OutWhyNot = LOCTEXT("Router", "Comfy Router runs single models and has no graph editor. Switch to Desktop or Comfy Cloud to edit graphs.");
		return FString();
	}
	return FString();
}

void SComfyGraph::Activate()
{
	FText WhyNot;
	const FString Url = GetFrontendUrl(WhyNot);
	if (Url.IsEmpty())
	{
		BrowserHost->SetContent(SNew(SBox).Padding(12)[SNew(STextBlock).AutoWrapText(true).Text(WhyNot)]);
		Browser.Reset();
		LoadedUrl.Reset();
		HandleLoadStarted();
		SetMessage(FText::GetEmpty(), false);
		return;
	}
	if (Url != LoadedUrl || !Browser.IsValid())
	{
		ShowBrowser(Url);
	}
}

void SComfyGraph::ShowBrowser(const FString& Url)
{
	SendDeadline = 0.0;
	const bool bCloud = Controls && FComfyStudioAccount::IsCloudUrl(Url);
#if PLATFORM_MAC && !WITH_CEF3
	// UE's Apple WebBrowser ignores FBrowserContextSettings and shares a single data store.
	BrowserHost->SetContent(
		SAssignNew(Browser, SComfyMacBrowser)
		.InitialURL(Url)
		.ProjectPath(FPaths::IsProjectFilePathSet() ? FPaths::GetProjectFilePath() : FPaths::ProjectDir())
		.Cloud(bCloud)
		.Bridge(Bridge.Get())
		.OnLoadStarted(this, &SComfyGraph::HandleLoadStarted)
		.OnLoadCompleted(this, &SComfyGraph::HandleLoadCompleted)
		.OnLoadFailed(this, &SComfyGraph::HandleLoadFailed));
#else
	// Load the module on first use: it isn't loaded at editor start, and loading it brings up CEF.
	IWebBrowserModule* WebBrowser = FModuleManager::Get().LoadModulePtr<IWebBrowserModule>(TEXT("WebBrowser"));
	if (!WebBrowser || !WebBrowser->IsWebModuleAvailable())
	{
		BrowserHost->SetContent(SNew(SBox).Padding(12)[SNew(STextBlock).AutoWrapText(true)
			.Text(LOCTEXT("NoWebBrowser", "The embedded web browser isn't available in this editor, so the graph can't be shown here. Use \"Open in browser\" instead."))]);
		LoadedUrl = Url;
		return;
	}

	IWebBrowserSingleton* Singleton = WebBrowser->GetSingleton();
	FCreateBrowserWindowSettings Settings;
	Settings.InitialURL = Url;
	Settings.BrowserFrameRate = 60;
	Settings.bJSBindingsInMainFrameOnly = bCloud;
	Settings.Context = ComfyBrowserProfile::ForProject(*Singleton, bCloud);
	const TSharedPtr<IWebBrowserWindow> Window = Singleton->CreateBrowserWindow(Settings);
	if (!Window)
	{
		BrowserHost->SetContent(SNew(SBox).Padding(12)[SNew(STextBlock).AutoWrapText(true)
			.Text(LOCTEXT("BrowserFailed", "The embedded browser could not start. Close other editor instances and retry."))]);
		Browser.Reset();
		LoadedUrl = Url;
		return;
	}
	if (bCloud && Settings.Context.IsSet() && Settings.Context->CookieStorageLocation.IsEmpty())
	{
		FSlateNotificationManager::Get().AddNotification(FNotificationInfo(
			LOCTEXT("PrivateSession", "The browser cache is unavailable. Comfy Cloud sign-in will last only for this editor session.")));
	}

	BrowserHost->SetContent(
		SAssignNew(Browser, SWebBrowser, Window)
		.ShowControls(false)
		.ShowAddressBar(false)
		.OnCreateWindow(this, &SComfyGraph::HandleCreateWindow)
		.OnCloseWindow(this, &SComfyGraph::HandleCloseWindow)
		.OnLoadStarted(this, &SComfyGraph::HandleLoadStarted)
		.OnLoadCompleted(this, &SComfyGraph::HandleLoadCompleted));
	Browser->BindUObject(TEXT("comfyunreal"), Bridge.Get(), true);
#endif
	LoadedUrl = Url;
	bPageLoading = true;
	SetMessage(FText::Format(LOCTEXT("Showing", "ComfyUI at {0}"), FText::FromString(Url)), false);
}

FReply SComfyGraph::OnSendToUnreal()
{
	if (Browser.IsValid() && !bPageLoading && SendDeadline == 0.0)
	{
		SendDeadline = FPlatformTime::Seconds() + 30.0;
		TWeakPtr<SComfyGraph> Weak = SharedThis(this);
		FTSTicker::GetCoreTicker().AddTicker(FTickerDelegate::CreateLambda([Weak, Deadline = SendDeadline](float)
		{
			if (const auto Self = Weak.Pin(); Self && Self->SendDeadline == Deadline)
			{
				Self->SendDeadline = 0.0;
				Self->SetMessage(LOCTEXT("SendTimeout", "Reading the graph timed out. Reload the page and try again."), true);
			}
			return false;
		}), 30.0f);
		SetMessage(LOCTEXT("Reading", "Reading the graph..."), false);
		Browser->ExecuteJavascript(ComfyGraphPrivate::Wrap(ComfyGraphPrivate::SendScript));
	}
	return FReply::Handled();
}

void SComfyGraph::HandleGraph(const FString& WorkflowJson, const FString& ApiJson, const FString& Name)
{
	FString Error;
	if (const UComfyWorkflow* Workflow = UComfyEditorLibrary::SaveGraphAsWorkflow(WorkflowJson, ApiJson, Name, Error))
	{
		SetMessage(FText::Format(LOCTEXT("Saved", "Saved {0} with {1} input(s)."), FText::FromString(Workflow->GetPathName()), FText::AsNumber(Workflow->Inputs.Num())), false);
		OnWorkflowSaved.ExecuteIfBound();
	}
	else
	{
		SetMessage(FText::Format(LOCTEXT("SaveFailed", "Couldn't save the graph: {0}"), FText::FromString(Error)), true);
	}
}

FReply SComfyGraph::OnOpenSelected()
{
	OpenWorkflow(SelectedWorkflow.Get());
	return FReply::Handled();
}

#if PLATFORM_MAC && !WITH_CEF3
void SComfyGraph::HandleLoadFailed()
{
	HandleLoadStarted();
	SetMessage(LOCTEXT("WebKitFailed", "Could not load the Comfy page in its isolated browser. Check the connection and reload."), true);
}
#endif

void SComfyGraph::HandleLoadStarted()
{
	SendDeadline = 0.0;
#if PLATFORM_MAC
	if (bLoginPending) SetMessage(FText::GetEmpty(), false);
	LoginPageId.Reset();
	bLoginReady = bLoginPending = bLoginFinishing = false;
#endif
	bPageLoading = true;
	Channel->Reset(TEXT("The Comfy page reloaded."));
	UComfySubsystem* Comfy = UComfySubsystem::Get();
	if (Controls && Comfy && Comfy->GetPageChannel() == Channel)
	{
		Controls->bSessionReady = Controls->bCanSignOut = Controls->bCanSwitchWorkspace = false;
		Controls->bWaitingForSession = true;
		Controls->WorkspaceId.Reset();
		Controls->Workspaces.Reset();
		Comfy->SetCloudAccount(FComfyCloudAccount());
	}
}

#if PLATFORM_MAC
void SComfyGraph::InstallBrowserLogin()
{
	const auto Plugin = IPluginManager::Get().FindPlugin(TEXT("ComfyUnreal"));
	if (!Plugin) return;
	const FString Folder = Plugin->GetBaseDir() / TEXT("Resources/Bridge");
	FString Login, Firebase;
	if (!FFileHelper::LoadFileToString(Login, *(Folder / TEXT("comfy_unreal_mac_login.js"))) ||
		!FFileHelper::LoadFileToString(Firebase, *(Folder / TEXT("firebase_signin.js"))))
	{
		SetMessage(LOCTEXT("MissingLogin", "Missing Mac sign-in files. Reinstall the complete plugin."), true);
		return;
	}
	// Bind events to this top-level Cloud document. Other frames and previous pages cannot supply login URLs.
	LoginPageId = FGuid::NewGuid().ToString(EGuidFormats::Digits);
	bLoginReady = bLoginPending = bLoginFinishing = false;
	Browser->ExecuteJavascript(FString::Printf(
		TEXT("(()=>{if(window!==top||location.origin!=='https://cloud.comfy.org')return;\n%s\n;%s('%s',ComfyFirebase.finish,%s);})()"),
		*Firebase, *Login, *LoginPageId, *ComfyGraphPrivate::JsString(Plugin->GetDescriptor().VersionName)));
}

void SComfyGraph::HandleBrowserLogin(const FString& PageId, const FString& Phase, const FString& Code)
{
	if (bPageLoading || LoginPageId.IsEmpty() || PageId != LoginPageId || !IsCloudPage()) return;
	if (Phase == TEXT("ready"))
	{
		bLoginReady = true;
		UE_LOG(LogComfy, Log, TEXT("Mac browser sign-in ready."));
	}
	else if (Phase == TEXT("starting") && bLoginReady && !bLoginPending)
	{
		bLoginPending = true;
		SetMessage(LOCTEXT("StartingLogin", "Preparing sign-in…"), false);
	}
	else if (Phase == TEXT("open") && bLoginPending && !bLoginFinishing)
	{
		if (ComfyMacLogin::Open(Code))
		{
			SetMessage(LOCTEXT("ApproveLogin", "Finish signing in and approve the connection in your browser."), false);
		}
		else
		{
			Browser->ExecuteJavascript(TEXT("window.__comfyMacLogin?.cancel()"));
			bLoginPending = false;
			SetMessage(LOCTEXT("LaunchFailed", "Could not open your browser. Check the default browser and retry."), true);
		}
	}
	else if (Phase == TEXT("finishing") && bLoginPending)
	{
		bLoginFinishing = true;
		SetMessage(LOCTEXT("FinishingLogin", "Connecting your Comfy account…"), false);
	}
	else if (Phase == TEXT("unavailable"))
	{
		SetMessage(LOCTEXT("LoginUnavailable", "Wait for the Comfy Cloud login page or reload it and try again."), true);
	}
	else if (bLoginPending)
	{
		bLoginPending = bLoginFinishing = false;
		if (Phase == TEXT("cancelled")) SetMessage(FText::GetEmpty(), false);
		else if (Phase == TEXT("expired")) SetMessage(LOCTEXT("LoginExpired", "Sign-in expired. Start again."), true);
		else SetMessage(LOCTEXT("LoginFailed", "Browser sign-in failed. Reload and try again."), true);
	}
}
#endif

void SComfyGraph::HandleLoadCompleted()
{
	bPageLoading = false;
	// The bridge reports the signed-in account and runs Comfy Cloud jobs for Unreal. It waits for the app to start.
	if (IsCloudPage() && !GetBridgeScript().IsEmpty())
	{
		Browser->ExecuteJavascript(GetBridgeScript());
#if PLATFORM_MAC
		InstallBrowserLogin();
#endif
	}
	if (PendingWorkflow.IsValid())
	{
		// The ComfyUI app finishes starting a moment after the page's load event.
		TWeakPtr<SComfyGraph> WeakThis = SharedThis(this);
		FTSTicker::GetCoreTicker().AddTicker(FTickerDelegate::CreateLambda([WeakThis](float)
		{
			if (const TSharedPtr<SComfyGraph> This = WeakThis.Pin())
			{
				const UComfyWorkflow* Pending = This->PendingWorkflow.Get();
				This->PendingWorkflow.Reset();
				This->OpenWorkflow(Pending);
			}
			return false;
		}), 2.f);
	}
}

void SComfyGraph::OpenWorkflow(const UComfyWorkflow* Workflow)
{
	if (!Workflow || bOpeningTemplate)
	{
		return;
	}
	if (!Browser.IsValid() || bPageLoading)
	{
		PendingWorkflow = Workflow;
		return;
	}
	// The canvas save keeps the layout; an API graph gets laid out by the frontend.
	const FString Body = Workflow->UiGraphJson.IsEmpty()
		? FString::Printf(TEXT("await app.loadApiJson(%s, %s);"), *Workflow->ApiGraphJson, *ComfyGraphPrivate::JsString(Workflow->GetDisplayNameString()))
		: FString::Printf(TEXT("await app.loadGraphData(%s);"), *Workflow->UiGraphJson);
	Browser->ExecuteJavascript(ComfyGraphPrivate::Wrap(Body));
	SetMessage(FText::Format(LOCTEXT("Opened", "Opened {0} in the graph."), FText::FromString(Workflow->GetDisplayNameString())), false);
}

void SComfyGraph::OpenTemplate(const FString& TemplateId)
{
	if (bOpeningTemplate) return;
	const bool bText = TemplateId.Equals(TEXT("image_tatami_t2mat"), ESearchCase::CaseSensitive);
	if (!bText && !TemplateId.Equals(TEXT("image_tatami_i2mat"), ESearchCase::CaseSensitive))
	{
		SetMessage(LOCTEXT("UnknownTemplate", "This template is unavailable."), true);
		return;
	}
	const UComfySubsystem* Comfy = UComfySubsystem::Get();
	if (!Browser || !Comfy)
	{
		SetMessage(LOCTEXT("NoGraph", "The ComfyUI graph editor is unavailable."), true);
		return;
	}
	const TSharedPtr<IPlugin> Plugin = IPluginManager::Get().FindPlugin(TEXT("ComfyUnreal"));
	const FString Resources = Plugin ? Plugin->GetBaseDir() / TEXT("Resources") : FString();
	TArray<uint8> Json;
	FString Loader;
	if (Resources.IsEmpty() ||
		!FFileHelper::LoadFileToArray(Json, *(Resources / TEXT("Templates") / (TemplateId + TEXT(".json")))) ||
		!FFileHelper::LoadFileToString(Loader, *(Resources / TEXT("Bridge/comfy_unreal_template.js"))))
	{
		SetMessage(LOCTEXT("MissingTemplate", "Could not read the packaged Tatami template or its Graph loader."), true);
		return;
	}

	// Pass the complete UTF-8 workflow as data. Parsing and reserializing it as an API prompt loses the canvas.
	const FString Title = bText ? TEXT("Tatami - Text to Material") : TEXT("Tatami - Image to Material");
	const FString Script = FString::Printf(TEXT("(%s\n)('%s', %s, '%s', "), *Loader, *FBase64::Encode(Json),
		*ComfyGraphPrivate::JsString(LoadedUrl), *Title);
	const FName Backend = Comfy->GetActiveBackend();
	const double Deadline = FPlatformTime::Seconds() + 30.0;
	TWeakPtr<SComfyGraph> WeakThis = SharedThis(this);
	TWeakPtr<SComfyGraphBrowser> Target = Browser;
	PendingWorkflow.Reset();
	bOpeningTemplate = true;
	SetMessage(LOCTEXT("OpeningTemplate", "Opening Tatami in a new workflow tab…"), false);
	FTSTicker::GetCoreTicker().AddTicker(FTickerDelegate::CreateLambda([WeakThis, Target, Backend, Deadline, Script](float)
	{
		const TSharedPtr<SComfyGraph> Self = WeakThis.Pin();
		if (!Self) return false;
		const UComfySubsystem* Current = UComfySubsystem::Get();
		if (!Current || Current->GetActiveBackend() != Backend || !Self->Browser || Self->Browser != Target.Pin() ||
			FPlatformTime::Seconds() >= Deadline)
		{
			Self->bOpeningTemplate = false;
			Self->SetMessage(LOCTEXT("TemplatePageChanged", "Graph changed or did not finish loading. Reopen the template when Graph is ready."), true);
			return false;
		}
		if (Self->bPageLoading) return true;

		Self->Channel->Dispatch(TEXT("open template"), [WeakThis](bool bOk, const FString&, const FString& Error)
		{
			if (const TSharedPtr<SComfyGraph> Graph = WeakThis.Pin())
			{
				Graph->bOpeningTemplate = false;
				Graph->SetMessage(bOk ? LOCTEXT("TemplateOpen", "Opened Tatami in a new workflow tab.") : FText::FromString(Error), !bOk);
			}
		}, 60.f, [&Self, &Script](const FString& Id)
		{
			Self->Browser->ExecuteJavascript(Script + TEXT("'") + Id + TEXT("');"));
			return true;
		});
		return false;
	}), 0.25f);
}

FReply SComfyGraph::OnReload()
{
	if (Browser.IsValid())
	{
		Browser->Reload();
	}
	else
	{
		Activate();
	}
	return FReply::Handled();
}

FReply SComfyGraph::OnOpenInBrowser()
{
	if (!LoadedUrl.IsEmpty())
	{
		FPlatformProcess::LaunchURL(*LoadedUrl, nullptr, nullptr);
	}
	return FReply::Handled();
}

bool SComfyGraph::HandleCreateWindow(const TWeakPtr<IWebBrowserWindow>& NewWindow, const TWeakPtr<IWebBrowserPopupFeatures>& Features)
{
	if (ComfyPrivacy::Enabled()) return false;
	const TSharedPtr<IWebBrowserWindow> NewWindowPinned = NewWindow.Pin();
	if (!NewWindowPinned.IsValid())
	{
		return false;
	}
	const TSharedPtr<IWebBrowserPopupFeatures> FeaturesPinned = Features.Pin();
	const int32 Width = FeaturesPinned.IsValid() && FeaturesPinned->IsWidthSet() ? FeaturesPinned->GetWidth() : 520;
	const int32 Height = FeaturesPinned.IsValid() && FeaturesPinned->IsHeightSet() ? FeaturesPinned->GetHeight() : 680;

	// Sign-in popups (Google, GitHub) talk back to the page through window.opener, so they stay in this browser's context.
	const TSharedRef<SWindow> PopupWindow = SNew(SWindow)
		.Title(LOCTEXT("PopupTitle", "Comfy"))
		.ClientSize(FVector2D(Width, Height))
		.SupportsMaximize(true)
		.SupportsMinimize(false);
	PopupWindow->SetContent(
		SNew(SWebBrowser, NewWindowPinned)
		.Visibility_Lambda([]() { return ComfyPrivacy::Enabled() ? EVisibility::Hidden : EVisibility::Visible; })
		.ShowControls(false)
		.ShowAddressBar(false)
		.OnCreateWindow(this, &SComfyGraph::HandleCreateWindow)
		.OnCloseWindow(this, &SComfyGraph::HandleCloseWindow));

	const TSharedPtr<SWindow> Parent = FSlateApplication::Get().FindWidgetWindow(SharedThis(this));
	if (Parent.IsValid())
	{
		FSlateApplication::Get().AddWindowAsNativeChild(PopupWindow, Parent.ToSharedRef());
	}
	else
	{
		FSlateApplication::Get().AddWindow(PopupWindow);
	}
	Popups.Emplace(NewWindow, PopupWindow);
	return true;
}

bool SComfyGraph::HandleCloseWindow(const TWeakPtr<IWebBrowserWindow>& ClosingWindow)
{
	for (int32 Index = Popups.Num() - 1; Index >= 0; --Index)
	{
		if (Popups[Index].Key == ClosingWindow)
		{
			if (const TSharedPtr<SWindow> Window = Popups[Index].Value.Pin())
			{
				Window->RequestDestroyWindow();
			}
			Popups.RemoveAt(Index);
			return true;
		}
	}
	return false;
}

#undef LOCTEXT_NAMESPACE
