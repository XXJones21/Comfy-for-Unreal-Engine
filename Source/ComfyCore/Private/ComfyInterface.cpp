// Copyright Comfy Org. All Rights Reserved.

#include "ComfyInterface.h"
#include "ComfyWorkflow.h"
#include "ComfyJson.h"
#include "Backends/ComfyHttp.h"

namespace ComfyInterface
{
	using FObject = TSharedPtr<FJsonObject>;
	using FValue = TSharedPtr<FJsonValue>;
	using FValues = TArray<FValue>;

	FString TextOf(const FValue& Value)
	{
		if (!Value.IsValid() || Value->IsNull()) return FString();
		if (Value->Type == EJson::Boolean) return Value->AsBool() ? TEXT("true") : TEXT("false");
		return Value->AsString();
	}

	bool IsLink(const FValue& Value)
	{
		return Value && Value->Type == EJson::Array && Value->AsArray().Num() == 2
			&& Value->AsArray()[0]->Type == EJson::String && Value->AsArray()[1]->Type == EJson::Number;
	}

	FValue Coerce(const FComfyWorkflowInput& Input, const FValue& Raw, FString& Error)
	{
		auto Reject = [&](const TCHAR* Reason) -> FValue
		{
			Error = FString::Printf(TEXT("Input '%s' %s."), *Input.Name, Reason);
			return nullptr;
		};
		if (!Raw || Raw->IsNull())
		{
			if (Input.Type == EComfyInputType::Seed) return MakeShared<FJsonValueNull>();
			return Reject(TEXT("needs a value"));
		}
		switch (Input.Type)
		{
		case EComfyInputType::Int:
		case EComfyInputType::Seed:
		case EComfyInputType::Float:
		{
			if (Raw->Type != EJson::Number || !FMath::IsFinite(Raw->AsNumber())) return Reject(TEXT("needs a finite number"));
			const double Number = Raw->AsNumber();
			if ((Input.bHasMin && Number < Input.Min) || (Input.bHasMax && Number > Input.Max))
			{
				const FString Range = Input.bHasMin && Input.bHasMax
					? FString::Printf(TEXT("must be between %g and %g"), Input.Min, Input.Max)
					: Input.bHasMin ? FString::Printf(TEXT("must be at least %g"), Input.Min)
						: FString::Printf(TEXT("must be at most %g"), Input.Max);
				return Reject(*Range);
			}
			if (Input.Type == EComfyInputType::Float) return MakeShared<FJsonValueNumberString>(ComfyJson::FloatString(Number));
			if (Number != FMath::TruncToDouble(Number)) return Reject(TEXT("needs a whole number"));
			const FString Token = Raw->AsString();
			if (!Token.Contains(TEXT(".")) && !Token.Contains(TEXT("e"))) return Raw;
			return MakeShared<FJsonValueNumberString>(FString::Printf(TEXT("%.0f"), Number));
		}
		case EComfyInputType::Bool:
			return Raw->Type == EJson::Boolean ? Raw : Reject(TEXT("needs true or false"));
		case EComfyInputType::Enum:
			if (Raw->Type != EJson::String || !Input.Options.Contains(Raw->AsString())) return Reject(TEXT("is not an allowed choice"));
			return Raw;
		default:
			return Raw->Type == EJson::String ? Raw : Reject(TEXT("needs a string"));
		}
	}

	FValue FromText(const FComfyWorkflowInput& Input, const FString& Text, FString& Error)
	{
		const FString Token = Text.TrimStartAndEnd();
		if (Input.Type == EComfyInputType::Seed && (Token.IsEmpty() || Token.Equals(TEXT("random"), ESearchCase::IgnoreCase)))
			return MakeShared<FJsonValueNull>();
		if (Input.Type == EComfyInputType::Bool)
		{
			if (Token.Equals(TEXT("true"), ESearchCase::IgnoreCase) || Token == TEXT("1")) return MakeShared<FJsonValueBoolean>(true);
			if (Token.Equals(TEXT("false"), ESearchCase::IgnoreCase) || Token == TEXT("0")) return MakeShared<FJsonValueBoolean>(false);
		}
		if (Input.Type == EComfyInputType::Int || Input.Type == EComfyInputType::Float || Input.Type == EComfyInputType::Seed)
		{
			// Parse exactly one JSON number, including exponent notation, without any truncation.
			TArray<FValue> Parsed;
			if (!Token.IsEmpty() && FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(TEXT("[") + Token + TEXT("]")), Parsed, FJsonSerializer::EFlags::StoreNumbersAsStrings)
				&& Parsed.Num() == 1 && Parsed[0]->Type == EJson::Number && Parsed[0]->AsString() == Token)
				return Coerce(Input, Parsed[0], Error);
		}
		return Coerce(Input, MakeShared<FJsonValueString>(Text), Error);
	}

	static FObject Child(const FObject& Parent, const FString& Name)
	{
		const FObject* Found = nullptr;
		return Parent && Parent->TryGetObjectField(Name, Found) ? *Found : nullptr;
	}

	static FString Hints(const FObject& Entry)
	{
		const FObject Obj = Child(Entry, TEXT("hints"));
		return Obj && !Obj->Values.IsEmpty() ? ComfyHttp::JsonToString(Obj.ToSharedRef()) : FString();
	}

	static bool ValidFields(const FObject& Entry, std::initializer_list<const TCHAR*> Strings)
	{
		for (const TCHAR* Key : Strings)
		{
			const FValue Value = Entry->TryGetField(Key);
			if (Value && !Value->IsNull() && Value->Type != EJson::String) return false;
		}
		const auto Value = Entry->TryGetField(TEXT("hints"));
		return !Value || Value->IsNull() || Value->Type == EJson::Object;
	}

	static bool ReadStrings(const FObject& Entry, const TCHAR* Key, TArray<FString>& Out)
	{
		const FValues* Values = nullptr;
		if (!Entry->HasField(Key)) return true;
		if (!Entry->TryGetArrayField(Key, Values)) return false;
		for (auto& Value : *Values)
		{
			if (Value->Type != EJson::String) return false;
			Out.Add(Value->AsString());
		}
		return true;
	}

	static bool NodeId(const FObject& Entry, FString& Out)
	{
		const FValue Id = Entry->TryGetField(TEXT("node_id"));
		if (!Id || (Id->Type != EJson::String && Id->Type != EJson::Number)) return false;
		Out = Id->AsString();
		return !Out.IsEmpty() && (Id->Type == EJson::String || !(Out.Contains(TEXT(".")) || Out.Contains(TEXT("e"))));
	}

	static EComfyImportRule DefaultImport(EComfyOutputKind Kind, const FString& Slot)
	{
		if (Kind == EComfyOutputKind::Mesh) return EComfyImportRule::StaticMesh;
		if (Kind == EComfyOutputKind::Audio) return EComfyImportRule::Sound;
		if (Kind != EComfyOutputKind::Image) return EComfyImportRule::Auto;
		if (Slot.Equals(TEXT("Normal"), ESearchCase::IgnoreCase)) return EComfyImportRule::NormalMap;
		for (auto Key : {TEXT("Roughness"), TEXT("Metallic"), TEXT("AO"), TEXT("Height"), TEXT("ORM"), TEXT("Opacity")})
			if (Slot.Equals(Key, ESearchCase::IgnoreCase)) return EComfyImportRule::Masks;
		return EComfyImportRule::Texture;
	}

	bool Read(UComfyWorkflow& W, const FObject& Graph, const FObject& Manifest, bool bLegacy, FString& Error)
	{
		auto Invalid = [&](FString Path)
		{
			Error = Path + TEXT(": invalid comfy_interface field.");
			return false;
		};
		const FValue Version = Manifest->TryGetField(TEXT("version"));
		if (!bLegacy && (!Version || Version->Type != EJson::Number || Version->AsNumber() < 1 ||
			Version->AsString().Contains(TEXT(".")) || Version->AsString().Contains(TEXT("e")))) return Invalid(TEXT("version"));
		if (!ValidFields(Manifest, {TEXT("display_name"), TEXT("description"), TEXT("category")})) return Invalid(TEXT("metadata"));
		FString Text;
		if (Manifest->TryGetStringField(TEXT("display_name"), Text)) W.DisplayName = FText::FromString(Text);
		if (Manifest->TryGetStringField(TEXT("description"), Text)) W.Description = FText::FromString(Text);
		if (Manifest->TryGetStringField(TEXT("category"), Text)) W.Category = bLegacy ? ComfyTypes::NormalizeCategory(Text) : Text;
		W.HintsJson = Hints(Manifest);
		const FObject Host = bLegacy ? Manifest : Child(Child(Manifest, TEXT("hints")), TEXT("unreal"));
		if (Host) Host->TryGetStringField(TEXT("group"), W.Group);
		for (const TCHAR* Key : {TEXT("inputs"), TEXT("outputs"), TEXT("presets")})
		{
			FValue Value = Manifest->TryGetField(Key);
			if (Value && !Value->IsNull() && Value->Type != EJson::Array) return Invalid(FString(TEXT(".")) + Key);
		}
		const FValues* List = nullptr;
		TSet<FString> Names;
		if (Manifest->TryGetArrayField(TEXT("inputs"), List))
		{
			W.Inputs.Reset();
			for (const FValue& Raw : *List)
			{
				const FString Path = FString::Printf(TEXT("inputs[%d]"), W.Inputs.Num());
				if (Raw->Type != EJson::Object) return Invalid(Path);
				const FObject Entry = Raw->AsObject();
				FComfyWorkflowInput& I = W.Inputs.AddDefaulted_GetRef();
				if (!ValidFields(Entry, {TEXT("name"), TEXT("type"), TEXT("input"), TEXT("label"), TEXT("tooltip"), TEXT("family"), TEXT("source")})) return Invalid(Path);
				if (!Entry->TryGetStringField(TEXT("name"), I.Name) || I.Name.IsEmpty()) return Invalid(Path + TEXT(".name"));
				if (Names.Contains(I.Name)) return Invalid(TEXT("inputs"));
				Names.Add(I.Name);
				if (!NodeId(Entry, I.NodeId)) return Invalid(Path + TEXT(".node_id"));
				if (!Entry->TryGetStringField(TEXT("input"), I.InputName) || I.InputName.IsEmpty()) return Invalid(Path + TEXT(".input"));
				FString Type;
				Entry->TryGetStringField(TEXT("type"), Type);
				auto Enum = StaticEnum<EComfyInputType>();
				const int64 Index = Enum->GetValueByNameString(Type);
				if (Index < 0 || Index >= Enum->GetMaxEnumValue() || Enum->GetNameStringByValue(Index) != Type) return Invalid(Path + TEXT(".type"));
				I.Type = EComfyInputType(Index);
				if ((I.Type == EComfyInputType::Enum && !Entry->HasField(TEXT("options"))) || !ReadStrings(Entry, TEXT("options"), I.Options))
					return Invalid(Path + TEXT(".options"));
				if (!ReadStrings(Entry, TEXT("prefer"), I.Prefer)) return Invalid(Path + TEXT(".prefer"));
				for (auto Key : {TEXT("min"), TEXT("max"), TEXT("step")})
				{
					const FValue V = Entry->TryGetField(Key);
					if (V && !V->IsNull() && (V->Type != EJson::Number || !FMath::IsFinite(V->AsNumber()))) return Invalid(Path + TEXT(".") + Key);
				}
				I.bHasMin = Entry->TryGetNumberField(TEXT("min"), I.Min);
				I.bHasMax = Entry->TryGetNumberField(TEXT("max"), I.Max);
				Entry->TryGetNumberField(TEXT("step"), I.Step);
				if ((I.bHasMin && I.bHasMax && I.Min > I.Max) || I.Step < 0) return Invalid(Path);
				Entry->TryGetStringField(TEXT("label"), I.Label);
				Entry->TryGetStringField(TEXT("tooltip"), I.Tooltip);
				Entry->TryGetStringField(TEXT("family"), I.Family);
				Entry->TryGetStringField(TEXT("source"), I.Source);
				I.HintsJson = Hints(Entry);
				if (const auto Hint = Child(Child(Entry, TEXT("hints")), TEXT("unreal"))) Hint->TryGetStringField(TEXT("source"), I.Source);
				if (const auto D = Child(Entry, TEXT("download")))
				{
					I.Download.MetadataJson = ComfyHttp::JsonToString(D.ToSharedRef());
					D->TryGetStringField(TEXT("file"), I.Download.File);
					D->TryGetStringField(TEXT("folder"), I.Download.Folder);
					D->TryGetStringField(TEXT("size"), I.Download.Size);
					D->TryGetStringField(TEXT("url"), I.Download.Url);
				}
				else if (Entry->HasField(TEXT("download"))) return Invalid(Path + TEXT(".download"));
				const auto Widgets = Child(Child(Graph, I.NodeId), TEXT("inputs"));
				const auto Saved = Widgets ? Widgets->TryGetField(I.InputName) : FValue();
				I.bLinked = IsLink(Saved);
				auto Value = Entry->TryGetField(TEXT("default"));
				if ((!Value || Value->IsNull()) && !I.bLinked) Value = Saved;
				if (Value && !Value->IsNull())
				{
					auto Checked = bLegacy && Value->Type == EJson::String ? FromText(I, TextOf(Value), Error) : Coerce(I, Value, Error);
					if (!Checked) return Invalid(Path + TEXT(".default"));
					I.DefaultValue = TextOf(Checked);
					I.bHasDefault = true;
				}
			}
		}
		Names.Reset();
		if (Manifest->TryGetArrayField(TEXT("outputs"), List))
		{
			W.Outputs.Reset();
			for (const FValue& Raw : *List)
			{
				const FString Path = FString::Printf(TEXT("outputs[%d]"), W.Outputs.Num());
				if (Raw->Type != EJson::Object) return Invalid(Path);
				const FObject Entry = Raw->AsObject();
				FComfyWorkflowOutput& O = W.Outputs.AddDefaulted_GetRef();
				if (!ValidFields(Entry, {TEXT("name"), TEXT("kind"), TEXT("role")})) return Invalid(Path);
				if (!Entry->TryGetStringField(TEXT("name"), O.Name) || O.Name.IsEmpty()) return Invalid(Path + TEXT(".name"));
				if (Names.Contains(O.Name)) return Invalid(TEXT("outputs"));
				Names.Add(O.Name);
				if (!NodeId(Entry, O.NodeId)) return Invalid(Path + TEXT(".node_id"));
				FString Kind;
				Entry->TryGetStringField(TEXT("kind"), Kind);
				if (bLegacy && Kind == TEXT("Texture")) Kind = TEXT("Image");
				if (bLegacy && (Kind == TEXT("Sound") || Kind == TEXT("Music"))) Kind = TEXT("Audio");
				auto Enum = StaticEnum<EComfyOutputKind>();
				const int64 Index = Enum->GetValueByNameString(Kind);
				if (Index < 0 || Index >= int64(EComfyOutputKind::Latent) || Enum->GetNameStringByValue(Index) != Kind) return Invalid(Path + TEXT(".kind"));
				O.Kind = EComfyOutputKind(Index);
				Entry->TryGetStringField(TEXT("role"), O.Role);
				O.HintsJson = Hints(Entry);
				const FObject Unreal = bLegacy ? Entry : Child(Child(Entry, TEXT("hints")), TEXT("unreal"));
				if (Unreal) Unreal->TryGetStringField(TEXT("slot"), O.Slot);
				if (O.Slot.IsEmpty()) O.Slot = O.Role == TEXT("base_color") ? FString(TEXT("BaseColor")) : O.Role;
				O.ImportRule = DefaultImport(O.Kind, O.Slot);
				if (Unreal && Unreal->TryGetStringField(TEXT("import"), Text))
				{
					auto Rules = StaticEnum<EComfyImportRule>();
					const auto Rule = Rules->GetValueByNameString(Text);
					if (Rule >= 0 && Rule < Rules->GetMaxEnumValue()) O.ImportRule = EComfyImportRule(Rule);
				}
			}
		}
		Names.Reset();
		W.Presets.Reset();
		if (Manifest->TryGetArrayField(TEXT("presets"), List))
		{
			for (const auto& Raw : *List)
			{
				const FString Path = FString::Printf(TEXT("presets[%d]"), W.Presets.Num());
				if (Raw->Type != EJson::Object) return Invalid(Path);
				const FObject Entry = Raw->AsObject();
				auto& P = W.Presets.AddDefaulted_GetRef();
				if (!Entry->HasTypedField<EJson::String>(TEXT("name")) || !Entry->TryGetStringField(TEXT("name"), P.Name) || P.Name.IsEmpty()) return Invalid(Path + TEXT(".name"));
				if (Names.Contains(P.Name)) return Invalid(TEXT("presets"));
				Names.Add(P.Name);
				const FObject Values = Child(Entry, TEXT("values"));
				if (!Values && Entry->HasField(TEXT("values"))) return Invalid(Path + TEXT(".values"));
				if (!Values) continue;
				for (const auto& Pair : Values->Values)
				{
					FComfyWorkflowInput I;
					if (!W.FindInput(FString(Pair.Key), I) || I.Type == EComfyInputType::File) return Invalid(Path + TEXT(".values.") + Pair.Key);
					auto Value = bLegacy && Pair.Value->Type == EJson::String ? FromText(I, TextOf(Pair.Value), Error) : Coerce(I, Pair.Value, Error);
					if (!Value) return Invalid(Path + TEXT(".values.") + Pair.Key);
					P.Values.Add(FString(Pair.Key), TextOf(Value));
				}
			}
		}
		return true;
	}
}
