// Copyright Comfy Org. All Rights Reserved.

#pragma once

#include "CoreMinimal.h"
#include "ComfyReplacement.h"
#include "ComfyTypes.h"
#include "UObject/StrongObjectPtr.h"
#include "Widgets/SCompoundWidget.h"

class SHorizontalBox;
class SVerticalBox;
class SScrollBox;
class SSearchBox;
class SWidgetSwitcher;
class UComfyJob;
class UComfyWorkflow;
class UTexture2D;
struct FSlateBrush;

DECLARE_DELEGATE_OneParam(FOnComfyOpenInGraph, const UComfyWorkflow*);
DECLARE_DELEGATE_OneParam(FOnComfyOpenTemplate, const FString&);

/**
 * Comfy Studio's Run view, laid out like ComfyUI's App mode: a workflow picker, input cards and a Run
 * button down the left, and an output gallery on the right with per-result actions for the project.
 */
class SComfyRunView : public SCompoundWidget
{
public:
	SLATE_BEGIN_ARGS(SComfyRunView) {}
		SLATE_ARGUMENT(TSharedPtr<struct FComfyStudioAccount>, Account)
		SLATE_EVENT(FOnComfyOpenInGraph, OnOpenInGraph)
		SLATE_EVENT(FOnComfyOpenTemplate, OnOpenTemplate)
		/** Show the Graph view, where Comfy Cloud's sign-in lives. */
		SLATE_EVENT(FSimpleDelegate, OnShowGraph)
		/** Check the active backend again. */
		SLATE_EVENT(FSimpleDelegate, OnCheckBackend)
	SLATE_END_ARGS()

	void Construct(const FArguments& InArgs);
	virtual ~SComfyRunView() override;

	void RefreshWorkflows();
	bool IsHome() const;
	bool IsTextureGenerator() const;
	static bool UsingRouter();
	void HandleBackendStatus(const FComfyBackendStatus& Status);
	UComfyWorkflow* GetSelectedWorkflow() const { return SelectedWorkflow.Get(); }

private:
	// Left column
	TSharedRef<SWidget> BuildPicker();
	TSharedRef<SWidget> BuildPickerMenu();

	// Project runs: this project's earlier runs, newest first, at the bottom of the left column.
	TSharedRef<SWidget> BuildRunsPicker();
	TSharedRef<SWidget> BuildRunsMenu();
	/** Shows a run's result and puts its workflow and inputs back in the form. */
	void OpenRun(UComfyJob* Job);
	/** The workflow a run used, when it's still in the library. */
	UComfyWorkflow* FindWorkflowFor(const UComfyJob* Job) const;
	TSharedRef<SWidget> BuildOptionsCard();
	TSharedRef<SWidget> BuildRunBar();
	void SelectWorkflow(UComfyWorkflow* Workflow);
	void RebuildForm();
	TSharedRef<SWidget> MakeInputCard(const FComfyWorkflowInput& Input);
	TSharedRef<SWidget> MakeInputWidget(const FComfyWorkflowInput& Input);
	TSharedRef<SWidget> MakeFileInput(const FComfyWorkflowInput& Input);
	void SetFileInputPath(const FString& Name, const FString& Path);
	void SetFileFromAsset(const FString& Name, UObject* Asset);
	bool CanRun() const;
	FReply OnRun();

	// Texture Generator shares the project history, backend selection and import pipeline.
	TSharedPtr<struct FComfyTextureState> Generator;
	TSharedPtr<class SBox> GeneratorHost;
	void ShowGenerator();
	void SwitchTextureMode(bool bText);
	void RefreshTextureResult();
	void RestoreTextureInputs(const UComfyJob& Job);
	TSharedRef<SWidget> TextureControls();
	TSharedRef<SWidget> TextureStage();
	TSharedRef<SWidget> TextureTools();
	TSharedRef<SWidget> TextureExamples();
	TSharedRef<SWidget> TextureModelMenu();
	TSharedRef<SWidget> TextureExportMenu();
	void ExportTexture(const FString& Role);
	void RunTexture();
	void OpenTextureGraph();
	void EnhanceTexturePrompt();
	void SubmitWorkflow(UComfyWorkflow* Workflow, TMap<FString, FString> Values, int32 Count);
	void WatchJob(UComfyJob* Job, bool bGenerator);

	// Main area
	enum class EHomePage : uint8 { Home, Templates, Workflows, Recents };
	TSharedRef<SWidget> BuildHome();
	TSharedRef<SWidget> BuildBackendSelector();
	TSharedRef<SWidget> BuildBackendMenu();
	TSharedRef<SWidget> BuildAccountFooter();
	TSharedRef<SWidget> BuildAccountMenu();
	TSharedPtr<FComfyStudioAccount> Account;
	TSharedRef<SWidget> BuildSidebar();
	TSharedRef<SWidget> WorkflowCover(UComfyWorkflow* Workflow);
	bool AddMaterialTemplates();
	static FString TatamiId(const UComfyWorkflow* Workflow);
	bool IsTatamiForm() const;
	TSharedRef<SWidget> RunShortcut(UComfyJob* Job);
	void ShowHome(EHomePage Page);
	void RebuildHome();
	virtual void Tick(const FGeometry& Geometry, const double CurrentTime, const float DeltaTime) override;

	EHomePage HomePage = EHomePage::Home;
	bool bSidebarCollapsed = false;
	bool bNarrow = false;
	int32 HomeColumns = 6;
	float CoverHeight = 220.f;
	FString HomeQuery;
	TSharedPtr<SSearchBox> HomeSearch;
	TSharedPtr<SScrollBox> HomeScroll;
	/** Shown above the library while the active backend isn't connected: what's wrong and what to do. */
	TSharedPtr<SWidget> MakeWelcomeCard() const;
	TSharedRef<SWidget> BuildGallery();
	void RebuildStrip();
	TSharedRef<SWidget> MakeJobTile(UComfyJob* Job);
	void SelectJob(UComfyJob* Job);
	const FSlateBrush* GetJobBrush(const UComfyJob* Job, const FString& MapName = FString(), bool bThumbnail = false);
	TSharedRef<SWidget> BuildMapPicker();
#if WITH_DEV_AUTOMATION_TESTS
	friend class FComfyMixedPreviewTest;
#endif
	TSharedRef<SWidget> BuildOutputPicker();
	TSharedRef<SWidget> BuildOutputMenu();
	FReply ChooseOutput(const FString& FileName);
	bool CanImportPrimary() const;
	FString SelectedMap;
	FText GetPreviewText() const;
	/** "Play", "Stop" or "Open" for a finished sound or mesh result; empty otherwise. */
	FText GetPreviewAction() const;
	FReply OnPreviewAction();
	/** The first asset of this class that the job put in the project. */
	UObject* FindImported(const UComfyJob* Job, const UClass* Class) const;

	// Result actions
	FReply OnImport();
	FReply OnReplace();
	FReply OnRevert();
	FReply OnShowInContentBrowser();
	FReply OnOpenInGraphClicked();
	struct FImportPlan
	{
		FString Folder;
		bool bAutomatic;
		bool bMaterial;
		bool bTileable;
	};
	FImportPlan CaptureImportPlan() const;
	TArray<UObject*> ImportJob(UComfyJob* Job) { return ImportJob(Job, CaptureImportPlan()); }
	TArray<UObject*> ImportJob(UComfyJob* Job, const FImportPlan& Plan);
	void HandleJobFinished(UComfyJob* Job, const FImportPlan& Plan);
	void SetStatus(const FText& Text, bool bError);

	static FString TypeOf(const UComfyWorkflow* Workflow);
	static FString OriginOf(const UComfyWorkflow* Workflow);

	FOnComfyOpenInGraph OnOpenInGraph;
	FOnComfyOpenTemplate OnOpenTemplate;
	FSimpleDelegate OnShowGraph;
	FSimpleDelegate OnCheckBackend;

	/** The active backend's last status, for the welcome card. */
	TOptional<FComfyBackendStatus> ActiveStatus;
	/** What the welcome card last showed, so it's only rebuilt when that changes. */
	FString WelcomeKey;
	/** The option lists the form was last built with. */
	FString FormOptionsSignature;
	/** Recomputed when model lists change. A user choice can only select an available model. */
	TSet<FString> MissingModelNames;

	TArray<TWeakObjectPtr<UComfyWorkflow>> Workflows;
	TWeakObjectPtr<UComfyWorkflow> SelectedWorkflow;
	TMap<FString, FString> InputValues;
	/** Seed inputs that get a new seed on every run. */
	TSet<FString> RandomSeeds;
	/** Option lists for combo boxes, which keep a pointer to them. */
	TArray<TSharedPtr<TArray<TSharedPtr<FString>>>> OptionLists;

	int32 BatchCount = 1;
	FString DestinationFolder;
	bool bAutoImport = true;
	bool bCreateMaterial = true;
	bool bMakeTileable = true;

	TSharedPtr<SVerticalBox> FormBox;
	TSharedPtr<SWidgetSwitcher> MainSwitcher;
	TSharedPtr<SVerticalBox> HomeSections;
	TSharedPtr<SHorizontalBox> Strip;

	TWeakObjectPtr<UComfyJob> SelectedJob;
	FText Status;
	bool bStatusIsError = false;

	/** Live assets by job and selected deliverable. Saved references are resolved through ComfyImportHistory. */
	TMap<FString, TArray<TWeakObjectPtr<UObject>>> ImportedAssets;

	/** Only restore a change if that job's exact replacement is still present. */
	TMap<FString, FComfyReplacement> Replacements;

	struct FPreview
	{
		TStrongObjectPtr<UTexture2D> Texture;
		TSharedPtr<FSlateBrush> Brush;
	};
	/** Result images loaded for the gallery, keyed by file path. */
	TMap<FString, FPreview> Previews;

	FDelegateHandle JobAddedHandle;

	/** The job whose sound is playing in the editor, if any. */
	TWeakObjectPtr<UComfyJob> PlayingJob;
};
