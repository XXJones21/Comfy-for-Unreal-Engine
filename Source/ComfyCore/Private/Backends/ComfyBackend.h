// Copyright Comfy Org. All Rights Reserved.

#pragma once

#include "CoreMinimal.h"
#include "ComfyTypes.h"
#include "ComfyHttp.h"

class UComfyJob;
class FJsonObject;
class FJsonValue;

enum class EComfyPollResult : uint8
{
	Pending,
	Done,
	Failed,
	Canceled,
};

/**
 * A service that runs API-format workflow graphs. One instance per backend profile.
 * All callbacks run on the game thread.
 */
class IComfyBackend : public TSharedFromThis<IComfyBackend>
{
public:
	using FUploadCallback = TFunction<void(bool bOk, TSharedPtr<FJsonValue> GraphValue, const FString& Error)>;
	using FResultCallback = TFunction<void(bool bOk, const FString& Error)>;
	using FPollCallback = TFunction<void(EComfyPollResult Result, const FString& Error, float NextPollSeconds)>;

	IComfyBackend(const FComfyBackendProfile& InProfile, const FString& InApiKey)
		: Profile(InProfile), ApiKey(InApiKey)
	{
		Profile.BaseUrl.RemoveFromEnd(TEXT("/"));
	}
	virtual ~IComfyBackend() = default;

	virtual void Probe(TFunction<void(const FComfyBackendStatus&)> Callback) = 0;

	/** Upload a local file and return the value to put in the graph in place of a filename. */
	virtual void UploadFile(const FString& LocalPath, FUploadCallback Callback) = 0;

	/** Submit a built graph. Sets Job->RemoteId on success. */
	virtual void Submit(UComfyJob* Job, const TSharedRef<FJsonObject>& Graph, FResultCallback Callback) = 0;

	/** Check on a submitted job, update its progress, and on Done fill Job->Outputs with remote references. */
	virtual void Poll(UComfyJob* Job, FPollCallback Callback) = 0;

	/** Download one output to OutputFile.LocalPath. */
	virtual void Download(const FComfyOutputFile& OutputFile, FResultCallback Callback) = 0;

	virtual void CancelJob(UComfyJob* Job) = 0;

	const FComfyBackendProfile& GetProfile() const { return Profile; }
	bool HasApiKey() const { return !ApiKey.IsEmpty(); }

protected:
	FComfyBackendProfile Profile;
	FString ApiKey;
};

/** Stock ComfyUI routes (Comfy Desktop, portable, manual installs). */
class FComfyNativeBackend : public IComfyBackend
{
public:
	FComfyNativeBackend(const FComfyBackendProfile& InProfile, const FString& InApiKey);
	virtual ~FComfyNativeBackend() override;

	virtual void Probe(TFunction<void(const FComfyBackendStatus&)> Callback) override;
	virtual void UploadFile(const FString& LocalPath, FUploadCallback Callback) override;
	virtual void Submit(UComfyJob* Job, const TSharedRef<FJsonObject>& Graph, FResultCallback Callback) override;
	virtual void Poll(UComfyJob* Job, FPollCallback Callback) override;
	virtual void Download(const FComfyOutputFile& OutputFile, FResultCallback Callback) override;
	virtual void CancelJob(UComfyJob* Job) override;

private:
	void EnsureSocket();
	void HandleSocketMessage(const FString& Message);

	FString ClientId;
	TSharedPtr<class IWebSocket> Socket;
	TMap<FString, TWeakObjectPtr<UComfyJob>> JobsByPromptId;
};

/**
 * Comfy Cloud through the signed-in Comfy Studio page, for when there's no API key. Each call runs in
 * the page with the page's sign-in (see IComfyPageChannel and Resources/Bridge/comfy_unreal_page.js).
 */
class FComfyPageBackend : public IComfyBackend
{
public:
	FComfyPageBackend(const FComfyBackendProfile& InProfile, const TSharedRef<class IComfyPageChannel>& InChannel);

	virtual void Probe(TFunction<void(const FComfyBackendStatus&)> Callback) override;
	virtual void UploadFile(const FString& LocalPath, FUploadCallback Callback) override;
	virtual void Submit(UComfyJob* Job, const TSharedRef<FJsonObject>& Graph, FResultCallback Callback) override;
	virtual void Poll(UComfyJob* Job, FPollCallback Callback) override;
	virtual void Download(const FComfyOutputFile& OutputFile, FResultCallback Callback) override;
	virtual void CancelJob(UComfyJob* Job) override;

private:
	TWeakPtr<class IComfyPageChannel> Channel;
};

namespace ComfyBackendShared
{
	/** Read a native or API v2 object_info response. An empty catalog differs from an unreadable one. */
	void ReadCatalog(const TSharedPtr<FJsonObject>& Info, FComfyBackendStatus& Status);
	/** Only string IDs that can identify one resource may become remote job or asset references. */
	bool ReadId(const TSharedPtr<FJsonObject>& Object, const TCHAR* Key, FString& Id);
	/** A single local filename, never a remote path or a reserved job record. */
	FString SafeFileName(const FString& Name);
	/** Apply the submitted workflow's output names, roles and import settings, and assign unique paths. */
	void BindOutputs(UComfyJob* Job, TArray<FComfyOutputFile>& Files);
	/** Write a text result to the same job folder used for downloaded files. */
	void SaveText(const FComfyOutputFile& File, IComfyBackend::FResultCallback Callback);

	/** Files from a ComfyUI node-outputs object ({node id: {images: [{filename, subfolder, type}], ...}}), named by the job's manifest. */
	TArray<FComfyOutputFile> CollectOutputs(UComfyJob* Job, const TSharedPtr<FJsonObject>& NodeOutputs);
}

namespace ComfyApiV2
{
	ComfyHttp::FHeaders WriteHeaders(const FComfyBackendProfile& Profile, ComfyHttp::FHeaders Headers);
	float RetryDelay(const ComfyHttp::FResponse& Response, double RemainingSeconds);
	bool ParseOutputs(UComfyJob* Job, const TSharedPtr<FJsonObject>& Snapshot);
	EComfyPollResult ParseStatus(const FString& Status);
}

/** Comfy API v2: Comfy Cloud, Comfy API deployments, and comfy-api-proxy. */
class FComfyApiV2Backend : public IComfyBackend
{
public:
	using IComfyBackend::IComfyBackend;

	virtual void Probe(TFunction<void(const FComfyBackendStatus&)> Callback) override;
	virtual void UploadFile(const FString& LocalPath, FUploadCallback Callback) override;
	virtual void Submit(UComfyJob* Job, const TSharedRef<FJsonObject>& Graph, FResultCallback Callback) override;
	virtual void Poll(UComfyJob* Job, FPollCallback Callback) override;
	virtual void Download(const FComfyOutputFile& OutputFile, FResultCallback Callback) override;
	virtual void CancelJob(UComfyJob* Job) override;

private:
	ComfyHttp::FHeaders AuthHeaders() const;
	void SubmitAttempt(UComfyJob* Job, const TSharedRef<FJsonObject>& Body, const ComfyHttp::FHeaders& Headers,
		double Deadline, FResultCallback Callback);
	TMap<FString, FString> SelfUrls;
	TMap<FString, FString> CancelUrls;
};
