// Copyright Comfy Org. All Rights Reserved.

#include "ComfyTatamiMap.h"
#include "HAL/PlatformFileManager.h"
#include "IImageWrapperModule.h"
#include "Modules/ModuleManager.h"

namespace ComfyTatamiRouter
{
	bool ValidateMap(const FString& Name, const FString& FilePath, FIntPoint& OutSize, FString& Error)
	{
		OutSize = FIntPoint::ZeroValue;
		Error = FString::Printf(TEXT("The Tatami %s download is missing or is not a readable PNG."), *Name);
		auto* Images = FModuleManager::GetModulePtr<IImageWrapperModule>(TEXT("ImageWrapper"));
		TUniquePtr<IFileHandle> File(FPlatformFileManager::Get().GetPlatformFile().OpenRead(*FilePath));
		const int64 Size = File ? File->Size() : 0;
		// Allow for a full 16-bit RGBA image plus PNG overhead. Bound the read
		// and inspect IHDR before ImageWrapper can allocate decoded pixels.
		if (!Images || Size < 45 || Size > 320 * 1024 * 1024) return false;
		TArray<uint8> Data;
		Data.SetNumUninitialized(int32(Size));
		static constexpr uint8 EndChunk[] = {0, 0, 0, 0, 'I', 'E', 'N', 'D', 0xae, 0x42, 0x60, 0x82};
		if (!File->Read(Data.GetData(), Size) || Images->DetectImageFormat(Data.GetData(), Size) != EImageFormat::PNG
			|| FMemory::Memcmp(Data.GetData() + 12, "IHDR", 4)
			|| FMemory::Memcmp(Data.GetData() + Size - sizeof(EndChunk), EndChunk, sizeof(EndChunk))) return false;
		const auto ReadBigEndian = [](const uint8* P)
		{
			return (uint32(P[0]) << 24) | (uint32(P[1]) << 16) | (uint32(P[2]) << 8) | uint32(P[3]);
		};
		const uint32 W = ReadBigEndian(Data.GetData() + 16);
		const uint32 H = ReadBigEndian(Data.GetData() + 20);
		if (!W || !H || W > 8192 || H > 8192 || W * H > 8192 * 4096)
		{
			Error = FString::Printf(TEXT("The Tatami %s PNG has invalid or oversized dimensions."), *Name);
			return false;
		}
		FImage Image;
		if (!Images->DecompressImage(Data.GetData(), Size, Image) || Image.NumSlices != 1
			|| Image.SizeX != int32(W) || Image.SizeY != int32(H)) return false;
		if (Name == TEXT("height") && Image.Format != ERawImageFormat::G16)
		{
			Error = TEXT("Tatami height requires a 16-bit grayscale PNG.");
			return false;
		}
		OutSize = FIntPoint(Image.SizeX, Image.SizeY);
		Error.Reset();
		return true;
	}
}
