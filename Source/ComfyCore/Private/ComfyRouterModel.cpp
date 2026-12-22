// Copyright Comfy Org. All Rights Reserved.
// Router schema and provider adapters follow comfy-python-sdk 11a131b (MIT, Tests/Conformance/LICENSE).

#include "ComfyRouterModel.h"

#include "Backends/ComfyHttp.h"
#include "ComfyInterface.h"
#include "ComfyOutputs.h"
#include "ComfyJson.h"
#include "Dom/JsonObject.h"
#include "Dom/JsonValue.h"
#include "Internationalization/Regex.h"
#include "Misc/Base64.h"
#include "Misc/FileHelper.h"
#include "Misc/Paths.h"

namespace ComfyRouterModelPrivate
{
using FObject = TSharedPtr<FJsonObject>;
using FValue = TSharedPtr<FJsonValue>;
using FValues = TArray<FValue>;

static FObject Parse(const FString& Json)
{
	FObject Root;
	return ComfyJson::Parse(Json, Root) ? Root : nullptr;
}

static FObject AsObject(const FValue& Value)
{
	return Value && Value->Type == EJson::Object ? Value->AsObject() : nullptr;
}

static FObject Child(const FObject& Object, const FString& Key)
{
	return Object ? AsObject(Object->TryGetField(Key)) : nullptr;
}

static FString String(const FObject& Object, const FString& Key)
{
	return Object && Object->HasTypedField<EJson::String>(Key) ? Object->GetStringField(Key) : FString();
}

static bool Flag(const FObject& Object, const FString& Key, bool bDefault = false)
{
	return Object && Object->HasTypedField<EJson::Boolean>(Key) ? Object->GetBoolField(Key) : bDefault;
}

static const FValues& List(const FObject& Object, const FString& Key)
{
	static const FValues Empty;
	const FValues* Items = nullptr;
	return Object && Object->TryGetArrayField(Key, Items) ? *Items : Empty;
}

static bool Has(const FValues& Items, const FValue& Value)
{
	return Items.ContainsByPredicate([&](const FValue& Item)
	{
		return Item->Type == Value->Type && FJsonValue::CompareEqual(*Item, *Value);
	});
}

static bool Required(const FObject& Object, const FString& Key)
{
	return Has(List(Object, TEXT("required")), MakeShared<FJsonValueString>(Key));
}

static void CopyField(const FObject& From, const FString& Key, const FObject& To, const FString& Destination)
{
	const FValue Value = From->TryGetField(Key);
	if (Value && !Value->IsNull()) To->SetField(Destination, Value);
}

// Resolve only the levels the adapters use. Recursive provider types (e.g. tools) can be present
// elsewhere in the same document. Never follow a reference outside this OpenAPI document.
struct FResolver
{
	FObject Document;
	FString Error;
	int32 Remaining = 4096;

	FObject Resolve(const FObject& Schema, int32 Depth = 0)
	{
		if (!Schema || !Error.IsEmpty()) return nullptr;
		if (Depth > 32 || --Remaining < 0)
		{
			Error = TEXT("Router schema contains a cycle or exceeds the reference limit.");
			return nullptr;
		}
		if (!Schema->HasField(TEXT("$ref")) && !Schema->HasField(TEXT("allOf"))) return Schema;
		FObject Result = MakeShared<FJsonObject>();
		if (Schema->HasField(TEXT("$ref")))
		{
			FString Ref = String(Schema, TEXT("$ref"));
			if (!Ref.RemoveFromStart(TEXT("#/")))
			{
				Error = TEXT("Only references within the Router schema are supported.");
				return nullptr;
			}
			FObject Target = Document;
			TArray<FString> Segments;
			Ref.ParseIntoArray(Segments, TEXT("/"), false);
			for (const FString& Part : Segments)
			{
				Target = Child(Target, Part.Replace(TEXT("~1"), TEXT("/")).Replace(TEXT("~0"), TEXT("~")));
			}
			Merge(Result, Resolve(Target, Depth + 1));
		}
		for (const FValue& Part : List(Schema, TEXT("allOf")))
		{
			Merge(Result, Resolve(AsObject(Part), Depth + 1));
		}
		Merge(Result, Schema);
		return Result;
	}

	// Every allOf member applies. Intersect constraints and combine child schemas lazily so that
	// refining a shared property cannot loosen an earlier bound or discard required children.
	void Merge(const FObject& Into, const FObject& Source)
	{
		if (!Error.IsEmpty()) return;
		if (!Source)
		{
			Error = TEXT("Missing or invalid Router schema reference.");
			return;
		}
		for (const auto& Pair : Source->Values)
		{
			const FString Key(Pair.Key);
			if (Key == TEXT("$ref") || Key == TEXT("allOf")) continue;
			const FValue Old = Into->TryGetField(Key);
			const FValue& Next = Pair.Value;
			if (!Old || *Old == *Next)
			{
				Into->SetField(Key, Next);
				continue;
			}
			if (Key == TEXT("properties") && AsObject(Old) && AsObject(Next))
			{
				FObject Properties = MakeShared<FJsonObject>();
				Properties->Values = Old->AsObject()->Values;
				for (const auto& Field : Next->AsObject()->Values)
				{
					const FString Name(Field.Key);
					if (FValue Prev = Properties->TryGetField(Name))
					{
						FObject Both = MakeShared<FJsonObject>();
						Both->SetArrayField(TEXT("allOf"), FValues{Prev, Field.Value});
						Properties->SetObjectField(Name, Both);
					}
					else Properties->SetField(Name, Field.Value);
				}
				Into->SetObjectField(Key, Properties);
			}
			else if (Key == TEXT("required") || Key == TEXT("not"))
			{
				const bool bNot = Key == TEXT("not");
				const FString Field = bNot ? TEXT("enum") : Key;
				FValues Items = List(bNot ? AsObject(Old) : Into, Field);
				for (const FValue& Item : List(bNot ? AsObject(Next) : Source, Field))
				{
					if (!Has(Items, Item)) Items.Add(Item);
				}
				FObject Target = bNot ? FObject(MakeShared<FJsonObject>()) : Into;
				Target->SetArrayField(Field, MoveTemp(Items));
				if (bNot) Into->SetObjectField(Key, Target);
			}
			else if (Key == TEXT("enum"))
			{
				FValues Items = List(Into, Key);
				Items.RemoveAll([&](const FValue& Item) { return !Has(List(Source, Key), Item); });
				if (Items.IsEmpty()) Error = TEXT("Router schema has incompatible enum choices.");
				Into->SetArrayField(Key, MoveTemp(Items));
			}
			else if ((Key == TEXT("minimum") || Key == TEXT("maximum") || Key == TEXT("maxLength"))
				&& Old->Type == EJson::Number && Next->Type == EJson::Number)
			{
				const bool bTighter = Key == TEXT("minimum") ? Next->AsNumber() > Old->AsNumber() : Next->AsNumber() < Old->AsNumber();
				if (bTighter) Into->SetField(Key, Next);
			}
			else if (Key == TEXT("type") || Key == TEXT("pattern") || Key == TEXT("anyOf") || Key == TEXT("oneOf"))
			{
				Error = FString::Printf(TEXT("Cannot safely merge differing Router schema %s constraints."), *Key);
			}
			else Into->SetField(Key, Next);
		}
	}

	FObject Property(const FObject& Schema, const FString& Name)
	{
		return Resolve(Child(Child(Schema, TEXT("properties")), Name));
	}
};

static FObject Input(const FString& Name, const FString& Path, const FString& Type, const FObject& Hints)
{
	FObject Spec = MakeShared<FJsonObject>();
	Spec->SetStringField(TEXT("name"), Name);
	Spec->SetStringField(TEXT("node_id"), TEXT(""));
	Spec->SetStringField(TEXT("input"), Path);
	Spec->SetStringField(TEXT("type"), Type);
	if (!Hints->Values.IsEmpty()) Spec->SetObjectField(TEXT("hints"), Hints);
	return Spec;
}

static FObject Scalar(const FString& Name, const FString& Path, const FObject& Schema, bool bRequired)
{
	if (!Schema) return nullptr;
	FObject Hints = MakeShared<FJsonObject>();
	if (bRequired) Hints->SetBoolField(TEXT("required"), true);
	if (const FObject Not = Child(Schema, TEXT("not"))) CopyField(Not, TEXT("enum"), Hints, TEXT("excluded"));
	CopyField(Schema, TEXT("maxLength"), Hints, TEXT("max_length"));
	CopyField(Schema, TEXT("pattern"), Hints, TEXT("pattern"));

	FString Kind = String(Schema, TEXT("type"));
	const FValues& Variants = List(Schema, Schema->HasField(TEXT("anyOf")) ? TEXT("anyOf") : TEXT("oneOf"));
	if ((Kind.IsEmpty() || Kind == TEXT("string")) && !Variants.IsEmpty())
	{
		FValues Choices;
		for (const FValue& Variant : Variants)
		{
			const FObject Part = AsObject(Variant);
			if (String(Part, TEXT("type")) != TEXT("string")) return nullptr;
			Kind = TEXT("string");
			Choices.Append(List(Part, TEXT("enum")));
			if (Part->HasField(TEXT("pattern")) && Hints->HasField(TEXT("pattern"))) return nullptr;
			CopyField(Part, TEXT("pattern"), Hints, TEXT("pattern"));
		}
		if (!Choices.IsEmpty()) Hints->SetArrayField(TEXT("choices"), MoveTemp(Choices));
	}

	const FString Format = String(Schema, TEXT("format"));
	const FValues& Enum = List(Schema, TEXT("enum"));
	FString Type;
	if (!Enum.IsEmpty() && !Enum.ContainsByPredicate([](const FValue& Item) { return Item->Type != EJson::String; })) Type = TEXT("Enum");
	else if (Kind == TEXT("boolean")) Type = TEXT("Bool");
	else if (Kind == TEXT("integer")) Type = Name == TEXT("seed") ? TEXT("Seed") : TEXT("Int");
	else if (Kind == TEXT("number")) Type = TEXT("Float");
	else if (Kind == TEXT("string"))
	{
		const bool bBase64 = Format == TEXT("byte") || Format == TEXT("binary") || String(Schema, TEXT("description")).Contains(TEXT("base64"));
		const bool bMedia = Name.Contains(TEXT("image")) || Name.Contains(TEXT("mask")) || Name.Contains(TEXT("video")) || Name.Contains(TEXT("audio"));
		if (bBase64 || (Format == TEXT("uri") && bMedia))
		{
			Type = TEXT("File");
			Hints->SetStringField(TEXT("encoding"), bBase64 ? TEXT("base64") : TEXT("url"));
		}
		else Type = Name.Contains(TEXT("prompt")) || Name.Equals(TEXT("text"), ESearchCase::IgnoreCase) ? TEXT("Text") : TEXT("String");
	}
	else return nullptr;

	FObject Spec = Input(Name, Path, Type, Hints);
	CopyField(Schema, TEXT("title"), Spec, TEXT("label"));
	CopyField(Schema, TEXT("description"), Spec, TEXT("tooltip"));
	if (Type != TEXT("File")) CopyField(Schema, TEXT("default"), Spec, TEXT("default"));
	if (!Enum.IsEmpty()) Spec->SetArrayField(TEXT("options"), Enum);
	CopyField(Schema, TEXT("minimum"), Spec, TEXT("min"));
	CopyField(Schema, TEXT("maximum"), Spec, TEXT("max"));
	return Spec;
}

static FObject BodySchema(const FObject& Body)
{
	return Child(Child(Child(Body, TEXT("content")), TEXT("application/json")), TEXT("schema"));
}

static FObject ReadManifest(const FString& SchemaJson, FString& Error)
{
	Error.Reset();
	const FObject Doc = Parse(SchemaJson);
	const FObject Paths = Child(Doc, TEXT("paths"));
	FObject Post;
	FString Model = String(Doc, TEXT("x-comfy-router-model-id"));
	if (Paths)
	{
		for (const auto& Pair : Paths->Values)
		{
			Post = Child(AsObject(Pair.Value), TEXT("post"));
			if (!Post) continue;
			if (Model.IsEmpty())
			{
				Model = FString(Pair.Key);
				Model.RemoveFromStart(TEXT("/v2/models/"));
			}
			break;
		}
	}
	FResolver Resolver{Doc, FString()};
	const FObject Request = Resolver.Resolve(BodySchema(Child(Post, TEXT("requestBody"))));
	const FObject Fields = Child(Request, TEXT("properties"));
	const bool bAuthored = Flag(Doc, TEXT("x-comfy-input-schema-authored"), true);
	if (!Post || Model.IsEmpty() || (bAuthored && !Fields))
	{
		Error = Resolver.Error.IsEmpty() ? TEXT("Expected a Router OpenAPI document with a model id and JSON POST schema.") : Resolver.Error;
		return nullptr;
	}

	const bool bGemini = Fields && Fields->HasField(TEXT("contents"));
	FValues Inputs, Outputs, Skipped, RequiredObjects;
	auto AddField = [&](const FString& Name, const FString& Path, const FObject& Property, bool bRequired)
	{
		if (FObject Spec = Scalar(Name, Path, Property, bRequired))
		{
			Inputs.Add(MakeShared<FJsonValueObject>(Spec));
		}
		else
		{
			Skipped.Add(MakeShared<FJsonValueString>(Path));
			if (bRequired) Error = FString::Printf(TEXT("Required field %s needs the native Router request API."), *Path);
		}
	};
	if (bGemini)
	{
		FObject RequiredHint = MakeShared<FJsonObject>();
		RequiredHint->SetBoolField(TEXT("required"), true);
		Inputs.Add(MakeShared<FJsonValueObject>(Input(TEXT("prompt"), TEXT("contents"), TEXT("Text"), RequiredHint)));
		FObject FileHint = MakeShared<FJsonObject>();
		FileHint->SetStringField(TEXT("encoding"), TEXT("base64"));
		FObject Image = Input(TEXT("image"), TEXT("contents"), TEXT("File"), FileHint);
		Image->SetStringField(TEXT("tooltip"), TEXT("An optional reference image."));
		Inputs.Add(MakeShared<FJsonValueObject>(Image));

		const FObject Config = Resolver.Property(Request, TEXT("generationConfig"));
		const FObject ImageConfig = Child(Resolver.Property(Config, TEXT("imageConfig")), TEXT("properties"));
		if (ImageConfig)
		{
			const FString Prefix = TEXT("generationConfig.imageConfig.");
			const TArray<FString> Keys{TEXT("aspectRatio"), TEXT("imageSize"), TEXT("background")};
			for (const FString& Key : Keys)
			{
				if (!ImageConfig->HasField(Key)) continue;
				const FString Name = Key == TEXT("aspectRatio") ? TEXT("aspect_ratio") : Key == TEXT("imageSize") ? TEXT("image_size") : TEXT("background");
				AddField(Name, Prefix + Key, Resolver.Resolve(Child(ImageConfig, Key)), false);
			}
			for (const auto& Pair : ImageConfig->Values)
			{
				const FString Key(Pair.Key);
				if (!Keys.Contains(Key)) Skipped.Add(MakeShared<FJsonValueString>(Prefix + Key));
			}
		}
	}
	else if (Fields)
	{
		for (const auto& Pair : Fields->Values)
		{
			const FString Name(Pair.Key);
			const FObject Prop = Resolver.Resolve(AsObject(Pair.Value));
			const FString Description = String(Prop, TEXT("description"));
			if (Name == TEXT("model") && (Description.Contains(TEXT("router fills")) || Description.Contains(TEXT("omits it")))) continue;
			const FObject Children = Child(Prop, TEXT("properties"));
			const bool bRequired = Required(Request, Name);
			if (Children && !Children->Values.IsEmpty())
			{
				if (bRequired) RequiredObjects.Add(MakeShared<FJsonValueString>(Name));
				for (const auto& Leaf : Children->Values)
				{
					const FString Key(Leaf.Key);
					AddField(Key, Name + TEXT(".") + Key, Resolver.Resolve(AsObject(Leaf.Value)), bRequired && Required(Prop, Key));
				}
			}
			else AddField(Name, Name, Prop, bRequired);
		}

		TMap<FString, int32> Counts;
		for (const FValue& Value : Inputs) ++Counts.FindOrAdd(String(AsObject(Value), TEXT("name")));
		TSet<FString> Names;
		for (const FValue& Value : Inputs)
		{
			const FObject Spec = AsObject(Value);
			FString Name = String(Spec, TEXT("name"));
			if (Counts.FindRef(Name) > 1)
			{
				Name = String(Spec, TEXT("input")).Replace(TEXT("."), TEXT("_"));
				Spec->SetStringField(TEXT("name"), Name);
			}
			if (Names.Contains(Name.ToLower())) Error = TEXT("The Router schema has ambiguous input names.");
			Names.Add(Name.ToLower());
		}
		Inputs.StableSort([](const FValue& A, const FValue& B)
		{
			return Flag(Child(AsObject(A), TEXT("hints")), TEXT("required")) && !Flag(Child(AsObject(B), TEXT("hints")), TEXT("required"));
		});
	}

	const FObject Response = Resolver.Resolve(BodySchema(Child(Child(Post, TEXT("responses")), TEXT("200"))));
	const FObject ResponseFields = Child(Response, TEXT("properties"));
	const FObject Result = Child(Resolver.Property(Response, TEXT("result")), TEXT("properties"));
	if (!Resolver.Error.IsEmpty()) Error = Resolver.Error;
	if (!Error.IsEmpty()) return nullptr;

	TArray<FString> Modalities;
	Doc->TryGetStringArrayField(TEXT("x-comfy-router-output-modalities"), Modalities);
	if (Modalities.IsEmpty()) Modalities.Add(TEXT("image"));
	TSet<FString> Seen;
	for (FString Kind : Modalities)
	{
		Kind.ToLowerInline();
		if (Kind == TEXT("3d")) Kind = TEXT("mesh");
		if (Seen.Contains(Kind) || (Kind != TEXT("image") && Kind != TEXT("video") && Kind != TEXT("audio") && Kind != TEXT("text") && Kind != TEXT("mesh"))) continue;
		Seen.Add(Kind);
		FObject Out = MakeShared<FJsonObject>();
		Out->SetStringField(TEXT("name"), Kind);
		Out->SetStringField(TEXT("node_id"), TEXT(""));
		Out->SetStringField(TEXT("kind"), Kind.Left(1).ToUpper() + Kind.Mid(1));
		Outputs.Add(MakeShared<FJsonValueObject>(Out));
	}

	FObject Router = MakeShared<FJsonObject>();
	Router->SetStringField(TEXT("model"), Model);
	Router->SetStringField(TEXT("input_family"), bGemini ? TEXT("gemini") : TEXT("flat"));
	Router->SetStringField(TEXT("output_family"), ResponseFields && ResponseFields->HasField(TEXT("candidates")) ? TEXT("gemini")
		: Result && Result->HasField(TEXT("sample")) ? TEXT("bfl") : TEXT("unknown"));
	Router->SetArrayField(TEXT("skipped_inputs"), MoveTemp(Skipped));
	Router->SetArrayField(TEXT("required_objects"), MoveTemp(RequiredObjects));
	Router->SetBoolField(TEXT("input_schema_authored"), bAuthored);
	FObject Hints = MakeShared<FJsonObject>();
	Hints->SetObjectField(TEXT("router"), Router);
	FObject Manifest = MakeShared<FJsonObject>();
	Manifest->SetNumberField(TEXT("version"), 1);
	Manifest->SetStringField(TEXT("display_name"), Model);
	Manifest->SetArrayField(TEXT("inputs"), MoveTemp(Inputs));
	Manifest->SetArrayField(TEXT("outputs"), MoveTemp(Outputs));
	Manifest->SetObjectField(TEXT("hints"), Hints);
	return Manifest;
}

static bool MatchesSpec(const FObject& Spec, FValue& Value)
{
	const FString Type = String(Spec, TEXT("type"));
	const FObject Hints = Child(Spec, TEXT("hints"));
	if (Has(List(Hints, TEXT("excluded")), Value)) return false;
	if (Spec->HasField(TEXT("options")) && !Has(List(Spec, TEXT("options")), Value)) return false;
	// Use the same scalar wire types, integer precision and range semantics as workflow inputs.
	if (Type == TEXT("Bool") || Type == TEXT("Int") || Type == TEXT("Seed") || Type == TEXT("Float"))
	{
		FComfyWorkflowInput Typed;
		Typed.Name = String(Spec, TEXT("name"));
		Typed.Type = EComfyInputType(StaticEnum<EComfyInputType>()->GetValueByNameString(Type));
		if (!(Typed.Type == EComfyInputType::Seed && Value->Type == EJson::Number && Value->AsNumber() < 0))
		{
			Typed.bHasMin = Spec->TryGetNumberField(TEXT("min"), Typed.Min);
			Typed.bHasMax = Spec->TryGetNumberField(TEXT("max"), Typed.Max);
		}
		FString Reason;
		Value = ComfyInterface::Coerce(Typed, Value, Reason);
		return Value.IsValid();
	}
	if (Value->Type != EJson::String) return false;
	const FString Text = Value->AsString();
	int32 Limit;
	if (Hints && Hints->TryGetNumberField(TEXT("max_length"), Limit))
	{
		// JSON Schema counts Unicode code points. A supplementary character takes two UTF-16 units.
		int32 Count = 0;
		for (const TCHAR C : Text) if (C < 0xdc00 || C > 0xdfff) ++Count;
		if (Count > Limit) return false;
	}
	const FValues& Choices = List(Hints, TEXT("choices"));
	if (Has(Choices, Value)) return true;
	const FString Pattern = String(Hints, TEXT("pattern"));
	if (!Pattern.IsEmpty())
	{
		FRegexMatcher Matcher(FRegexPattern(Pattern), Text);
		if (!Matcher.FindNext() || Matcher.GetMatchBeginning() != 0 || Matcher.GetMatchEnding() != Text.Len()) return false;
	}
	else if (!Choices.IsEmpty()) return false;
	if (String(Spec, TEXT("input")) == TEXT("generationConfig.imageConfig.imageSize"))
	{
		FString Width, Height;
		if (Text.Split(TEXT("x"), &Width, &Height))
		{
			const int64 W = FCString::Atoi64(*Width), H = FCString::Atoi64(*Height);
			if (W <= 0 || H <= 0 || W > 16384 || H > 16384 || W * H > 2048 * 2048 || W > H * 8 || H > W * 8) return false;
		}
	}
	return true;
}

static FObject Check(const FObject& Manifest, const FString& Json, bool bComplete, FString& Error)
{
	if (!Manifest) return nullptr;
	const FObject Values = Parse(Json);
	if (!Values)
	{
		Error = TEXT("Router inputs must be a JSON object of named values.");
		return nullptr;
	}
	const FObject Router = Child(Child(Manifest, TEXT("hints")), TEXT("router"));
	if (!Flag(Router, TEXT("input_schema_authored")))
	{
		Error = TEXT("No authored input schema. Use Run Router Model with the provider's native body.");
		return nullptr;
	}

	FObject Checked = MakeShared<FJsonObject>();
	TMap<FString, FValue> ByName;
	for (const auto& Pair : Values->Values)
	{
		const FString Name = FString(Pair.Key).ToLower();
		if (ByName.Contains(Name))
		{
			Error = TEXT("Duplicate Router input ") + Name;
			return nullptr;
		}
		ByName.Add(Name, Pair.Value);
	}
	for (const FValue& Field : List(Manifest, TEXT("inputs")))
	{
		const FObject Spec = AsObject(Field);
		const FString Name = String(Spec, TEXT("name"));
		const bool bRequired = bComplete && Flag(Child(Spec, TEXT("hints")), TEXT("required"));
		FValue Value;
		if (!ByName.RemoveAndCopyValue(Name.ToLower(), Value))
		{
			if (!bRequired) continue;
			Value = Spec->TryGetField(TEXT("default"));
		}
		if (!Value || (bRequired && (Value->IsNull() || (Value->Type == EJson::String && Value->AsString().IsEmpty()))))
		{
			Error = TEXT("Required Router input missing: ") + Name;
			return nullptr;
		}
		if (!MatchesSpec(Spec, Value))
		{
			Error = TEXT("Invalid Router input: ") + Name + TEXT(". Check its type, range and allowed values.");
			return nullptr;
		}
		if (bComplete && String(Spec, TEXT("type")) == TEXT("Seed") && (Value->IsNull() || Value->AsNumber() < 0))
		{
			double Minimum = 0, Maximum = MAX_int32;
			Spec->TryGetNumberField(TEXT("min"), Minimum);
			Spec->TryGetNumberField(TEXT("max"), Maximum);
			Minimum = FMath::Max(0.0, Minimum);
			Maximum = FMath::Min(double(MAX_int32), Maximum);
			if (Minimum > Maximum)
			{
				Error = TEXT("No valid nonnegative seed for ") + Name;
				return nullptr;
			}
			const uint32 Seed = uint32(Minimum) + FGuid::NewGuid().A % (uint32(Maximum) - uint32(Minimum) + 1u);
			Value = MakeShared<FJsonValueNumber>(Seed);
			if (!MatchesSpec(Spec, Value))
			{
				Error = TEXT("Random seed is excluded. Supply an explicit seed.");
				return nullptr;
			}
		}
		Checked->SetField(Name, Value);
	}
	if (!ByName.IsEmpty())
	{
		Error = TEXT("Unknown Router input: ") + ByName.CreateConstIterator().Key();
		return nullptr;
	}
	return Checked;
}

static bool IsHttp(const FString& Text)
{
	return !ComfyHttp::Origin(Text).IsEmpty();
}

static FString WithoutQuery(const FString& Url)
{
	int32 End;
	FString Path = Url.FindChar(TEXT('?'), End) ? Url.Left(End) : Url;
	if (Path.FindChar(TEXT('#'), End)) Path.LeftInline(End);
	return Path;
}

static bool DecodeDataUri(const FString& Uri, FString& Mime, FString& Encoded, TArray<uint8>& Bytes)
{
	if (!Uri.StartsWith(TEXT("data:")) || !Uri.Mid(5).Split(TEXT(","), &Mime, &Encoded) || !Mime.RemoveFromEnd(TEXT(";base64"))) return false;
	return !Encoded.IsEmpty() && FBase64::Decode(Encoded, Bytes);
}

static FValue EncodeFile(const FString& Text, bool bGemini, bool bUrlOnly)
{
	FString Mime = ComfyTypes::ContentTypeFromFileName(WithoutQuery(Text));
	if (bGemini && Mime == TEXT("application/octet-stream")) Mime = TEXT("image/png");
	FObject Part = MakeShared<FJsonObject>();
	FObject File = MakeShared<FJsonObject>();
	if (IsHttp(Text))
	{
		if (!bGemini) return MakeShared<FJsonValueString>(Text);
		File->SetStringField(TEXT("fileUri"), Text);
		Part->SetObjectField(TEXT("fileData"), File);
	}
	else
	{
		if (bUrlOnly) return nullptr;
		TArray<uint8> Bytes;
		FString Encoded;
		if (Text.StartsWith(TEXT("data:")))
		{
			if (!DecodeDataUri(Text, Mime, Encoded, Bytes)) return nullptr;
			if (!bGemini) return MakeShared<FJsonValueString>(Text);
			if (Mime.IsEmpty()) Mime = TEXT("image/png");
		}
		else
		{
			if (Text.Contains(TEXT("://")) || FPaths::IsRelative(Text) || !FFileHelper::LoadFileToArray(Bytes, *Text) || Bytes.IsEmpty()) return nullptr;
			Encoded = FBase64::Encode(Bytes);
			if (!bGemini) return MakeShared<FJsonValueString>(Encoded);
		}
		File->SetStringField(TEXT("data"), Encoded);
		Part->SetObjectField(TEXT("inlineData"), File);
	}
	File->SetStringField(TEXT("mimeType"), Mime);
	return MakeShared<FJsonValueObject>(Part);
}

static FObject Build(const FObject& Manifest, const FObject& Checked, FString& Error)
{
	const FObject Router = Child(Child(Manifest, TEXT("hints")), TEXT("router"));
	const bool bGemini = String(Router, TEXT("input_family")) == TEXT("gemini");
	FObject Body = MakeShared<FJsonObject>();
	FObject ImageConfig = MakeShared<FJsonObject>();
	FValues Parts;
	for (const FValue& Parent : List(Router, TEXT("required_objects")))
	{
		Body->SetObjectField(Parent->AsString(), MakeShared<FJsonObject>());
	}

	// A custom pixel size fixes the aspect ratio. Do not also submit a stale saved ratio.
	if (bGemini && String(Checked, TEXT("image_size")).Contains(TEXT("x"))) Checked->RemoveField(TEXT("aspect_ratio"));
	for (const FValue& Field : List(Manifest, TEXT("inputs")))
	{
		const FObject Spec = AsObject(Field);
		const FString Name = String(Spec, TEXT("name"));
		const FString Path = String(Spec, TEXT("input"));
		FValue Value = Checked->TryGetField(Name);
		if (!Value) continue;
		if (String(Spec, TEXT("type")) == TEXT("File"))
		{
			Value = EncodeFile(Value->AsString(), bGemini, String(Child(Spec, TEXT("hints")), TEXT("encoding")) == TEXT("url"));
			if (!Value)
			{
				Error = TEXT("Cannot use the file or URL supplied for Router input ") + Name;
				return nullptr;
			}
		}
		FString Parent, Key;
		if (bGemini)
		{
			if (Name == TEXT("prompt"))
			{
				FObject Text = MakeShared<FJsonObject>();
				Text->SetField(TEXT("text"), Value);
				Parts.Add(MakeShared<FJsonValueObject>(Text));
			}
			else if (Name == TEXT("image")) Parts.Add(Value);
			else if (Path.Split(TEXT("."), &Parent, &Key, ESearchCase::CaseSensitive, ESearchDir::FromEnd)) ImageConfig->SetField(Key, Value);
		}
		else if (Path.Split(TEXT("."), &Parent, &Key))
		{
			if (!Child(Body, Parent)) Body->SetObjectField(Parent, MakeShared<FJsonObject>());
			Child(Body, Parent)->SetField(Key, Value);
		}
		else Body->SetField(Path, Value);
	}
	if (bGemini)
	{
		FObject User = MakeShared<FJsonObject>();
		User->SetStringField(TEXT("role"), TEXT("user"));
		User->SetArrayField(TEXT("parts"), MoveTemp(Parts));
		Body->SetArrayField(TEXT("contents"), FValues{MakeShared<FJsonValueObject>(User)});
		const bool bImage = List(Manifest, TEXT("outputs")).ContainsByPredicate([](const FValue& Output)
		{
			return String(AsObject(Output), TEXT("kind")) == TEXT("Image");
		});
		FObject Config = MakeShared<FJsonObject>();
		Config->SetArrayField(TEXT("responseModalities"), FValues{MakeShared<FJsonValueString>(bImage ? TEXT("IMAGE") : TEXT("TEXT"))});
		if (!ImageConfig->Values.IsEmpty()) Config->SetObjectField(TEXT("imageConfig"), ImageConfig);
		Body->SetObjectField(TEXT("generationConfig"), Config);
	}
	return Body;
}

static EComfyOutputKind KindOf(const FString& Mime, EComfyOutputKind Fallback)
{
	const FString Extension = ComfyOutputs::ExtensionFromContentType(Mime);
	if (Extension != TEXT("bin")) return ComfyTypes::KindFromFileName(TEXT("output.") + Extension);
	if (Mime.StartsWith(TEXT("image/"))) return EComfyOutputKind::Image;
	if (Mime.StartsWith(TEXT("video/"))) return EComfyOutputKind::Video;
	if (Mime.StartsWith(TEXT("audio/"))) return EComfyOutputKind::Audio;
	if (Mime.StartsWith(TEXT("text/"))) return EComfyOutputKind::Text;
	if (Mime.StartsWith(TEXT("model/"))) return EComfyOutputKind::Mesh;
	return Fallback;
}

static void Add(TArray<FComfyRouterOutput>& Results, FComfyRouterOutput&& Item, EComfyOutputKind Fallback)
{
	Item.Kind = KindOf(Item.ContentType, Fallback);
	Item.Name = StaticEnum<EComfyOutputKind>()->GetNameStringByValue(int64(Item.Kind)).ToLower();
	Results.Add(MoveTemp(Item));
}

static FString ImageRole(FString Key, const FString& Parent)
{
	if (Key.Contains(TEXT("thumbnail")) || Key.Contains(TEXT("preview")) || Key.Contains(TEXT("cover"))
		|| Key.Contains(TEXT("poster")) || Key.Contains(TEXT("last_frame")) || Key.Contains(TEXT("rendered_image"))) return TEXT("preview");
	if (Key == TEXT("generated_image_url")) return TEXT("reference");
	Key.ToLowerInline();
	Key.RemoveFromEnd(TEXT("_url"));
	Key.RemoveFromEnd(TEXT("_map"));
	for (const TCHAR* Role : {TEXT("base_color"), TEXT("albedo"), TEXT("basecolor"), TEXT("diffuse"), TEXT("normal"),
		TEXT("height"), TEXT("roughness"), TEXT("ao"), TEXT("ambient_occlusion"), TEXT("metallic"), TEXT("metalness"), TEXT("emissive")})
		if (Key == Role) return Role;
	return Parent;
}

static void Collect(const FValue& Value, const FString& Key, EComfyOutputKind Fallback, TArray<FComfyRouterOutput>& Results, int32 Depth, const FString& ParentRole = FString())
{
	if (!Value || Depth > 64) return;
	// A queued result may repeat its control links. They are never media to download.
	if (Key == TEXT("status_url") || Key == TEXT("cancel_url") || Key == TEXT("response_url")) return;
	const FString Role = ImageRole(Key, ParentRole);
	if (Key.Contains(TEXT("video"))) Fallback = EComfyOutputKind::Video;
	else if (Key.Contains(TEXT("audio"))) Fallback = EComfyOutputKind::Audio;
	else if (Key.Contains(TEXT("image")) || Key.Contains(TEXT("frame")) || Key == TEXT("sample")) Fallback = EComfyOutputKind::Image;
	if (Value->Type == EJson::Object)
	{
		for (const auto& Pair : Value->AsObject()->Values) Collect(Pair.Value, FString(Pair.Key), Fallback, Results, Depth + 1, Role);
	}
	else if (Value->Type == EJson::Array)
	{
		for (const FValue& Item : Value->AsArray()) Collect(Item, Key, Fallback, Results, Depth + 1, Role);
	}
	else if (Value->Type == EJson::String)
	{
		const FString Text = Value->AsString();
		FComfyRouterOutput Item;
		Item.ImageRole = Role;
		if (IsHttp(Text))
		{
			const FString Path = WithoutQuery(Text);
			// Some providers put the format on the key and use an extensionless signed URL.
			const FString FormatHint = TEXT("output.") + Key;
			const bool bNamedFormat = (FPaths::GetExtension(Path).IsEmpty() || Path.EndsWith(TEXT(".bin")))
				&& !Key.Contains(TEXT(".")) && ComfyTypes::KindFromFileName(FormatHint) == EComfyOutputKind::Mesh;
			const FString& MediaName = bNamedFormat ? FormatHint : Path;
			const EComfyOutputKind FromName = ComfyTypes::KindFromFileName(MediaName);
			if (FromName == EComfyOutputKind::File && !Key.EndsWith(TEXT("url")) && !Key.EndsWith(TEXT("uri")) && !Key.EndsWith(TEXT("sample")) && !Path.EndsWith(TEXT(".bin"))) return;
			if (FromName != EComfyOutputKind::File) Fallback = FromName;
			Item.Url = Text;
			Item.ContentType = ComfyTypes::ContentTypeFromFileName(MediaName);
			if (Key == TEXT("sample") && Item.ContentType == TEXT("application/octet-stream")) Item.ContentType = TEXT("image/jpeg");
		}
		else
		{
			FString Encoded;
			if (!DecodeDataUri(Text, Item.ContentType, Encoded, Item.Bytes)) return;
		}
		Add(Results, MoveTemp(Item), Fallback);
	}
}

static void CollectGemini(const FObject& Response, EComfyOutputKind Fallback, TArray<FComfyRouterOutput>& Results)
{
	for (const FValue& Candidate : List(Response, TEXT("candidates")))
	{
		for (const FValue& Field : List(Child(AsObject(Candidate), TEXT("content")), TEXT("parts")))
		{
			const FObject Part = AsObject(Field);
			if (!Part || Flag(Part, TEXT("thought"))) continue;
			FComfyRouterOutput Item;
			if (const FObject Inline = Child(Part, TEXT("inlineData")))
			{
				Item.ContentType = String(Inline, TEXT("mimeType"));
				if (!FBase64::Decode(String(Inline, TEXT("data")), Item.Bytes) || Item.Bytes.IsEmpty()) continue;
			}
			else if (const FObject File = Child(Part, TEXT("fileData")))
			{
				Item.ContentType = String(File, TEXT("mimeType"));
				Item.Url = String(File, TEXT("fileUri"));
				if (!IsHttp(Item.Url)) continue;
				if (Item.ContentType.IsEmpty()) Item.ContentType = ComfyTypes::ContentTypeFromFileName(WithoutQuery(Item.Url));
			}
			else if (Part->HasTypedField<EJson::String>(TEXT("text")))
			{
				Item.ContentType = TEXT("text/plain");
				const FString Text = String(Part, TEXT("text"));
				const FTCHARToUTF8 Utf8(*Text);
				Item.Bytes.Append(reinterpret_cast<const uint8*>(Utf8.Get()), Utf8.Length());
			}
			else continue;
			Add(Results, MoveTemp(Item), Fallback);
		}
	}
}
}

bool UComfyRouterModel::DescribeRouterModel(const FString& SchemaJson, FString& ModelId, FString& ManifestJson, FString& Error)
{
	using namespace ComfyRouterModelPrivate;
	const FObject Manifest = ReadManifest(SchemaJson, Error);
	ModelId = String(Manifest, TEXT("display_name"));
	ManifestJson = Manifest ? ComfyHttp::JsonToString(Manifest.ToSharedRef()) : FString();
	return Manifest.IsValid();
}

bool UComfyRouterModel::ValidateRouterInputs(const FString& SchemaJson, const FString& InputsJson, FString& CheckedInputsJson, FString& Error)
{
	using namespace ComfyRouterModelPrivate;
	const FObject Checked = Check(ReadManifest(SchemaJson, Error), InputsJson, false, Error);
	CheckedInputsJson = Checked ? ComfyHttp::JsonToString(Checked.ToSharedRef()) : FString();
	return Checked.IsValid();
}

bool UComfyRouterModel::BuildRouterRequest(const FString& SchemaJson, const FString& InputsJson, FString& ModelId,
	FString& RequestJson, FString& UsedInputsJson, FString& Error)
{
	using namespace ComfyRouterModelPrivate;
	const FObject Manifest = ReadManifest(SchemaJson, Error);
	const FObject Checked = Check(Manifest, InputsJson, true, Error);
	const FObject Body = Checked ? Build(Manifest, Checked, Error) : nullptr;
	ModelId = Body ? String(Manifest, TEXT("display_name")) : FString();
	RequestJson = Body ? ComfyHttp::JsonToString(Body.ToSharedRef()) : FString();
	UsedInputsJson = Body ? ComfyHttp::JsonToString(Checked.ToSharedRef()) : FString();
	return Body.IsValid();
}

TArray<FComfyRouterOutput> UComfyRouterModel::ExtractOutputs(const TSharedPtr<FJsonObject>& Response, EComfyOutputKind Fallback)
{
	using namespace ComfyRouterModelPrivate;
	TArray<FComfyRouterOutput> Results;
	if (!Response) return Results;
	if (Response->HasTypedField<EJson::Array>(TEXT("candidates"))) CollectGemini(Response, Fallback, Results);
	else Collect(MakeShared<FJsonValueObject>(Response), FString(), Fallback, Results, 0);
	return Results;
}
