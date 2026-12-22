// Copyright Comfy Org. All Rights Reserved.
#pragma once

#include "ComfyCredentialVault.h"
#include "ComfySettings.h"

#if WITH_EDITOR && (PLATFORM_WINDOWS || PLATFORM_MAC)
namespace ComfyCredentialVault
{
	FString ProjectTarget(FString ProjectFile);

	struct FStore
	{
		virtual ~FStore() = default;
		virtual ERead Load(FString& Out) const = 0;
		virtual bool Set(const FString& Value) = 0;
		virtual bool DeleteKey() = 0;
		virtual FString LegacyKey() const = 0;
		virtual bool DeleteLegacy() = 0;
	};

#if WITH_DEV_AUTOMATION_TESTS
	TUniquePtr<FStore> CreateTestStore(const FGuid& RunId, const FString& TestIni);
#endif

	// Cache once per editor process instead of polling the keychain on every Slate tick.
	struct FProjectKey
	{
		using EState = EComfySavedApiKeyState;
		FString Value;
		EState State = EState::Empty;
		FStore& Store;

		explicit FProjectKey(FStore& InStore);
		bool Save(FString Key);
		bool Clear();
	};
}
#endif
