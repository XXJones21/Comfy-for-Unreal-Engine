// Copyright Comfy Org. All Rights Reserved.
#include "ComfyMacLogin.h"
#include "Misc/CoreDelegates.h"
#include "Apple/PreAppleSystemHeaders.h"
#import <AppKit/NSWorkspace.h>
#include "Apple/PostAppleSystemHeaders.h"

bool ComfyMacLogin::Open(const FString& Code)
{
	if (Code.Len() != 47 || !Code.StartsWith(TEXT("dlc_"), ESearchCase::CaseSensitive)) return false;
	for (int32 Index = 4; Index < Code.Len(); ++Index)
	{
		const TCHAR C = Code[Index];
		if (!((C >= 'a' && C <= 'z') || (C >= 'A' && C <= 'Z') || (C >= '0' && C <= '9') || C == '-' || C == '_')) return false;
	}
	const FString Url = TEXT("https://cloud.comfy.org/cloud/login?desktop_login_code=") + Code;
	if (FCoreDelegates::ShouldLaunchUrl.IsBound() && !FCoreDelegates::ShouldLaunchUrl.Execute(*Url)) return false;
	// UE's Mac LaunchURL logs the full URL, which would include the single-use login code.
	@autoreleasepool
	{
		NSURL* LoginUrl = [NSURL URLWithString:[NSString stringWithUTF8String:TCHAR_TO_UTF8(*Url)]];
		return LoginUrl && [[NSWorkspace sharedWorkspace] openURL:LoginUrl];
	}
}
