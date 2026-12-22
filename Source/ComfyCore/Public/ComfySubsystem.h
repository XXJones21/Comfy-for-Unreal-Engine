// Copyright Comfy Org. All Rights Reserved.

#pragma once

#include "CoreMinimal.h"
#include "Subsystems/EngineSubsystem.h"
#include "ComfyTypes.h"
#include "ComfyCredits.h"
#include "ComfySubsystem.generated.h"

class UComfyJob;
class UComfyWorkflow;
class IComfyBackend;
class IComfyPageChannel;
class FJsonObject;

DECLARE_DYNAMIC_DELEGATE_OneParam(FComfyBackendStatusDelegate, const FComfyBackendStatus&, Status);
DECLARE_DYNAMIC_DELEGATE_TwoParams(FComfyTextResultDelegate, bool, bSuccess, const FString&, Text);
DECLARE_MULTICAST_DELEGATE_OneParam(FOnComfyJobAdded, UComfyJob*);
DECLARE_MULTICAST_DELEGATE_OneParam(FOnComfyBackendStatus, const FComfyBackendStatus&);
DECLARE_MULTICAST_DELEGATE(FOnComfyActiveBackendChanged);
DECLARE_MULTICAST_DELEGATE(FOnComfyServerWorkflowsChanged);
DECLARE_MULTICAST_DELEGATE_OneParam(FOnComfyCloudAccountChanged, const FComfyCloudAccount&);

/**
 * Entry point for running Comfy workflows from C++, Blueprints and Python, in the editor
 * and at runtime. Every Run function returns a UComfyJob at once; the work happens
 * asynchronously and the job's events report progress, completion and failure.
 *
 * Python: unreal.get_engine_subsystem(unreal.ComfySubsystem)
 */
UCLASS()
class COMFYCORE_API UComfySubsystem : public UEngineSubsystem
{
	GENERATED_BODY()

public:
	static UComfySubsystem* Get();

	virtual void Initialize(FSubsystemCollectionBase& Collection) override;
	virtual void Deinitialize() override;

	/**
	 * Run with a spending policy. A no-spend request needs a local backend with a current,
	 * complete catalog and no partner nodes. Profile restrictions always apply.
	 */
	UFUNCTION(BlueprintCallable, Category = "Comfy", meta = (AutoCreateRefTerm = "Inputs"))
	UComfyJob* RunWorkflowChecked(UComfyWorkflow* Workflow, const TMap<FString, FString>& Inputs, FName Backend, bool bAllowCreditSpend);

	/** Run by name using the profile's spending policy. None selects the active backend. */
	UFUNCTION(BlueprintCallable, Category = "Comfy", meta = (AutoCreateRefTerm = "Inputs"))
	UComfyJob* RunWorkflow(UComfyWorkflow* Workflow, const TMap<FString, FString>& Inputs, UPARAM(meta = (ComfyBackend = "true")) FName Backend = NAME_None);

	/**
	 * Run a workflow asset with typed inputs (see Comfy|Inputs). Unlike RunWorkflow, every name must be one of the
	 * workflow's inputs and every value must fit its type, or the job fails before anything is sent. A Seed of -1,
	 * or one left out, gets a new seed, and assets are written to files for File inputs. A null Workflow runs the
	 * one the inputs name.
	 */
	UFUNCTION(BlueprintCallable, Category = "Comfy")
	UComfyJob* RunWorkflowWithInputs(UComfyWorkflow* Workflow, const FComfyInputs& Inputs, UPARAM(meta = (ComfyBackend = "true")) FName Backend = NAME_None);

	/** Run an API-format graph given as JSON, without an asset. */
	UFUNCTION(BlueprintCallable, Category = "Comfy", meta = (AutoCreateRefTerm = "Inputs"))
	UComfyJob* RunWorkflowJson(const FString& ApiGraphJson, const TMap<FString, FString>& Inputs, UPARAM(meta = (ComfyBackend = "true")) FName Backend = NAME_None);

	/**
	 * Call one Comfy Router model (for example "bfl/flux-2-pro") with its native request body.
	 * Media URLs in the result are downloaded as the job's outputs. Spends Comfy credits.
	 */
	UFUNCTION(BlueprintCallable, Category = "Comfy|Router")
	UComfyJob* RunRouterModel(const FString& ModelId, const FString& RequestJson, UPARAM(meta = (ComfyBackend = "true")) FName Backend = NAME_None);

	/** Run the hosted Tatami model. Image mode uploads the explicitly supplied local file.
	 * Both modes produce a complete tileable PBR map set. Requires permission to spend credits. */
	UFUNCTION(BlueprintCallable, Category = "Comfy|Router")
	UComfyJob* RunTatamiRouter(bool bText, const FString& Prompt, int64 Seed, const FString& ImageFile,
		UPARAM(meta = (ComfyBackend = "true")) FName Backend, bool bAllowCreditSpend);

	/** Bind typed values to a Router schema before a paid request. Requires explicit spend permission. */
	UFUNCTION(BlueprintCallable, Category = "Comfy|Router")
	UComfyJob* RunRouterModelFromSchema(const FString& SchemaJson, const FString& InputsJson, FName Backend, bool bAllowCreditSpend);

	/** Fetch a Router model's OpenAPI document (its input and output schema). */
	UFUNCTION(BlueprintCallable, Category = "Comfy|Router")
	void GetRouterModelSchema(const FString& ModelId, FComfyTextResultDelegate OnResult, UPARAM(meta = (ComfyBackend = "true")) FName Backend = NAME_None);

	/** List Router models, one page at a time. Pass the previous page's next_cursor, or empty. */
	UFUNCTION(BlueprintCallable, Category = "Comfy|Router")
	void ListRouterModels(const FString& Cursor, FComfyTextResultDelegate OnResult, UPARAM(meta = (ComfyBackend = "true")) FName Backend = NAME_None);

	/** Check that a backend answers and accepts our key. Native backends also report their node types. */
	UFUNCTION(BlueprintCallable, Category = "Comfy|Backends")
	void ProbeBackend(UPARAM(meta = (ComfyBackend = "true")) FName Backend, FComfyBackendStatusDelegate OnStatus);

	/** The last probe result for a backend. */
	UFUNCTION(BlueprintPure, Category = "Comfy|Backends")
	FComfyBackendStatus GetLastStatus(UPARAM(meta = (ComfyBackend = "true")) FName Backend) const;

	/** Query cached checks without sending a probe or accessing the network. */
	bool HasStatus(FName Name) const { return Statuses.Contains(Name.IsNone() ? GetActiveBackend() : Name); }
	bool CanUseCloudPage(const FComfyBackendProfile& Profile) const;

	UFUNCTION(BlueprintPure, Category = "Comfy|Backends")
	TArray<FName> GetBackendNames() const;

	UFUNCTION(BlueprintPure, Category = "Comfy|Backends")
	bool GetBackendProfile(UPARAM(meta = (ComfyBackend = "true")) FName Backend, FComfyBackendProfile& OutProfile) const;

	/**
	 * The profile a Backend choice on the Blueprint nodes runs on: None for Active backend, otherwise the active profile
	 * if it's that kind. Router requires an explicit choice when several exist. Other kinds use the default or first matching profile. When none is set up,
	 * a name no profile has, so the run fails and says so.
	 */
	UFUNCTION(BlueprintPure, Category = "Comfy|Backends")
	FName GetBackendForTarget(EComfyBackendTarget Target) const;

	/** The Backend choice for a profile name, for pins that held a name before the choice existed. Active for none or an unknown name. */
	static EComfyBackendTarget GetTargetForBackend(FName Backend);

	/** The backend used when a run doesn't name one. */
	UFUNCTION(BlueprintPure, Category = "Comfy|Backends")
	FName GetActiveBackend() const;

	/** Switch the active backend. In the editor, bRemember saves it to your user settings. */
	UFUNCTION(BlueprintCallable, Category = "Comfy|Backends")
	void SetActiveBackend(UPARAM(meta = (ComfyBackend = "true")) FName Backend, bool bRemember = true);

	/**
	 * Use this API key for the rest of the session, without saving it. For shipped games,
	 * prefer calling your own server, which holds the key, over putting a key in a client.
	 */
	UFUNCTION(BlueprintCallable, Category = "Comfy|Backends")
	void SetSessionApiKey(const FString& ApiKey);

	/** True when running this workflow on this backend can spend Comfy credits. */
	UFUNCTION(BlueprintPure, Category = "Comfy|Backends")
	bool SpendsCredits(UPARAM(meta = (ComfyBackend = "true")) FName Backend, const UComfyWorkflow* Workflow) const;

	/** Workflow choices from the backend, including Tatami LoRAs validated at submission on standard Cloud. Empty when unknown. */
	UFUNCTION(BlueprintPure, Category = "Comfy|Backends")
	TArray<FString> GetInputOptions(UPARAM(meta = (ComfyBackend = "true")) FName Backend, const UComfyWorkflow* Workflow, const FString& InputName) const;

	/**
	 * The value a Model input gets when nobody sets it: the first backend file matching its Prefer list.
	 * Standard Cloud can resolve unlisted Tatami LoRAs. Other unmatched preferences return an empty value.
	 */
	UFUNCTION(BlueprintPure, Category = "Comfy|Backends")
	FString GetDefaultInputValue(UPARAM(meta = (ComfyBackend = "true")) FName Backend, const UComfyWorkflow* Workflow, const FString& InputName) const;

	/** Model inputs whose file the backend doesn't have, for the values a run would use. Empty when all are there, or when the backend can't say. */
	UFUNCTION(BlueprintPure, Category = "Comfy|Backends")
	TArray<FComfyWorkflowInput> GetMissingModels(UPARAM(meta = (ComfyBackend = "true")) FName Backend, const UComfyWorkflow* Workflow, const TMap<FString, FString>& Inputs) const;

	/** One line per missing model: the file, its size and folder, and where to download it. */
	static FString DescribeMissingModels(FName Backend, const TArray<FComfyWorkflowInput>& Missing);

	/** Node classes the workflow needs that the backend doesn't have. Empty when all are there, or when the backend can't say. */
	UFUNCTION(BlueprintPure, Category = "Comfy|Backends")
	TArray<FString> GetMissingNodeClasses(UPARAM(meta = (ComfyBackend = "true")) FName Backend, const UComfyWorkflow* Workflow) const;

	/**
	 * The default workflows that ship with the plugin (Resources/Workflows), loaded as
	 * transient assets. Duplicate one into your project to customize it.
	 */
	UFUNCTION(BlueprintCallable, Category = "Comfy|Workflow")
	TArray<UComfyWorkflow*> GetBuiltInWorkflows(bool bReload = false);

	/**
	 * Fetch the workflows the Comfy for Unreal ComfyUI extension saved on a local backend
	 * (GET /comfy_unreal/workflows). Backends without the extension, and Comfy Cloud, simply have none.
	 */
	UFUNCTION(BlueprintCallable, Category = "Comfy|Workflow")
	void RefreshServerWorkflows(UPARAM(meta = (ComfyBackend = "true")) FName Backend = NAME_None);

	/** The last fetched server workflows, as transient assets. */
	UFUNCTION(BlueprintPure, Category = "Comfy|Workflow")
	TArray<UComfyWorkflow*> GetServerWorkflows() const;

	/** Tell the extension an Unreal editor is connected (POST /comfy_unreal/heartbeat). Comfy Studio sends one while it's open. */
	UFUNCTION(BlueprintCallable, Category = "Comfy|Workflow")
	void SendHeartbeat(UPARAM(meta = (ComfyBackend = "true")) FName Backend = NAME_None);

	UFUNCTION(BlueprintPure, Category = "Comfy|Jobs")
	TArray<UComfyJob*> GetJobs() const;

	UFUNCTION(BlueprintPure, Category = "Comfy|Jobs")
	UComfyJob* FindJob(const FString& JobId) const;

	UFUNCTION(BlueprintCallable, Category = "Comfy|Jobs")
	void ClearFinishedJobs();

	/** Includes saved project runs beyond the recent jobs list. Omits prompts, keys and signed URLs. */
	UFUNCTION(BlueprintCallable, Category = "Comfy|Credits")
	FString GetCreditReport(bool bCsv = false) const;

	/** Save a new CSV or JSON ledger in Saved/Comfy/Reports. */
	UFUNCTION(BlueprintCallable, Category = "Comfy|Credits")
	bool ExportCreditReport(bool bCsv, FString& OutPath) const;

	/** Stop local polling only. The remote request continues running. */
	UFUNCTION(BlueprintCallable, Category = "Comfy|Jobs")
	bool DetachJob(UComfyJob* Job, FString& Error);

	/** Recheck the original remote id and collect missing outputs. Never submits a generation. */
	UFUNCTION(BlueprintCallable, Category = "Comfy|Jobs")
	bool ResumeJob(UComfyJob* Job, FString& Error, bool bFetchVariant = false);

	/** The Comfy account signed in to Comfy Studio's Comfy Cloud page, with its free runs and credits. */
	UFUNCTION(BlueprintPure, Category = "Comfy|Backends")
	FComfyCloudAccount GetCloudAccount() const { return CloudAccount; }

	/** Ask the signed-in Comfy Cloud page to read the account again, for example after a run. */
	UFUNCTION(BlueprintCallable, Category = "Comfy|Backends")
	void RefreshCloudAccount();

	/** Called by the editor when the Comfy Cloud page reports the account. Updates Comfy Cloud's status. */
	void SetCloudAccount(const FComfyCloudAccount& Account);

	/** The signed-in page Comfy Cloud runs go through when there's no API key. Set by Comfy Studio. */
	void SetPageChannel(TSharedPtr<IComfyPageChannel> Channel);
	TSharedPtr<IComfyPageChannel> GetPageChannel() const { return PageChannel; }

	/** Named Router, actively selected Router, or the only configured Router. Never guess between accounts. */
	bool FindRouterProfile(FName Backend, FComfyBackendProfile& OutProfile) const;
	/** Human-readable source only. Browser identity never substitutes for an API key's workspace. */
	FText GetBillingIdentity(FName Backend) const;
	FString ResolveApiKey(const FComfyBackendProfile& Profile) const;
	/** Where ResolveApiKey's key comes from; OutName is the environment variable's name for Environment. */
	EComfyApiKeySource GetApiKeySource(const FComfyBackendProfile& Profile, FString& OutName) const;
	/** True when the profile's current key was refused by its backend. A different key is tried again. */
	bool IsApiKeyRefused(const FComfyBackendProfile& Profile) const;

	// C++ forms of the Router queries, which report errors as well as results.
	void GetRouterModelSchemaNative(const FString& ModelId, TFunction<void(bool, const FString&)> OnResult, FName Backend = NAME_None);
	void ListRouterModelsNative(const FString& Cursor, TFunction<void(bool, const FString&)> OnResult, FName Backend = NAME_None);

	/** Validate and quote the actual request without running it. An unknown price can be a successful response. */
	void QuoteRouterModelNative(const FString& ModelId, const FString& RequestJson,
		TFunction<void(bool, const FComfyCreditQuote&, const FString&)> Done, FName Backend = NAME_None);
	bool CheckRouterBudget(const FComfyCreditQuote& Quote, int32 Count, FString& Error) const;

	/** Studio confirms the exact body once, after any image upload and before dispatch. */
	UComfyJob* RunTatamiRouterWithQuote(bool bText, const FString& Prompt, int64 Seed, const FString& ImageFile,
		FName Backend, bool bAllowCreditSpend, TFunction<bool(const FComfyCreditQuote&)> Confirm);

	FOnComfyJobAdded OnJobAdded;
	FOnComfyBackendStatus OnBackendStatus;
	FOnComfyActiveBackendChanged OnActiveBackendChanged;
	FOnComfyServerWorkflowsChanged OnServerWorkflowsChanged;
	FOnComfyCloudAccountChanged OnCloudAccountChanged;
	/** Comfy Studio answers this by asking its Comfy Cloud page for the account again. */
	FSimpleMulticastDelegate OnCloudAccountRefreshRequested;

private:
	/**
	 * For a local profile that may look for ComfyUI, find an address that answers. bSearch tries every
	 * candidate; otherwise a remembered address is used as is. Done gets the profile with the address
	 * that answered, or the configured one and a reason when none did.
	 */
	void ResolveLocalProfile(const FComfyBackendProfile& Configured, bool bSearch, TFunction<void(const FComfyBackendProfile& Resolved, const FString& NotFound, EComfyDesktopInstall Desktop)> Done);
	void BeginUploads(UComfyJob* Job);
	void StartJob(UComfyJob* Job, const FComfyBackendProfile& Profile);
	/** Status as shown: Comfy Cloud's gets the signed-in account. */
	FComfyBackendStatus Decorate(const FComfyBackendStatus& Raw) const;
	void BroadcastCloudStatuses();

	UComfyJob* NewJob(FName Backend, const FString& Title);
	void ObserveJob(UComfyJob* Job);
	FString RecoveryScopeFor(const UComfyJob* Job, const FComfyBackendProfile& Profile, const FString& Key) const;

	TSharedPtr<IComfyBackend> GetOrCreateBackend(const FComfyBackendProfile& Profile);
	void UploadInputs(UComfyJob* Job, TSharedPtr<IComfyBackend> Backend, TArray<TPair<FString, FString>> PendingFiles, TMap<FString, TSharedPtr<class FJsonValue>> References);
	void SubmitGraph(UComfyJob* Job, TSharedPtr<IComfyBackend> Backend, const TMap<FString, TSharedPtr<class FJsonValue>>& References);
	void PollJob(UComfyJob* Job, TSharedPtr<IComfyBackend> Backend, double StartSeconds);
	void DownloadOutputs(UComfyJob* Job, TSharedPtr<IComfyBackend> Backend, int32 Index);

	void RouterPoll(UComfyJob* Job, FComfyBackendProfile Profile, FString ApiKey, FString StatusUrl, FString ResponseUrl, double StartSeconds);
	void SubmitRouterRequest(UComfyJob* Job, const FComfyBackendProfile& Profile, const FString& Key,
		const TSharedPtr<FJsonObject>& Body, TFunction<bool(const FComfyCreditQuote&)> Confirm = {});
	void DispatchRouterRequest(UComfyJob* Job, const FComfyBackendProfile& Profile, const FString& Key, const TSharedPtr<FJsonObject>& Body);
	void RouterCollect(UComfyJob* Job, FComfyBackendProfile Profile, FString ApiKey, FString ResponseUrl, double StartSeconds);

	UPROPERTY(Transient)
	TArray<TObjectPtr<UComfyJob>> Jobs;

	UPROPERTY(Transient)
	TArray<TObjectPtr<UComfyWorkflow>> BuiltInWorkflows;

	UPROPERTY(Transient)
	TArray<TObjectPtr<UComfyWorkflow>> ServerWorkflows;
	bool bBuiltInsLoaded = false;

	/** Reads the project's earlier runs from Saved/Comfy/Jobs into Jobs, oldest first. */
	void LoadJobHistory();

	TMap<FName, TSharedPtr<IComfyBackend>> BackendInstances;
	TMap<FName, FString> BackendFingerprints;
	friend class FComfyTatamiCloudTest;
	friend class FComfyRecoveryTest;
	friend class FComfyLoopbackTest;
	TMap<FName, FComfyBackendStatus> Statuses;
	FString SessionApiKey;
	FName SessionActiveBackend;
	/** Local profiles' addresses that last answered, when they differ from the configured one. */
	TMap<FName, FString> ResolvedUrls;
	FComfyCloudAccount CloudAccount;
	TSharedPtr<IComfyPageChannel> PageChannel;
	/** Per profile: a hash of the key its backend refused, and what the backend said. */
	TMap<FName, FString> RefusedKeyHashes;
	TMap<FName, FString> RefusedKeyDetails;
};
