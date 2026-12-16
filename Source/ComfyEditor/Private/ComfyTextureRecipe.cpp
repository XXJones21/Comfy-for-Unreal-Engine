// Copyright Comfy Org. All Rights Reserved.

#include "ComfyTextureRecipe.h"
#include "ComfyWorkflow.h"
#include "Dom/JsonObject.h"
#include "Dom/JsonValue.h"
#include "Engine/Texture2D.h"
#include "ImageCore.h"
#include "ImageUtils.h"
#include "Interfaces/IPluginManager.h"
#include "Misc/FileHelper.h"
#include "Misc/Paths.h"
#include "Policies/CondensedJsonPrintPolicy.h"
#include "Serialization/JsonSerializer.h"
#include "UObject/Package.h"

UTexture2D* FComfyTextureRecipe::LoadThumbnail(const FString& Path)
{
	FImage Image;
	if (!IsInGameThread() || Path.IsEmpty() || !FPaths::FileExists(Path) || !FImageUtils::LoadImage(*Path, Image)
		|| Image.NumSlices != 1 || Image.SizeX <= 0 || Image.SizeY <= 0) return nullptr;

	// Filter at native precision before expanding gray maps to four channels.
	// This avoids a full-resolution float copy of a 4K height map.
	const bool bGray = Image.Format == ERawImageFormat::G8 || Image.Format == ERawImageFormat::G16;
	if (bGray) Image.GammaSpace = EGammaSpace::Linear;
	const int32 Largest = FMath::Max(Image.SizeX, Image.SizeY);
	if (Largest > 256)
	{
		const double Scale = 256.0 / Largest;
		FImageCore::ResizeImageInPlace(Image, FMath::Max(1, FMath::RoundToInt32(Image.SizeX * Scale)),
			FMath::Max(1, FMath::RoundToInt32(Image.SizeY * Scale)));
	}
	// Show the raw intensity of a scalar map as gray in Slate, without an extra gamma conversion.
	Image.ChangeFormat(ERawImageFormat::BGRA8, bGray ? EGammaSpace::Linear : EGammaSpace::sRGB);
	Image.GammaSpace = EGammaSpace::sRGB;
	return FImageUtils::CreateTexture2DFromImage(Image);
}

const TArray<FComfyTextureModel>& FComfyTextureRecipe::Models()
{
	static const TArray<FComfyTextureModel> Catalog = []
	{
		TArray<FComfyTextureModel> Result;
		const auto Plugin = IPluginManager::Get().FindPlugin(TEXT("ComfyUnreal"));
		FString Json;
		TSharedPtr<FJsonObject> Root;
		const TArray<TSharedPtr<FJsonValue>>* Entries = nullptr;
		if (!Plugin || !FFileHelper::LoadFileToString(Json, *(Plugin->GetBaseDir() / TEXT("Resources/TextureGenerator/models.json")))
			|| !FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(Json), Root)
			|| !Root->TryGetArrayField(TEXT("models"), Entries)) return Result;

		for (const auto& Entry : *Entries)
		{
			const TSharedPtr<FJsonObject>* Item = nullptr;
			FComfyTextureModel Model;
			if (!Entry->TryGetObject(Item) || !(*Item)->TryGetStringField(TEXT("id"), Model.Id)
				|| !(*Item)->TryGetStringField(TEXT("name"), Model.Name)
				|| !(*Item)->TryGetStringField(TEXT("maker"), Model.Maker)
				|| !(*Item)->TryGetBoolField(TEXT("partner"), Model.bPartner)
				|| !(*Item)->TryGetBoolField(TEXT("seamless"), Model.bSeamless)
				|| !(*Item)->TryGetBoolField(TEXT("big"), Model.bBig)
				|| !(*Item)->TryGetBoolField(TEXT("seed"), Model.bSeed)
				|| !(*Item)->HasTypedField<EJson::Array>(TEXT("files"))
				|| !(*Item)->HasTypedField<EJson::Object>(TEXT("2k"))
				|| (Model.bBig && !(*Item)->HasTypedField<EJson::Object>(TEXT("4k")))) continue;
			Model.Definition = *Item;
			Result.Add(MoveTemp(Model));
		}
		return Result;
	}();
	return Catalog;
}

namespace ComfyTextureRecipePrivate
{
	static FString SurfacePrompt(FString Text)
	{
		Text.TrimStartAndEndInline();
		while (Text.RemoveFromEnd(TEXT("."))) Text.TrimEndInline();
		const FString Prefix = TEXT("seamless tileable texture");
		if (Text.StartsWith(Prefix, ESearchCase::IgnoreCase)
			&& (Text.Len() == Prefix.Len() || (!FChar::IsAlnum(Text[Prefix.Len()]) && Text[Prefix.Len()] != '_')))
			return Text + TEXT(".");

		return TEXT("Seamless tileable texture, flat top-down orthographic view of ") + Text
			+ TEXT(", even soft lighting, no vignette, no perspective, photorealistic, highly detailed.");
	}

	// Only mutate a per-run copy of the selected source graph. Prompts may contain
	// quotes, newlines, or the numeric seed marker itself.
	static bool AddSource(FJsonObject& Graph, const TSharedPtr<FJsonObject>& Template, const FString& Prompt, int64 Seed)
	{
		TSharedPtr<FJsonObject> Source = MakeShared<FJsonObject>();
		FJsonObject::Duplicate(Template, Source);
		bool bFoundPrompt = false;
		for (const auto& Pair : Source->Values)
		{
			const TSharedPtr<FJsonObject>* Node = nullptr;
			const TSharedPtr<FJsonObject>* Inputs = nullptr;
			if (!Pair.Value->TryGetObject(Node) || !(*Node)->TryGetObjectField(TEXT("inputs"), Inputs)) return false;
			for (auto& Field : (*Inputs)->Values)
			{
				if (Field.Value->Type == EJson::String)
				{
					FString Value = Field.Value->AsString();
					if (Value.ReplaceInline(TEXT("__COMFY_SURFACE_PROMPT__"), *Prompt, ESearchCase::CaseSensitive))
					{
						Field.Value = MakeShared<FJsonValueString>(MoveTemp(Value));
						bFoundPrompt = true;
					}
				}
				else if (Field.Value->Type == EJson::Number && Field.Value->AsNumber() == 123456789)
					Field.Value = MakeShared<FJsonValueNumberString>(LexToString(Seed));
			}
			Graph.SetField(Pair.Key, Pair.Value);
		}
		return bFoundPrompt && Source->HasField(TEXT("121"));
	}

	// Walk backwards from each selected save. Skipping a tiling node reconnects
	// the consumer to its original model or VAE and leaves that node unvisited.
	static bool Visit(const FJsonObject& Graph, const FString& Id, bool bTiling, TSet<FString>& Keep)
	{
		if (Keep.Contains(Id)) return true;
		const TSharedPtr<FJsonObject>* Node = nullptr;
		const TSharedPtr<FJsonObject>* Inputs = nullptr;
		if (!Graph.TryGetObjectField(Id, Node) || !(*Node)->TryGetObjectField(TEXT("inputs"), Inputs)) return false;
		Keep.Add(Id);
		for (auto& Field : (*Inputs)->Values)
		{
			const TArray<TSharedPtr<FJsonValue>>* Link = nullptr;
			int32 Bypassed = 0;
			while (Field.Value && Field.Value->TryGetArray(Link) && Link->Num() == 2
				&& (*Link)[0]->Type == EJson::String && (*Link)[1]->Type == EJson::Number)
			{
				const FString Parent = (*Link)[0]->AsString();
				const TSharedPtr<FJsonObject>* Upstream = nullptr;
				FString Class;
				if (!Graph.TryGetObjectField(Parent, Upstream) || !(*Upstream)->TryGetStringField(TEXT("class_type"), Class)) return false;
				if (bTiling || !Class.StartsWith(TEXT("SeamlessTiling")))
				{
					if (!Visit(Graph, Parent, bTiling, Keep)) return false;
					break;
				}
				const TSharedPtr<FJsonObject>* Through = nullptr;
				if (++Bypassed > Graph.Values.Num() || !(*Upstream)->TryGetObjectField(TEXT("inputs"), Through)) return false;
				Field.Value = (*Through)->TryGetField((*Through)->HasField(TEXT("model")) ? TEXT("model") : TEXT("vae"));
				if (!Field.Value || Field.Value->Type != EJson::Array) return false;
			}
		}
		return true;
	}

	static bool AddModelInput(UComfyWorkflow& Workflow, const FJsonObject& Graph, const FJsonObject& File, const FString& Family)
	{
		const FString Class = File.GetStringField(TEXT("node"));
		const FString Field = File.GetStringField(TEXT("field"));
		const FString Name = File.GetStringField(TEXT("name"));
		for (const auto& Pair : Graph.Values)
		{
			const auto& Node = Pair.Value->AsObject();
			FString Value;
			if (Node->GetStringField(TEXT("class_type")) != Class
				|| !Node->GetObjectField(TEXT("inputs"))->TryGetStringField(Field, Value) || Value != Name) continue;

			FComfyWorkflowInput& Input = Workflow.Inputs.AddDefaulted_GetRef();
			Input.Type = EComfyInputType::Model;
			Input.NodeId = FString(Pair.Key);
			Input.InputName = Field;
			Input.Name = TEXT("source_") + Input.NodeId + TEXT("_") + Field;
			Input.Label = File.GetStringField(TEXT("label"));
			Input.Family = Family;
			Input.bHasDefault = true;
			Input.DefaultValue = Name;
			Input.Prefer.Add(Name);
			Input.Download.File = Name;
			Input.Download.Folder = File.GetStringField(TEXT("folder"));
			Input.Download.Url = File.GetStringField(TEXT("url"));
			Input.Download.Size = FString::Printf(TEXT("%.2f GB"), File.GetNumberField(TEXT("size")) / 1.e9);
			return true;
		}
		return false;
	}
}

UComfyWorkflow* FComfyTextureRecipe::Build(UComfyWorkflow* Base, FString& OutError) const
{
	using namespace ComfyTextureRecipePrivate;
	OutError.Reset();
	TSharedPtr<FJsonObject> Graph;
	if (!Base || !FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(Base->ApiGraphJson), Graph,
		FJsonSerializer::EFlags::StoreNumbersAsStrings) || Graph->HasField(TEXT("121")) == Graph->HasField(TEXT("99")))
	{
		OutError = TEXT("Choose the Tatami Text to Material or Image to Material workflow.");
		return nullptr;
	}
	const bool bText = Graph->HasField(TEXT("121"));
	const FComfyTextureModel* Model = nullptr;
	if (bText)
	{
		Model = Models().FindByPredicate([this](const auto& Item) { return Item.Id == ModelId; });
		if (!Model || Prompt.TrimStartAndEnd().IsEmpty() || Seed < 0)
		{
			OutError = !Model ? TEXT("Texture Generator model unavailable. Check Resources/TextureGenerator/models.json.")
				: Seed < 0 ? TEXT("Choose a nonnegative seed.") : TEXT("Describe the surface to generate.");
			return nullptr;
		}
		// The built-in MiniMax source occupies 113 and above. Every encoder
		// consumes save 121, which is present in all Desktop source variants.
		for (auto It = Graph->Values.CreateIterator(); It; ++It)
			if (FCString::Atoi(*FString(It.Key())) >= 113) It.RemoveCurrent();
		const auto& Source = Model->Definition->GetObjectField(b4K && Model->bBig ? TEXT("4k") : TEXT("2k"));
		if (!AddSource(*Graph, Source, SurfacePrompt(Prompt), Model->bPartner ? Seed % 2147483648LL : Seed))
		{
			OutError = TEXT("Invalid texture model recipe for ") + Model->Name;
			return nullptr;
		}
	}

	const bool bTiling = bSeamless && (!Model || Model->bSeamless);
	TSet<FString> Keep;
	TArray<FComfyWorkflowOutput> Outputs;
	for (const auto& Output : Base->Outputs)
	{
		if (!Maps.Contains(Output.Name) && !(bText && Output.Name == TEXT("texture"))) continue;
		if (!Visit(*Graph, Output.NodeId, bTiling, Keep))
		{
			OutError = TEXT("Incomplete texture graph for ") + Output.Name;
			return nullptr;
		}
		Outputs.Add(Output);
	}
	if (Outputs.IsEmpty() || Outputs.Num() != Maps.Num() + (bText ? 1 : 0))
	{
		OutError = TEXT("Choose valid material maps. Image mode needs at least one map.");
		return nullptr;
	}
	for (auto It = Graph->Values.CreateIterator(); It; ++It)
		if (!Keep.Contains(FString(It.Key()))) It.RemoveCurrent();

	FString Json;
	FJsonSerializer::Serialize(Graph.ToSharedRef(), TJsonWriterFactory<TCHAR, TCondensedJsonPrintPolicy<TCHAR>>::Create(&Json));
	UComfyWorkflow* Workflow = NewObject<UComfyWorkflow>(GetTransientPackage(), NAME_None, RF_Transient);
	if (!Workflow->SetGraphFromJson(Json, false, OutError)) return nullptr;
	Workflow->DisplayName = Base->DisplayName;
	Workflow->Description = Base->Description;
	Workflow->Category = Base->Category;
	Workflow->Group = Base->Group;
	Workflow->InterfaceOrigin = Base->InterfaceOrigin;
	Workflow->HintsJson = Base->HintsJson;
	Workflow->SourceFile = Base->SourceFile.IsEmpty()
		? (bText ? TEXT("image_tatami_t2mat.json") : TEXT("image_tatami_i2mat.json")) : Base->SourceFile;
	Workflow->Outputs = MoveTemp(Outputs);
	// The generic class-name heuristic also matches the local Ideogram 4.6
	// scheduler. The catalog knows which source variants are actually paid.
	Workflow->bUsesPartnerNodes = Base->bUsesPartnerNodes || (Model && Model->bPartner);
	for (const auto& Input : Base->Inputs)
		if ((Input.Type == EComfyInputType::File || Input.Type == EComfyInputType::Model) && Keep.Contains(Input.NodeId))
			Workflow->Inputs.Add(Input);
	if (Model)
	{
		for (const auto& File : Model->Definition->GetArrayField(TEXT("files")))
		{
			if (File->Type != EJson::Object || !AddModelInput(*Workflow, *Graph, *File->AsObject(), Model->Name))
			{
				OutError = TEXT("Missing model loader for ") + Model->Name;
				return nullptr;
			}
		}
	}
	return Workflow;
}
