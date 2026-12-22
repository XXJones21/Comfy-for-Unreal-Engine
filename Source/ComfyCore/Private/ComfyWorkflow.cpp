// Copyright Comfy Org. All Rights Reserved.

#include "ComfyWorkflow.h"
#include "ComfyInterface.h"
#include "ComfyJson.h"
#include "ComfyRuntimeLibrary.h"
#include "Backends/ComfyHttp.h"
#include "Dom/JsonObject.h"
#include "Dom/JsonValue.h"
#include "Serialization/JsonReader.h"
#include "Serialization/JsonSerializer.h"
#include "Serialization/JsonWriter.h"
#include "Policies/CondensedJsonPrintPolicy.h"
#include "Misc/FileHelper.h"
#include "HAL/PlatformFileManager.h"
#include "Misc/Paths.h"
#include "Misc/SecureHash.h"
#include "Math/UnrealMathUtility.h"
#include "UObject/Package.h"

namespace ComfyWorkflowPrivate
{
	// v0.2 ships both JSON and baked .uassets with some ranges only in tooltips.
	// Upgrade the in-memory form without dirtying packages or changing source hashes.
	static void ApplyStarterRanges(UComfyWorkflow& Workflow)
	{
		if (Workflow.Group != TEXT("Starter")) return;
		struct FRange
		{
			const TCHAR* NodeClass;
			const TCHAR* Name;
			double Min, Max, Step;
		};
		// Template contracts for duration and dimensions. Remaining ranges are
		// the corresponding ComfyUI node limits.
		static constexpr FRange Ranges[] = {
			{TEXT("ConditioningStableAudio"), TEXT("seconds"), 1, 47, .05},
			{TEXT("TextEncodeAceStepAudio1.5"), TEXT("seconds"), 10, 240, .05},
			{TEXT("TextEncodeAceStepAudio1.5"), TEXT("bpm"), 10, 300, 1},
			{TEXT("VAEDecodeHunyuan3D"), TEXT("octree_resolution"), 16, 512, 1},
			{TEXT("ImageScaleToTotalPixels"), TEXT("megapixels"), .01, 16, .01},
			{TEXT("ImageScaleBy"), TEXT("scale"), .01, 8, .01},
			{TEXT("EmptyFlux2LatentImage"), TEXT("width"), 512, 2048, 1},
			{TEXT("EmptyFlux2LatentImage"), TEXT("height"), 512, 2048, 1},
		};
		for (auto& Input : Workflow.Inputs)
		{
			if (Input.Type != EComfyInputType::Int && Input.Type != EComfyInputType::Float) continue;
			if (Input.bHasMin || Input.bHasMax) continue; // Preserve explicitly authored limits.
			for (const auto& Range : Ranges)
			{
				if (Input.Name != Range.Name || !Workflow.RequiredNodeClasses.Contains(Range.NodeClass)) continue;
				Input.bHasMin = Input.bHasMax = true;
				Input.Min = Range.Min;
				Input.Max = Range.Max;
				if (Input.Step == 0) Input.Step = Range.Step;
				break;
			}
		}
	}

	/** Partner (API) node classes share these prefixes and suffixes in ComfyUI's comfy_api_nodes. */
	static bool IsPartnerNodeClass(const FString& ClassType)
	{
		// This core conditioning node uses a local CLIP model. The live catalog still decides credit safety.
		if (ClassType == TEXT("MiniMaxH3ImageConditioning")) return false;
		static const TCHAR* Markers[] = {
			TEXT("ApiNode"), TEXT("OpenAI"), TEXT("Gemini"), TEXT("Kling"), TEXT("Runway"), TEXT("Luma"), TEXT("Pika"),
			TEXT("Ideogram"), TEXT("Recraft"), TEXT("Tripo"), TEXT("Meshy"), TEXT("Rodin"), TEXT("Minimax"), TEXT("ElevenLabs"),
			TEXT("Veo"), TEXT("ByteDance"), TEXT("Seedance"), TEXT("Seedream"), TEXT("Higgsfield"), TEXT("FluxPro"), TEXT("BFL"),
			TEXT("StabilityStable"), TEXT("Moonvalley"), TEXT("Vidu"), TEXT("Wan2"), TEXT("FishAudio"), TEXT("Tencent3D"),
		};
		for (const TCHAR* Marker : Markers)
		{
			if (ClassType.Contains(Marker))
			{
				return true;
			}
		}
		return false;
	}

}

void UComfyWorkflow::PostLoad()
{
	Super::PostLoad();
	if (IsBuiltIn()) ComfyWorkflowPrivate::ApplyStarterRanges(*this);
}

bool ComfyWorkflowInputs::IsImage(const FComfyWorkflowInput& Input)
{
	return Input.Type == EComfyInputType::File && (Input.Source.Equals(TEXT("SelectedTextures"), ESearchCase::IgnoreCase)
		|| Input.Source.Equals(TEXT("ViewportCapture"), ESearchCase::IgnoreCase)
		|| Input.InputName.Equals(TEXT("image"), ESearchCase::IgnoreCase));
}

FString ComfyWorkflowInputs::NewSeed(const FComfyWorkflowInput& Input, const FString& Previous)
{
	// Bounds are doubles. Generate in the exactly representable integer range,
	// while preserving wider explicit seed tokens in the regular binding path.
	constexpr double Limit = 9007199254740991.;
	const double Low = Input.bHasMin ? FMath::Max(0., Input.Min) : 0.;
	const double High = Input.bHasMax ? FMath::Min(Limit, Input.Max) : Limit;
	if (Low > High) return {};
	const int64 Min = FMath::CeilToInt64(Low);
	const int64 Max = FMath::FloorToInt64(High);
	if (Min > Max) return {};
	int64 Seed = Min + UComfyRuntimeLibrary::NewSeed() % (Max - Min + 1);
	if (LexToString(Seed) == Previous) Seed = Seed == Max ? Min : Seed + 1;
	return LexToString(Seed);
}

bool ComfyWorkflowInputs::ValidateFile(const FComfyWorkflowInput& Input, const FString& Path, FString& Error)
{
	if (!IsImage(Input) || Path.IsEmpty()) return true;
	const FString Ext = FPaths::GetExtension(Path).ToLower();
	static const TSet<FString> Images = {TEXT("png"), TEXT("jpg"), TEXT("jpeg"), TEXT("webp"),
		TEXT("bmp"), TEXT("tif"), TEXT("tiff"), TEXT("gif")};
	auto Reject = [&]()
	{
		Error = FString::Printf(TEXT("Input '%s' needs a PNG, JPEG, WebP, BMP, GIF or TIFF image."), *Input.Name);
		return false;
	};
	if (!Images.Contains(Ext)) return Reject();
	// Graph-only callers may be supplying a backend reference. RunWorkflow
	// separately requires an actual file for every explicitly selected upload.
	if (!FPaths::FileExists(Path)) return true;
	TUniquePtr<IFileHandle> File(FPlatformFileManager::Get().GetPlatformFile().OpenRead(*Path));
	uint8 Header[12];
	if (!File || File->Size() < int64(sizeof(Header)) || !File->Read(Header, sizeof(Header))) return Reject();
	// Check the signature as well, so renaming an exported mesh cannot authorize its upload.
	auto Starts = [&Header](const char* Magic, int32 Size) { return !FMemory::Memcmp(Header, Magic, Size); };
	if (Ext == TEXT("png") && Starts("\x89PNG\r\n\x1a\n", 8)) return true;
	if ((Ext == TEXT("jpg") || Ext == TEXT("jpeg")) && Starts("\xff\xd8\xff", 3)) return true;
	if (Ext == TEXT("webp") && Starts("RIFF", 4) && !FMemory::Memcmp(Header + 8, "WEBP", 4)) return true;
	if (Ext == TEXT("bmp") && Starts("BM", 2)) return true;
	if ((Ext == TEXT("tif") || Ext == TEXT("tiff")) && (Starts("II*\0", 4) || Starts("MM\0*", 4))) return true;
	if (Ext == TEXT("gif") && (Starts("GIF87a", 6) || Starts("GIF89a", 6))) return true;
	return Reject();
}

bool FComfyBuiltInSource::Read(const FString& WorkflowPath, FString& OutError)
{
	OutError.Reset();
	Hash.Reset();
	Canvas.Reset();
	if (!FFileHelper::LoadFileToString(Document, *WorkflowPath))
	{
		OutError = TEXT("Could not read ") + WorkflowPath;
		return false;
	}
	// Keep the existing six assets current across LF and CRLF checkouts.
	Document.ReplaceInline(TEXT("\r\n"), TEXT("\n"));
	const FString Resources = FPaths::GetPath(FPaths::GetPath(WorkflowPath));
	const FString TemplatePath = Resources / TEXT("Templates") / FPaths::GetCleanFilename(WorkflowPath);
	if (FPaths::FileExists(TemplatePath))
	{
		TSharedPtr<FJsonObject> Layout;
		if (!FFileHelper::LoadFileToString(Canvas, *TemplatePath) || !ComfyJson::Parse(Canvas, Layout)
			|| !Layout->HasTypedField<EJson::Array>(TEXT("nodes")) || !Layout->HasTypedField<EJson::Array>(TEXT("links")))
		{
			OutError = TEXT("Invalid ComfyUI layout in ") + TemplatePath;
			return false;
		}
	}
	// The original ASCII documents retain their MD5. Hash the full UTF-8 text for Unicode layouts.
	const FString Source = Canvas.IsEmpty() ? Document : Document + TEXT("\n") + Canvas.Replace(TEXT("\r\n"), TEXT("\n"));
	const FTCHARToUTF8 Bytes(*Source);
	Hash = FMD5::HashBytes(reinterpret_cast<const uint8*>(Bytes.Get()), Bytes.Length());
	return true;
}

bool FComfyBuiltInSource::ApplyTo(UComfyWorkflow& Workflow, FString& OutError) const
{
	if (!Workflow.SetGraphFromJson(Document, true, OutError)) return false;
	Workflow.UiGraphJson = Canvas;
	Workflow.BuiltInSourceHash = Hash;
	return true;
}

bool UComfyWorkflow::SetGraphFromJson(const FString& Json, bool bDetectInterface, FString& OutError)
{
	return LoadDocument(Json, bDetectInterface, true, OutError);
}

bool UComfyWorkflow::LoadCanvas(const FString& CanvasJson, const FString& ApiJson, bool bDetectInterface, FString& OutError)
{
	TSharedPtr<FJsonObject> Canvas, Api;
	if (!ComfyJson::Parse(CanvasJson, Canvas) || !ComfyJson::Parse(ApiJson, Api))
	{
		OutError = TEXT("Invalid ComfyUI workflow or API prompt.");
		return false;
	}
	const TSharedPtr<FJsonObject>* Extra = nullptr;
	auto Bundle = MakeShared<FJsonObject>();
	Bundle->SetObjectField(TEXT("prompt"), Api);
	if (Canvas->TryGetObjectField(TEXT("extra"), Extra))
	{
		for (auto Key : {TEXT("comfy_interface"), TEXT("comfy_unreal"), TEXT("linearData")})
			if ((*Extra)->HasField(Key)) Bundle->SetField(Key, (*Extra)->TryGetField(Key));
	}
	if (!LoadDocument(ComfyHttp::JsonToString(Bundle), bDetectInterface, true, OutError)) return false;
	UiGraphJson = CanvasJson;
	return true;
}

bool UComfyWorkflow::LoadDocument(const FString& Json, bool bDetectInterface, bool bMigrateLegacy, FString& OutError)
{
	OutError.Reset();
	TSharedPtr<FJsonObject> Document;
	if (!ComfyJson::Parse(Json, Document))
	{
		OutError = TEXT("The file isn't valid JSON.");
		return false;
	}
	if (Document->HasField(TEXT("nodes")) && Document->HasField(TEXT("links")))
	{
		OutError = TEXT("This is ComfyUI's canvas save format. Use Export (API) or Send to Unreal instead.");
		return false;
	}
	TSharedPtr<FJsonObject> Graph = Document, Manifest, Linear;
	bool bLegacy = false;
	const TSharedPtr<FJsonObject>* Wrapped = nullptr;
	if (Document->TryGetObjectField(TEXT("prompt"), Wrapped) && !(*Wrapped)->HasTypedField<EJson::String>(TEXT("class_type")))
	{
		Graph = *Wrapped;
		const TSharedPtr<FJsonObject>* Obj = nullptr;
		if (Document->HasField(TEXT("comfy_interface")))
		{
			if (!Document->TryGetObjectField(TEXT("comfy_interface"), Obj))
			{
				OutError = TEXT("comfy_interface must be an object.");
				return false;
			}
			Manifest = *Obj;
		}
		else if (bMigrateLegacy && (Document->TryGetObjectField(TEXT("comfy_unreal"), Obj) || Document->TryGetObjectField(TEXT("manifest"), Obj)))
		{
			Manifest = *Obj;
			bLegacy = true;
		}
		else if (Document->TryGetObjectField(TEXT("linearData"), Obj)) Linear = *Obj;
	}

	TSet<FString> Classes;
	bool bPartner = false;
	for (const auto& Pair : Graph->Values)
	{
		const TSharedPtr<FJsonObject>* Node = nullptr;
		FString ClassType;
		if (!Pair.Value->TryGetObject(Node) || !(*Node)->HasTypedField<EJson::String>(TEXT("class_type"))
			|| !(*Node)->TryGetStringField(TEXT("class_type"), ClassType) || ClassType.IsEmpty())
		{
			OutError = FString::Printf(TEXT("Node '%s' has no class_type. Import an API-format workflow."), *FString(Pair.Key));
			return false;
		}
		Classes.Add(ClassType);
		bPartner |= ComfyWorkflowPrivate::IsPartnerNodeClass(ClassType);
	}
	if (Classes.IsEmpty())
	{
		OutError = TEXT("The workflow has no nodes.");
		return false;
	}

	// Validate against a temporary interface first so a failed reimport leaves the asset intact.
	UComfyWorkflow* Pending = nullptr;
	if (bDetectInterface || Manifest || Linear)
	{
		Pending = NewObject<UComfyWorkflow>();
		ComfyInterface::Detect(Graph, Linear, Pending->Inputs, Pending->Outputs);
		if (Manifest && !ComfyInterface::Read(*Pending, Graph, Manifest, bLegacy, OutError)) return false;
	}
	Modify();
	ApiGraphJson = ComfyHttp::JsonToString(Graph.ToSharedRef());
	GraphHash = FMD5::HashAnsiString(*ApiGraphJson);
	RequiredNodeClasses = Classes.Array();
	RequiredNodeClasses.Sort();
	bUsesPartnerNodes = bPartner;
	if (Pending)
	{
		InterfaceOrigin = Manifest ? TEXT("comfy_interface") : Linear ? TEXT("linear_data") : TEXT("detected");
		Inputs = MoveTemp(Pending->Inputs);
		Outputs = MoveTemp(Pending->Outputs);
		Presets = MoveTemp(Pending->Presets);
		HintsJson = MoveTemp(Pending->HintsJson);
		Group = MoveTemp(Pending->Group);
		if (!Pending->DisplayName.IsEmpty()) DisplayName = Pending->DisplayName;
		Description = Pending->Description;
		Category = Pending->Category;
		ComfyWorkflowPrivate::ApplyStarterRanges(*this);
	}
	return true;
}

TSharedPtr<FJsonObject> UComfyWorkflow::ParseGraph(FString& OutError) const
{
	TSharedPtr<FJsonObject> Graph;
	if (!ComfyJson::Parse(ApiGraphJson, Graph)) OutError = TEXT("Workflow has no valid API graph.");
	return Graph;
}

void UComfyWorkflow::DetectInterface()
{
	FString Error;
	if (auto Graph = ParseGraph(Error))
	{
		Modify();
		ComfyInterface::Detect(Graph, nullptr, Inputs, Outputs);
		Presets.Reset();
		InterfaceOrigin = TEXT("detected");
	}
}

bool UComfyWorkflow::FindInput(const FString& Name, FComfyWorkflowInput& OutInput) const
{
	if (const FComfyWorkflowInput* Found = Inputs.FindByPredicate([&Name](const FComfyWorkflowInput& Input) { return Input.Name == Name; }))
	{
		OutInput = *Found;
		return true;
	}
	return false;
}

TArray<FString> UComfyWorkflow::GetInputNames() const
{
	TArray<FString> Names;
	for (const FComfyWorkflowInput& Input : Inputs)
	{
		Names.Add(Input.Name);
	}
	return Names;
}

FString UComfyWorkflow::GetInputSchemaJson() const
{
	const TSharedRef<FJsonObject> Schema = MakeShared<FJsonObject>();
	Schema->SetStringField(TEXT("type"), TEXT("object"));
	const TSharedRef<FJsonObject> Properties = MakeShared<FJsonObject>();
	for (const FComfyWorkflowInput& Input : Inputs)
	{
		const TSharedRef<FJsonObject> Prop = MakeShared<FJsonObject>();
		switch (Input.Type)
		{
		case EComfyInputType::Seed:
		case EComfyInputType::Int:
			Prop->SetStringField(TEXT("type"), TEXT("integer"));
			break;
		case EComfyInputType::Float:
			Prop->SetStringField(TEXT("type"), TEXT("number"));
			break;
		case EComfyInputType::Bool:
			Prop->SetStringField(TEXT("type"), TEXT("boolean"));
			break;
		default:
			Prop->SetStringField(TEXT("type"), TEXT("string"));
			break;
		}
		FString PropDescription = Input.Label;
		if (Input.Type == EComfyInputType::File)
		{
			PropDescription += ComfyWorkflowInputs::IsImage(Input)
				? TEXT(". Absolute path to a PNG, JPEG, WebP, BMP, GIF or TIFF image.")
				: TEXT(". Absolute path of a local file to upload.");
		}
		if (Input.Type == EComfyInputType::Seed)
		{
			PropDescription += TEXT(". A negative value means a new random seed.");
		}
		if (Input.Type == EComfyInputType::Model)
		{
			PropDescription += Input.Family.IsEmpty() ? FString(TEXT(". A model file on the backend.")) : FString::Printf(TEXT(". A %s model file on the backend."), *Input.Family);
		}
		Prop->SetStringField(TEXT("description"), PropDescription);
		Prop->SetStringField(TEXT("title"), Input.Label.IsEmpty() ? Input.Name : Input.Label);
		if (Input.bHasMin) Prop->SetNumberField(TEXT("minimum"), Input.Min);
		if (Input.bHasMax) Prop->SetNumberField(TEXT("maximum"), Input.Max);
		if (Input.Type == EComfyInputType::Text) Prop->SetBoolField(TEXT("x-multiline"), true);
		if (Input.Type != EComfyInputType::File && (Input.bHasDefault || !Input.DefaultValue.IsEmpty()))
		{
			FString Error;
			if (auto Default = ComfyInterface::FromText(Input, Input.DefaultValue, Error)) Prop->SetField(TEXT("default"), Default);
		}
		if (Input.Options.Num() > 0)
		{
			TArray<TSharedPtr<FJsonValue>> Enum;
			for (const FString& Option : Input.Options)
			{
				Enum.Add(MakeShared<FJsonValueString>(Option));
			}
			Prop->SetArrayField(TEXT("enum"), Enum);
		}
		Properties->SetObjectField(Input.Name, Prop);
	}
	Schema->SetObjectField(TEXT("properties"), Properties);
	Schema->SetBoolField(TEXT("additionalProperties"), false);
	Schema->SetStringField(TEXT("$schema"), TEXT("https://json-schema.org/draft/2020-12/schema"));

	FString Out;
	const TSharedRef<TJsonWriter<>> Writer = TJsonWriterFactory<>::Create(&Out);
	FJsonSerializer::Serialize(Schema, Writer);
	return Out;
}

UComfyWorkflow* UComfyWorkflow::CreateTransientFromJson(const FString& Json, FString& OutError)
{
	UComfyWorkflow* Workflow = NewObject<UComfyWorkflow>(GetTransientPackage(), NAME_None, RF_Transient);
	if (!Workflow->SetGraphFromJson(Json, true, OutError))
	{
		return nullptr;
	}
	if (Workflow->DisplayName.IsEmpty()) Workflow->DisplayName = FText::FromString(TEXT("Inline workflow"));
	return Workflow;
}

bool UComfyWorkflow::BindInputsJson(const FString& Json, TMap<FString, FString>& Values, FString& OutError) const
{
	OutError.Reset();
	TSharedPtr<FJsonObject> Object;
	if (!ComfyJson::Parse(Json, Object))
	{
		OutError = TEXT("Expected a JSON object of named inputs.");
		return false;
	}
	TMap<FString, FString> Result;
	for (const auto& Pair : Object->Values)
	{
		FComfyWorkflowInput Spec;
		if (!FindInput(FString(Pair.Key), Spec))
		{
			OutError = FString::Printf(TEXT("Unknown input '%s'."), *FString(Pair.Key));
			return false;
		}
		auto Value = ComfyInterface::Coerce(Spec, Pair.Value, OutError);
		if (!Value) return false;
		if (Spec.Type == EComfyInputType::File && !ComfyWorkflowInputs::ValidateFile(Spec, Value->AsString(), OutError)) return false;
		Result.Add(Spec.Name, ComfyInterface::TextOf(Value));
	}
	Values = MoveTemp(Result);
	return true;
}

bool UComfyWorkflow::GetPresetValues(const FString& Name, TMap<FString, FString>& Values, FString& OutError) const
{
	OutError.Reset();
	for (const auto& Preset : Presets)
	{
		if (Preset.Name != Name) continue;
		for (const auto& Pair : Preset.Values)
		{
			FComfyWorkflowInput Spec;
			if (!FindInput(FString(Pair.Key), Spec) || Spec.Type == EComfyInputType::File || !ComfyInterface::FromText(Spec, Pair.Value, OutError))
			{
				OutError = TEXT("Invalid preset input: ") + Pair.Key;
				return false;
			}
		}
		Values = Preset.Values;
		return true;
	}
	OutError = TEXT("Unknown preset: ") + Name;
	return false;
}

TSharedPtr<FJsonObject> UComfyWorkflow::BuildGraph(const TMap<FString, FString>& Values,
	const TMap<FString, TSharedPtr<FJsonValue>>& FileReferences, FString& OutError, TSharedPtr<FJsonObject> Used) const
{
	OutError.Reset();
	auto Graph = ParseGraph(OutError);
	if (!Graph) return nullptr;
	for (const auto& Pair : Values)
	{
		FComfyWorkflowInput Spec;
		if (!FindInput(FString(Pair.Key), Spec))
		{
			OutError = FString::Printf(TEXT("Workflow %s has no input named '%s'. Inputs: %s"), *GetDisplayNameString(), *Pair.Key, *FString::Join(GetInputNames(), TEXT(", ")));
			return nullptr;
		}
	}
	TSet<FString> Names;
	TMap<FString, TSet<FString>> Targets;
	for (const auto& I : Inputs)
	{
		const TSharedPtr<FJsonObject>* Node = nullptr;
		const TSharedPtr<FJsonObject>* Widgets = nullptr;
		if (I.Name.IsEmpty() || Names.Contains(I.Name) || Targets.FindOrAdd(I.NodeId).Contains(I.InputName)
			|| !Graph->TryGetObjectField(I.NodeId, Node) || !(*Node)->TryGetObjectField(TEXT("inputs"), Widgets)
			|| !(*Widgets)->HasField(I.InputName))
		{
			OutError = FString::Printf(TEXT("Input '%s' has a duplicate name or a missing or duplicate target %s.%s."), *I.Name, *I.NodeId, *I.InputName);
			return nullptr;
		}
		Names.Add(I.Name);
		Targets.FindChecked(I.NodeId).Add(I.InputName);
		const auto Original = (*Widgets)->TryGetField(I.InputName);
		const FString* Given = Values.Find(I.Name);
		TSharedPtr<FJsonValue> Value;
		if (ComfyInterface::IsLink(Original))
		{
			if (Given && !Given->IsEmpty() && !(I.Type == EComfyInputType::Seed && (*Given == TEXT("-1") || *Given == TEXT("random"))))
			{
				OutError = TEXT("Cannot override a connected widget: ") + I.Name;
				return nullptr;
			}
			Value = Original;
		}
		else if (I.Type == EComfyInputType::File)
		{
			// Imported paths are remote references only. Uploads are authorized solely by an explicit selection.
			if (Given && !Given->IsEmpty())
			{
				if (!FileReferences.Contains(I.Name) && !ComfyWorkflowInputs::ValidateFile(I, *Given, OutError)) return nullptr;
				Value = MakeShared<FJsonValueString>(*Given);
			}
			else if (Original->Type == EJson::String && !Original->AsString().IsEmpty()) Value = Original;
			else if (Original->Type == EJson::Object) Value = Original;
			else
			{
				OutError = TEXT("Choose a file for input ") + I.Name;
				return nullptr;
			}
		}
		else
		{
			if (Given) Value = ComfyInterface::FromText(I, *Given, OutError);
			else if (I.Type == EComfyInputType::Seed) Value = MakeShared<FJsonValueNull>();
			else if (I.bHasDefault || !I.DefaultValue.IsEmpty()) Value = ComfyInterface::FromText(I, I.DefaultValue, OutError);
			else Value = ComfyInterface::Coerce(I, Original, OutError);
			if (!Value) return nullptr;
			if (I.Type == EComfyInputType::Seed && (Value->IsNull() || Value->AsNumber() < 0))
			{
				const FString Seed = ComfyWorkflowInputs::NewSeed(I);
				if (Seed.IsEmpty())
				{
					OutError = FString::Printf(TEXT("Input '%s' needs a fixed seed within its permitted range."), *I.Name);
					return nullptr;
				}
				Value = MakeShared<FJsonValueNumberString>(Seed);
			}
		}
		if (Used) Used->SetField(I.Name, Value);
		if (I.Type == EComfyInputType::File && FileReferences.Contains(I.Name))
		{
			Value = FileReferences.FindChecked(I.Name);
			if (!Value || Value->IsNull())
			{
				OutError = TEXT("Missing backend file reference for ") + I.Name;
				return nullptr;
			}
		}
		(*Widgets)->SetField(I.InputName, Value);
	}
	Names.Reset();
	for (const auto& O : Outputs)
	{
		if (O.Name.IsEmpty() || Names.Contains(O.Name) || !Graph->HasTypedField<EJson::Object>(O.NodeId))
		{
			OutError = TEXT("Duplicate or invalid output: ") + O.Name;
			return nullptr;
		}
		Names.Add(O.Name);
	}
	return Graph;
}

FString UComfyWorkflow::GetNodeClass(const FString& NodeId) const
{
	FString Error;
	const TSharedPtr<FJsonObject> Graph = ParseGraph(Error);
	const TSharedPtr<FJsonObject>* Node = nullptr;
	FString ClassType;
	if (Graph.IsValid() && Graph->TryGetObjectField(NodeId, Node) && Node)
	{
		(*Node)->TryGetStringField(TEXT("class_type"), ClassType);
	}
	return ClassType;
}

const FComfyWorkflowOutput* UComfyWorkflow::FindOutputForNode(const FString& NodeId) const
{
	return Outputs.FindByPredicate([&NodeId](const FComfyWorkflowOutput& Output) { return Output.NodeId == NodeId; });
}

bool UComfyWorkflow::IsBuiltIn() const
{
	if (GetPathName().StartsWith(FString(BuiltInAssetPath) + TEXT("/")))
	{
		return true;
	}
	return HasAnyFlags(RF_Transient) && FPaths::GetPath(SourceFile).EndsWith(TEXT("Resources/Workflows"));
}

FString UComfyWorkflow::GetDisplayNameString() const
{
	return DisplayName.IsEmpty() ? GetName() : DisplayName.ToString();
}
