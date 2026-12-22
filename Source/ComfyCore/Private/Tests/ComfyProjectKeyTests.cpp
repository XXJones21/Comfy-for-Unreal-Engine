// Copyright Comfy Org. All Rights Reserved.
#include "ComfyProjectKey.h"

#if WITH_DEV_AUTOMATION_TESTS && WITH_EDITOR && (PLATFORM_WINDOWS || PLATFORM_MAC)
#include "HAL/FileManager.h"
#include "Misc/AutomationTest.h"
#include "Misc/CommandLine.h"
#include "Misc/ConfigCacheIni.h"
#include "Misc/FileHelper.h"
#include "Misc/Parse.h"
#include "Misc/Paths.h"
#include "Misc/ScopeExit.h"

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FComfyProjectKeyTest, "Comfy.Settings.ProjectKey",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FComfyProjectKeyTest::RunTest(const FString& Parameters)
{
	using namespace ComfyCredentialVault;
	using EState = EComfySavedApiKeyState;
	TestNull(TEXT("No property export of the secret"), UComfyUserSettings::StaticClass()->FindPropertyByName(TEXT("ApiKey")));
	TestNull(TEXT("No project config setting for the secret"), UComfySettings::StaticClass()->FindPropertyByName(TEXT("ApiKey")));
	const FString Root = FPaths::ProjectDir();
	TestTrue(TEXT("Same filename but different project directories are isolated"),
		ProjectTarget(Root / TEXT("A/Test.uproject")) != ProjectTarget(Root / TEXT("B/Test.uproject")));
	TestTrue(TEXT("Stable project identity across relative paths"),
		ProjectTarget(Root / TEXT("A/Test.uproject")) == ProjectTarget(Root / TEXT("A/../A/Test.uproject")));

	struct FFixture final : FStore
	{
		FString Old;
		FString Vault;
		bool bWrite = true;
		bool bVerify = true;
		bool bRemove = true;
		virtual ERead Load(FString& Out) const override
		{
			if (Vault.IsEmpty()) return ERead::Missing;
			Out = bVerify ? Vault : Vault.ToUpper();
			return ERead::Found;
		}
		virtual bool Set(const FString& Value) override
		{
			if (!bWrite) return false;
			Vault = Value;
			return true;
		}
		virtual bool DeleteKey() override { Vault.Reset(); return true; }
		virtual FString LegacyKey() const override { return Old; }
		virtual bool DeleteLegacy() override
		{
			if (!bRemove) return false;
			Old.Reset();
			return true;
		}
	} Fixture;

	Fixture.Old = TEXT("example");
	Fixture.bWrite = false;
	TestTrue(TEXT("Failed migration keeps original"), FProjectKey(Fixture).State == EState::LegacyPending && !Fixture.Old.IsEmpty());
	Fixture.bWrite = true;
	Fixture.bVerify = false;
	TestTrue(TEXT("Read-back must preserve exact case"), FProjectKey(Fixture).State == EState::LegacyPending && !Fixture.Old.IsEmpty());
	Fixture.bVerify = true;
	Fixture.Vault.Reset();
	FProjectKey Initial(Fixture);
	TestTrue(TEXT("Verified migration removes legacy value"), Initial.Value == TEXT("example")
		&& Initial.State == EState::Saved && Fixture.Old.IsEmpty());
	TestFalse(TEXT("Blank cannot accidentally clear"), Initial.Save(TEXT("  ")));
	TestFalse(TEXT("Reject multiline header value"), Initial.Save(TEXT("abc\r\nexample")));
	TestTrue(TEXT("Replace trims outside spaces"), Initial.Save(TEXT("  replacement  ")));
	FProjectKey Restart(Fixture);
	TestTrue(TEXT("Replacement survives re-open"), Restart.Value == TEXT("replacement"));
	Fixture.bWrite = false;
	TestTrue(TEXT("Write failure retains previous key"), !Restart.Save(TEXT("other")) && Restart.Value == TEXT("replacement"));
	Fixture.Old = TEXT("restored");
	Fixture.bRemove = false;
	FProjectKey Conflict(Fixture);
	TestTrue(TEXT("Old preferences cannot overwrite vault"), Conflict.Value == TEXT("replacement") && Conflict.State == EState::LegacyPending);
	TestTrue(TEXT("Clear won't resurrect old key"), !Conflict.Clear() && !Fixture.Vault.IsEmpty());
	Fixture.bRemove = true;
	TestTrue(TEXT("Clear persists"), Conflict.Clear() && FProjectKey(Fixture).State == EState::Empty);
	return true;
}

// Reuse the browser restart test's two launches with an extra, unique -ComfyVaultProbe=<32 hex digits>.
IMPLEMENT_COMPLEX_AUTOMATION_TEST(FComfyVaultRestartTest, "Comfy.Settings.VaultRestart",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

void FComfyVaultRestartTest::GetTests(TArray<FString>& Names, TArray<FString>& Commands) const
{
	FString Stage, Id;
	FGuid RunId;
	if (FParse::Value(FCommandLine::Get(), TEXT("ComfyBrowserProbe="), Stage)
		&& (Stage == TEXT("Write") || Stage == TEXT("Read"))
		&& FParse::Value(FCommandLine::Get(), TEXT("ComfyVaultProbe="), Id)
		&& FGuid::ParseExact(Id, EGuidFormats::Digits, RunId) && RunId.IsValid())
	{
		Names.Add(Stage);
		Commands.Add(Stage);
	}
}

bool FComfyVaultRestartTest::RunTest(const FString& Parameters)
{
	using namespace ComfyCredentialVault;
	FString Id;
	FGuid RunId;
	if (!FParse::Value(FCommandLine::Get(), TEXT("ComfyVaultProbe="), Id)
		|| !FGuid::ParseExact(Id, EGuidFormats::Digits, RunId) || !RunId.IsValid()) return false;
	const FString Ini = FConfigCacheIni::NormalizeConfigIniPath(FPaths::ProjectSavedDir()
		/ TEXT("Automation") / (TEXT("ComfyVault-") + RunId.ToString(EGuidFormats::Digits) + TEXT(".ini")));
	TUniquePtr<FStore> Store = CreateTestStore(RunId, Ini);
	if (Parameters == TEXT("Write"))
	{
		FString Prior;
		if (!TestTrue(TEXT("Unique fixture"), Store->Load(Prior) == ERead::Missing && !FPaths::FileExists(Ini))) return false;
		if (!IFileManager::Get().MakeDirectory(*FPaths::GetPath(Ini), true)) return false;
		if (!FFileHelper::SaveStringToFile(TEXT("[/Script/ComfyCore.ComfyUserSettings]\nApiKey=legacy-fixture\nActiveBackend=Desktop\n"), *Ini)) return false;
		GConfig->LoadFile(Ini);
		ON_SCOPE_EXIT { GConfig->UnloadFile(Ini); IFileManager::Get().Delete(*Ini); };
		FProjectKey Key(*Store);
		FString Contents;
		TestTrue(TEXT("Legacy preference migrated"), Key.Value == TEXT("legacy-fixture")
			&& Key.State == EComfySavedApiKeyState::Saved);
		TestTrue(TEXT("Secret removed from preferences, other settings retained"),
			FFileHelper::LoadFileToString(Contents, *Ini) && !Contents.Contains(TEXT("legacy-fixture"))
			&& Contents.Contains(TEXT("ActiveBackend=Desktop")));
		return TestTrue(TEXT("Persisting replacement"), Key.Save(TEXT("restart-fixture")));
	}
	if (Parameters != TEXT("Read")) return false;
	FProjectKey Key(*Store);
	if (!TestTrue(TEXT("Saved key survived editor restart"), Key.Value == TEXT("restart-fixture"))) return false;
	return TestTrue(TEXT("Removed key stays cleared"), Key.Clear() && FProjectKey(*Store).State == EComfySavedApiKeyState::Empty);
}

#if PLATFORM_WINDOWS
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FComfyCredentialVaultTest, "Comfy.Settings.WindowsVault",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FComfyCredentialVaultTest::RunTest(const FString& Parameters)
{
	using namespace ComfyCredentialVault;
	// Only operate on a fresh, random, non-project test entry. Never inspect a user's project key.
	const FString Target = TEXT("ComfyUnreal/Automation/") + FGuid::NewGuid().ToString(EGuidFormats::Digits);
	FString Result;
	if (!TestTrue(TEXT("Unique test target"), Read(Target, Result) == ERead::Missing)) return false;
	ON_SCOPE_EXIT { Remove(Target); };
	TestTrue(TEXT("Create"), Write(Target, TEXT("fixture")));
	TestTrue(TEXT("Read"), Read(Target, Result) == ERead::Found && Result == TEXT("fixture"));
	TestTrue(TEXT("Update"), Write(Target, TEXT("replacement")));
	TestTrue(TEXT("Re-read"), Read(Target, Result) == ERead::Found && Result == TEXT("replacement"));
	TestTrue(TEXT("Idempotent clear"), Remove(Target) && Remove(Target) && Read(Target, Result) == ERead::Missing);
	return true;
}
#endif
#endif
