// Copyright Comfy Org. All Rights Reserved.

#pragma once

#include "CoreMinimal.h"
#include "Engine/DeveloperSettings.h"
#include "ComfyTypes.h"
#include "ComfySettings.generated.h"

/**
 * Project-wide Comfy settings, shared through source control (Config/DefaultGame.ini).
 * Project Settings > Plugins > Comfy.
 */
UCLASS(config = Game, defaultconfig, meta = (DisplayName = "Comfy"))
class COMFYCORE_API UComfySettings : public UDeveloperSettings
{
	GENERATED_BODY()

public:
	UComfySettings();

	/** Services this project can run workflows on. Give each profile a unique name, ignoring case. Use API Key above for a secret. Backend key variables are environment variable names only. */
	UPROPERTY(config, EditAnywhere, Category = "Backends")
	TArray<FComfyBackendProfile> Backends;

	/** Backend used when a run doesn't name one. Each user can override it in Editor Preferences. */
	UPROPERTY(config, EditAnywhere, Category = "Backends")
	FName DefaultBackend;

	/** Content folder that generated assets are imported into. */
	UPROPERTY(config, EditAnywhere, Category = "Import", meta = (ContentDir))
	FString DefaultImportFolder = TEXT("/Game/Comfy/Generated");

	/** Seconds between status checks while a job runs. */
	UPROPERTY(config, EditAnywhere, Category = "Advanced", meta = (ClampMin = "0.25", ClampMax = "10.0"))
	float PollIntervalSeconds = 1.0f;

	/** Give up on a job after this many minutes. */
	UPROPERTY(config, EditAnywhere, Category = "Advanced", meta = (ClampMin = "1", ClampMax = "240"))
	int32 JobTimeoutMinutes = 30;

	/** Limit the sum of quoted credits for a batch and other Router jobs still running. Zero disables this check. */
	UPROPERTY(config, EditAnywhere, Category = "Credits", meta = (ClampMin = "0"))
	double RouterBatchCreditLimit = 0;

	/** Maximum number of runs in one Studio batch that can spend credits. Workflow prices can be unknown. */
	UPROPERTY(config, EditAnywhere, Category = "Credits", meta = (ClampMin = "1", ClampMax = "16"))
	int32 PaidWorkflowBatchLimit = 16;

	/** Limit Router spending recorded in this project's 0.3 job history. Missing charges reserve the upper quote.
	 * Zero disables the check. This local estimate cannot enforce a workspace billing limit. */
	UPROPERTY(config, EditAnywhere, Category = "Credits", meta = (ClampMin = "0"))
	double RouterProjectCreditLimit = 0;

	/** Agents must get a person's confirmation before running workflows on backends that spend credits (Cloud, deployments, Router, or local partner nodes). */
	UPROPERTY(config, EditAnywhere, Category = "Agents")
	bool bAgentsMustConfirmCreditSpend = true;

	virtual FName GetCategoryName() const override { return TEXT("Plugins"); }

	const FComfyBackendProfile* FindBackend(FName Name) const;
};

enum class EComfySavedApiKeyState : uint8
{
	Empty,
	Saved,
	Unavailable,
	LegacyPending
};

/**
 * Per-user Comfy preferences for this project. The API key is held by the operating system.
 * Editor Preferences > Plugins > Comfy.
 */
UCLASS(config = EditorPerProjectUserSettings, meta = (DisplayName = "Comfy"))
class COMFYCORE_API UComfyUserSettings : public UDeveloperSettings
{
	GENERATED_BODY()

public:
	/** Your backend for this project. Empty uses the project default. */
	UPROPERTY(config, EditAnywhere, Category = "Comfy")
	FName ActiveBackend;

	/** Hide account, workspace, history inputs, paths, and backend details in Comfy Studio. Live prompt editing and generated previews remain visible. */
	UPROPERTY(config, EditAnywhere, Category = "Comfy", meta = (DisplayName = "Streamer Mode"))
	bool bStreamerMode = false;

	// Never reflect key material. INI, settings import/export and property copy must not see it.
	static FString GetSavedApiKey();
	static EComfySavedApiKeyState GetSavedApiKeyState();
	static bool SaveApiKey(const FString& Key);
	static bool ClearSavedApiKey();

	virtual FName GetContainerName() const override { return TEXT("Editor"); }
	virtual FName GetCategoryName() const override { return TEXT("Plugins"); }
};
