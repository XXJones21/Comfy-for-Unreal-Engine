// Copyright Comfy Org. All Rights Reserved.
#include "ComfyCredentialVault.h"

#if WITH_EDITOR && PLATFORM_MAC
#include "Apple/PreAppleSystemHeaders.h"
// The Foundation umbrella imports Carbon's FVector, which conflicts with Unreal's alias.
#import <CoreFoundation/CFData.h>
#import <Foundation/NSData.h>
#import <Foundation/NSDictionary.h>
#import <Foundation/NSString.h>
#import <Security/SecItem.h>
#include "Apple/PostAppleSystemHeaders.h"

namespace ComfyCredentialVault
{
	// Use the user's login keychain. No shared access group or iCloud synchronization.
	static NSMutableDictionary* Query(const FString& Target)
	{
		return [NSMutableDictionary dictionaryWithDictionary:@{
			(__bridge id)kSecClass: (__bridge id)kSecClassGenericPassword,
			(__bridge id)kSecAttrService: @"Comfy for Unreal",
			(__bridge id)kSecAttrAccount: [NSString stringWithUTF8String:TCHAR_TO_UTF8(*Target)]
		}];
	}

	ERead Read(const FString& Target, FString& Key)
	{
		@autoreleasepool
		{
			NSMutableDictionary* Request = Query(Target);
			Request[(__bridge id)kSecReturnData] = (__bridge id)kCFBooleanTrue;
			CFTypeRef Result = nullptr;
			const OSStatus Status = SecItemCopyMatching((__bridge CFDictionaryRef)Request, &Result);
			if (Status == errSecItemNotFound) return ERead::Missing;
			if (Status != errSecSuccess || !Result) return ERead::Error;
			CFDataRef Data = static_cast<CFDataRef>(Result);
			const CFIndex Size = CFDataGetLength(Data);
			const bool bValid = Size > 0 && Size <= MAX_int32;
			if (bValid)
			{
				const FUTF8ToTCHAR Text(reinterpret_cast<const ANSICHAR*>(CFDataGetBytePtr(Data)), static_cast<int32>(Size));
				Key = FString(Text.Length(), Text.Get());
			}
			CFRelease(Result);
			return bValid ? ERead::Found : ERead::Error;
		}
	}

	bool Write(const FString& Target, const FString& Key)
	{
		@autoreleasepool
		{
			NSMutableDictionary* Request = Query(Target);
			const FTCHARToUTF8 Bytes(*Key);
			NSDictionary* Fields = @{ (__bridge id)kSecValueData: [NSData dataWithBytes:Bytes.Get() length:Bytes.Length()] };
			const OSStatus Status = SecItemUpdate((__bridge CFDictionaryRef)Request, (__bridge CFDictionaryRef)Fields);
			if (Status != errSecItemNotFound) return Status == errSecSuccess;
			[Request addEntriesFromDictionary:Fields];
			return SecItemAdd((__bridge CFDictionaryRef)Request, nullptr) == errSecSuccess;
		}
	}

	bool Remove(const FString& Target)
	{
		@autoreleasepool
		{
			const OSStatus Status = SecItemDelete((__bridge CFDictionaryRef)Query(Target));
			return Status == errSecSuccess || Status == errSecItemNotFound;
		}
	}
}
#endif
