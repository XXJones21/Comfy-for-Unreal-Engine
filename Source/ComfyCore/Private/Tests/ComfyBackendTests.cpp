// Copyright Comfy Org. All Rights Reserved.

#include "Backends/ComfyBackend.h"

#if WITH_DEV_AUTOMATION_TESTS

#include "ComfyJob.h"
#include "ComfyJson.h"
#include "ComfyPageChannel.h"
#include "ComfyWorkflow.h"
#include "Misc/AutomationTest.h"
#include "Misc/Paths.h"

namespace ComfyBackendTests
{
	static TSharedPtr<FJsonObject> Object(const FString& Text)
	{
		TSharedPtr<FJsonObject> Result;
		ComfyJson::Parse(Text, Result);
		return Result;
	}

	class FTestPage final : public IComfyPageChannel
	{
	public:
		FReply QueueReply;
		FString Canceled;
		virtual bool IsReady() const override { return true; }
		virtual void Call(const FString& Method, const FString& Args, FReply Reply, float) override
		{
			if (Method == TEXT("queue"))
			{
				QueueReply = MoveTemp(Reply);
				return;
			}
			if (Method == TEXT("cancel")) Canceled = Object(Args)->GetStringField(TEXT("prompt_id"));
			Reply(true, TEXT("{}"), FString());
		}
	};
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FComfyBackendLinksTest, "Comfy.Backend.Links",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FComfyBackendLinksTest::RunTest(const FString& Parameters)
{
	const FString Base = TEXT("https://example.test/gateway");
	TestTrue(TEXT("Same HTTPS origin, explicit port"), ComfyHttp::IsSameOrigin(Base, TEXT("HTTPS://EXAMPLE.TEST:443/path?q=v")));
	TestTrue(TEXT("IPv6 localhost"), ComfyHttp::IsLoopback(TEXT("http://[::1]:8189")));
	TestFalse(TEXT("Lookalike localhost"), ComfyHttp::IsLoopback(TEXT("http://localhost.example.test")));
	for (const TCHAR* Bad : { TEXT("https://example.test.other"), TEXT("https://example.test:8080"), TEXT("http://example.test"),
		TEXT("https://example.test@other"), TEXT("https://example.test\\@other"), TEXT("https://example.test\n"), TEXT("") })
	{
		TestFalse(Bad, ComfyHttp::IsSameOrigin(Base, Bad));
	}
	for (const TCHAR* Bad : { TEXT("https://"), TEXT("https://user@host"), TEXT("https://host:0"), TEXT("https://host:65536"),
		TEXT("https://host:bad"), TEXT("file:///tmp"), TEXT("https://host?token=x"), TEXT("https://host/#fragment") })
	{
		TestFalse(Bad, ComfyHttp::IsValidBaseUrl(Bad));
	}
	TestEqual(TEXT("No repeated gateway prefix"), ComfyHttp::ResolveLink(Base, TEXT("/gateway/api/v2/jobs/9")), Base + TEXT("/api/v2/jobs/9"));
	TestTrue(TEXT("No scheme-relative server links"), ComfyHttp::ResolveLink(Base, TEXT("//other.test/jobs")).IsEmpty());
	const FString Storage = TEXT("https://storage.test/abc.png?signature=x");
	TestEqual(TEXT("Preserve signed asset URL"), ComfyHttp::ResolveLink(Base, Storage), Storage);
	TestFalse(TEXT("No bearer for storage"), ComfyHttp::IsSameOrigin(Base, Storage));
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FComfyBackendSubmissionTest, "Comfy.Backend.Submission",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FComfyBackendSubmissionTest::RunTest(const FString& Parameters)
{
	FComfyBackendProfile Profile;
	Profile.ProjectId = TEXT("p-1");
	Profile.Kind = EComfyBackendKind::Deployment;
	const auto Job = ComfyApiV2::WriteHeaders(Profile, {});
	const auto Upload = ComfyApiV2::WriteHeaders(Profile, {});
	TestEqual(TEXT("Job project"), Job.FindRef(TEXT("X-Comfy-Project-ID")), Profile.ProjectId);
	TestEqual(TEXT("Upload project"), Upload.FindRef(TEXT("X-Comfy-Project-ID")), Profile.ProjectId);
	TestTrue(TEXT("One key per write"), Job.FindRef(TEXT("Idempotency-Key")) != Upload.FindRef(TEXT("Idempotency-Key")));
	Profile.Kind = EComfyBackendKind::Local;
	TestFalse(TEXT("Local proxy gets no project"), ComfyApiV2::WriteHeaders(Profile, {}).Contains(TEXT("X-Comfy-Project-ID")));
	Profile.Kind = EComfyBackendKind::Cloud;
	Profile.ProjectId.Reset();
	TestFalse(TEXT("Workspace default has no header"), ComfyApiV2::WriteHeaders(Profile, {}).Contains(TEXT("X-Comfy-Project-ID")));

	ComfyHttp::FResponse Response;
	Response.bConnected = true;
	Response.Json = ComfyBackendTests::Object(TEXT(R"({"error":"echoed-private-value"})"));
	for (int32 Code : {401, 402, 403})
	{
		Response.Code = Code;
		TestFalse(TEXT("An auth or billing gateway must not echo its body"), Response.Describe(TEXT("Probe")).Contains(TEXT("echoed-private-value")));
	}
	Response.Code = 400;
	Response.Json.Reset();
	for (const auto* Detail : {TEXT("Bearer sample-private"), TEXT("X-API-Key: sample-private"), TEXT("https://store.example/a?signature=sample-private")})
	{
		Response.Body = Detail;
		TestFalse(TEXT("Private details are not shown"), Response.Describe(TEXT("Probe")).Contains(TEXT("sample-private")));
	}
	Response.Body = TEXT("Missing prompt");
	TestTrue(TEXT("Ordinary validation messages remain actionable"), Response.Describe(TEXT("Probe")).Contains(Response.Body));
	Response.Body.Reset();
	Response.Code = 429;
	TestEqual(TEXT("Unpaced 429"), ComfyApiV2::RetryDelay(Response, 60.), 0.f);
	Response.Json = ComfyBackendTests::Object(TEXT(R"({"error":{"code":"queue_full"}})"));
	TestEqual(TEXT("Legacy queue pacing"), ComfyApiV2::RetryDelay(Response, 60.), 2.f);
	TestEqual(TEXT("Budget exhausted"), ComfyApiV2::RetryDelay(Response, 0.), 0.f);
	Response.Code = 503;
	TestEqual(TEXT("No replay on 5xx"), ComfyApiV2::RetryDelay(Response, 60.), 0.f);
	Response.bConnected = false;
	TestEqual(TEXT("No replay on disconnect"), ComfyApiV2::RetryDelay(Response, 60.), 0.f);
	TestTrue(TEXT("Only succeeded reports done"), ComfyApiV2::ParseStatus(TEXT("succeeded")) == EComfyPollResult::Done);
	TestTrue(TEXT("Unknown states never imply success"), ComfyApiV2::ParseStatus(TEXT("future")) == EComfyPollResult::Failed);
	TestTrue(TEXT("Cancel request is pending"), ComfyApiV2::ParseStatus(TEXT("canceling")) == EComfyPollResult::Pending);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FComfyBackendOutputsTest, "Comfy.Backend.Outputs",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FComfyBackendOutputsTest::RunTest(const FString& Parameters)
{
	using ComfyBackendTests::Object;
	UComfyJob* Job = NewObject<UComfyJob>();
	Job->JobId = TEXT("BackendOutputTest");
	Job->Workflow = NewObject<UComfyWorkflow>(Job);
	FComfyWorkflowOutput& Output = Job->Workflow->Outputs.AddDefaulted_GetRef();
	Output.NodeId = TEXT("9");
	Output.Name = TEXT("albedo");
	Output.Role = TEXT("base_color");
	Output.ImportRule = EComfyImportRule::Texture;
	const auto Snapshot = Object(TEXT(R"({"outputs":[
		{"node_id":"9","name":"a/image.png","id":"asset_a","type":"image"},
		{"node_id":"9","name":"b/IMAGE.png","id":"asset_b","type":"image"},
		{"node_id":"10","name":"data.bin","id":"asset_c","type":"latent"}]})"));
	if (!TestTrue(TEXT("Parse outputs"), ComfyApiV2::ParseOutputs(Job, Snapshot)) || !TestEqual(TEXT("All outputs"), Job->Outputs.Num(), 3)) return false;
	TestEqual(TEXT("Manifest name"), Job->Outputs[0].Name, Output.Name);
	TestEqual(TEXT("Role applied across batch"), Job->Outputs[1].Role, Output.Role);
	TestEqual(TEXT("Disambiguated case-insensitive paths"), Job->Outputs[1].FileName, FString(TEXT("IMAGE_2.png")));
	TestTrue(TEXT("Keep latent"), Job->Outputs[2].Kind == EComfyOutputKind::Latent);
	TestFalse(TEXT("No partial success on bad ID"), ComfyApiV2::ParseOutputs(Job, Object(TEXT(R"({"outputs":[{"name":"a","id":0}]})"))));
	const auto History = Object(TEXT(R"({"9":{"images":[{"filename":"..\\..\\paint.png","type":"output"}]},
		"10":{"text":["caption","second"]},"11":{"images":[{"type":"temp","filename":"preview.png"}]}})"));
	const auto Files = ComfyBackendShared::CollectOutputs(Job, History);
	if (!TestEqual(TEXT("Suppress only unnamed preview"), Files.Num(), 3)) return false;
	TestEqual(TEXT("Local leaf"), Files[0].LocalPath, Job->GetOutputDirectory() / TEXT("paint.png"));
	TestEqual(TEXT("Remote ref retained"), Files[0].RemoteRef, FString(TEXT("..\\..\\paint.png")));
	TestTrue(TEXT("Inline text"), Files[1].InlineText.IsSet() && Files[1].InlineText.GetValue() == TEXT("caption"));
	TestEqual(TEXT("Text batch"), Files[2].FileName, FString(TEXT("10_2.txt")));
	TestEqual(TEXT("Protect history"), ComfyBackendShared::SafeFileName(TEXT("../JOB.JSON")), FString(TEXT("output_JOB.JSON")));
	TestEqual(TEXT("Protect Win32 device"), ComfyBackendShared::SafeFileName(TEXT("NUL.txt")), FString(TEXT("output_NUL.txt")));
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FComfyBackendPageTest, "Comfy.Backend.CatalogAndPage",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FComfyBackendPageTest::RunTest(const FString& Parameters)
{
	FComfyBackendStatus Status;
	ComfyBackendShared::ReadCatalog(ComfyBackendTests::Object(TEXT(R"({"Bad":null,"Local":{"api_node":false},"BrandNew":{"api_node":true}})")), Status);
	TestEqual(TEXT("Ignore malformed entries"), Status.NodeClasses.Num(), 2);
	TestTrue(TEXT("Identify partner via catalog"), Status.PartnerNodeClasses.Contains(TEXT("BrandNew")) && Status.PartnerNodeClasses.Num() == 1);
	ComfyBackendShared::ReadCatalog(MakeShared<FJsonObject>(), Status);
	TestTrue(TEXT("Known empty catalog"), Status.bCatalogChecked && Status.NodeClasses.IsEmpty());
	ComfyBackendShared::ReadCatalog(nullptr, Status);
	TestFalse(TEXT("Unknown catalog"), Status.bCatalogChecked);

	UComfyJob* Job = NewObject<UComfyJob>();
	auto Page = MakeShared<ComfyBackendTests::FTestPage>();
	auto Backend = MakeShared<FComfyPageBackend>(FComfyBackendProfile{}, Page);
	Job->BackendImpl = Backend;
	bool bCompleted = false;
	Backend->Submit(Job, MakeShared<FJsonObject>(), [&bCompleted](bool, const FString&) { bCompleted = true; });
	Job->Cancel();
	if (!TestTrue(TEXT("Queue callback pending"), !!Page->QueueReply)) return false;
	Page->QueueReply(true, TEXT(R"({"prompt_id":"late"})"), FString());
	TestEqual(TEXT("Cancel remote job once ID arrives"), Page->Canceled, FString(TEXT("late")));
	TestFalse(TEXT("No polling after cancel"), bCompleted);
	return true;
}

#endif
