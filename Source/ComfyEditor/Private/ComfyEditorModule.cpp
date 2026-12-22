// Copyright Comfy Org. All Rights Reserved.

#include "ComfyEditorModule.h"
#include "ComfyBuiltInAssets.h"
#include "ComfyEditorLibrary.h"
#include "ComfyEditorStyle.h"
#include "ComfyGraphPins.h"
#include "ComfyInputsCustomization.h"
#include "ComfyInputsLibrary.h"
#include "ComfyKeyCustomization.h"
#include "ComfySettings.h"
#include "EdGraphUtilities.h"
#include "SComfyStudio.h"
#include "Framework/Docking/TabManager.h"
#include "HAL/PlatformMisc.h"
#include "Interfaces/IPluginManager.h"
#include "Misc/ConfigCacheIni.h"
#include "Misc/Paths.h"
#include "PropertyEditorModule.h"
#include "Styling/AppStyle.h"
#include "ToolMenus.h"
#include "Widgets/Docking/SDockTab.h"
#include "WorkspaceMenuStructure.h"
#include "WorkspaceMenuStructureModule.h"

#define LOCTEXT_NAMESPACE "ComfyEditor"

const FName FComfyEditorModule::StudioTabName(TEXT("ComfyStudio"));

namespace
{
	constexpr const TCHAR* CanvasRootsVariable = TEXT("MERLIN_PLUGINS_ROOTS");
}

void FComfyEditorModule::RegisterCanvasExtension()
{
	// UE 5.9's bridge starts its server at OnFEngineLoopInitComplete. Advertise the
	// extension before then, without changing user settings or granting it trust.
	if (IsRunningCommandlet() || !FModuleManager::Get().IsModuleLoaded(TEXT("UnrealCanvasBridge")))
	{
		return;
	}
	const TSharedPtr<IPlugin> Plugin = IPluginManager::Get().FindPlugin(TEXT("ComfyUnreal"));
	if (!Plugin)
	{
		return;
	}
	const FString Root = FPaths::ConvertRelativePathToFull(Plugin->GetBaseDir() / TEXT("Resources/UnrealCanvas"));
	const TCHAR* Delimiter = FPlatformMisc::GetPathVarDelimiter();
	if (Root.Contains(Delimiter) || !FPaths::FileExists(Root / TEXT("comfy-unreal/manifest.json")))
	{
		return;
	}
	PreviousCanvasRoots = FPlatformMisc::GetEnvironmentVariable(CanvasRootsVariable);
	TArray<FString> Roots;
	PreviousCanvasRoots.ParseIntoArray(Roots, Delimiter);
	if (Roots.ContainsByPredicate([&Root](const FString& Path) { return FPaths::IsSamePath(Path, Root); }))
	{
		return;
	}
	RegisteredCanvasRoots = PreviousCanvasRoots.IsEmpty() ? Root : PreviousCanvasRoots + Delimiter + Root;
	FPlatformMisc::SetEnvironmentVar(CanvasRootsVariable, *RegisteredCanvasRoots);
}

void FComfyEditorModule::SetStudioView(const FString& View)
{
	SComfyStudio::SetActiveView(View);
}

void FComfyEditorModule::StartupModule()
{
	RegisterCanvasExtension();
	FComfyEditorStyle::Register();

	// Migrate old preference keys even when an environment override wins for this session.
	FString Legacy;
	if (!IsRunningCommandlet() && GConfig && GConfig->GetString(TEXT("/Script/ComfyCore.ComfyUserSettings"),
		TEXT("ApiKey"), Legacy, GEditorPerProjectIni) && !Legacy.IsEmpty())
	{
		UComfyUserSettings::GetSavedApiKeyState();
	}

	FGlobalTabmanager::Get()->RegisterNomadTabSpawner(StudioTabName, FOnSpawnTab::CreateRaw(this, &FComfyEditorModule::SpawnStudioTab))
		.SetDisplayName(LOCTEXT("StudioTabTitle", "Comfy Studio"))
		.SetTooltipText(LOCTEXT("StudioTabTooltip", "Run ComfyUI workflows and import the results."))
		.SetGroup(WorkspaceMenu::GetMenuStructure().GetToolsCategory())
		.SetIcon(FComfyEditorStyle::GetIcon());

	UToolMenus::RegisterStartupCallback(FSimpleMulticastDelegate::FDelegate::CreateRaw(this, &FComfyEditorModule::RegisterMenus));

	// Dropdowns for the Run Comfy Workflow node's choice and model pins.
	PinFactory = MakeShared<FComfyGraphPinFactory>();
	FEdGraphUtilities::RegisterVisualPinFactory(PinFactory);

	// Comfy Inputs variables show their workflow's inputs as a form.
	FPropertyEditorModule& PropertyModule = FModuleManager::LoadModuleChecked<FPropertyEditorModule>("PropertyEditor");
	PropertyModule.RegisterCustomPropertyTypeLayout(FComfyInputs::StaticStruct()->GetFName(), FOnGetPropertyTypeCustomizationInstance::CreateStatic(&FComfyInputsCustomization::MakeInstance));
	for (UClass* Settings : { UComfySettings::StaticClass(), UComfyUserSettings::StaticClass() })
	{
		PropertyModule.RegisterCustomClassLayout(Settings->GetFName(), FOnGetDetailCustomizationInstance::CreateStatic(&FComfyKeyCustomization::MakeInstance));
	}
	PropertyModule.NotifyCustomizationModuleChanged();

	// Comfy Inputs can carry meshes, sounds and textures with source art; only the editor can write those to files.
	UComfyInputsLibrary::EditorAssetExporter = [](UObject* Asset, FString& OutError)
	{
		return UComfyEditorLibrary::ExportAssetForInput(Asset, OutError);
	};

	ComfyBuiltInAssets::Sync();
}

void FComfyEditorModule::ShutdownModule()
{
	if (!RegisteredCanvasRoots.IsEmpty() && FPlatformMisc::GetEnvironmentVariable(CanvasRootsVariable) == RegisteredCanvasRoots)
	{
		FPlatformMisc::SetEnvironmentVar(CanvasRootsVariable, *PreviousCanvasRoots);
	}
	UComfyInputsLibrary::EditorAssetExporter = nullptr;
	if (FPropertyEditorModule* PropertyModule = FModuleManager::GetModulePtr<FPropertyEditorModule>("PropertyEditor"))
	{
		PropertyModule->UnregisterCustomPropertyTypeLayout(FComfyInputs::StaticStruct()->GetFName());
		PropertyModule->UnregisterCustomClassLayout(UComfySettings::StaticClass()->GetFName());
		PropertyModule->UnregisterCustomClassLayout(UComfyUserSettings::StaticClass()->GetFName());
	}
	if (PinFactory.IsValid())
	{
		FEdGraphUtilities::UnregisterVisualPinFactory(PinFactory);
		PinFactory.Reset();
	}
	UToolMenus::UnRegisterStartupCallback(this);
	UToolMenus::UnregisterOwner(this);
	if (FSlateApplication::IsInitialized())
	{
		FGlobalTabmanager::Get()->UnregisterNomadTabSpawner(StudioTabName);
	}
	FComfyEditorStyle::Unregister();
}

void FComfyEditorModule::RegisterMenus()
{
	FToolMenuOwnerScoped OwnerScoped(this);

	// Toolbar button next to the other level editor tools.
	UToolMenu* Toolbar = UToolMenus::Get()->ExtendMenu("LevelEditor.LevelEditorToolBar.User");
	FToolMenuSection& Section = Toolbar->FindOrAddSection("Comfy");
	FToolMenuEntry Entry = FToolMenuEntry::InitToolBarButton(
		"OpenComfyStudio",
		FUIAction(FExecuteAction::CreateLambda([]() { FGlobalTabmanager::Get()->TryInvokeTab(FComfyEditorModule::StudioTabName); })),
		LOCTEXT("ToolbarLabel", "Comfy"),
		LOCTEXT("ToolbarTooltip", "Open Comfy Studio"),
		FComfyEditorStyle::GetIcon());
	// The style the level toolbar's own Settings button uses, so "Comfy" shows next to the logo in compact mode too.
	Entry.StyleNameOverride = "CalloutToolbar";
	Section.AddEntry(Entry);
}

TSharedRef<SDockTab> FComfyEditorModule::SpawnStudioTab(const FSpawnTabArgs& Args)
{
	return SNew(SDockTab)
		.TabRole(ETabRole::NomadTab)
		[
			SNew(SComfyStudio)
		];
}

#undef LOCTEXT_NAMESPACE

IMPLEMENT_MODULE(FComfyEditorModule, ComfyEditor)
