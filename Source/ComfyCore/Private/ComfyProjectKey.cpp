// Copyright Comfy Org. All Rights Reserved.
#include "ComfyProjectKey.h"

#if WITH_EDITOR && (PLATFORM_WINDOWS || PLATFORM_MAC)
#include "Misc/ConfigCacheIni.h"
#include "Misc/Paths.h"
#include "Misc/SecureHash.h"

namespace ComfyCredentialVault
{
	FString ProjectTarget(FString ProjectFile)
	{
		ProjectFile = FPaths::ConvertRelativePathToFull(ProjectFile);
		FPaths::NormalizeFilename(ProjectFile);
		FPaths::CollapseRelativeDirectories(ProjectFile);
#if PLATFORM_WINDOWS
		ProjectFile.ToLowerInline();
#endif
		// This digest is a stable label for the project file, not a hash of the API key.
		const FTCHARToUTF8 Path(*ProjectFile);
		return TEXT("ComfyUnreal/ApiKey/") + FMD5::HashBytes(reinterpret_cast<const uint8*>(Path.Get()), Path.Length());
	}

	static bool IsValidKey(const FString& Key)
	{
		if (Key.IsEmpty()) return false;
		for (TCHAR C : Key)
		{
			if (C <= 32 || C > 126) return false;
		}
		return true;
	}

	FProjectKey::FProjectKey(FStore& InStore) : Store(InStore)
	{
		const FString Legacy = Store.LegacyKey();
		const ERead Result = Store.Load(Value);
		if (Result == ERead::Error || (Result == ERead::Found && !IsValidKey(Value)))
		{
			Value.Reset();
			State = Legacy.IsEmpty() ? EState::Unavailable : EState::LegacyPending;
			return;
		}
		if (Result == ERead::Found)
		{
			// Never overwrite a newer vault entry with a restored .ini backup.
			State = Legacy.IsEmpty() || (Legacy.Equals(Value, ESearchCase::CaseSensitive) && Store.DeleteLegacy())
				? EState::Saved : EState::LegacyPending;
		}
		else if (!Legacy.IsEmpty() && !Save(Legacy))
		{
			State = EState::LegacyPending;
		}
	}

	bool FProjectKey::Save(FString Key)
	{
		Key.TrimStartAndEndInline();
		if (!IsValidKey(Key) || !Store.Set(Key)) return false;
		FString Verified;
		if (Store.Load(Verified) != ERead::Found || !Verified.Equals(Key, ESearchCase::CaseSensitive))
		{
			Value.Reset();
			State = EState::Unavailable;
			return false;
		}
		Value = MoveTemp(Verified);
		State = Store.DeleteLegacy() ? EState::Saved : EState::LegacyPending;
		return true;
	}

	bool FProjectKey::Clear()
	{
		// Remove old preferences first so a deleted key cannot be migrated back at startup.
		if (!Store.DeleteLegacy() || !Store.DeleteKey()) return false;
		Value.Reset();
		State = EState::Empty;
		return true;
	}

	struct FEditorStore final : FStore
	{
		const FString Target;
		const FString Ini;

		FEditorStore(FString InTarget, const FString& InIni) : Target(MoveTemp(InTarget)), Ini(InIni) {}

		virtual ERead Load(FString& Out) const override { return Read(Target, Out); }
		virtual bool Set(const FString& Value) override { return Write(Target, Value); }
		virtual bool DeleteKey() override { return Remove(Target); }

		virtual FString LegacyKey() const override
		{
			// Read only this user's generated file. Ignore defaults supplied by a shared project.
			FString Old;
			if (FPaths::FileExists(Ini))
			{
				FConfigFile File;
				File.Read(Ini);
				File.GetString(TEXT("/Script/ComfyCore.ComfyUserSettings"), TEXT("ApiKey"), Old);
			}
			return Old.TrimStartAndEnd();
		}

		virtual bool DeleteLegacy() override
		{
			if (LegacyKey().IsEmpty()) return true;
			GConfig->RemoveKey(TEXT("/Script/ComfyCore.ComfyUserSettings"), TEXT("ApiKey"), Ini);
			GConfig->Flush(false, Ini);
			return LegacyKey().IsEmpty();
		}
	};

#if WITH_DEV_AUTOMATION_TESTS
	TUniquePtr<FStore> CreateTestStore(const FGuid& RunId, const FString& TestIni)
	{
		const FString Target = TEXT("ComfyUnreal/Automation/") + ProjectTarget(FPaths::GetProjectFilePath())
			+ TEXT("/") + RunId.ToString(EGuidFormats::Digits);
		return MakeUnique<FEditorStore>(Target, TestIni);
	}
#endif

	static FProjectKey* Current()
	{
		if (!GIsEditor || !GConfig || !FPaths::IsProjectFilePathSet() || IsRunningCommandlet()) return nullptr;
		static FEditorStore Store(ProjectTarget(FPaths::GetProjectFilePath()), GEditorPerProjectIni);
		static FProjectKey Key(Store);
		return &Key;
	}
}
#endif

FString UComfyUserSettings::GetSavedApiKey()
{
#if WITH_EDITOR && (PLATFORM_WINDOWS || PLATFORM_MAC)
	if (const auto* Key = ComfyCredentialVault::Current()) return Key->Value;
#endif
	return {};
}

EComfySavedApiKeyState UComfyUserSettings::GetSavedApiKeyState()
{
#if WITH_EDITOR && (PLATFORM_WINDOWS || PLATFORM_MAC)
	if (const auto* Key = ComfyCredentialVault::Current()) return Key->State;
#endif
	return EComfySavedApiKeyState::Unavailable;
}

bool UComfyUserSettings::SaveApiKey(const FString& Value)
{
#if WITH_EDITOR && (PLATFORM_WINDOWS || PLATFORM_MAC)
	if (auto* Key = ComfyCredentialVault::Current()) return Key->Save(Value);
#endif
	return false;
}

bool UComfyUserSettings::ClearSavedApiKey()
{
#if WITH_EDITOR && (PLATFORM_WINDOWS || PLATFORM_MAC)
	if (auto* Key = ComfyCredentialVault::Current()) return Key->Clear();
#endif
	return false;
}
