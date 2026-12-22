// Copyright Comfy Org. All Rights Reserved.

#pragma once

#include "CoreMinimal.h"
#include "ComfyTypes.h"
#include "Kismet/BlueprintFunctionLibrary.h"
#include "ComfyRouterModel.generated.h"

/** Provider results are either inline bytes or a temporary URL which authorizes its own download. */
struct COMFYCORE_API FComfyRouterOutput
{
	FString Name;
	EComfyOutputKind Kind = EComfyOutputKind::File;
	FString ContentType;
	FString Url;
	TArray<uint8> Bytes;
	/** Recognized artwork and PBR channel names only, never provider metadata. */
	FString ImageRole;
};

/** Offline adapters for the OpenAPI document returned by Get Router Model Schema. */
UCLASS()
class COMFYCORE_API UComfyRouterModel : public UBlueprintFunctionLibrary
{
	GENERATED_BODY()

public:
	/** Read a model's named inputs and outputs as a comfy_interface v1 manifest. */
	UFUNCTION(BlueprintCallable, Category = "Comfy|Router")
	static bool DescribeRouterModel(const FString& SchemaJson, FString& ModelId, FString& ManifestJson, FString& Error);

	/** Check a partial set of named values, leaving required-field and file reads until Build Router Request. */
	UFUNCTION(BlueprintCallable, Category = "Comfy|Router")
	static bool ValidateRouterInputs(const FString& SchemaJson, const FString& InputsJson, FString& CheckedInputsJson, FString& Error);

	/**
	 * Convert a JSON object of typed, named values to the native body accepted by Run Router Model.
	 * An explicit File input authorizes reading that absolute path. Only pass trusted selections.
	 * The schema's own defaults can never cause a local file read. No network calls are made.
	 */
	UFUNCTION(BlueprintCallable, Category = "Comfy|Router")
	static bool BuildRouterRequest(const FString& SchemaJson, const FString& InputsJson, FString& ModelId,
		FString& RequestJson, FString& UsedInputsJson, FString& Error);

	/** Decode provider output in source order. Repeated output names are intentional. */
	static TArray<FComfyRouterOutput> ExtractOutputs(const TSharedPtr<FJsonObject>& Response, EComfyOutputKind Fallback = EComfyOutputKind::File);
};
