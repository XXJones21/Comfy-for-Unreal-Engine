// Copyright Comfy Org. All Rights Reserved.

#include "ComfyJson.h"
#include <charconv>
THIRD_PARTY_INCLUDES_START
#include <openssl/sha.h>
THIRD_PARTY_INCLUDES_END

namespace ComfyJson
{
	// UE 5.9's FJsonObject stores keys in a case-insensitive map. Only escape a
	// colliding key (or the escape prefix itself) so opaque graph fields survive
	// a parse, edit and submit cycle. The original name is used on both wire and hash.
	constexpr TCHAR KeyEscape = 0x1f;

	static FString OriginalName(FString Name)
	{
		int32 Separator;
		if (!Name.IsEmpty() && Name[0] == KeyEscape && Name.FindChar(':', Separator))
			Name.RightChopInline(Separator + 1);
		return Name;
	}

	struct FGraphPolicy : FJsonSerializerPolicy_JsonObject
	{
		struct FGlobalState : FJsonSerializerPolicy_JsonObject::FGlobalState
		{
			TSharedRef<bool> Valid = MakeShared<bool>(true);
		};
		struct FStackState : FJsonSerializerPolicy_JsonObject::FStackState
		{
			TSharedPtr<bool> Valid;
			FStackState() = default;
			explicit FStackState(const FGlobalState& Global)
				: FJsonSerializerPolicy_JsonObject::FStackState(Global), Valid(Global.Valid) {}
		};
		static bool GetValueFromState(const FStackState& State, FMapOfValues& Out)
		{
			return State.Valid && *State.Valid && FJsonSerializerPolicy_JsonObject::GetValueFromState(State, Out);
		}
		static void AddValueToObject(FStackState& State, const FString& Identifier, FValue& NewValue)
		{
			FString StorageKey = Identifier;
			if ((!Identifier.IsEmpty() && Identifier[0] == KeyEscape) || State.Object->HasField(Identifier))
			{
				// Exact duplicates are ambiguous even for case-sensitive consumers.
				for (const auto& Pair : State.Object->Values)
				{
					if (OriginalName(FString(Pair.Key)).Equals(Identifier, ESearchCase::CaseSensitive))
					{
						*State.Valid = false;
						return;
					}
				}
				int32 Suffix = 0;
				do
				{
					StorageKey = FString::Printf(TEXT("%c%d:"), KeyEscape, Suffix++) + Identifier;
				} while (State.Object->HasField(StorageKey));
			}
			State.Object->SetField(StorageKey, NewValue);
		}
	};

	bool Parse(const FString& Text, TSharedPtr<FJsonObject>& Object)
	{
		using FReader = TJsonSerializer<FGraphPolicy>;
		return FReader::Deserialize(TJsonReaderFactory<>::Create(Text), Object, FReader::EFlags::StoreNumbersAsStrings)
			&& Object.IsValid();
	}

	FString FloatString(double Number)
	{
		// Shortest round-trip digits, then Python's choice of positional vs exponential form.
		char Buffer[64];
		auto Result = std::to_chars(Buffer, Buffer + sizeof(Buffer) - 1, Number, std::chars_format::scientific);
		*Result.ptr = '\0';
		FString Scientific(ANSI_TO_TCHAR(Buffer));
		int32 E;
		if (!Scientific.FindChar('e', E)) return FString();
		const int32 Exponent = FCString::Atoi(*Scientific.Mid(E + 1));
		if (Exponent < -4 || Exponent >= 16) return Scientific;
		FString Digits = Scientific.Left(E).Replace(TEXT("."), TEXT(""));
		const FString Sign = Digits.RemoveFromStart(TEXT("-")) ? TEXT("-") : TEXT("");
		const int32 Dot = Exponent + 1;
		if (Dot <= 0) return Sign + TEXT("0.") + FString::ChrN(-Dot, '0') + Digits;
		if (Dot >= Digits.Len()) return Sign + Digits + FString::ChrN(Dot - Digits.Len(), '0') + TEXT(".0");
		return Sign + Digits.Left(Dot) + TEXT(".") + Digits.Mid(Dot);
	}

	static void Quote(const FString& Text, FString& Out)
	{
		Out.AppendChar('"');
		for (TCHAR Ch : Text)
		{
			switch (Ch)
			{
			case '"': Out += TEXT("\\\""); break;
			case '\\': Out += TEXT("\\\\"); break;
			case '\n': Out += TEXT("\\n"); break;
			case '\r': Out += TEXT("\\r"); break;
			case '\t': Out += TEXT("\\t"); break;
			case '\b': Out += TEXT("\\b"); break;
			case '\f': Out += TEXT("\\f"); break;
			default:
				if (Ch < 32) Out += FString::Printf(TEXT("\\u%04x"), unsigned(Ch));
				else Out.AppendChar(Ch);
			}
		}
		Out.AppendChar('"');
	}

	static void Append(const TSharedPtr<FJsonValue>& Value, FString& Out, bool bSort)
	{
		switch (Value->Type)
		{
		case EJson::Array:
			Out.AppendChar('[');
			for (int32 Index = 0; Index < Value->AsArray().Num(); ++Index)
			{
				if (Index) Out.AppendChar(',');
				Append(Value->AsArray()[Index], Out, bSort);
			}
			Out.AppendChar(']');
			break;
		case EJson::Object:
		{
			const auto& Object = Value->AsObject();
			using FMember = TPair<FString, TSharedPtr<FJsonValue>>;
			TArray<FMember> Members;
			Members.Reserve(Object->Values.Num());
			for (const auto& Pair : Object->Values)
			{
				Members.Emplace(OriginalName(FString(Pair.Key)), Pair.Value);
			}
			if (bSort) Members.Sort([](const FMember& A, const FMember& B)
			{
				// Lexicographic UTF-8 byte order is Unicode code point order, even for surrogate pairs.
				FTCHARToUTF8 Left(*A.Key), Right(*B.Key);
				int32 Diff = FMemory::Memcmp(Left.Get(), Right.Get(), FMath::Min(Left.Length(), Right.Length()));
				return Diff == 0 ? Left.Length() < Right.Length() : Diff < 0;
			});
			Out.AppendChar('{');
			for (int32 Index = 0; Index < Members.Num(); ++Index)
			{
				if (Index) Out.AppendChar(',');
				Quote(Members[Index].Key, Out);
				Out.AppendChar(':');
				Append(Members[Index].Value, Out, bSort);
			}
			Out.AppendChar('}');
			break;
		}
		case EJson::Number:
		{
			const FString Token = Value->AsString();
			if (Token.Contains(TEXT(".")) || Token.Contains(TEXT("e"))) Out += FloatString(Value->AsNumber());
			else Out += Token == TEXT("-0") ? FString(TEXT("0")) : Token;
			break;
		}
		case EJson::String: Quote(Value->AsString(), Out); break;
		case EJson::Boolean: Out += Value->AsBool() ? TEXT("true") : TEXT("false"); break;
		default: Out += TEXT("null"); break;
		}
	}

	FString Canonical(const TSharedPtr<FJsonValue>& Value)
	{
		FString Out;
		Append(Value, Out, true);
		return Out;
	}

	FString Write(const TSharedPtr<FJsonObject>& Object)
	{
		FString Out;
		Append(MakeShared<FJsonValueObject>(Object), Out, false);
		return Out;
	}

	FString Digest(const TSharedPtr<FJsonObject>& Object)
	{
		const FString Json = Canonical(MakeShared<FJsonValueObject>(Object));
		const FTCHARToUTF8 Utf8(*Json);
		uint8 Hash[SHA256_DIGEST_LENGTH];
		SHA256(reinterpret_cast<const uint8*>(Utf8.Get()), Utf8.Length(), Hash);
		return BytesToHex(Hash, sizeof(Hash)).ToLower();
	}

	bool IsDigest(const FString& Text)
	{
		if (Text.Len() != 64) return false;
		for (TCHAR Ch : Text) if (!FChar::IsHexDigit(Ch)) return false;
		return true;
	}
}
