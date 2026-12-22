// Copyright Comfy Org. All Rights Reserved.
#pragma once

#include "CoreMinimal.h"
#include "Widgets/SLeafWidget.h"

#if PLATFORM_MAC && !WITH_CEF3
class UComfyGraphBridge;
struct FComfyMacPage;

/** Native WebKit surface for engine builds without per-window browser contexts. */
class SComfyMacBrowser final : public SLeafWidget
{
public:
	SLATE_BEGIN_ARGS(SComfyMacBrowser) : _Cloud(false), _Bridge(nullptr) {}
		SLATE_ARGUMENT(FString, InitialURL)
		SLATE_ARGUMENT(FString, ProjectPath)
		SLATE_ARGUMENT(bool, Cloud)
		SLATE_ARGUMENT(UComfyGraphBridge*, Bridge)
		SLATE_EVENT(FSimpleDelegate, OnLoadStarted)
		SLATE_EVENT(FSimpleDelegate, OnLoadCompleted)
		SLATE_EVENT(FSimpleDelegate, OnLoadFailed)
#if WITH_DEV_AUTOMATION_TESTS
		SLATE_ARGUMENT(FString, TestHTML)
#endif
	SLATE_END_ARGS()

	void Construct(const FArguments& Args);
	virtual ~SComfyMacBrowser() override;
	void ExecuteJavascript(const FString& Script);
	void Reload();
	FString GetUrl() const;
#if WITH_DEV_AUTOMATION_TESTS
	FString GetTitle() const;
#endif

	virtual FVector2D ComputeDesiredSize(float) const override { return FVector2D(640, 480); }
	virtual int32 OnPaint(const FPaintArgs&, const FGeometry&, const FSlateRect&, FSlateWindowElementList&,
		int32 LayerId, const FWidgetStyle&, bool) const override;
	virtual bool SupportsKeyboardFocus() const override { return true; }
	virtual FReply OnKeyDown(const FGeometry&, const FKeyEvent&) override;
	virtual FReply OnKeyUp(const FGeometry&, const FKeyEvent&) override;
	virtual FReply OnKeyChar(const FGeometry&, const FCharacterEvent&) override { return FReply::Handled(); }

private:
	void Present(float);
	TSharedPtr<FComfyMacPage> Page;
	mutable TSharedPtr<class FGenericWindow> PaintedWindow;
	mutable FSlateRect PaintedRect;
	TWeakPtr<class FGenericWindow> LastWindow;
	FSlateRect LastRect;
};
#endif
