// Copyright Comfy Org. All Rights Reserved.

#include "ComfyWorkflow.h"

#if WITH_DEV_AUTOMATION_TESTS

#include "Backends/ComfyHttp.h"
#include "ComfyInterface.h"
#include "ComfyJson.h"
#include "Interfaces/IPluginManager.h"
#include "Misc/AutomationTest.h"
#include "Misc/FileHelper.h"

namespace ComfyWorkflowConformance
{
	using FObject = TSharedPtr<FJsonObject>;
	using FValue = TSharedPtr<FJsonValue>;

	static FValue Wrap(const FObject& Object)
	{
		if (!Object) return nullptr;
		return MakeShared<FJsonValueObject>(Object);
	}

	// Object order does not matter. 2 and 2.0 compare equal, but large integer seeds must
	// never pass via a rounded IEEE double. Report the first differing path for each case.
	static FString Difference(const FValue& Expected, const FValue& Actual, const FString& Path)
	{
		if (!Expected || !Actual || Actual->Type != Expected->Type) return Path + TEXT(" missing or wrong type");
		if (Expected->Type == EJson::Object)
		{
			for (const auto& Pair : Expected->AsObject()->Values)
			{
				const FString Name(Pair.Key);
				const FString Diff = Difference(Pair.Value, Actual->AsObject()->TryGetField(Name), Path + TEXT(".") + Name);
				if (!Diff.IsEmpty()) return Diff;
			}
			for (const auto& Pair : Actual->AsObject()->Values)
			{
				const FString Name(Pair.Key);
				if (!Expected->AsObject()->HasField(Name)) return Path + TEXT(".") + Name + TEXT(" unexpected");
			}
			return {};
		}
		if (Expected->Type == EJson::Array)
		{
			if (Expected->AsArray().Num() != Actual->AsArray().Num()) return Path + TEXT(" wrong array size");
			for (int32 Index = 0; Index < Expected->AsArray().Num(); ++Index)
			{
				const FString Diff = Difference(Expected->AsArray()[Index], Actual->AsArray()[Index], Path + FString::Printf(TEXT("[%d]"), Index));
				if (!Diff.IsEmpty()) return Diff;
			}
			return {};
		}
		const bool bLarge = Expected->Type == EJson::Number && FMath::Abs(Expected->AsNumber()) >= 9007199254740992.0;
		if (bLarge ? Expected->AsString() == Actual->AsString() : *Expected == *Actual) return {};
		return Path + TEXT(" expected ") + ComfyJson::Canonical(Expected) + TEXT(", got ") + ComfyJson::Canonical(Actual);
	}

	static bool LoadCases(FAutomationTestBase& Test, const FString& Suite, int32 Count,
		TFunctionRef<void(const FString&, const FObject&, const FString&, const FObject&)> Run)
	{
		const TSharedPtr<IPlugin> Plugin = IPluginManager::Get().FindPlugin(TEXT("ComfyUnreal"));
		if (!Test.TestTrue(TEXT("Plugin found"), Plugin.IsValid())) return false;
		const FString Root = Plugin->GetBaseDir() / TEXT("Tests/Conformance");
		FString Json;
		FObject Corpus;
		if (!Test.TestTrue(Suite + TEXT(" suite loads"), FFileHelper::LoadFileToString(Json, *(Root / TEXT("cases") / (Suite + TEXT(".json"))))
			&& ComfyJson::Parse(Json, Corpus))) return false;
		const auto& Cases = Corpus->GetArrayField(TEXT("cases"));
		Test.TestEqual(Suite + TEXT(" vectors at 11a131b"), Cases.Num(), Count);
		for (const auto& Entry : Cases)
		{
			const FObject Case = Entry->AsObject();
			const FString Id = Case->GetStringField(TEXT("id"));
			FString Document, File;
			if (Case->TryGetStringField(TEXT("workflow"), File))
			{
				if (!Test.TestTrue(Id + TEXT(" file loads"), FFileHelper::LoadFileToString(Document, *(Root / File)))) continue;
			}
			else if (Case->HasField(TEXT("document")))
			{
				Document = ComfyHttp::JsonToString(Case->GetObjectField(TEXT("document")).ToSharedRef());
			}
			Run(Id, Case, Document, Case->GetObjectField(TEXT("expect")));
		}
		return true;
	}

	static FObject AsTyped(const UComfyWorkflow* Workflow, const TMap<FString, FString>& Values)
	{
		FObject Result = MakeShared<FJsonObject>();
		for (const auto& Pair : Values)
		{
			FComfyWorkflowInput Spec;
			FString Error;
			if (!Workflow->FindInput(Pair.Key, Spec)) return nullptr;
			FValue Value = ComfyInterface::FromText(Spec, Pair.Value, Error);
			if (!Value) return nullptr;
			Result->SetField(Pair.Key, Value);
		}
		return Result;
	}
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FComfyInterfaceConformance, "Comfy.Workflow.Conformance.Interface",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FComfyInterfaceConformance::RunTest(const FString& Parameters)
{
	using namespace ComfyWorkflowConformance;
	return LoadCases(*this, TEXT("interface"), 34, [this](const FString& Id, const FObject& Case, const FString& Document, const FObject& Expect)
	{
		UComfyWorkflow* Workflow = NewObject<UComfyWorkflow>();
		FString Error;
		const bool bOk = Workflow->LoadDocument(Document, true, false, Error);
		if (Expect->HasField(TEXT("error")))
		{
			const FObject Failure = Expect->GetObjectField(TEXT("error"));
			TestFalse(Id, bOk);
			TestEqual(Id + TEXT(" invalid_interface"), Failure->GetStringField(TEXT("code")), FString(TEXT("invalid_interface")));
			TestTrue(Id + TEXT(" field path in ") + Error, Error.StartsWith(Failure->GetStringField(TEXT("path")) + TEXT(":"), ESearchCase::CaseSensitive));
			return;
		}
		if (!TestTrue(Id + TEXT(" ") + Error, bOk)) return;
		const FObject Expected = Expect->GetObjectField(TEXT("ok"));
		TestEqual(Id + TEXT(" origin"), Workflow->InterfaceOrigin, Expected->GetStringField(TEXT("origin")));
		FObject Manifest;
		if (!TestTrue(Id + TEXT(" export parses"), ComfyJson::Parse(Workflow->GetInterfaceManifestJson(), Manifest))) return;
		TestEqual(Id, Difference(Expected->TryGetField(TEXT("manifest")), Wrap(Manifest), TEXT("manifest")), FString());
		if (Id.Contains(TEXT("to_manifest_")))
		{
			const FValue Original = Case->GetObjectField(TEXT("document"))->TryGetField(TEXT("comfy_interface"));
			TestEqual(Id + TEXT(" round trip"), Difference(Original, Wrap(Manifest), TEXT("manifest")), FString());
		}
	});
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FComfyBindingConformance, "Comfy.Workflow.Conformance.Bind",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FComfyBindingConformance::RunTest(const FString& Parameters)
{
	using namespace ComfyWorkflowConformance;
	return LoadCases(*this, TEXT("bind"), 170, [this](const FString& Id, const FObject& Case, const FString& Document, const FObject& Expect)
	{
		UComfyWorkflow* Workflow = NewObject<UComfyWorkflow>();
		FString Error;
		const bool bLoaded = Workflow->LoadDocument(Document, true, false, Error);
		if (!TestTrue(Id + TEXT(" load ") + Error, bLoaded)) return;
		const FString Snapshot = Workflow->ApiGraphJson;
		TMap<FString, FString> Values;
		if (Case->HasField(TEXT("set")))
		{
			const FObject Set = Case->GetObjectField(TEXT("set"));
			const FString Name = Set->GetStringField(TEXT("name"));
			const auto Given = MakeShared<FJsonObject>();
			Given->SetField(Name, Set->TryGetField(TEXT("value")));
			const bool bOk = Workflow->BindInputsJson(ComfyHttp::JsonToString(Given), Values, Error);
			if (Expect->HasField(TEXT("error")))
			{
				TestFalse(Id, bOk);
				TestTrue(Id + TEXT(" error identifies input"), Error.Contains(Name));
				const FString Code = Error.StartsWith(TEXT("Unknown input")) ? TEXT("unknown_input") : TEXT("invalid_input_value");
				TestEqual(Id + TEXT(" error code"), Code, Expect->GetObjectField(TEXT("error"))->GetStringField(TEXT("code")));
				TestTrue(Id + TEXT(" no partial values"), Values.IsEmpty());
			}
			else if (TestTrue(Id + TEXT(" set ") + Error, bOk))
			{
				const FObject Checked = AsTyped(Workflow, Values);
				if (!TestTrue(Id + TEXT(" typed result"), Checked && Checked->Values.Num() == 1)) return;
				TestEqual(Id, Difference(Expect->TryGetField(TEXT("ok")), Checked->TryGetField(Name), Name), FString());
			}
		}
		else if (Case->HasField(TEXT("preset")))
		{
			const bool bOk = Workflow->GetPresetValues(Case->GetStringField(TEXT("preset")), Values, Error);
			if (!TestTrue(Id + TEXT(" preset ") + Error, bOk)) return;
			TestEqual(Id, Difference(Expect->TryGetField(TEXT("ok")), Wrap(AsTyped(Workflow, Values)), TEXT("preset")), FString());
		}
		else
		{
			const FString Given = ComfyHttp::JsonToString(Case->GetObjectField(TEXT("values")).ToSharedRef());
			const bool bOk = Workflow->BindInputsJson(Given, Values, Error);
			if (!TestTrue(Id + TEXT(" bind ") + Error, bOk)) return;
			const FObject Expected = Expect->GetObjectField(TEXT("ok"));
			const FObject Used = MakeShared<FJsonObject>();
			const FObject Graph = Workflow->BuildGraph(Values, {}, Error, Used);
			if (!TestTrue(Id + TEXT(" materialize ") + Error, Graph.IsValid())) return;
			TestEqual(Id + TEXT(" graph"), Difference(Expected->TryGetField(TEXT("graph")), Wrap(Graph), TEXT("graph")), FString());
			TestEqual(Id + TEXT(" inputs"), Difference(Expected->TryGetField(TEXT("inputs")), Wrap(Used), TEXT("inputs")), FString());
		}
		TestEqual(Id + TEXT(" leaves original graph intact"), Workflow->ApiGraphJson, Snapshot);
	});
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FComfyProvenanceConformance, "Comfy.Workflow.Conformance.Provenance",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FComfyProvenanceConformance::RunTest(const FString& Parameters)
{
	using namespace ComfyWorkflowConformance;
	return LoadCases(*this, TEXT("provenance"), 17, [this](const FString& Id, const FObject& Case, const FString& Document, const FObject& Expect)
	{
		FObject Graph;
		if (Case->HasField(TEXT("graph"))) Graph = Case->GetObjectField(TEXT("graph"));
		else
		{
			UComfyWorkflow* Workflow = NewObject<UComfyWorkflow>();
			FString Error;
			const bool bLoaded = Workflow->LoadDocument(Document, true, false, Error);
			if (!TestTrue(Id + TEXT(" load ") + Error, bLoaded && ComfyJson::Parse(Workflow->ApiGraphJson, Graph))) return;
		}
		const FObject Expected = Expect->GetObjectField(TEXT("ok"));
		FString Canonical;
		if (Expected->TryGetStringField(TEXT("canonical_json"), Canonical)) TestEqual(Id + TEXT(" canonical bytes"), ComfyJson::Canonical(Wrap(Graph)), Canonical);
		TestEqual(Id + TEXT(" SHA-256"), ComfyJson::Digest(Graph), Expected->GetStringField(TEXT("sha256")));
	});
}

#endif
