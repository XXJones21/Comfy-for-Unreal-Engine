// Copyright Comfy Org. All Rights Reserved.

#include "ComfyTextureRecipe.h"

#if WITH_DEV_AUTOMATION_TESTS && !UE_BUILD_SHIPPING

#include "ComfyEditorLibrary.h"
#include "ComfyTextureState.h"
#include "HAL/FileManager.h"
#include "Misc/Guid.h"
#include "ComfyWorkflow.h"
#include "Dom/JsonObject.h"
#include "Dom/JsonValue.h"
#include "Misc/AutomationTest.h"
#include "Misc/Paths.h"

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FComfyTextureHistoryTest, "Comfy.Editor.TextureGenerator.History",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FComfyTextureHistoryTest::RunTest(const FString& Parameters)
{
	FComfyTextureState State;
	State.Draft.Prompt = TEXT("polished basalt");
	State.Draft.Maps = {TEXT("height")};
	State.Draft.b4K = true;
	State.Draft.Seed = State.MaxSeed;
	State.SeedMode = TEXT("Increment");
	UComfyJob* Job = NewObject<UComfyJob>();
	Job->JobId = TEXT("texture-test-") + FGuid::NewGuid().ToString(EGuidFormats::Digits);
	Job->State = EComfyJobState::Succeeded;
	Job->CreatedAt = Job->FinishedAt = FDateTime::UtcNow();
	State.Record(*Job);
	State.AdvanceSeed();
	TestEqual(TEXT("Increment wraps"), State.Seed, FString(TEXT("0")));
	State.Draft.Seed = 0;
	State.SeedMode = TEXT("Decrement");
	State.AdvanceSeed();
	TestEqual(TEXT("Decrement wraps"), State.Seed, LexToString(State.MaxSeed));
	State.SeedMode = TEXT("Random");
	State.AdvanceSeed();
	TestTrue(TEXT("Random clears the seed"), State.Seed.IsEmpty());
	Job->SaveRecord();
	const FString Folder = Job->GetOutputDirectory();
	UComfyJob* Read = UComfyJob::LoadRecord(GetTransientPackage(), Folder);
	IFileManager::Get().Delete(*(Folder / TEXT("job.json")));
	IFileManager::Get().DeleteDirectory(*Folder);
	if (!TestNotNull(TEXT("Run record restored"), Read)) return false;
	TestTrue(TEXT("Local controls stay out of submitted inputs"), Read->Inputs.IsEmpty());
	TestEqual(TEXT("Original seed retained"), Read->StudioInputs.FindRef(TEXT("seed")), LexToString(State.MaxSeed));
	TestEqual(TEXT("Prompt retained"), Read->StudioInputs.FindRef(TEXT("prompt")), State.Draft.Prompt);
	TestEqual(TEXT("Only requested maps retained"), Read->StudioInputs.FindRef(TEXT("maps")), FString(TEXT("height")));
	TestEqual(TEXT("Resolution retained"), Read->StudioInputs.FindRef(TEXT("size")), FString(TEXT("4k")));
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FComfyTextureRecipeTest, "Comfy.Editor.TextureGenerator.Recipe",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FComfyTextureRecipeTest::RunTest(const FString& Parameters)
{
	UComfyWorkflow* Text = UComfyEditorLibrary::FindWorkflow(TEXT("image_tatami_t2mat"));
	UComfyWorkflow* Image = UComfyEditorLibrary::FindWorkflow(TEXT("image_tatami_i2mat"));
	if (!TestNotNull(TEXT("Text template"), Text) || !TestNotNull(TEXT("Image template"), Image)) return false;
	const FString OriginalText = Text->ApiGraphJson;
	const FString OriginalImage = Image->ApiGraphJson;
	FString Error;
	FComfyTextureRecipe Recipe;
	TestNull(TEXT("Blank text rejected"), Recipe.Build(Text, Error));
	Recipe.Prompt = TEXT("  a \"brick\" wall\nwith ivy and 123456789  ... ");
	Recipe.Seed = 9007199254740991LL;
	Recipe.b4K = true;
	UComfyWorkflow* Full = Recipe.Build(Text, Error);
	if (!TestNotNull(TEXT("4K MiniMax recipe ") + Error, Full)) return false;
	TestTrue(TEXT("Transient recipe"), Full->HasAnyFlags(RF_Transient));
	TestEqual(TEXT("Text source identity"), FPaths::GetBaseFilename(Full->SourceFile), FString(TEXT("image_tatami_t2mat")));
	TestTrue(TEXT("Display name preserved"), Full->DisplayName.EqualTo(Text->DisplayName));
	TestTrue(TEXT("No stale canvas"), Full->UiGraphJson.IsEmpty());
	TestEqual(TEXT("Five maps and texture"), Full->Outputs.Num(), 6);
	TestEqual(TEXT("Twelve Tatami and three MiniMax files"), Full->Inputs.Num(), 15);
	TestTrue(TEXT("Tiling enabled"), Full->RequiredNodeClasses.Contains(TEXT("SeamlessTilingVAE")));
	TestFalse(TEXT("Open model"), Full->bUsesPartnerNodes);
	auto Graph = Full->BuildGraph({}, {}, Error);
	if (!TestTrue(TEXT("Build full API prompt ") + Error, Graph.IsValid())) return false;
	const auto Inputs = [&Graph](const TCHAR* Id) { return Graph->GetObjectField(Id)->GetObjectField(TEXT("inputs")); };
	const auto Link = [&Inputs](const TCHAR* Id, const TCHAR* Field) { return Inputs(Id)->GetArrayField(Field)[0]->AsString(); };
	TestFalse(TEXT("Original text source removed"), Graph->HasField(TEXT("115")) || Graph->HasField(TEXT("124")));
	TestEqual(TEXT("Generated image drives map encoders"), Link(TEXT("101"), TEXT("pixels")), FString(TEXT("121")));
	TestEqual(TEXT("4K width"), Inputs(TEXT("positive"))->GetIntegerField(TEXT("width")), 4096);
	TestEqual(TEXT("Large integer seed"), Inputs(TEXT("ks"))->GetNumberField(TEXT("seed")), double(Recipe.Seed));
	TestEqual(TEXT("Prompt wrapping and escaping"), Inputs(TEXT("positive"))->GetStringField(TEXT("prompt")),
		FString(TEXT("Seamless tileable texture, flat top-down orthographic view of a \"brick\" wall\nwith ivy and 123456789, even soft lighting, no vignette, no perspective, photorealistic, highly detailed.")));

	Recipe.Maps = { TEXT("normal") };
	Recipe.bSeamless = false;
	UComfyWorkflow* Partial = Recipe.Build(Image, Error);
	if (!TestNotNull(TEXT("Image recipe ") + Error, Partial)) return false;
	TestEqual(TEXT("Image source identity"), FPaths::GetBaseFilename(Partial->SourceFile), FString(TEXT("image_tatami_i2mat")));
	TestEqual(TEXT("Just one selected output"), Partial->Outputs.Num(), 1);
	TestEqual(TEXT("Image, model, normal LoRA, conditioning and VAE"), Partial->Inputs.Num(), 5);
	FComfyWorkflowInput Input;
	TestTrue(TEXT("File binding retained"), Partial->FindInput(TEXT("image"), Input) && Input.Type == EComfyInputType::File);
	TestTrue(TEXT("Normal LoRA retained"), Partial->FindInput(TEXT("normal_lora"), Input));
	TestFalse(TEXT("Base color LoRA pruned"), Partial->FindInput(TEXT("basecolor_lora"), Input));
	Graph = Partial->BuildGraph({ { TEXT("image"), TEXT("ivy.png") } }, {}, Error);
	if (!TestTrue(TEXT("Build image API prompt ") + Error, Graph.IsValid())) return false;
	TestEqual(TEXT("Source texture upload"), Inputs(TEXT("99"))->GetStringField(TEXT("image")), FString(TEXT("ivy.png")));
	TestFalse(TEXT("No orphan saves or encoders"), Graph->HasField(TEXT("121")) || Graph->HasField(TEXT("69"))
		|| Graph->HasField(TEXT("101")) || Graph->HasField(TEXT("105")));
	TestEqual(TEXT("Model bypass"), Link(TEXT("53"), TEXT("model")), FString(TEXT("52")));
	TestEqual(TEXT("VAE bypass"), Link(TEXT("109"), TEXT("vae")), FString(TEXT("85")));
	TestFalse(TEXT("No stale tiling requirement"), Partial->ApiGraphJson.Contains(TEXT("SeamlessTiling")));

	Recipe.Maps.Reset();
	TestNull(TEXT("Image needs a map"), Recipe.Build(Image, Error));
	Recipe.Prompt = TEXT("Seamless tileable texture, blue wool... ");
	Recipe.ModelId = TEXT("ideogram");
	Recipe.Seed = 2147483671LL;
	UComfyWorkflow* SourceOnly = Recipe.Build(Text, Error);
	if (!TestNotNull(TEXT("Texture only ") + Error, SourceOnly)) return false;
	TestFalse(TEXT("Local Ideogram nodes are not partner nodes"), SourceOnly->bUsesPartnerNodes);
	TestEqual(TEXT("No unused Tatami files"), SourceOnly->Inputs.Num(), 4);
	TestEqual(TEXT("Texture is always saved"), SourceOnly->Outputs.Num(), 1);
	Graph = SourceOnly->BuildGraph({}, {}, Error);
	if (!TestTrue(TEXT("Build texture API prompt ") + Error, Graph.IsValid())) return false;
	TestFalse(TEXT("No material branches"), Graph->HasField(TEXT("52")));
	TestEqual(TEXT("Unsupported 4K falls back to 2K"), Inputs(TEXT("magic"))->GetIntegerField(TEXT("width")), 2048);
	TestEqual(TEXT("Avoid double wrapping"), Inputs(TEXT("magic"))->GetStringField(TEXT("prompt")), FString(TEXT("Seamless tileable texture, blue wool.")));
	TestEqual(TEXT("Prompt seed"), Inputs(TEXT("magic"))->GetNumberField(TEXT("seed")), double(Recipe.Seed));
	TestEqual(TEXT("Noise seed"), Inputs(TEXT("noise"))->GetNumberField(TEXT("noise_seed")), double(Recipe.Seed));
	TestEqual(TEXT("Open model bypass"), Link(TEXT("magicLora"), TEXT("model")), FString(TEXT("unet")));

	Recipe.Maps = { TEXT("height") };
	Recipe.bSeamless = true;
	Recipe.ModelId = TEXT("nano-banana-3");
	UComfyWorkflow* Partner = Recipe.Build(Text, Error);
	if (!TestNotNull(TEXT("Partner recipe ") + Error, Partner)) return false;
	TestTrue(TEXT("Requires credit confirmation"), Partner->bUsesPartnerNodes);
	TestFalse(TEXT("Unsupported tiling disabled for whole graph"), Partner->ApiGraphJson.Contains(TEXT("SeamlessTiling")));
	Graph = Partner->BuildGraph({}, {}, Error);
	if (!TestTrue(TEXT("Build partner API prompt ") + Error, Graph.IsValid())) return false;
	TestEqual(TEXT("Partner seed reduced to 31 bits"), Inputs(TEXT("gen1"))->GetIntegerField(TEXT("seed")), 23);
	TestEqual(TEXT("Partner size"), Inputs(TEXT("gen1"))->GetStringField(TEXT("resolution")), FString(TEXT("4K")));
	Recipe.ModelId = TEXT("missing-model");
	TestNull(TEXT("Invalid model rejected"), Recipe.Build(Text, Error));
	TestTrue(TEXT("Source templates unchanged"), Text->ApiGraphJson == OriginalText && Image->ApiGraphJson == OriginalImage);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FComfyTextureCatalogTest, "Comfy.Editor.TextureGenerator.Models",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FComfyTextureCatalogTest::RunTest(const FString& Parameters)
{
	UComfyWorkflow* Base = UComfyEditorLibrary::FindWorkflow(TEXT("image_tatami_t2mat"));
	if (!TestNotNull(TEXT("Text template"), Base)) return false;
	const auto& Models = FComfyTextureRecipe::Models();
	TestEqual(TEXT("Desktop model count"), Models.Num(), 33);
	TSet<FString> Ids;
	for (const FComfyTextureModel& Model : Models)
	{
		TestFalse(Model.Id + TEXT(" unique ID"), Ids.Contains(Model.Id));
		Ids.Add(Model.Id);
		for (bool b4K : { false, true })
		{
			FComfyTextureRecipe Recipe;
			Recipe.ModelId = Model.Id;
			Recipe.Prompt = b4K ? TEXT("Blue wool") : TEXT("Orange silk");
			Recipe.b4K = b4K;
			Recipe.Seed = b4K ? 33 : 42;
			Recipe.bSeamless = !b4K;
			Recipe.Maps.Reset();
			FString Error;
			UComfyWorkflow* Workflow = Recipe.Build(Base, Error);
			if (!TestNotNull(Model.Id + TEXT(" ") + Error, Workflow)) continue;
			TestEqual(Model.Id + TEXT(" credit classification"), Workflow->bUsesPartnerNodes, Model.bPartner);
			TestEqual(Model.Id + TEXT(" model dependencies"), Workflow->Inputs.IsEmpty(), Model.bPartner);
			TestTrue(Model.Id + TEXT(" selected prompt"), Workflow->ApiGraphJson.Contains(Recipe.Prompt));
			TestFalse(Model.Id + TEXT(" placeholders replaced"), Workflow->ApiGraphJson.Contains(TEXT("__COMFY_SURFACE_PROMPT__"))
				|| Workflow->ApiGraphJson.Contains(TEXT("123456789")));
			for (const auto& Input : Workflow->Inputs)
				TestTrue(Model.Id + TEXT(" loader download"), Input.Type == EComfyInputType::Model && Input.bHasDefault
					&& Input.Prefer.Contains(Input.DefaultValue) && Input.Download.File == Input.DefaultValue
					&& !Input.Download.Folder.IsEmpty() && Input.Download.Url.StartsWith(TEXT("https://")));
			auto Prompt = Workflow->BuildGraph({}, {}, Error);
			TestTrue(Model.Id + TEXT(" valid API prompt ") + Error, Prompt.IsValid());
		}
	}
	return true;
}

#endif
