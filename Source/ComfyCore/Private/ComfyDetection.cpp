// Copyright Comfy Org. All Rights Reserved.
// Detection rules and default titles follow comfy-python-sdk 11a131b (MIT, Tests/Conformance/LICENSE).

#include "ComfyInterface.h"
#include "ComfyJson.h"

namespace ComfyDetection
{
	using FObject = TSharedPtr<FJsonObject>;
	using FValue = TSharedPtr<FJsonValue>;

	static FObject Object(const FObject& Parent, const FString& Key)
	{
		const FObject* Found = nullptr;
		return Parent && Parent->TryGetObjectField(Key, Found) ? *Found : nullptr;
	}

	static FString String(const FObject& Parent, const FString& Key)
	{
		return Parent && Parent->HasTypedField<EJson::String>(Key) ? Parent->GetStringField(Key) : FString();
	}

	// Sort subgraph addresses by each integer component. Compare digits without overflowing
	// on very large ids. Non-numeric names sort lexicographically after numeric addresses.
	struct FAddress
	{
		FString Id;
		TArray<FString> Parts;

		explicit FAddress(FString InId) : Id(MoveTemp(InId))
		{
			Id.ParseIntoArray(Parts, TEXT(":"), false);
			for (FString& Part : Parts)
			{
				if (Part.IsEmpty() || !Part.IsNumeric() || Part.Contains(TEXT(".")) || Part.Contains(TEXT("+")) || Part.Contains(TEXT("-")))
				{
					Parts.Reset();
					return;
				}
				int32 First = 0;
				while (First + 1 < Part.Len() && Part[First] == '0') ++First;
				Part.RightChopInline(First);
			}
		}

		bool operator<(const FAddress& Other) const
		{
			if (Parts.IsEmpty() != Other.Parts.IsEmpty()) return !Parts.IsEmpty();
			for (int32 Index = 0; Index < FMath::Min(Parts.Num(), Other.Parts.Num()); ++Index)
			{
				if (Parts[Index].Len() != Other.Parts[Index].Len()) return Parts[Index].Len() < Other.Parts[Index].Len();
				if (Parts[Index] != Other.Parts[Index]) return Parts[Index] < Other.Parts[Index];
			}
			return Parts.Num() == Other.Parts.Num() ? Id < Other.Id : Parts.Num() < Other.Parts.Num();
		}
	};

	struct FNamer
	{
		TSet<FString> Taken;

		FString Take(const FString& Base)
		{
			FString Name = Base;
			for (int32 N = 2; Taken.Contains(Name); ++N) Name = Base + TEXT("_") + FString::FromInt(N);
			Taken.Add(Name);
			return Name;
		}
	};

	static FString Words(const FString& Text, bool bCamel)
	{
		FString Result;
		bool bSpace = false;
		TCHAR Prev = 0;
		for (int32 Index = 0; Index < Text.Len(); ++Index)
		{
			const TCHAR C = Text[Index];
			if (C > 127 || !FChar::IsAlnum(C))
			{
				bSpace = true;
				continue;
			}
			const bool bBeforeLower = Index + 1 < Text.Len() && FChar::IsLower(Text[Index + 1]);
			if (bCamel && FChar::IsUpper(C) && (!FChar::IsUpper(Prev) || bBeforeLower)) bSpace = true;
			if (bSpace && !Result.IsEmpty()) Result.AppendChar('_');
			bSpace = false;
			Result.AppendChar(FChar::ToLower(C));
			Prev = C;
		}
		return Result;
	}

	static FString Snake(const FString& Text)
	{
		bool bCamel = true;
		for (TCHAR C : Text) if (FChar::IsWhitespace(C)) bCamel = false;
		const FString Result = Words(Text, bCamel);
		return Result.IsEmpty() ? FString(TEXT("input")) : Result;
	}

	static void AddStems(TSet<FString>& Out, const FString& Text, bool bCamel)
	{
		TArray<FString> Tokens;
		Words(Text, bCamel).ParseIntoArray(Tokens, TEXT("_"));
		for (FString& Token : Tokens)
		{
			if (Token.Len() > 4)
			{
				for (const TCHAR* Suffix : {TEXT("ers"), TEXT("er"), TEXT("ing"), TEXT("s")})
				{
					if (Token.RemoveFromEnd(Suffix)) break;
				}
			}
			Out.Add(Token);
		}
	}

	// Most ComfyUI display names share at least half the words of their class. The SDK also
	// records exceptions, so e.g. a default partner-node title never renames the prompt.
	static bool IsCustom(const FString& Class, const FString& Title)
	{
		static const TMap<FString, FString> Defaults = {
			{ TEXT("APG"), TEXT("Adaptive Projected Guidance") },
			{ TEXT("BuildPoseFile"), TEXT("Create 3D Animation File") },
			{ TEXT("ByteDance2ReferenceNodeV2"), TEXT("ByteDance Seedance 2.5 Reference to Video") },
			{ TEXT("ColorToRGBInt"), TEXT("Color Picker") },
			{ TEXT("ComfyAndNode"), TEXT("And") },
			{ TEXT("ComfyNotNode"), TEXT("Not") },
			{ TEXT("ComfyOrNode"), TEXT("Or") },
			{ TEXT("ComfySwitchNode"), TEXT("If/Else Switch") },
			{ TEXT("ConditioningSetProperties"), TEXT("Cond Set Props") },
			{ TEXT("ConditioningSetPropertiesAndCombine"), TEXT("Cond Set Props Combine") },
			{ TEXT("ControlNetApplySD3"), TEXT("Apply Controlnet with VAE") },
			{ TEXT("DA3Inference"), TEXT("Run Depth Anything 3") },
			{ TEXT("File3DToSplat"), TEXT("Get Splat") },
			{ TEXT("Flux2ImageNode"), TEXT("Flux.2 Image") },
			{ TEXT("Flux31ImageNode"), TEXT("FLUX 3.1 Image") },
			{ TEXT("Flux3ImageNode"), TEXT("FLUX 3 Image") },
			{ TEXT("FluxKontextMultiReferenceLatentMethod"), TEXT("Edit Model Reference Method") },
			{ TEXT("FluxVTONode"), TEXT("Flux Virtual Try-On") },
			{ TEXT("GeminiImage2Node"), TEXT("Nano Banana Pro (Google Gemini Image)") },
			{ TEXT("GeminiNanoBanana2"), TEXT("Nano Banana 2") },
			{ TEXT("GeminiNanoBanana2V2"), TEXT("Nano Banana 2.1") },
			{ TEXT("GeminiNodeV2"), TEXT("Google Gemini") },
			{ TEXT("GeminiNodeV3"), TEXT("Google Gemini") },
			{ TEXT("Kling4ImageNode"), TEXT("Kling 4.0 Image") },
			{ TEXT("Krea2ImageNode"), TEXT("Krea 2 Image") },
			{ TEXT("Krea3ImageNode"), TEXT("Krea 3 Image") },
			{ TEXT("LoadDA3Model"), TEXT("Load Depth Anything 3") },
			{ TEXT("Mahiro"), TEXT("Positive-Biased Guidance") },
			{ TEXT("OpenAIGPTImage1"), TEXT("OpenAI GPT Image 2") },
			{ TEXT("OpenAIGPTImageNodeV2"), TEXT("OpenAI GPT Image") },
			{ TEXT("OpenAIGPTImageNodeV3"), TEXT("OpenAI GPT Image 2.6") },
			{ TEXT("PrimitiveString"), TEXT("Text") },
			{ TEXT("PrimitiveStringMultiline"), TEXT("Text (Multiline)") },
			{ TEXT("RTDETR_detect"), TEXT("Run Real-Time Detection (RT-DETR)") },
			{ TEXT("Rodin3D_Gen2"), TEXT("Rodin 3D Generate - Gen-2 Generate") },
			{ TEXT("TCFG"), TEXT("Tangential Damping CFG") },
			{ TEXT("TencentHunyuan3D36ImageToModelNode"), TEXT("Hy3D 3.6: Image(s) to Model") },
			{ TEXT("TencentHunyuan3D36TextToModelNode"), TEXT("Hy3D 3.6: Text to Model") },
			{ TEXT("TencentModelTo3DUVNode"), TEXT("Hy3D: Model to UV") },
			{ TEXT("TripoConversionNode"), TEXT("Tripo: Convert model") },
		};
		if (Title.TrimStartAndEnd().IsEmpty() || Title == Class || Defaults.FindRef(Class) == Title) return false;
		const FString FlatClass = Words(Class, false).Replace(TEXT("_"), TEXT(""));
		if (Words(Title, false).Replace(TEXT("_"), TEXT("")).Contains(FlatClass)) return false;
		TSet<FString> ClassWords, TitleWords;
		AddStems(ClassWords, Class, true);
		AddStems(TitleWords, Title, false);
		AddStems(TitleWords, Title, true);
		int32 Shared = 0;
		for (const FString& Word : ClassWords) if (TitleWords.Contains(Word)) ++Shared;
		return Shared * 2 < ClassWords.Num();
	}

	static EComfyOutputKind OutputKind(const FString& Class)
	{
		if (Class.IsEmpty()) return EComfyOutputKind::File;
		if (Class.Contains(TEXT("Audio"), ESearchCase::CaseSensitive)) return EComfyOutputKind::Audio;
		for (const TCHAR* Word : {TEXT("GLB"), TEXT("3D"), TEXT("Mesh")})
			if (Class.Contains(Word, ESearchCase::CaseSensitive)) return EComfyOutputKind::Mesh;
		for (const TCHAR* Word : {TEXT("Video"), TEXT("Animated"), TEXT("WEBM")})
			if (Class.Contains(Word, ESearchCase::CaseSensitive)) return EComfyOutputKind::Video;
		if (Class.Contains(TEXT("Text"), ESearchCase::CaseSensitive) || Class.Contains(TEXT("String"), ESearchCase::CaseSensitive)) return EComfyOutputKind::Text;
		return EComfyOutputKind::Image;
	}

	static FString DefaultName(EComfyOutputKind Kind)
	{
		return StaticEnum<EComfyOutputKind>()->GetNameStringByValue(int64(Kind)).ToLower();
	}

	static void DetectNode(const FObject& Node, const FString& Id, FNamer& InputNames, FNamer& OutputNames,
		TArray<FComfyWorkflowInput>& Inputs, TArray<FComfyWorkflowOutput>& Outputs)
	{
		static const TMap<FString, FString> Loaders = {
			{TEXT("LoadImage"), TEXT("image")}, {TEXT("LoadImageMask"), TEXT("image")}, {TEXT("LoadImageOutput"), TEXT("image")},
			{TEXT("LoadAudio"), TEXT("audio")}, {TEXT("LoadVideo"), TEXT("file")},
			{TEXT("Load3D"), TEXT("model_file")}, {TEXT("Load3DModel"), TEXT("model_file")},
		};
		static const TSet<FString> Previews{TEXT("PreviewImage"), TEXT("PreviewAudio"), TEXT("Preview3D"), TEXT("PreviewVideo")};
		static const TSet<FString> Text{TEXT("text"), TEXT("prompt"), TEXT("negative_prompt"), TEXT("tags"), TEXT("lyrics")};
		static const TSet<FString> Integers{TEXT("steps"), TEXT("width"), TEXT("height"), TEXT("batch_size"), TEXT("length")};
		static const TSet<FString> Floats{TEXT("cfg"), TEXT("denoise"), TEXT("seconds"), TEXT("duration")};
		static const TSet<FString> Models{TEXT("ckpt_name"), TEXT("unet_name"), TEXT("lora_name"), TEXT("vae_name")};

		const FString Class = String(Node, TEXT("class_type"));
		if (Class.IsEmpty()) return;
		const FString Title = String(Object(Node, TEXT("_meta")), TEXT("title"));
		const bool bCustom = IsCustom(Class, Title);
		const FObject Widgets = Object(Node, TEXT("inputs"));
		if (Class.StartsWith(TEXT("Save"), ESearchCase::CaseSensitive) || Previews.Contains(Class))
		{
			auto& Output = Outputs.AddDefaulted_GetRef();
			Output.NodeId = Id;
			Output.Kind = OutputKind(Class);
			Output.Name = OutputNames.Take(bCustom ? Snake(Title) : DefaultName(Output.Kind));
			return;
		}

		auto AddInput = [&](const FString& Widget, const FString& Base, EComfyInputType Type, const FValue& Value)
		{
			auto& Input = Inputs.AddDefaulted_GetRef();
			Input.NodeId = Id;
			Input.InputName = Widget;
			Input.Type = Type;
			Input.Name = InputNames.Take(Base);
			if (bCustom) Input.Label = Title + TEXT(" · ") + Widget;
			if (!Value) return;
			Input.bHasDefault = true;
			if (Type == EComfyInputType::Float) Input.DefaultValue = ComfyJson::FloatString(Value->AsNumber());
			else if ((Type == EComfyInputType::Int || Type == EComfyInputType::Seed) && Value->AsString().Contains(TEXT(".")))
				Input.DefaultValue = FString::Printf(TEXT("%.0f"), FMath::TruncToDouble(Value->AsNumber()));
			else Input.DefaultValue = ComfyInterface::TextOf(Value);
		};
		if (const FString* File = Loaders.Find(Class))
		{
			const FValue Value = Widgets ? Widgets->TryGetField(*File) : nullptr;
			if (!ComfyInterface::IsLink(Value))
			{
				AddInput(*File, bCustom ? Snake(Title) : *File, EComfyInputType::File, Value && Value->Type == EJson::String ? Value : nullptr);
			}
			return;
		}
		if (!Widgets) return;
		for (const auto& Pair : Widgets->Values)
		{
			const FString Widget(Pair.Key);
			const auto& Value = Pair.Value;
			FString Base = bCustom ? Snake(Title) + TEXT("_") + Widget : Widget;
			if (Value->Type == EJson::String && Text.Contains(Widget))
			{
				if (Widget != TEXT("tags") && Widget != TEXT("lyrics"))
				{
					if (Widget.Contains(TEXT("negative")) || Title.Contains(TEXT("negative"))) Base = TEXT("negative_prompt");
					else Base = bCustom ? Snake(Title) : FString(TEXT("prompt"));
				}
				AddInput(Widget, Base, EComfyInputType::Text, Value);
			}
			else if (Value->Type == EJson::String && Models.Contains(Widget)) AddInput(Widget, Base, EComfyInputType::Model, Value);
			else if (Value->Type == EJson::Number && FMath::IsFinite(Value->AsNumber()))
			{
				if (Widget == TEXT("seed") || Widget == TEXT("noise_seed")) AddInput(Widget, TEXT("seed"), EComfyInputType::Seed, Value);
				else if (Integers.Contains(Widget)) AddInput(Widget, Base, EComfyInputType::Int, Value);
				else if (Floats.Contains(Widget)) AddInput(Widget, Base, EComfyInputType::Float, Value);
			}
		}
	}

	static bool ReadId(const FValue& Value, FString& Id)
	{
		if (!Value || (Value->Type != EJson::Number && Value->Type != EJson::String)) return false;
		Id = Value->AsString();
		return Value->Type == EJson::String || (!Id.Contains(TEXT(".")) && !Id.Contains(TEXT("e")));
	}

	static bool ReadPick(const FValue& Pick, FString& Id, FString& Widget)
	{
		FValue NodeId, Name;
		if (Pick->Type == EJson::Array && Pick->AsArray().Num() >= 2)
		{
			NodeId = Pick->AsArray()[0];
			Name = Pick->AsArray()[1];
		}
		else if (Pick->Type == EJson::Object)
		{
			for (const TCHAR* Key : {TEXT("nodeId"), TEXT("node_id"), TEXT("node")})
				if ((NodeId = Pick->AsObject()->TryGetField(Key))) break;
			for (const TCHAR* Key : {TEXT("widgetName"), TEXT("name"), TEXT("input")})
				if ((Name = Pick->AsObject()->TryGetField(Key))) break;
		}
		if (!ReadId(NodeId, Id) || !Name || Name->Type != EJson::String) return false;
		Widget = Name->AsString();
		return !Widget.IsEmpty();
	}

	// A selection can include other scalar widgets. Keep its order and reuse detected names
	// and types when possible. Never turn a connection into a user-editable value.
	static void PickInputs(const FObject& Graph, const TArray<FValue>& Picks, TArray<FComfyWorkflowInput>& Inputs)
	{
		TArray<FComfyWorkflowInput> Chosen;
		FNamer Names;
		for (const FValue& Pick : Picks)
		{
			FString Id, Widget;
			if (!ReadPick(Pick, Id, Widget)) continue;
			const auto* Detected = Inputs.FindByPredicate([&](const auto& Input) { return Input.NodeId == Id && Input.InputName == Widget; });
			if (Detected)
			{
				Chosen.Add(*Detected);
				Chosen.Last().Name = Names.Take(Detected->Name);
				continue;
			}
			const auto Widgets = Object(Object(Graph, Id), TEXT("inputs"));
			const FValue Value = Widgets ? Widgets->TryGetField(Widget) : nullptr;
			if (!Widgets || (Value && (Value->Type == EJson::Array || Value->Type == EJson::Object))) continue;
			auto& Input = Chosen.AddDefaulted_GetRef();
			Input.Name = Names.Take(Snake(Widget) + TEXT("_") + Snake(Id));
			Input.NodeId = Id;
			Input.InputName = Widget;
			if (!Value || Value->IsNull()) continue;
			Input.bHasDefault = true;
			Input.DefaultValue = ComfyInterface::TextOf(Value);
			if (Value->Type == EJson::Boolean) Input.Type = EComfyInputType::Bool;
			if (Value->Type == EJson::Number)
			{
				const bool bFloat = Input.DefaultValue.Contains(TEXT(".")) || Input.DefaultValue.Contains(TEXT("e"));
				Input.Type = bFloat ? EComfyInputType::Float : EComfyInputType::Int;
			}
		}
		Inputs = MoveTemp(Chosen);
	}

	static void PickOutputs(const FObject& Graph, const TArray<FValue>& Picks, TArray<FComfyWorkflowOutput>& Outputs)
	{
		TArray<FComfyWorkflowOutput> Chosen;
		FNamer Names;
		for (const FValue& Pick : Picks)
		{
			FString Id;
			if (!ReadId(Pick, Id)) continue;
			const FObject Node = Object(Graph, Id);
			if (!Node) continue;
			const auto* Detected = Outputs.FindByPredicate([&](const auto& Output) { return Output.NodeId == Id; });
			auto& Output = Chosen.AddDefaulted_GetRef();
			Output.NodeId = Id;
			Output.Kind = Detected ? Detected->Kind : OutputKind(String(Node, TEXT("class_type")));
			Output.Name = Names.Take(Detected ? Detected->Name : DefaultName(Output.Kind));
		}
		Outputs = MoveTemp(Chosen);
	}
}

void ComfyInterface::Detect(const TSharedPtr<FJsonObject>& Graph, const TSharedPtr<FJsonObject>& Linear,
	TArray<FComfyWorkflowInput>& Inputs, TArray<FComfyWorkflowOutput>& Outputs)
{
	using namespace ComfyDetection;
	Inputs.Reset();
	Outputs.Reset();
	if (!Graph) return;
	TArray<FAddress> Nodes;
	for (const auto& Pair : Graph->Values) Nodes.Emplace(FString(Pair.Key));
	Nodes.Sort();
	FNamer InputNames, OutputNames;
	for (const FAddress& Node : Nodes)
	{
		DetectNode(Object(Graph, Node.Id), Node.Id, InputNames, OutputNames, Inputs, Outputs);
	}
	if (!Linear) return;
	const TArray<TSharedPtr<FJsonValue>>* Picks = nullptr;
	if (Linear->TryGetArrayField(TEXT("inputs"), Picks)) PickInputs(Graph, *Picks, Inputs);
	if (Linear->TryGetArrayField(TEXT("outputs"), Picks)) PickOutputs(Graph, *Picks, Outputs);
}
