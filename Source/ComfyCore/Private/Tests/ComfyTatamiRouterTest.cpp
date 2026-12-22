// Copyright Comfy Org. All Rights Reserved.

#include "ComfyTatamiRouter.h"

#if WITH_DEV_AUTOMATION_TESTS

#include "ComfyJson.h"
#include "Misc/AutomationTest.h"

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FComfyTatamiRouterRequestsTest, "Comfy.Router.Tatami.Requests",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FComfyTatamiRouterRequestsTest::RunTest(const FString& Parameters)
{
	using namespace ComfyTatamiRouter;
	TestEqual(TEXT("Text model"), ModelId(true), FString(TEXT("comfy-cloud/comfy-tatami-text-to-material")));
	TestEqual(TEXT("Image model"), ModelId(false), FString(TEXT("comfy-cloud/comfy-tatami-image-to-material")));
	TestFalse(TEXT("No prefix match"), IsModel(ModelId(true) + TEXT("-other")));
	TestFalse(TEXT("Model IDs are case sensitive"), IsModel(ModelId(true).ToUpper()));

	FString Error;
	TestFalse(TEXT("Blank descriptions rejected"), TextRequest(TEXT(" \n\t"), 42, Error).IsValid());
	const FString Limit = FString::ChrN(4095, TEXT('a')) + TEXT("\U0001F9F1");
	TestTrue(TEXT("Unicode character counts once"), ValidatePrompt(Limit, Error));
	TestFalse(TEXT("Prompt exceeds 4096 characters"), ValidatePrompt(Limit + TEXT("."), Error));
	const FString Prompt = TEXT("Worn \"cobblestones\"\nwith pale mortar");
	TestFalse(TEXT("Resolve random seed before submission"), TextRequest(Prompt, -1, Error).IsValid());
	TestFalse(TEXT("Queue cannot preserve a larger seed"), TextRequest(Prompt, 9007199254740992LL, Error).IsValid());
	for (int64 Seed : { 0LL, 42LL, 9007199254740991LL })
	{
		auto Body = TextRequest(Prompt, Seed, Error);
		if (!TestTrue(TEXT("Valid Studio prompt and seed"), Body.IsValid() && Error.IsEmpty())) return false;
		TestEqual(TEXT("No extra workflow fields"), Body->Values.Num(), 2);
		TestEqual(TEXT("Studio description passed unchanged"), Body->GetStringField(TEXT("prompt")), Prompt);
		TestTrue(TEXT("Seed is a JSON integer"), Body->HasTypedField<EJson::Number>(TEXT("seed")));
		TestTrue(TEXT("Exact seed on the wire"), ComfyJson::Write(Body).Contains(TEXT("\"seed\":") + LexToString(Seed)));
	}

	const FString Signed = TEXT("https://storage.example.invalid/asset?signature=abc%2Fdef&size=large");
	auto Body = ImageRequest(Signed, Error);
	if (!TestTrue(TEXT("Signed link accepted"), Body.IsValid() && Error.IsEmpty())) return false;
	TestEqual(TEXT("URL only"), Body->Values.Num(), 1);
	TestTrue(TEXT("Signed URL unchanged"), Body->GetStringField(TEXT("image_url")).Equals(Signed, ESearchCase::CaseSensitive));
	for (const TCHAR* Bad : { TEXT("file:///tmp/source.png"), TEXT("data:image/png;base64,AA=="),
		TEXT("http://127.0.0.1.example.invalid/a"), TEXT("https://user@host/a"), TEXT("https://host/a#fragment"),
		TEXT("https://host:65536/a"), TEXT("http://host/a?signature=private") })
	{
		TestFalse(TEXT("Malformed or unsafe link rejected"), ImageRequest(Bad, Error).IsValid());
		TestTrue(TEXT("Errors omit signed URL"), !Error.IsEmpty() && !Error.Contains(TEXT("private")));
	}
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FComfyTatamiRouterOutputsTest, "Comfy.Router.Tatami.Outputs",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FComfyTatamiRouterOutputsTest::RunTest(const FString& Parameters)
{
	using namespace ComfyTatamiRouter;
	// Shuffled, extensionless storage URLs. Only the map keys identify the outputs.
	TSharedPtr<FJsonObject> Response;
	if (!ComfyJson::Parse(TEXT(R"({
		"status":"completed", "task_id":"fixture", "progress":100,
		"status_url":"https://example.invalid/status",
		"output_urls":{
			"ao":"https://example.invalid/ao?sig=a",
			"basecolor":"https://example.invalid/basecolor?sig=a",
			"height":"https://example.invalid/height?sig=a",
			"normal":"https://example.invalid/normal?sig=a",
			"roughness":"https://example.invalid/roughness?sig=a",
			"preview":"https://example.invalid/ignore.png"
		}})"), Response)) return false;

	FString Error;
	TArray<FComfyRouterOutput> Maps;
	const TSharedPtr<FJsonObject> Urls = Response->GetObjectField(TEXT("output_urls"));
	TestFalse(TEXT("Text requires the original texture"), ParseOutputs(ModelId(true), Response, Maps, Error));
	TestTrue(TEXT("No partial results"), Maps.IsEmpty() && Error.Contains(TEXT("texture")));
	const TArray<FString> Names{ TEXT("basecolor"), TEXT("normal"), TEXT("roughness"), TEXT("ao"), TEXT("height"), TEXT("texture") };
	for (bool bText : { false, true })
	{
		if (bText) Urls->SetStringField(TEXT("texture"), TEXT("https://example.invalid/texture?sig=a"));
		if (!TestTrue(TEXT("Complete material"), ParseOutputs(ModelId(bText), Response, Maps, Error) && Error.IsEmpty())
			|| !TestEqual(TEXT("Map count"), Maps.Num(), bText ? 6 : 5)) return false;
		for (int32 Index = 0; Index < Maps.Num(); ++Index)
		{
			const auto& Map = Maps[Index];
			TestEqual(TEXT("Import order"), Map.Name, Names[Index]);
			TestEqual(TEXT("PNG content type"), Map.ContentType, FString(TEXT("image/png")));
			TestTrue(TEXT("Named image URL"), Map.Kind == EComfyOutputKind::Image
				&& Map.Url == Urls->GetStringField(Names[Index]) && Map.Bytes.IsEmpty());
		}
	}
	const FString Id = ModelId(false);
	TestFalse(TEXT("Other models are excluded"), ParseOutputs(TEXT("other/model"), Response, Maps, Error));
	TestTrue(TEXT("Previously parsed results cleared"), Maps.IsEmpty());
	TestFalse(TEXT("Empty document"), ParseOutputs(Id, nullptr, Maps, Error));
	Response->SetStringField(TEXT("status"), TEXT("failed"));
	TestFalse(TEXT("Failed status"), ParseOutputs(Id, Response, Maps, Error));
	Response->SetStringField(TEXT("status"), TEXT("completed"));
	Response->SetNumberField(TEXT("task_id"), 12);
	TestFalse(TEXT("Task ID must be a string"), ParseOutputs(Id, Response, Maps, Error));
	Response->SetStringField(TEXT("task_id"), TEXT("fixture"));
	Urls->SetStringField(TEXT("height"), TEXT("http://example.invalid/height?sig=private"));
	TestFalse(TEXT("Unsafe map URL"), ParseOutputs(Id, Response, Maps, Error));
	TestTrue(TEXT("Name the map without leaking its signed link"), Maps.IsEmpty() && Error.Contains(TEXT("height"))
		&& !Error.Contains(TEXT("private")) && !Error.Contains(TEXT("example.invalid")));
	Urls->RemoveField(TEXT("height"));
	TestFalse(TEXT("Required map missing"), ParseOutputs(Id, Response, Maps, Error));
	return true;
}

#endif
