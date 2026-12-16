// Copyright Comfy Org. All Rights Reserved.

#include "ComfyRouterModel.h"

#if WITH_DEV_AUTOMATION_TESTS

#include "Backends/ComfyHttp.h"
#include "ComfyJson.h"
#include "Interfaces/IPluginManager.h"
#include "Misc/AutomationTest.h"
#include "Misc/FileHelper.h"

namespace ComfyRouterModelTests
{
static FString SuitePath()
{
	const TSharedPtr<IPlugin> Plugin = IPluginManager::Get().FindPlugin(TEXT("ComfyUnreal"));
	return Plugin ? Plugin->GetBaseDir() / TEXT("Tests/Conformance") : FString();
}

static TSharedPtr<FJsonObject> Parse(const FString& Json)
{
	TSharedPtr<FJsonObject> Root;
	return ComfyJson::Parse(Json, Root) ? Root : nullptr;
}

static bool Matches(const TSharedPtr<FJsonObject>& Expected, const FString& Actual)
{
	const TSharedPtr<FJsonObject> Parsed = Parse(Actual);
	return Expected && Parsed && FJsonValueObject(Expected) == FJsonValueObject(Parsed);
}
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FComfyRouterConformanceTest, "Comfy.Router.Conformance",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FComfyRouterConformanceTest::RunTest(const FString& Parameters)
{
	using namespace ComfyRouterModelTests;
	const FString Root = SuitePath();
	FString Json;
	if (!TestTrue(TEXT("SDK model corpus present"), FFileHelper::LoadFileToString(Json, *(Root / TEXT("cases/model.json"))))) return false;
	const TSharedPtr<FJsonObject> Suite = Parse(Json);
	if (!TestTrue(TEXT("SDK model corpus parses"), Suite.IsValid())) return false;
	const TArray<TSharedPtr<FJsonValue>>& Cases = Suite->GetArrayField(TEXT("cases"));
	TestEqual(TEXT("Router vectors at 11a131b"), Cases.Num(), 24);
	for (const TSharedPtr<FJsonValue>& Case : Cases)
	{
		const TSharedPtr<FJsonObject> Data = Case->AsObject();
		const TSharedPtr<FJsonObject> Expect = Data->GetObjectField(TEXT("expect"));
		const FString Id = Data->GetStringField(TEXT("id"));
		FString Schema, Model, Body, Used, Error;
		if (!TestTrue(Id + TEXT(" schema loads"), FFileHelper::LoadFileToString(Schema, *(Root / Data->GetStringField(TEXT("schema")))))) continue;
		if (Data->HasField(TEXT("set")))
		{
			const TSharedPtr<FJsonObject> Set = Data->GetObjectField(TEXT("set"));
			const FString Name = Set->GetStringField(TEXT("name"));
			const TSharedRef<FJsonObject> Values = MakeShared<FJsonObject>();
			Values->SetField(Name, Set->TryGetField(TEXT("value")));
			const bool bValid = UComfyRouterModel::ValidateRouterInputs(Schema, ComfyHttp::JsonToString(Values), Used, Error);
			if (Expect->HasField(TEXT("error")))
			{
				TestFalse(Id, bValid);
				TestTrue(Id + TEXT(" invalid_input_value"), Error.StartsWith(TEXT("Invalid Router input: ")) && Error.Contains(Name));
			}
			else if (TestTrue(Id + TEXT(" ") + Error, bValid))
			{
				Values->SetField(Name, Expect->TryGetField(TEXT("ok")));
				TestTrue(Id + TEXT(" value"), Matches(Values, Used));
			}
			continue;
		}
		const TSharedPtr<FJsonObject> Expected = Expect->GetObjectField(TEXT("ok"));
		if (Data->HasField(TEXT("values")))
		{
			const FString Inputs = ComfyHttp::JsonToString(Data->GetObjectField(TEXT("values")).ToSharedRef());
			const bool bValid = UComfyRouterModel::BuildRouterRequest(Schema, Inputs, Model, Body, Used, Error);
			if (!TestTrue(Id + TEXT(" ") + Error, bValid)) continue;
			TestTrue(Id + TEXT(" native body"), Matches(Expected->GetObjectField(TEXT("body")), Body));
			TestTrue(Id + TEXT(" resolved inputs"), Matches(Expected->GetObjectField(TEXT("inputs")), Used));
		}
		else
		{
			const bool bValid = UComfyRouterModel::DescribeRouterModel(Schema, Model, Body, Error);
			if (!TestTrue(Id + TEXT(" ") + Error, bValid)) continue;
			const TSharedPtr<FJsonObject> Manifest = Expected->GetObjectField(TEXT("manifest"));
			TestEqual(Id + TEXT(" model id"), Model, Manifest->GetStringField(TEXT("display_name")));
			TestTrue(Id + TEXT(" manifest"), Matches(Manifest, Body));
		}
	}
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FComfyRouterRegressionTest, "Comfy.Router.SchemaRegressions",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FComfyRouterRegressionTest::RunTest(const FString& Parameters)
{
	const FString Schema = TEXT(R"({"paths":{"/v2/models/test/model":{"post":{"requestBody":{"content":{"application/json":{"schema":{
		"allOf":[
			{"properties":{"count":{"type":"integer","minimum":1,"maximum":5},"mode":{"enum":["a","b"]}}},
			{"properties":{"count":{"maximum":10},"mode":{"enum":["b","c"]}}}
		],
		"properties":{
			"prompt":{"type":"string","maxLength":3},
			"seed":{"type":"integer"},
			"image":{"type":"string","format":"byte","default":"D:/unapproved.txt"}
		},
		"required":["image"]
	}}}}}}}})");
	FString Model, Body, Used, Error;
	auto Validate = [&](const FString& Values) { return UComfyRouterModel::ValidateRouterInputs(Schema, Values, Used, Error); };
	TestTrue(TEXT("Intersect allOf bounds and enums"), Validate(TEXT(R"({"count":5,"mode":"b"})")));
	TestFalse(TEXT("Later maximum cannot loosen previous maximum"), Validate(TEXT(R"({"count":6})")));
	TestFalse(TEXT("Later enum cannot add excluded value"), Validate(TEXT(R"({"mode":"c"})")));
	TestFalse(TEXT("No string to integer coercion"), Validate(TEXT(R"({"count":"2"})")));
	TestFalse(TEXT("Reject fractional integer"), Validate(TEXT(R"({"count":2.5})")));
	TestFalse(TEXT("Reject excessive prompt length"), Validate(TEXT(R"({"prompt":"four"})")));
	TestFalse(TEXT("Reject typo"), Validate(TEXT(R"({"promt":"abc"})")));
	TestFalse(TEXT("Reject an uploaded asset handle"), Validate(TEXT(R"({"image":{"__type":"core/ASSET"}})")));
	TestFalse(TEXT("Never read a schema file default"), UComfyRouterModel::BuildRouterRequest(Schema, TEXT("{}"), Model, Body, Used, Error));
	TestTrue(TEXT("File needs an explicit value"), Error.Contains(TEXT("Required Router input missing: image")));
	TestTrue(TEXT("Failed build returns no stale values"), Model.IsEmpty() && Body.IsEmpty() && Used.IsEmpty());
	TestTrue(TEXT("Expose only explicit file selection"), UComfyRouterModel::DescribeRouterModel(Schema, Model, Body, Error)
		&& !Body.Contains(TEXT("unapproved.txt")));
	TestTrue(TEXT("Explicit media and exact large seed"), UComfyRouterModel::BuildRouterRequest(Schema,
		TEXT(R"({"image":"https://cdn.example/image.jpg","seed":9223372036854775807})"), Model, Body, Used, Error));
	TestTrue(TEXT("Seed survives serialization"), Body.Contains(TEXT("9223372036854775807")));
	const FString Cycle = TEXT(R"({"loop":{"$ref":"#/loop"},"paths":{"/v2/models/test/model":{"post":{"requestBody":{"content":{"application/json":{"schema":{"$ref":"#/loop"}}}}}}}})");
	TestFalse(TEXT("Reject circular local refs"), UComfyRouterModel::DescribeRouterModel(Cycle, Model, Body, Error));

	FString Gemini;
	if (!TestTrue(TEXT("Read Gemini schema"), FFileHelper::LoadFileToString(Gemini, *(ComfyRouterModelTests::SuitePath() / TEXT("models/gemini_nano_banana_pro_3.json"))))) return false;
	auto Build = [&](const FString& Values) { return UComfyRouterModel::BuildRouterRequest(Gemini, Values, Model, Body, Used, Error); };
	TestFalse(TEXT("Reject excessive area"), Build(TEXT(R"({"prompt":"sky","image_size":"5632x1024"})")));
	TestFalse(TEXT("Reject excessive ratio"), Build(TEXT(R"({"prompt":"sky","image_size":"4000x400"})")));
	TestTrue(TEXT("Custom size and URL"), Build(TEXT(R"({"prompt":"sky","image_size":"1536x1024","aspect_ratio":"16:9","image":"https://cdn.example/ref.jpg?x=1"})")));
	TestFalse(TEXT("Omit stale aspect ratio"), Body.Contains(TEXT("aspectRatio")) || Used.Contains(TEXT("aspect_ratio")));
	TestTrue(TEXT("URL becomes fileData"), Body.Contains(TEXT("fileData")) && Body.Contains(TEXT("image/jpeg")));
	TestTrue(TEXT("Data URI becomes inlineData"), Build(TEXT(R"({"prompt":"sky","image":"data:image/png;base64,YQ=="})")) && Body.Contains(TEXT("inlineData")));
	TestFalse(TEXT("Reject invalid data URI"), Build(TEXT(R"({"prompt":"sky","image":"data:image/png;base64,!!!"})")));
	TestFalse(TEXT("Reject embedded URL credentials"), Build(TEXT(R"({"prompt":"sky","image":"https://user:pass@cdn.example/ref.png"})")));
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FComfyRouterConstraintsTest, "Comfy.Router.NestedConstraints",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FComfyRouterConstraintsTest::RunTest(const FString& Parameters)
{
	// Both the root and nested objects are refined. A shallow allOf merge would silently
	// drop the required resolution, the tighter duration bounds, and one of the exclusions.
	const FString Schema = TEXT(R"({"paths":{"/v2/models/test/bounds":{"post":{"requestBody":{"content":{"application/json":{"schema":{
		"allOf":[
			{"required":["parameters"],"properties":{"parameters":{"required":["resolution"],"properties":{
				"resolution":{"type":"string","enum":["720P","1080P"]},
				"duration":{"type":"integer","minimum":-1,"maximum":45,"not":{"enum":[0]}}
			}}}},
			{"required":["input"],"properties":{
				"parameters":{"properties":{"duration":{"minimum":-5,"maximum":100,"not":{"enum":[1]}}}},
				"input":{"properties":{"image":{"type":"string","format":"byte","default":"D:/unapproved.txt"}}},
				"seed":{"type":"integer","minimum":4,"maximum":4}
			}}
		]
	}}}}}}}})");
	FString Model, Body, Used, Error;
	auto Build = [&](const FString& Values) { return UComfyRouterModel::BuildRouterRequest(Schema, Values, Model, Body, Used, Error); };
	TestFalse(TEXT("Do not assume a billable resolution"), Build(TEXT("{}")));
	TestTrue(TEXT("Nested required field named"), Error.Contains(TEXT("resolution")));
	for (int32 Value : {-2, 0, 1, 46})
	{
		TestFalse(FString::Printf(TEXT("Reject duration %d"), Value), Build(FString::Printf(TEXT(R"({"resolution":"720P","duration":%d})"), Value)));
		TestTrue(TEXT("Exclusion or range rejection names duration"), Error.Contains(TEXT("duration")));
	}
	TestFalse(TEXT("Seed upper bound"), Build(TEXT(R"({"resolution":"720P","seed":5})")));
	TestTrue(TEXT("Accept sentinel duration and bounded random seed"), Build(TEXT(R"({"resolution":"720P","duration":-1,"seed":-1})")));
	TestTrue(TEXT("Required object sent empty, optional local file default excluded"),
		ComfyRouterModelTests::Matches(ComfyRouterModelTests::Parse(TEXT(R"({"input":{},"parameters":{"resolution":"720P","duration":-1},"seed":4})")), Body));
	TestFalse(TEXT("Local file default also absent from provenance values"), Used.Contains(TEXT("unapproved.txt")));
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FComfyRouterOutputTest, "Comfy.Router.ProviderOutputs",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FComfyRouterOutputTest::RunTest(const FString& Parameters)
{
	using namespace ComfyRouterModelTests;
	const auto Gemini = UComfyRouterModel::ExtractOutputs(Parse(TEXT(R"({"candidates":[{"content":{"parts":[
		{"text":"internal","thought":true},{"text":"ok"},
		{"inlineData":{"mimeType":"image/png","data":"!!!"}},
		{"inlineData":{"mimeType":"image/png","data":"YQ=="}},
		{"fileData":{"mimeType":"image/jpeg","fileUri":"https://cdn.example/signed?token=test"}}
	]}}]})")));
	if (!TestEqual(TEXT("All valid Gemini parts"), Gemini.Num(), 3)) return false;
	TestTrue(TEXT("Gemini text"), Gemini[0].Name == TEXT("text") && Gemini[0].Bytes.Num() == 2);
	TestTrue(TEXT("Gemini inline"), Gemini[1].Name == TEXT("image") && Gemini[1].Bytes == TArray<uint8>{97});
	TestTrue(TEXT("Gemini signed file"), Gemini[2].Name == TEXT("image") && Gemini[2].Url.EndsWith(TEXT("token=test")));
	const auto Bfl = UComfyRouterModel::ExtractOutputs(Parse(TEXT(R"({"result":{"sample":"https://cdn.example/id"}})")));
	TestTrue(TEXT("BFL extensionless image"), Bfl.Num() == 1 && Bfl[0].Name == TEXT("image") && Bfl[0].ContentType == TEXT("image/jpeg"));
	const auto Wan = UComfyRouterModel::ExtractOutputs(Parse(TEXT(R"({"output":{"video_url":"https://cdn.example/id","last_frame_url":"https://cdn.example/frame"}})")));
	TestTrue(TEXT("HappyWan results by name"), Wan.Num() == 2 && Wan[0].Name == TEXT("video") && Wan[1].Name == TEXT("image"));
	const auto Links = UComfyRouterModel::ExtractOutputs(Parse(TEXT(R"({
		"status_url":"https://router.example/request/status",
		"response_url":"https://router.example/request",
		"cancel_url":"https://other.example/cancel",
		"unsafe_url":"https://user:pass@cdn.example/image.png",
		"file_url":"file:///tmp/generated.png",
		"image_url":"https://cdn.example/item?signature=a%2Bb&expires=99"
	})")));
	if (!TestEqual(TEXT("Only usable media enters the download list"), Links.Num(), 1)) return false;
	TestFalse(TEXT("External storage has its own origin"), ComfyHttp::IsSameOrigin(TEXT("https://router.example"), Links[0].Url));
	TestEqual(TEXT("Preserve the signed storage URL verbatim"), Links[0].Url, FString(TEXT("https://cdn.example/item?signature=a%2Bb&expires=99")));
	return true;
}

#endif
