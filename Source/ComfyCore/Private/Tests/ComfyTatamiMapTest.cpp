// Copyright Comfy Org. All Rights Reserved.

#include "ComfyTatamiMap.h"

#if WITH_DEV_AUTOMATION_TESTS

#include "HAL/FileManager.h"
#include "IImageWrapperModule.h"
#include "Misc/AutomationTest.h"
#include "Misc/FileHelper.h"
#include "Misc/Paths.h"
#include "Misc/ScopeExit.h"
#include "Modules/ModuleManager.h"

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FComfyTatamiMapTest, "Comfy.Router.Tatami.DownloadedMap",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FComfyTatamiMapTest::RunTest(const FString& Parameters)
{
	using ComfyTatamiRouter::ValidateMap;
	auto& Images = FModuleManager::LoadModuleChecked<IImageWrapperModule>(TEXT("ImageWrapper"));
	const FString Directory = FPaths::AutomationTransientDir();
	if (!IFileManager::Get().MakeDirectory(*Directory, true)) return false;
	const FString Path = Directory / (FGuid::NewGuid().ToString() + TEXT(".png"));
	ON_SCOPE_EXIT { IFileManager::Get().Delete(*Path); };
	FIntPoint Size(1, 1);
	FString Error;
	TestFalse(TEXT("Missing download"), ValidateMap(TEXT("normal"), Path, Size, Error));
	TestTrue(TEXT("Failure clears dimensions and hides path"), Size == FIntPoint::ZeroValue && !Error.IsEmpty() && !Error.Contains(Path));
	if (!FFileHelper::SaveStringToFile(FString::ChrN(100, TEXT('x')), *Path)) return false;
	TestFalse(TEXT("Successful HTTP response containing text"), ValidateMap(TEXT("ao"), Path, Size, Error));

	TArray64<uint8> Encoded;
	auto WriteImage = [&](ERawImageFormat::Type Format, int32 Width)
	{
		FImage Image(Width, 64, Format);
		FMemory::Memzero(Image.RawData.GetData(), Image.RawData.Num());
		Encoded.Reset();
		return Images.CompressImage(Encoded, EImageFormat::PNG, Image)
			&& FFileHelper::SaveArrayToFile(Encoded, *Path);
	};
	if (!TestTrue(TEXT("Write color fixture"), WriteImage(ERawImageFormat::BGRA8, 96))) return false;
	for (const TCHAR* Name : {TEXT("basecolor"), TEXT("normal"), TEXT("texture")})
	{
		TestTrue(TEXT("8-bit color or source"), ValidateMap(Name, Path, Size, Error));
		TestTrue(TEXT("Actual dimensions"), Size == FIntPoint(96, 64) && Error.IsEmpty());
	}
	TestFalse(TEXT("Color is not height"), ValidateMap(TEXT("height"), Path, Size, Error));
	if (!TestTrue(TEXT("Write mask fixture"), WriteImage(ERawImageFormat::G8, 64))) return false;
	TestTrue(TEXT("8-bit roughness"), ValidateMap(TEXT("roughness"), Path, Size, Error));
	TestFalse(TEXT("8-bit height"), ValidateMap(TEXT("height"), Path, Size, Error));
	if (!TestTrue(TEXT("Write height fixture"), WriteImage(ERawImageFormat::G16, 64))) return false;
	TestTrue(TEXT("16-bit grayscale height"), ValidateMap(TEXT("height"), Path, Size, Error));
	TestTrue(TEXT("Map size independent of source"), Size == FIntPoint(64, 64));
	Encoded[16] = 1;
	if (!FFileHelper::SaveArrayToFile(Encoded, *Path)) return false;
	TestFalse(TEXT("Oversized IHDR rejected before decode"), ValidateMap(TEXT("height"), Path, Size, Error));
	TestTrue(TEXT("Dimension error"), Error.Contains(TEXT("dimensions")));
	Encoded[16] = 0;
	Encoded.SetNum(Encoded.Num() - 1);
	if (!FFileHelper::SaveArrayToFile(Encoded, *Path)) return false;
	TestFalse(TEXT("Truncated PNG"), ValidateMap(TEXT("height"), Path, Size, Error));
	return true;
}

#endif
