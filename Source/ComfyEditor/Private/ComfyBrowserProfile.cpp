// Copyright Comfy Org. All Rights Reserved.

#include "ComfyBrowserProfile.h"
#include "IWebBrowserSingleton.h"
#include "Misc/Paths.h"

#if WITH_CEF3 && (PLATFORM_WINDOWS || PLATFORM_MAC)
#include "CEF3Utils.h"
#include "HAL/PlatformProcess.h"
#include "Misc/ScopeExit.h"
#if PLATFORM_WINDOWS
#include "Windows/AllowWindowsPlatformTypes.h"
#endif
#pragma push_macro("OVERRIDE")
#undef OVERRIDE
THIRD_PARTY_INCLUDES_START
#if PLATFORM_MAC
PRAGMA_DISABLE_DEPRECATION_WARNINGS
#endif
#include "include/capi/cef_request_context_capi.h"
#if PLATFORM_MAC
PRAGMA_ENABLE_DEPRECATION_WARNINGS
#endif
THIRD_PARTY_INCLUDES_END
#pragma pop_macro("OVERRIDE")
#if PLATFORM_WINDOWS
#include "Windows/HideWindowsPlatformTypes.h"
#endif
#endif

namespace ComfyBrowserProfile
{
	// ApplicationCacheDir() is the parent of UE's cache, not the CEF root. Its child
	// contains a Chromium build number and sometimes a concurrent-editor suffix.
	// Ask UE's running CEF instance for the actual path instead of guessing either.
	static FString ActiveCachePath(IWebBrowserSingleton& Browser)
	{
#if WITH_CEF3 && (PLATFORM_WINDOWS || PLATFORM_MAC)
		if (Browser.IsShuttingDown() || !Browser.GetCookieManager()) return {};
#if PLATFORM_WINDOWS
		void* Module = CEF3Utils::GetCEF3ModuleHandle();
#else
		const FString Framework = CEF3Utils::GetCEF3ModulePath();
		if (Framework.IsEmpty()) return {};
		void* Module = FPlatformProcess::GetDllHandle(*Framework);
		ON_SCOPE_EXIT { if (Module) FPlatformProcess::FreeDllHandle(Module); };
#endif
		if (!Module) return {};
		const auto Global = reinterpret_cast<decltype(&cef_request_context_get_global_context)>(
			FPlatformProcess::GetDllExport(Module, TEXT("cef_request_context_get_global_context")));
		const auto Free = reinterpret_cast<decltype(&cef_string_userfree_utf16_free)>(
			FPlatformProcess::GetDllExport(Module, TEXT("cef_string_userfree_utf16_free")));
		if (!Global || !Free) return {};
		cef_request_context_t* Context = Global();
		if (!Context) return {};
		ON_SCOPE_EXIT { Context->base.base.release(&Context->base.base); };
		const auto Path = Context->get_cache_path(Context);
		if (!Path) return {};
		ON_SCOPE_EXIT { Free(Path); };
		return FString(static_cast<int32>(Path->length), reinterpret_cast<const UTF16CHAR*>(Path->str));
#else
		return {};
#endif
	}

#if PLATFORM_WINDOWS
	bool FlushCloud()
	{
#if WITH_CEF3
		void* Module = CEF3Utils::GetCEF3ModuleHandle();
		if (!Module) return false;
		const auto GetManager = reinterpret_cast<decltype(&cef_cookie_manager_get_global_manager)>(
			FPlatformProcess::GetDllExport(Module, TEXT("cef_cookie_manager_get_global_manager")));
		cef_cookie_manager_t* Manager = GetManager ? GetManager(nullptr) : nullptr;
		if (!Manager) return false;
		ON_SCOPE_EXIT { Manager->base.release(&Manager->base); };
		return Manager->flush_store(Manager, nullptr) != 0;
#else
		return false;
#endif
	}
#endif

	TOptional<FBrowserContextSettings> Make(const FString& CachePath, const FString& Project, bool bCloud)
	{
		const bool bCanPersist = bCloud && !CachePath.IsEmpty() && !FPaths::IsRelative(CachePath);
#if PLATFORM_WINDOWS
		// UE 5.9 supplies a forward-slash cache root. CEF 147 rejects native child
		// paths, while Chromium rejects forward-slash children. The default profile
		// already lives in UE's per-user, per-project-name cache on Windows.
		if (bCanPersist) return {};
#endif
		FString Identity = FPaths::ConvertRelativePathToFull(Project);
		FPaths::NormalizeFilename(Identity);
		FPaths::CollapseRelativeDirectories(Identity);
#if PLATFORM_WINDOWS
		Identity.ToLowerInline();
#endif
		const FString Id = (bCloud ? TEXT("ComfyCloud_") : TEXT("ComfyLocal_")) +
			FGuid::NewDeterministicGuid(Identity).ToString(EGuidFormats::Digits);
		FBrowserContextSettings Settings(Id);
#if !PLATFORM_WINDOWS
		// macOS editors share the same bundle cache. Give each project its own profile.
		if (!bCanPersist) return Settings;
		FString Root = CachePath;
		FPaths::NormalizeDirectoryName(Root);
		// Some CEF versions return the global profile rather than its data directory.
		if (FPaths::GetPathLeaf(Root) == TEXT("Default")) Root = FPaths::GetPath(Root);
		// WebBrowser appends its own CEF version to the profile leaf.
		Settings.CookieStorageLocation = Root / Id;
		Settings.bPersistSessionCookies = true;
#endif
		return Settings;
	}

	TOptional<FBrowserContextSettings> ForProject(IWebBrowserSingleton& Browser, bool bCloud)
	{
		const FString Project = FPaths::IsProjectFilePathSet() ? FPaths::GetProjectFilePath() : FPaths::ProjectDir();
		return Make(bCloud ? ActiveCachePath(Browser) : FString(), Project, bCloud);
	}
}
