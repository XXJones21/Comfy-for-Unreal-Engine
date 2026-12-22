// Copyright Comfy Org. All Rights Reserved.
#include "ComfyPrivacyFilter.h"
#include "ComfyJson.h"

namespace ComfyPrivacyFilter
{
	bool SensitiveName(FString Key)
	{
		// ComfyJson prefixes case-colliding graph keys with a unit separator and index.
		int32 Colon;
		if (!Key.IsEmpty() && Key[0] == 0x1f && Key.FindChar(':', Colon)) Key.RightChopInline(Colon + 1);
		Key.ToLowerInline();
		Key.ReplaceInline(TEXT("-"), TEXT("_"));
		return Key == TEXT("key") || Key == TEXT("apikey") || Key == TEXT("auth") || Key == TEXT("authorization")
			|| Key == TEXT("cookie") || Key == TEXT("set_cookie") || Key == TEXT("password")
			|| Key == TEXT("token") || Key == TEXT("secret") || Key == TEXT("signature") || Key == TEXT("sig")
			|| Key.EndsWith(TEXT("_token")) || Key.EndsWith(TEXT("_secret")) || Key.EndsWith(TEXT("api_key"))
			|| Key.EndsWith(TEXT("accesstoken")) || Key.EndsWith(TEXT("refreshtoken"))
			|| Key == TEXT("headers") || Key == TEXT("credentials") || Key == TEXT("signedurl")
			|| Key == TEXT("signed_url") || Key == TEXT("api_keys");
	}

	FString SafeText(const FString& Value)
	{
		// A URL can be embedded inside an error message, in another JSON document or in a key.
		// Never attempt to preserve a signed URL by removing just one query parameter.
		if (Value.Contains(TEXT("Bearer ")) || Value.Contains(TEXT("comfyui-")) ||
			Value.Contains(TEXT("X-API-Key")) || Value.Contains(TEXT("X-Amz-Signature=")) ||
			Value.Contains(TEXT("X-Goog-Signature=")) || Value.Contains(TEXT("access_token=")) ||
			Value.Contains(TEXT("api_key=")) || Value.Contains(TEXT(";base64,")) ||
			((Value.Contains(TEXT("://")) || Value.StartsWith(TEXT("//"))) &&
			 (Value.Contains(TEXT("?")) || Value.Contains(TEXT("#")) || Value.Contains(TEXT("@")))))
			return TEXT("[private]");
		return Value;
	}

	static void Scrub(TSharedPtr<FJsonObject> Object);
	static TSharedPtr<FJsonValue> ScrubValue(const TSharedPtr<FJsonValue>& Value)
	{
		if (Value->Type == EJson::Object) Scrub(Value->AsObject());
		else if (Value->Type == EJson::Array)
		{
			TArray<TSharedPtr<FJsonValue>> Items;
			for (const auto& Item : Value->AsArray()) Items.Add(ScrubValue(Item));
			return MakeShared<FJsonValueArray>(MoveTemp(Items));
		}
		else if (Value->Type == EJson::String)
		{
			const auto& S = Value->AsString();
			if (S.StartsWith(TEXT("data:"))) return MakeShared<FJsonValueString>(TEXT("[inline data]"));
			return MakeShared<FJsonValueString>(SafeText(S));
		}
		return Value;
	}

	static void Scrub(TSharedPtr<FJsonObject> Object)
	{
		for (auto It = Object->Values.CreateIterator(); It; ++It)
		{
			const FString Name(It.Key());
			if (SensitiveName(Name) || SafeText(Name) != Name) It.RemoveCurrent();
			else It.Value() = ScrubValue(It.Value());
		}
	}

	FString SanitizeJson(const FString& Json)
	{
		TSharedPtr<FJsonObject> Root;
		if (!ComfyJson::Parse(Json, Root) || !Root) return {};
		Scrub(Root);
		return ComfyJson::Write(Root);
	}
}
