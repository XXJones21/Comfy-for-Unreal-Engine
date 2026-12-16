// Copyright Comfy Org. All Rights Reserved.
#pragma once

#include "Dom/JsonObject.h"
#include "Serialization/JsonSerializer.h"

namespace ComfyJson
{
	// Keep the original numeric tokens. A double loses seed bits and cannot distinguish 8 from 8.0.
	bool Parse(const FString& Text, TSharedPtr<FJsonObject>& Object);
	FString Write(const TSharedPtr<FJsonObject>& Object);
	FString FloatString(double Number);
	FString Canonical(const TSharedPtr<FJsonValue>& Value);
	FString Digest(const TSharedPtr<FJsonObject>& Object);
	bool IsDigest(const FString& Text);
}
