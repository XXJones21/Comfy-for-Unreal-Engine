// Copyright Comfy Org. All Rights Reserved.

#include "Backends/ComfyTatamiUpload.h"

#if WITH_DEV_AUTOMATION_TESTS

#include "ComfyJob.h"
#include "IImageWrapperModule.h"
#include "Misc/AutomationTest.h"
#include "Modules/ModuleManager.h"

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FComfyTatamiUploadTest, "Comfy.Router.Tatami.Upload",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FComfyTatamiUploadTest::RunTest(const FString& Parameters)
{
	using namespace ComfyTatamiUpload;
	TestEqual(TEXT("Official assets host"), AssetsUrl(TEXT("https://api.comfy.org/")), FString(TEXT("https://cloud.comfy.org/api/v2/assets")));
	TestEqual(TEXT("Local test server keeps the mount"), AssetsUrl(TEXT("http://127.0.0.1:40123/router"), 40123),
		FString(TEXT("http://127.0.0.1:40123/router/api/v2/assets")));
	TestTrue(TEXT("No automatic local upload"), AssetsUrl(TEXT("http://127.0.0.1:40123/router")).IsEmpty());
	TestTrue(TEXT("Test fixture port mismatch"), AssetsUrl(TEXT("http://127.0.0.1:40123/router"), 40124).IsEmpty());
	for (const TCHAR* Invalid : { TEXT("http://api.comfy.org"), TEXT("https://api.comfy.org.evil.test"), TEXT("https://example.test"),
		TEXT("https://api.comfy.org@other.test"), TEXT("http://127.0.0.1.example.test"), TEXT("http://127.0.0.1:0/test") })
	{
		TestTrue(TEXT("No upload to custom origin"), AssetsUrl(Invalid).IsEmpty());
	}

	auto& Images = FModuleManager::LoadModuleChecked<IImageWrapperModule>(TEXT("ImageWrapper"));
	TArray<FColor> Pixels;
	Pixels.Init(FColor::Blue, 64 * 64);
	FString Mime, Error;
	for (EImageFormat Format : { EImageFormat::PNG, EImageFormat::JPEG })
	{
		TArray64<uint8> Encoded;
		if (!TestTrue(TEXT("Encode image"), Images.CompressImage(Encoded, Format, FImageView(Pixels.GetData(), 64, 64)))) return false;
		const TArray<uint8> Data(Encoded.GetData(), int32(Encoded.Num()));
		TestTrue(TEXT("Accept 64 px images"), InspectImage(Data, Mime, Error));
		TestEqual(TEXT("MIME by content"), Mime, FString(Format == EImageFormat::PNG ? TEXT("image/png") : TEXT("image/jpeg")));
	}

	// Synthetic WebP headers exercise dimension checks without allocating large pixel buffers.
	TestTrue(TEXT("VP8"), InspectImage({'R','I','F','F',24,0,0,0,'W','E','B','P',
		'V','P','8',' ',12,0,0,0,0,0,0,0x9d,1,0x2a,64,0,64,0,0,0}, Mime, Error));
	TestTrue(TEXT("VP8L"), InspectImage({'R','I','F','F',18,0,0,0,'W','E','B','P',
		'V','P','8','L',6,0,0,0,0x2f,63,0xc0,15,0,0}, Mime, Error));
	auto Extended = [](int32 W, int32 H)
	{
		TArray<uint8> Data = {'R','I','F','F',36,0,0,0,'W','E','B','P','V','P','8','X',10,0,0,0};
		Data.SetNumZeroed(30);
		for (int32 i = 0; i < 3; ++i)
		{
			Data[24 + i] = uint8((W - 1) >> (8 * i));
			Data[27 + i] = uint8((H - 1) >> (8 * i));
		}
		const uint32 Bits = uint32(W - 1) | (uint32(H - 1) << 14);
		Data.Append({'V','P','8','L',6,0,0,0,0x2f,uint8(Bits),uint8(Bits >> 8),uint8(Bits >> 16),uint8(Bits >> 24),0});
		return Data;
	};
	TestTrue(TEXT("WebP maximum side"), InspectImage(Extended(8192, 64), Mime, Error));
	TestEqual(TEXT("WebP MIME"), Mime, FString(TEXT("image/webp")));
	TestTrue(TEXT("32 MP"), InspectImage(Extended(8000, 4000), Mime, Error));
	TestFalse(TEXT("Over 32 MP"), InspectImage(Extended(8000, 4001), Mime, Error));
	TestFalse(TEXT("Short side"), InspectImage(Extended(63, 256), Mime, Error));
	TestFalse(TEXT("Long side"), InspectImage(Extended(256, 8193), Mime, Error));
	TArray<uint8> Truncated = Extended(256, 256);
	Truncated[24] = 0;
	TestFalse(TEXT("WebP frame disagrees with canvas"), InspectImage(Truncated, Mime, Error));
	Truncated[34] = 255;
	TestFalse(TEXT("WebP chunk overflows file"), InspectImage(Truncated, Mime, Error));
	Truncated.SetNum(29);
	TestFalse(TEXT("Truncated WebP"), InspectImage(Truncated, Mime, Error));
	TArray<uint8> Large;
	Large.SetNumZeroed(25 * 1024 * 1024 + 1);
	TestFalse(TEXT("File exceeds 25 MiB"), InspectImage(Large, Mime, Error));
	TestTrue(TEXT("Size check runs before format detection"), Error.Contains(TEXT("25 MiB")));

	FComfyBackendProfile Profile;
	Profile.Kind = EComfyBackendKind::Router;
	Profile.BaseUrl = TEXT("https://api.comfy.org");
	auto* Job = NewObject<UComfyJob>();
	auto Callback = [&Error](const FString&, const FString& Message) { Error = Message; };
	Error.Reset();
	Job->bAllowCreditSpend = false;
	Upload(Job, Profile, TEXT("fake-secret"), TEXT("private-image.png"), Callback);
	TestTrue(TEXT("Check spending before file access"), Error.Contains(TEXT("permission")));
	TestFalse(TEXT("No credential or file in error"), Error.Contains(TEXT("fake-secret")) || Error.Contains(TEXT("private-image")));
	Error.Reset();
	Job->State = EComfyJobState::Canceled;
	Upload(Job, Profile, TEXT("fake-secret"), TEXT("private-image.png"), Callback);
	TestTrue(TEXT("No callback after cancellation"), Error.IsEmpty());
	return true;
}

#endif
