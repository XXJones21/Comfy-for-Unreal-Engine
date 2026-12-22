// Copyright Comfy Org. All Rights Reserved.
#include "ComfyCredentialVault.h"

#if WITH_EDITOR && PLATFORM_WINDOWS
#include "Windows/WindowsHWrapper.h"
#include "Windows/AllowWindowsPlatformTypes.h"
#include <wincred.h>
#include "Windows/HideWindowsPlatformTypes.h"

namespace ComfyCredentialVault
{
	ERead Read(const FString& Target, FString& Key)
	{
		PCREDENTIALW Entry = nullptr;
		if (!::CredReadW(*Target, CRED_TYPE_GENERIC, 0, &Entry))
		{
			return ::GetLastError() == ERROR_NOT_FOUND ? ERead::Missing : ERead::Error;
		}
		const bool bValid = Entry->CredentialBlob && Entry->CredentialBlobSize > 0
			&& Entry->CredentialBlobSize <= CRED_MAX_CREDENTIAL_BLOB_SIZE;
		if (bValid)
		{
			const FUTF8ToTCHAR Text(reinterpret_cast<const ANSICHAR*>(Entry->CredentialBlob), Entry->CredentialBlobSize);
			Key = FString(Text.Length(), Text.Get());
			FMemory::Memzero(Entry->CredentialBlob, Entry->CredentialBlobSize);
		}
		::CredFree(Entry);
		return bValid ? ERead::Found : ERead::Error;
	}

	bool Write(const FString& Target, const FString& Key)
	{
		FTCHARToUTF8 Bytes(*Key);
		if (Bytes.Length() > CRED_MAX_CREDENTIAL_BLOB_SIZE) return false;
		CREDENTIALW Entry{};
		Entry.Type = CRED_TYPE_GENERIC;
		Entry.TargetName = const_cast<WCHAR*>(*Target);
		Entry.Persist = CRED_PERSIST_LOCAL_MACHINE; // Current Windows account on this machine only.
		Entry.CredentialBlobSize = Bytes.Length();
		Entry.CredentialBlob = const_cast<LPBYTE>(reinterpret_cast<const BYTE*>(Bytes.Get()));
		return ::CredWriteW(&Entry, 0) != 0;
	}

	bool Remove(const FString& Target)
	{
		return ::CredDeleteW(*Target, CRED_TYPE_GENERIC, 0) != 0 || ::GetLastError() == ERROR_NOT_FOUND;
	}
}
#endif
