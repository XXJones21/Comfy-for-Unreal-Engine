// Copyright Comfy Org. All Rights Reserved.

#include "ComfyTatamiUpload.h"
#include "ComfyBackend.h"
#include "ComfyJob.h"
#include "Dom/JsonObject.h"
#include "HAL/PlatformFileManager.h"
#include "IImageWrapperModule.h"
#include "Misc/Paths.h"
#include "Modules/ModuleManager.h"
#if WITH_DEV_AUTOMATION_TESTS
#include "Misc/CommandLine.h"
#include "Misc/Parse.h"
#endif

namespace ComfyTatamiUpload
{
	static constexpr int32 MaxBytes = 25 * 1024 * 1024;

	FString AssetsUrl(const FString& BaseUrl, int32 LoopbackTestPort)
	{
		if (!ComfyHttp::IsValidBaseUrl(BaseUrl)) return {};
		FString Base = BaseUrl;
		Base.RemoveFromEnd(TEXT("/"));
		if (Base.Equals(TEXT("https://api.comfy.org"), ESearchCase::IgnoreCase))
			return TEXT("https://cloud.comfy.org/api/v2/assets");

#if WITH_DEV_AUTOMATION_TESTS
		// Only the explicitly enabled loopback fixture may use its own asset endpoint.
		if (LoopbackTestPort > 0 && LoopbackTestPort <= 65535
			&& ComfyHttp::IsSameOrigin(Base, FString::Printf(TEXT("http://127.0.0.1:%d"), LoopbackTestPort)))
			return Base + TEXT("/api/v2/assets");
#endif
		return {};
	}

	// UE 5.9 ImageWrapper has no WebP reader. Read the RIFF canvas or first frame
	// dimensions without decoding or rewriting the original compressed bytes.
	static bool WebPSize(const TArray<uint8>& Bytes, int64& Width, int64& Height)
	{
		const uint8* Data = Bytes.GetData();
		if (Bytes.Num() < 26 || FMemory::Memcmp(Data, "RIFF", 4) || FMemory::Memcmp(Data + 8, "WEBP", 4)) return false;
		const auto Read24 = [](const uint8* P) { return uint32(P[0]) | (uint32(P[1]) << 8) | (uint32(P[2]) << 16); };
		const auto Read32 = [&Read24](const uint8* P) { return Read24(P) | (uint32(P[3]) << 24); };
		const uint32 Length = uint32(Bytes.Num());
		if (Read32(Data + 4) != Length - 8) return false;

		// VP8X is only a canvas header. Skip metadata and alpha chunks and make
		// sure a still frame actually exists and agrees with the declared size.
		const bool bExtended = !FMemory::Memcmp(Data + 12, "VP8X", 4);
		if (bExtended)
		{
			if (Length < 30 || Read32(Data + 16) != 10) return false;
			Width = 1 + Read24(Data + 24);
			Height = 1 + Read24(Data + 27);
		}
		for (uint32 Offset = bExtended ? 30 : 12; Offset + 8 <= Length;)
		{
			const uint8* Chunk = Data + Offset;
			const uint8* Frame = Chunk + 8;
			const uint32 Size = Read32(Chunk + 4);
			if (Size > Length - Offset - 8) return false;
			Offset += 8 + Size + (Size & 1); // RIFF chunks are padded to even lengths.
			if (Offset > Length) return false;
			int64 FrameWidth, FrameHeight;
			if (!FMemory::Memcmp(Chunk, "VP8L", 4))
			{
				if (Size <= 5 || Frame[0] != 0x2f) return false;
				const uint32 Bits = Read32(Frame + 1);
				if (Bits >> 29) return false;
				FrameWidth = 1 + (Bits & 0x3fff);
				FrameHeight = 1 + ((Bits >> 14) & 0x3fff);
			}
			else if (!FMemory::Memcmp(Chunk, "VP8 ", 4))
			{
				if (Size <= 10 || (Frame[0] & 1) || Frame[3] != 0x9d || Frame[4] != 1 || Frame[5] != 0x2a) return false;
				FrameWidth = (Frame[6] | (Frame[7] << 8)) & 0x3fff;
				FrameHeight = (Frame[8] | (Frame[9] << 8)) & 0x3fff;
			}
			else if (!bExtended) return false;
			else if (!FMemory::Memcmp(Chunk, "ANMF", 4))
			{
				// Animated frames are subrectangles of the extended canvas.
				return (Data[20] & 2) && Size >= 30
					&& 2 * Read24(Frame) + 1 + Read24(Frame + 6) <= Width
					&& 2 * Read24(Frame + 3) + 1 + Read24(Frame + 9) <= Height;
			}
			else continue;
			if (bExtended) return Width == FrameWidth && Height == FrameHeight;
			Width = FrameWidth;
			Height = FrameHeight;
			return true;
		}
		return false;
	}

	bool InspectImage(const TArray<uint8>& Bytes, FString& ContentType, FString& Error)
	{
		ContentType.Reset();
		Error.Reset();
		if (Bytes.IsEmpty() || Bytes.Num() > MaxBytes)
		{
			Error = TEXT("Choose a nonempty image up to 25 MiB for Tatami on Router.");
			return false;
		}
		int64 Width = 0, Height = 0;
		if (WebPSize(Bytes, Width, Height))
		{
			ContentType = TEXT("image/webp");
		}
		else
		{
			auto& Images = FModuleManager::LoadModuleChecked<IImageWrapperModule>(TEXT("ImageWrapper"));
			const EImageFormat Format = Images.DetectImageFormat(Bytes.GetData(), Bytes.Num());
			if (Format == EImageFormat::PNG || Format == EImageFormat::JPEG || Format == EImageFormat::GrayscaleJPEG)
			{
				auto Wrapper = Images.CreateImageWrapper(Format);
				if (Wrapper && Wrapper->SetCompressed(Bytes.GetData(), Bytes.Num()))
				{
					Width = Wrapper->GetWidth();
					Height = Wrapper->GetHeight();
					ContentType = Format == EImageFormat::PNG ? TEXT("image/png") : TEXT("image/jpeg");
				}
			}
		}
		if (ContentType.IsEmpty())
		{
			Error = TEXT("Tatami on Router requires a readable PNG, JPEG or WebP image.");
			return false;
		}
		if (Width < 64 || Height < 64 || Width > 8192 || Height > 8192 || Width * Height > 32000000)
		{
			Error = TEXT("Tatami on Router needs 64 to 8192 pixels per side and at most 32 megapixels.");
			return false;
		}
		return true;
	}

	static bool IsAssetResponse(const ComfyHttp::FResponse& Response, const FString& Endpoint)
	{
		return Response.IsOk() && Response.Json && Response.Raw
			&& ComfyHttp::IsSameOrigin(Endpoint, Response.Raw->GetEffectiveURL());
	}

	void Upload(UComfyJob* Job, const FComfyBackendProfile& Router, const FString& Key, const FString& LocalFile,
		TFunction<void(const FString&, const FString&)> Done)
	{
		if (!Job || Job->IsFinished()) return;
		int32 LoopbackTestPort = 0;
#if WITH_DEV_AUTOMATION_TESTS
		FParse::Value(FCommandLine::Get(), TEXT("ComfyLoopbackTestPort="), LoopbackTestPort);
#endif
		const FString Endpoint = AssetsUrl(Router.BaseUrl, LoopbackTestPort);
		if (Endpoint.IsEmpty() || Router.Kind != EComfyBackendKind::Router || Key.IsEmpty()
			|| !Router.bAllowCreditSpend || !Job->bAllowCreditSpend)
		{
			Done({}, TEXT("Image to Material needs the official Comfy Router profile, a valid key and permission to spend credits."));
			return;
		}
		if (LocalFile.IsEmpty() || FPaths::IsRelative(LocalFile))
		{
			Done({}, TEXT("Choose a local image for Tatami on Router."));
			return;
		}

		// Bound the allocation before reading. Inspect the same bytes that will be uploaded.
		TUniquePtr<IFileHandle> File(FPlatformFileManager::Get().GetPlatformFile().OpenRead(*LocalFile));
		const int64 Size = File ? File->Size() : 0;
		if (Size <= 0 || Size > MaxBytes)
		{
			Done({}, TEXT("Choose a readable, nonempty image up to 25 MiB for Tatami on Router."));
			return;
		}
		TArray<uint8> Bytes;
		Bytes.SetNumUninitialized(int32(Size));
		if (!File->Read(Bytes.GetData(), Size))
		{
			Done({}, TEXT("Couldn't read the selected image for Tatami on Router."));
			return;
		}
		FString Mime, Error;
		if (!InspectImage(Bytes, Mime, Error))
		{
			Done({}, Error);
			return;
		}

		// Keep the user's filename and path out of multipart headers and Cloud storage.
		const FString Name = TEXT("tatami-") + FGuid::NewGuid().ToString(EGuidFormats::Digits) + TEXT(".") + Mime.Mid(6);
		const ComfyHttp::FHeaders Auth = { { TEXT("Authorization"), TEXT("Bearer ") + Key } };
		const TArray<ComfyHttp::FMultipartField> Fields = {
			{TEXT("content_type"), Mime}, {TEXT("file_path"), Name}, {TEXT("tags"), TEXT("input")} };
		TWeakObjectPtr<UComfyJob> WeakJob = Job;
		Job->SetState(EComfyJobState::Uploading);
		if (Job->IsFinished()) return;
		ComfyHttp::SendMultipart(Endpoint, ComfyApiV2::WriteHeaders(Router, Auth), Fields, TEXT("file"), Name, Mime, Bytes,
			[WeakJob, Endpoint, Auth, Done = MoveTemp(Done)](const ComfyHttp::FResponse& Uploaded)
		{
			if (!WeakJob.IsValid() || WeakJob->IsFinished()) return;
			FString Id;
			if (!IsAssetResponse(Uploaded, Endpoint) || !ComfyBackendShared::ReadId(Uploaded.Json, TEXT("id"), Id))
			{
				Done({}, FString::Printf(TEXT("Tatami image upload failed (HTTP %d). Check the image and API key."), Uploaded.Code));
				return;
			}
			ComfyHttp::Send(TEXT("GET"), Endpoint + TEXT("/") + ComfyHttp::UrlEncode(Id), Auth,
				[WeakJob, Endpoint, Done](const ComfyHttp::FResponse& Asset)
			{
				if (!WeakJob.IsValid() || WeakJob->IsFinished()) return;
				FString Url;
				if (!IsAssetResponse(Asset, Endpoint) || !Asset.Json->HasTypedField<EJson::String>(TEXT("url"))
					|| !Asset.Json->TryGetStringField(TEXT("url"), Url) || ComfyHttp::Origin(Url).IsEmpty()
					|| (!Url.StartsWith(TEXT("https://")) && !(ComfyHttp::IsLoopback(Endpoint) && ComfyHttp::IsLoopback(Url))))
				{
					Done({}, FString::Printf(TEXT("Couldn't obtain a Comfy storage link for the Tatami image (HTTP %d)."), Asset.Code));
					return;
				}
				Done(Url, {});
			});
		});
	}
}
