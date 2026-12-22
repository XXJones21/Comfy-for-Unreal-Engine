// Copyright Comfy Org. All Rights Reserved.

#include "ComfyTatamiRouter.h"
#include "Backends/ComfyHttp.h"
#include "Containers/StringConv.h"
#include "Dom/JsonObject.h"
#if WITH_DEV_AUTOMATION_TESTS
#include "Misc/CommandLine.h"
#include "Misc/Parse.h"
#endif

namespace ComfyTatamiRouter
{
	static constexpr const TCHAR* TextModel = TEXT("comfy-cloud/comfy-tatami-text-to-material");
	static constexpr const TCHAR* ImageModel = TEXT("comfy-cloud/comfy-tatami-image-to-material");

	FString ModelId(bool bText)
	{
		return bText ? TextModel : ImageModel;
	}

	bool IsModel(const FString& Id)
	{
		return Id.Equals(TextModel, ESearchCase::CaseSensitive) || Id.Equals(ImageModel, ESearchCase::CaseSensitive);
	}

	bool ValidatePrompt(const FString& Prompt, FString& Error)
	{
		Error.Reset();
		if (FStringView(Prompt).TrimStart().IsEmpty())
		{
			Error = TEXT("Describe the surface to generate.");
			return false;
		}
		// OpenAPI maxLength counts Unicode code points. A supplementary character
		// occupies two TCHARs in a UTF-16 build.
		int32 Length = 0;
		for (int32 Index = 0; Index < Prompt.Len(); ++Index)
		{
			if (++Length > 4096)
			{
				Error = TEXT("Tatami on Router accepts up to 4,096 characters.");
				return false;
			}
			const uint32 C = Prompt[Index];
			if (StringConv::IsHighSurrogate(C) && Index + 1 < Prompt.Len() && StringConv::IsLowSurrogate(Prompt[Index + 1]))
			{
				++Index;
			}
			else if (StringConv::IsHighSurrogate(C) || StringConv::IsLowSurrogate(C) || C == 0)
			{
				Error = TEXT("The Tatami description contains an invalid character.");
				return false;
			}
		}
		return true;
	}

	TSharedPtr<FJsonObject> TextRequest(const FString& Prompt, int64 Seed, FString& Error)
	{
		if (!ValidatePrompt(Prompt, Error)) return nullptr;
		// The queue can round larger integers even if the originating JSON is exact.
		if (Seed < 0 || Seed > 9007199254740991LL)
		{
			Error = TEXT("Use a whole number from 0 to 9007199254740991 for the Tatami seed.");
			return nullptr;
		}
		auto Body = MakeShared<FJsonObject>();
		Body->SetStringField(TEXT("prompt"), Prompt);
		Body->SetField(TEXT("seed"), MakeShared<FJsonValueNumberString>(LexToString(Seed)));
		return Body;
	}

	static bool IsMediaUrl(const FString& Url)
	{
		if (Url.Contains(TEXT("#"))) return false;
		const FString Origin = ComfyHttp::Origin(Url);
		if (Origin.StartsWith(TEXT("https://"))) return true;
#if WITH_DEV_AUTOMATION_TESTS
		// Only the explicitly enabled backend fixture serves media over HTTP.
		int32 Port = 0;
		return Origin.StartsWith(TEXT("http://127.0.0.1:"))
			&& FParse::Value(FCommandLine::Get(), TEXT("ComfyLoopbackTestPort="), Port) && Port > 0 && Port <= 65535;
#else
		return false;
#endif
	}

	TSharedPtr<FJsonObject> ImageRequest(const FString& Url, FString& Error)
	{
		Error.Reset();
		if (!IsMediaUrl(Url))
		{
			Error = TEXT("Tatami needs a valid Comfy download link for the uploaded image.");
			return nullptr;
		}
		auto Body = MakeShared<FJsonObject>();
		Body->SetStringField(TEXT("image_url"), Url);
		return Body;
	}

	bool ParseOutputs(const FString& Id, const TSharedPtr<FJsonObject>& Response,
		TArray<FComfyRouterOutput>& Results, FString& Error)
	{
		Results.Reset();
		Error.Reset();
		const TSharedPtr<FJsonObject>* Urls = nullptr;
		if (!IsModel(Id) || !Response || !Response->HasTypedField<EJson::String>(TEXT("task_id"))
			|| Response->GetStringField(TEXT("task_id")).TrimStartAndEnd().IsEmpty()
			|| !Response->HasTypedField<EJson::String>(TEXT("status"))
			|| !Response->GetStringField(TEXT("status")).Equals(TEXT("completed"), ESearchCase::CaseSensitive)
			|| !Response->TryGetObjectField(TEXT("output_urls"), Urls) || !Urls || !Urls->IsValid())
		{
			Error = TEXT("Router did not return a completed Tatami material.");
			return false;
		}

		// Match the material importer's slots, independent of JSON field order or
		// signed filenames. Ignore other provider fields, including control links.
		static constexpr const TCHAR* Names[] = {
			TEXT("basecolor"), TEXT("normal"), TEXT("roughness"), TEXT("ao"), TEXT("height"), TEXT("texture")
		};
		// Only the text model creates and returns a source texture.
		const int32 Count = int32(UE_ARRAY_COUNT(Names)) - (Id.Equals(ImageModel, ESearchCase::CaseSensitive) ? 1 : 0);
		TArray<FComfyRouterOutput> Maps;
		Maps.Reserve(Count);
		for (int32 Index = 0; Index < Count; ++Index)
		{
			const TCHAR* Name = Names[Index];
			FComfyRouterOutput& Map = Maps.AddDefaulted_GetRef();
			if (!(*Urls)->TryGetStringField(Name, Map.Url) || !IsMediaUrl(Map.Url))
			{
				Error = FString::Printf(TEXT("The Tatami result has a missing or invalid %s link."), Name);
				return false;
			}
			Map.Name = Name;
			Map.Kind = EComfyOutputKind::Image;
			Map.ContentType = TEXT("image/png");
		}
		Results = MoveTemp(Maps);
		return true;
	}
}
