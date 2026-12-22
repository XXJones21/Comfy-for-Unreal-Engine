// Copyright Comfy Org. All Rights Reserved.

#pragma once

#include "ComfyJob.h"
#include "ComfyWorkflow.h"
#include "Dom/JsonObject.h"
#include "Misc/Paths.h"

namespace ComfyRunInputs
{
	inline bool CanVary(const FComfyWorkflowInput& Input)
	{
		return Input.Type == EComfyInputType::Seed && !Input.bLinked;
	}

	/** Reopening a run pins the exact seed that was sent, even if it was initially random. */
	inline void Restore(const TArray<FComfyWorkflowInput>& Inputs, const UComfyJob& Job, bool bPrivate,
		TMap<FString, FString>& Values, TSet<FString>& RandomSeeds)
	{
		for (const auto& Input : Inputs)
		{
			if (Input.bLinked) continue;
			const FString* Value = Job.Inputs.Find(Input.Name);
			if (CanVary(Input))
			{
				// Keep the original integer token. Converting through double can lose seed bits.
				FString Seed = Value ? Value->TrimStartAndEnd() : FString();
				if (Seed.IsEmpty() || !Seed.IsNumeric() || Seed.StartsWith(TEXT("-")))
				{
					const auto Used = Job.UsedInputs ? Job.UsedInputs->TryGetField(Input.Name) : nullptr;
					Seed = Used && Used->Type == EJson::Number ? Used->AsString() : FString();
				}
				if (Seed.IsEmpty() || !Seed.IsNumeric() || Seed.StartsWith(TEXT("-"))) continue;
				Values.Add(Input.Name, Seed);
				RandomSeeds.Remove(Input.Name);
				continue;
			}
			if (!Value || (bPrivate && (Input.Type == EComfyInputType::Text || Input.Type == EComfyInputType::String
				|| Input.Type == EComfyInputType::File || Input.Source == TEXT("Prompt")))) continue;
			if (Input.Type == EComfyInputType::File && !FPaths::FileExists(*Value)) continue;
			Values.Add(Input.Name, *Value);
		}
	}

	/** Change only editable seeds. The user can inspect them before explicitly running. */
	inline void NewVariation(const TArray<FComfyWorkflowInput>& Inputs, TMap<FString, FString>& Values, TSet<FString>& RandomSeeds)
	{
		for (const auto& Input : Inputs)
		{
			if (!CanVary(Input)) continue;
			const FString Seed = ComfyWorkflowInputs::NewSeed(Input, Values.FindRef(Input.Name));
			if (Seed.IsEmpty()) continue;
			Values.Add(Input.Name, Seed);
			RandomSeeds.Remove(Input.Name);
		}
	}
}
