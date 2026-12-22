// Copyright Comfy Org. All Rights Reserved.

#include "ComfyHttp.h"
#include "ComfyJson.h"
#include "ComfyCoreModule.h"
#include "HttpModule.h"
#include "Dom/JsonObject.h"
#include "Serialization/JsonReader.h"
#include "Serialization/JsonSerializer.h"
#include "Serialization/JsonWriter.h"
#include "Policies/CondensedJsonPrintPolicy.h"
#include "Containers/Ticker.h"
#include "Misc/FileHelper.h"
#include "Misc/Paths.h"
#include "Misc/Guid.h"
#include "HAL/PlatformFileManager.h"
#include "GenericPlatform/GenericPlatformHttp.h"

namespace ComfyHttp
{
	float FResponse::RetryAfter(float Default) const
	{
		if (Raw.IsValid())
		{
			const FString Header = Raw->GetHeader(TEXT("Retry-After"));
			if (!Header.IsEmpty() && Header.IsNumeric())
			{
				return FMath::Clamp(FCString::Atof(*Header), 0.25f, 60.f);
			}
		}
		return Default;
	}

	FString FResponse::Describe(const FString& What) const
	{
		if (!bConnected)
		{
			return FString::Printf(TEXT("%s: couldn't connect. Check that the server is running and the URL in Project Settings > Plugins > Comfy is right."), *What);
		}
		// An authentication gateway can echo request details. Never surface its body.
		if (Code == 401 || Code == 403)
		{
			return FString::Printf(TEXT("%s: access refused (%d). Check the credential and permissions for this backend."), *What, Code);
		}
		if (Code == 402)
		{
			return FString::Printf(TEXT("%s: out of credits (402). Add credits at platform.comfy.org."), *What);
		}
		FString Message;
		if (Json.IsValid())
		{
			const TSharedPtr<FJsonObject>* ErrorObject = nullptr;
			FString ErrorString;
			if (Json->TryGetObjectField(TEXT("error"), ErrorObject) && ErrorObject)
			{
				FString ErrorCode;
				(*ErrorObject)->TryGetStringField(TEXT("code"), ErrorCode);
				(*ErrorObject)->TryGetStringField(TEXT("message"), Message);
				if (ErrorCode.IsEmpty())
				{
					(*ErrorObject)->TryGetStringField(TEXT("type"), ErrorCode);
				}
				if (!ErrorCode.IsEmpty())
				{
					Message = FString::Printf(TEXT("%s (%s)"), *Message, *ErrorCode);
				}
			}
			else if (Json->TryGetStringField(TEXT("error"), ErrorString))
			{
				Message = ErrorString;
			}
			else if (Json->TryGetStringField(TEXT("detail"), ErrorString))
			{
				Message = ErrorString;
			}
			FString ErrorType;
			if (Json->TryGetStringField(TEXT("error_type"), ErrorType))
			{
				Message = FString::Printf(TEXT("%s (%s)"), *Message, *ErrorType);
			}
		}
		if (Message.IsEmpty())
		{
			Message = Body.Left(300);
		}
		if (Message.Contains(TEXT("comfyui-")) || Message.Contains(TEXT("Bearer ")) ||
			Message.Contains(TEXT("X-API-Key")) || (Message.Contains(TEXT("://")) && Message.Contains(TEXT("?"))))
		{
			return FString::Printf(TEXT("%s failed with HTTP %d. The server response contained private data."), *What, Code);
		}
		return FString::Printf(TEXT("%s failed with HTTP %d: %s"), *What, Code, *Message);
	}

	static void Bind(const TSharedRef<IHttpRequest, ESPMode::ThreadSafe>& Request, FCallback Callback)
	{
		Request->OnProcessRequestComplete().BindLambda([Callback = MoveTemp(Callback)](FHttpRequestPtr, FHttpResponsePtr HttpResponse, bool bConnected)
		{
			FResponse Response;
			Response.bConnected = bConnected && HttpResponse.IsValid();
			if (HttpResponse.IsValid())
			{
				Response.Raw = HttpResponse;
				Response.Code = HttpResponse->GetResponseCode();
				Response.ContentType = HttpResponse->GetContentType();
				Response.Bytes = HttpResponse->GetContent();
				if (!Response.ContentType.StartsWith(TEXT("image/")) && !Response.ContentType.StartsWith(TEXT("audio/")) && !Response.ContentType.StartsWith(TEXT("video/")) && !Response.ContentType.StartsWith(TEXT("model/")) && !Response.ContentType.StartsWith(TEXT("application/octet-stream")))
				{
					Response.Body = HttpResponse->GetContentAsString();
					if (FStringView(Response.Body).TrimStart().StartsWith(TEXT("{")))
					{
						ComfyJson::Parse(Response.Body, Response.Json);
					}
				}
			}
			Callback(Response);
		});
	}

	static TSharedRef<IHttpRequest, ESPMode::ThreadSafe> Make(const FString& Verb, const FString& Url, const FHeaders& Headers, float TimeoutSeconds)
	{
		TSharedRef<IHttpRequest, ESPMode::ThreadSafe> Request = FHttpModule::Get().CreateRequest();
		Request->SetVerb(Verb);
		Request->SetURL(Url);
		Request->SetTimeout(TimeoutSeconds);
		Request->SetHeader(TEXT("User-Agent"), TEXT("ComfyUnreal/0.1"));
		for (const TPair<FString, FString>& Header : Headers)
		{
			Request->SetHeader(Header.Key, Header.Value);
		}
		return Request;
	}

	void Send(const FString& Verb, const FString& Url, const FHeaders& Headers, FCallback Callback, float TimeoutSeconds)
	{
		TSharedRef<IHttpRequest, ESPMode::ThreadSafe> Request = Make(Verb, Url, Headers, TimeoutSeconds);
		Bind(Request, MoveTemp(Callback));
		Request->ProcessRequest();
	}

	void SendJson(const FString& Verb, const FString& Url, const FHeaders& Headers, const TSharedRef<FJsonObject>& Body, FCallback Callback, float TimeoutSeconds)
	{
		TSharedRef<IHttpRequest, ESPMode::ThreadSafe> Request = Make(Verb, Url, Headers, TimeoutSeconds);
		Request->SetHeader(TEXT("Content-Type"), TEXT("application/json"));
		Request->SetContentAsString(JsonToString(Body));
		Bind(Request, MoveTemp(Callback));
		Request->ProcessRequest();
	}

	void SendMultipart(const FString& Url, const FHeaders& Headers, const TArray<FMultipartField>& Fields, const FString& FileField, const FString& FileName, const FString& FileContentType, const TArray<uint8>& FileBytes, FCallback Callback, float TimeoutSeconds)
	{
		const FString Boundary = FString::Printf(TEXT("----ComfyUnreal%s"), *FGuid::NewGuid().ToString(EGuidFormats::Digits));
		TArray<uint8> Body;
		auto Append = [&Body](const FString& Text)
		{
			const FTCHARToUTF8 Utf8(*Text);
			Body.Append(reinterpret_cast<const uint8*>(Utf8.Get()), Utf8.Length());
		};
		for (const FMultipartField& Field : Fields)
		{
			Append(FString::Printf(TEXT("--%s\r\nContent-Disposition: form-data; name=\"%s\"\r\n\r\n%s\r\n"), *Boundary, *Field.Name, *Field.Value));
		}
		Append(FString::Printf(TEXT("--%s\r\nContent-Disposition: form-data; name=\"%s\"; filename=\"%s\"\r\nContent-Type: %s\r\n\r\n"), *Boundary, *FileField, *FileName, *FileContentType));
		Body.Append(FileBytes);
		Append(FString::Printf(TEXT("\r\n--%s--\r\n"), *Boundary));

		TSharedRef<IHttpRequest, ESPMode::ThreadSafe> Request = Make(TEXT("POST"), Url, Headers, TimeoutSeconds);
		Request->SetHeader(TEXT("Content-Type"), FString::Printf(TEXT("multipart/form-data; boundary=%s"), *Boundary));
		Request->SetContent(MoveTemp(Body));
		Bind(Request, MoveTemp(Callback));
		Request->ProcessRequest();
	}

	void Download(const FString& Url, const FHeaders& Headers, const FString& LocalPath, TFunction<void(bool, const FString&)> Callback)
	{
		Send(TEXT("GET"), Url, Headers, [LocalPath, Callback = MoveTemp(Callback)](const FResponse& Response)
		{
			if (!Response.IsOk())
			{
				Callback(false, Response.Describe(FString::Printf(TEXT("Downloading %s"), *FPaths::GetCleanFilename(LocalPath))));
				return;
			}
			IPlatformFile& PlatformFile = FPlatformFileManager::Get().GetPlatformFile();
			PlatformFile.CreateDirectoryTree(*FPaths::GetPath(LocalPath));
			if (!FFileHelper::SaveArrayToFile(Response.Bytes, *LocalPath))
			{
				Callback(false, FString::Printf(TEXT("Couldn't write %s."), *LocalPath));
				return;
			}
			Callback(true, FString());
		}, 600.f);
	}

	void Delay(float Seconds, TFunction<void()> Function)
	{
		FTSTicker::GetCoreTicker().AddTicker(FTickerDelegate::CreateLambda([Function = MoveTemp(Function)](float) -> bool
		{
			Function();
			return false;
		}), FMath::Max(0.f, Seconds));
	}

	// Do not compare by URL prefix. The authority must match as a whole, including any non-default port.
	FString Origin(const FString& Url)
	{
		const bool bHttps = Url.StartsWith(TEXT("https://"));
		if (!bHttps && !Url.StartsWith(TEXT("http://"))) return {};
		for (TCHAR C : Url)
		{
			if (C <= 32 || C == 127 || C == TEXT('\\')) return {};
		}
		const FString Authority = FGenericPlatformHttp::GetUrlDomainAndPort(Url);
		FString Host = Authority;
		int32 PortIndex;
		if (Authority.FindLastChar(TEXT(':'), PortIndex) && PortIndex > Authority.Find(TEXT("]")))
		{
			const FString Port = Authority.Mid(PortIndex + 1);
			if (Port.IsEmpty() || Port.Len() > 5) return {};
			for (TCHAR C : Port)
			{
				if (C < TEXT('0') || C > TEXT('9')) return {};
			}
			if (FCString::Atoi(*Port) < 1 || FCString::Atoi(*Port) > 65535) return {};
			Host = Authority.Left(PortIndex);
		}
		if (Host.IsEmpty()) return {};
		if (Host.StartsWith(TEXT("[")) && Host.EndsWith(TEXT("]")) && Host.Contains(TEXT(":")))
		{
			for (TCHAR C : Host.Mid(1, Host.Len() - 2))
			{
				if (!FChar::IsHexDigit(C) && C != TEXT(':') && C != TEXT('.')) return {};
			}
		}
		else
		{
			for (TCHAR C : Host)
			{
				if (!FChar::IsAlnum(C) && C != TEXT('-') && C != TEXT('.') && C != TEXT('_')) return {};
			}
		}
		FString Base = FGenericPlatformHttp::GetUrlBase(Url).ToLower();
		Base.RemoveFromEnd(bHttps ? TEXT(":443") : TEXT(":80"));
		return Base;
	}

	bool IsValidBaseUrl(const FString& Url)
	{
		return !Url.Contains(TEXT("?")) && !Url.Contains(TEXT("#")) && !Origin(Url).IsEmpty();
	}

	bool IsSameOrigin(const FString& BaseUrl, const FString& Url)
	{
		const FString Base = Origin(BaseUrl);
		return !Base.IsEmpty() && Base == Origin(Url);
	}

	bool IsLoopback(const FString& Url)
	{
		const FString Authority = FGenericPlatformHttp::GetUrlDomainAndPort(Origin(Url));
		const FString Host = FGenericPlatformHttp::GetUrlDomain(Authority);
		return Host == TEXT("127.0.0.1") || Host == TEXT("localhost") || Authority == TEXT("[::1]") || Authority.StartsWith(TEXT("[::1]:"));
	}

	FString ResolveLink(const FString& BaseUrl, const FString& Link)
	{
		if (Link.IsEmpty() || Link.StartsWith(TEXT("//")) || !IsValidBaseUrl(BaseUrl)) return {};
		if (Link.Contains(TEXT("://")) && !Link.StartsWith(TEXT("/")))
		{
			return Origin(Link).IsEmpty() ? FString() : Link;
		}
		FString Base = BaseUrl;
		Base.RemoveFromEnd(TEXT("/"));
		const FString Resolved = Link.StartsWith(TEXT("/")) ? Origin(Base) + Link : Base + TEXT("/") + Link;
		return Origin(Resolved).IsEmpty() ? FString() : Resolved;
	}

	FString UrlEncode(const FString& Value)
	{
		return FGenericPlatformHttp::UrlEncode(Value);
	}

	FString NewIdempotencyKey()
	{
		return FGuid::NewGuid().ToString(EGuidFormats::DigitsWithHyphensLower);
	}

	FString JsonToString(const TSharedRef<FJsonObject>& Object)
	{
		return ComfyJson::Write(Object);
	}
}
