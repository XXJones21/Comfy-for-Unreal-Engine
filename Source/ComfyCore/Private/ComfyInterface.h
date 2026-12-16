// Copyright Comfy Org. All Rights Reserved.
#pragma once

#include "ComfyTypes.h"
#include "Dom/JsonObject.h"

namespace ComfyInterface
{
	// Typed SDK callers must supply JSON values of the right type. Text maps are the Unreal adapter.
	TSharedPtr<FJsonValue> Coerce(const FComfyWorkflowInput& Input, const TSharedPtr<FJsonValue>& Raw, FString& Error);
	TSharedPtr<FJsonValue> FromText(const FComfyWorkflowInput& Input, const FString& Text, FString& Error);
	FString TextOf(const TSharedPtr<FJsonValue>& Value);
	bool IsLink(const TSharedPtr<FJsonValue>& Value);
	void Detect(const TSharedPtr<FJsonObject>& Graph, const TSharedPtr<FJsonObject>& Linear, TArray<FComfyWorkflowInput>& Inputs, TArray<FComfyWorkflowOutput>& Outputs);
	bool Read(UComfyWorkflow& Workflow, const TSharedPtr<FJsonObject>& Graph, const TSharedPtr<FJsonObject>& Manifest, bool bLegacy, FString& Error);
}
