// Copyright Comfy Org. All Rights Reserved.

#include "ComfyTypes.h"
#include "ComfyOutputs.h"
#include "Misc/Paths.h"
#include "Dom/JsonObject.h"
#include "Dom/JsonValue.h"

namespace ComfyFormat
{
	struct FFormat
	{
		const TCHAR* Extension;
		const TCHAR* Mime;
		EComfyOutputKind Kind;
	};

	// A single allowlist for URL paths, upload MIME types and Router downloads.
	// The first row for a MIME is the default for inline and extensionless results.
	static constexpr FFormat Formats[] = {
		{ TEXT("png"), TEXT("image/png"), EComfyOutputKind::Image },
		{ TEXT("jpg"), TEXT("image/jpeg"), EComfyOutputKind::Image },
		{ TEXT("jpeg"), TEXT("image/jpeg"), EComfyOutputKind::Image },
		{ TEXT("webp"), TEXT("image/webp"), EComfyOutputKind::Image },
		{ TEXT("exr"), TEXT("image/x-exr"), EComfyOutputKind::Image },
		{ TEXT("tga"), TEXT("image/x-tga"), EComfyOutputKind::Image },
		{ TEXT("bmp"), TEXT("image/bmp"), EComfyOutputKind::Image },
		{ TEXT("wav"), TEXT("audio/wav"), EComfyOutputKind::Audio },
		{ TEXT("aiff"), TEXT("audio/aiff"), EComfyOutputKind::Audio },
		{ TEXT("aif"), TEXT("audio/aiff"), EComfyOutputKind::Audio },
		{ TEXT("flac"), TEXT("audio/flac"), EComfyOutputKind::Audio },
		{ TEXT("mp3"), TEXT("audio/mpeg"), EComfyOutputKind::Audio },
		{ TEXT("ogg"), TEXT("audio/ogg"), EComfyOutputKind::Audio },
		{ TEXT("opus"), TEXT("audio/opus"), EComfyOutputKind::Audio },
		{ TEXT("glb"), TEXT("model/gltf-binary"), EComfyOutputKind::Mesh },
		{ TEXT("gltf"), TEXT("model/gltf+json"), EComfyOutputKind::Mesh },
		{ TEXT("fbx"), TEXT("application/x-fbx"), EComfyOutputKind::Mesh },
		{ TEXT("obj"), TEXT("model/obj"), EComfyOutputKind::Mesh },
		{ TEXT("usd"), TEXT("model/vnd.usd"), EComfyOutputKind::Mesh },
		{ TEXT("usdz"), TEXT("model/vnd.usdz+zip"), EComfyOutputKind::Mesh },
		{ TEXT("stl"), TEXT("model/stl"), EComfyOutputKind::Mesh },
		{ TEXT("mp4"), TEXT("video/mp4"), EComfyOutputKind::Video },
		{ TEXT("webm"), TEXT("video/webm"), EComfyOutputKind::Video },
		{ TEXT("mov"), TEXT("video/quicktime"), EComfyOutputKind::Video },
		{ TEXT("gif"), TEXT("image/gif"), EComfyOutputKind::Video },
		{ TEXT("txt"), TEXT("text/plain"), EComfyOutputKind::Text },
		{ TEXT("json"), TEXT("application/json"), EComfyOutputKind::Text },
	};

	static const FFormat* Find(const FString& FileName)
	{
		const FString Ext = FPaths::GetExtension(FileName).ToLower();
		for (const auto& Format : Formats)
			if (Ext == Format.Extension) return &Format;
		return nullptr;
	}
}

FString ComfyOutputs::ExtensionFromContentType(const FString& ContentType)
{
	FString Type = ContentType.ToLower();
	int32 Params;
	if (Type.FindChar(TEXT(';'), Params)) Type.LeftInline(Params);
	Type.TrimStartAndEndInline();
	for (const auto& Format : ComfyFormat::Formats)
		if (Type == Format.Mime) return Format.Extension;
	if (Type == TEXT("model/fbx") || Type == TEXT("model/x-fbx")) return TEXT("fbx");
	if (Type == TEXT("application/sla") || Type == TEXT("model/x-stl")) return TEXT("stl");
	if (Type == TEXT("audio/x-wav") || Type == TEXT("audio/wave")) return TEXT("wav");
	if (Type == TEXT("audio/x-aiff")) return TEXT("aiff");
	if (Type == TEXT("audio/mp3")) return TEXT("mp3");
	if (Type == TEXT("audio/x-flac")) return TEXT("flac");
	if (Type == TEXT("image/jpg")) return TEXT("jpg");
	return TEXT("bin");
}

namespace ComfyTypes
{
	EComfyOutputKind KindFromFileName(const FString& FileName)
	{
		const auto* Format = ComfyFormat::Find(FileName);
		return Format ? Format->Kind : EComfyOutputKind::File;
	}

	FString ContentTypeFromFileName(const FString& FileName)
	{
		const auto* Format = ComfyFormat::Find(FileName);
		return Format ? Format->Mime : TEXT("application/octet-stream");
	}

	const TCHAR* StateToString(EComfyJobState State)
	{
		switch (State)
		{
		case EComfyJobState::Pending: return TEXT("Pending");
		case EComfyJobState::Uploading: return TEXT("Uploading inputs");
		case EComfyJobState::Queued: return TEXT("Queued");
		case EComfyJobState::Running: return TEXT("Running");
		case EComfyJobState::Downloading: return TEXT("Downloading");
		case EComfyJobState::Succeeded: return TEXT("Succeeded");
		case EComfyJobState::Failed: return TEXT("Failed");
		case EComfyJobState::Canceled: return TEXT("Canceled");
		case EComfyJobState::Interrupted: return TEXT("Interrupted");
		}
		return TEXT("Unknown");
	}

	bool IsTerminal(EComfyJobState State)
	{
		return State == EComfyJobState::Succeeded || State == EComfyJobState::Failed
			|| State == EComfyJobState::Canceled || State == EComfyJobState::Interrupted;
	}

	FString NormalizeCategory(const FString& Category)
	{
		if (Category.Equals(TEXT("Textures"), ESearchCase::IgnoreCase)) return TEXT("Texture");
		if (Category.Equals(TEXT("Audio"), ESearchCase::IgnoreCase)) return TEXT("Sound");
		if (Category.Equals(TEXT("Meshes"), ESearchCase::IgnoreCase)) return TEXT("Mesh");
		if (Category.Equals(TEXT("Materials"), ESearchCase::IgnoreCase)) return TEXT("Material");
		return Category;
	}

	FString MatchModel(const TArray<FString>& Options, const TArray<FString>& Prefer)
	{
		for (const FString& Wanted : Prefer)
		{
			for (const FString& Option : Options)
			{
				if (Option.Equals(Wanted, ESearchCase::IgnoreCase) || FPaths::GetCleanFilename(Option).Equals(Wanted, ESearchCase::IgnoreCase))
				{
					return Option;
				}
			}
			for (const FString& Option : Options)
			{
				if (Option.Contains(Wanted, ESearchCase::IgnoreCase))
				{
					return Option;
				}
			}
		}
		return FString();
	}

	FString PickModel(const TArray<FString>& Options, const TArray<FString>& Prefer, const FString& Fallback)
	{
		const FString Match = MatchModel(Options, Prefer);
		if (!Match.IsEmpty())
		{
			return Match;
		}
		if (Options.Num() == 0 || Options.Contains(Fallback))
		{
			return Fallback;
		}
		return Options[0];
	}

	void ReadInputOptions(const TSharedPtr<FJsonObject>& ObjectInfo, TMap<FString, TArray<FString>>& OutOptions)
	{
		if (!ObjectInfo.IsValid())
		{
			return;
		}
		for (const TPair<FString, TSharedPtr<FJsonValue>>& Node : ObjectInfo->Values)
		{
			const TSharedPtr<FJsonObject> NodeObject = Node.Value.IsValid() && Node.Value->Type == EJson::Object ? Node.Value->AsObject() : nullptr;
			const TSharedPtr<FJsonObject>* Input = nullptr;
			if (!NodeObject.IsValid() || !NodeObject->TryGetObjectField(TEXT("input"), Input) || !Input)
			{
				continue;
			}
			for (const TCHAR* Group : { TEXT("required"), TEXT("optional") })
			{
				const TSharedPtr<FJsonObject>* Fields = nullptr;
				if (!(*Input)->TryGetObjectField(Group, Fields) || !Fields)
				{
					continue;
				}
				for (const TPair<FString, TSharedPtr<FJsonValue>>& Field : (*Fields)->Values)
				{
					// Both legacy [[choices], metadata] and V3 ["COMBO", {"options": [...]}] are in use.
					const TArray<TSharedPtr<FJsonValue>>* Spec = nullptr;
					const TArray<TSharedPtr<FJsonValue>>* Choices = nullptr;
					if (!Field.Value.IsValid() || !Field.Value->TryGetArray(Spec) || Spec->IsEmpty() || !(*Spec)[0])
					{
						continue;
					}
					if (!(*Spec)[0]->TryGetArray(Choices))
					{
						const TSharedPtr<FJsonObject>* Metadata = nullptr;
						if ((*Spec)[0]->Type != EJson::String || (*Spec)[0]->AsString() != TEXT("COMBO")
							|| Spec->Num() < 2 || !(*Spec)[1] || !(*Spec)[1]->TryGetObject(Metadata)
							|| !(*Metadata)->TryGetArrayField(TEXT("options"), Choices))
						{
							continue;
						}
					}
					TArray<FString> Names;
					for (const TSharedPtr<FJsonValue>& Choice : *Choices)
					{
						FString Name;
						if (Choice.IsValid() && Choice->TryGetString(Name))
						{
							Names.Add(Name);
						}
					}
					if (Choices->IsEmpty() || !Names.IsEmpty())
					{
						OutOptions.Add(FString(Node.Key) + TEXT(".") + FString(Field.Key), MoveTemp(Names));
					}
				}
			}
		}
	}
}

FString FComfyCloudAccount::Describe() const
{
	if (!bSignedIn)
	{
		return TEXT("Not signed in");
	}
	const FString& Who = DisplayName.IsEmpty() ? Email : DisplayName;
	FString Text = Who.IsEmpty() ? FString(TEXT("Signed in")) : FString::Printf(TEXT("Signed in as %s"), *Who);
	if (!Workspace.IsEmpty())
	{
		Text += FString::Printf(TEXT(" (%s)"), *Workspace);
	}
	if (FreeRunsAllowance > 0)
	{
		Text += FString::Printf(TEXT("  ·  %d of %d free runs left"), FMath::Max(FreeRunsRemaining, 0), FreeRunsAllowance);
	}
	if (Credits >= 0.0)
	{
		Text += FString::Printf(TEXT("  ·  %s credits"), *FText::AsNumber(FMath::FloorToInt64(Credits)).ToString());
	}
	return Text;
}

bool FComfyCloudAccount::operator==(const FComfyCloudAccount& Other) const
{
	return bSignedIn == Other.bSignedIn && DisplayName == Other.DisplayName && Email == Other.Email && Workspace == Other.Workspace
		&& WorkspaceId == Other.WorkspaceId
		&& FreeRunsRemaining == Other.FreeRunsRemaining && FreeRunsAllowance == Other.FreeRunsAllowance && Credits == Other.Credits;
}
