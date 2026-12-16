// Copyright Comfy Org. All Rights Reserved.

#include "ComfyWorkflow.h"
#include "ComfyInterface.h"
#include "ComfyJson.h"
#include "Backends/ComfyHttp.h"

FString UComfyWorkflow::GetInterfaceManifestJson() const
{
	auto Root = MakeShared<FJsonObject>();
	auto Optional = [](const TSharedRef<FJsonObject>& Entry, const TCHAR* Key, const FString& Text)
	{
		if (!Text.IsEmpty()) Entry->SetStringField(Key, Text);
	};
	auto AddHints = [](const TSharedRef<FJsonObject>& Entry, const FString& Json, const TMap<FString, FString>& Fields)
	{
		TSharedPtr<FJsonObject> Hints;
		if (Json.IsEmpty() || !ComfyJson::Parse(Json, Hints)) Hints = MakeShared<FJsonObject>();
		const TSharedPtr<FJsonObject>* Saved = nullptr;
		TSharedPtr<FJsonObject> Host = MakeShared<FJsonObject>();
		if (Hints->TryGetObjectField(TEXT("unreal"), Saved)) Host = *Saved;
		for (const auto& Pair : Fields) if (!Pair.Value.IsEmpty()) Host->SetStringField(Pair.Key, Pair.Value);
		if (!Host->Values.IsEmpty()) Hints->SetObjectField(TEXT("unreal"), Host);
		if (!Hints->Values.IsEmpty()) Entry->SetObjectField(TEXT("hints"), Hints);
	};
	Root->SetNumberField(TEXT("version"), 1);
	Optional(Root, TEXT("display_name"), DisplayName.ToString());
	Optional(Root, TEXT("category"), Category);
	Optional(Root, TEXT("description"), Description.ToString());
	AddHints(Root, HintsJson, {{TEXT("group"), Group}});
	TArray<TSharedPtr<FJsonValue>> List;
	FString Error;
	for (const auto& I : Inputs)
	{
		auto Entry = MakeShared<FJsonObject>();
		Entry->SetStringField(TEXT("name"), I.Name);
		Entry->SetStringField(TEXT("node_id"), I.NodeId);
		Entry->SetStringField(TEXT("input"), I.InputName);
		Entry->SetStringField(TEXT("type"), StaticEnum<EComfyInputType>()->GetNameStringByValue(int64(I.Type)));
		Optional(Entry, TEXT("label"), I.Label);
		Optional(Entry, TEXT("tooltip"), I.Tooltip);
		Optional(Entry, TEXT("family"), I.Family);
		const bool bHostSource = I.Source == TEXT("Prompt") || I.Source == TEXT("SelectedTextures")
			|| I.Source == TEXT("SelectedMeshes") || I.Source == TEXT("ViewportCapture") || I.Source == TEXT("Constant");
		if (!bHostSource && I.Source != TEXT("user")) Optional(Entry, TEXT("source"), I.Source);
		AddHints(Entry, I.HintsJson, {{TEXT("source"), bHostSource ? I.Source : FString()}});
		if (I.bHasDefault || !I.DefaultValue.IsEmpty())
		{
			if (const auto Value = ComfyInterface::FromText(I, I.DefaultValue, Error)) Entry->SetField(TEXT("default"), Value);
		}
		if (I.bHasMin) Entry->SetNumberField(TEXT("min"), I.Min);
		if (I.bHasMax) Entry->SetNumberField(TEXT("max"), I.Max);
		if (I.Step > 0) Entry->SetNumberField(TEXT("step"), I.Step);
		auto Strings = [&](const TCHAR* Key, const TArray<FString>& Values)
		{
			TArray<TSharedPtr<FJsonValue>> Items;
			for (const FString& Value : Values) Items.Add(MakeShared<FJsonValueString>(Value));
			Entry->SetArrayField(Key, Items);
		};
		if (!I.Options.IsEmpty() || I.Type == EComfyInputType::Enum) Strings(TEXT("options"), I.Options);
		if (!I.Prefer.IsEmpty()) Strings(TEXT("prefer"), I.Prefer);
		TSharedPtr<FJsonObject> Download;
		if (I.Download.MetadataJson.IsEmpty() || !ComfyJson::Parse(I.Download.MetadataJson, Download)) Download = MakeShared<FJsonObject>();
		Optional(Download.ToSharedRef(), TEXT("file"), I.Download.File);
		Optional(Download.ToSharedRef(), TEXT("folder"), I.Download.Folder);
		Optional(Download.ToSharedRef(), TEXT("size"), I.Download.Size);
		Optional(Download.ToSharedRef(), TEXT("url"), I.Download.Url);
		if (!Download->Values.IsEmpty()) Entry->SetObjectField(TEXT("download"), Download);
		List.Add(MakeShared<FJsonValueObject>(Entry));
	}
	Root->SetArrayField(TEXT("inputs"), List);
	List.Reset();
	for (const auto& O : Outputs)
	{
		auto Entry = MakeShared<FJsonObject>();
		Entry->SetStringField(TEXT("name"), O.Name);
		Entry->SetStringField(TEXT("node_id"), O.NodeId);
		Entry->SetStringField(TEXT("kind"), StaticEnum<EComfyOutputKind>()->GetNameStringByValue(int64(O.Kind)));
		Optional(Entry, TEXT("role"), O.Role);
		const FString RoleSlot = O.Role == TEXT("base_color") ? FString(TEXT("BaseColor")) : O.Role;
		const bool bCustomImport = O.ImportRule == EComfyImportRule::None || O.ImportRule == EComfyImportRule::UserInterface;
		AddHints(Entry, O.HintsJson, {
			{TEXT("slot"), O.Slot == RoleSlot ? FString() : O.Slot},
			{TEXT("import"), bCustomImport ? StaticEnum<EComfyImportRule>()->GetNameStringByValue(int64(O.ImportRule)) : FString()}
		});
		List.Add(MakeShared<FJsonValueObject>(Entry));
	}
	Root->SetArrayField(TEXT("outputs"), List);
	List.Reset();
	for (const auto& P : Presets)
	{
		auto Entry = MakeShared<FJsonObject>();
		Entry->SetStringField(TEXT("name"), P.Name);
		auto Values = MakeShared<FJsonObject>();
		for (const auto& Pair : P.Values)
		{
			FComfyWorkflowInput I;
			if (FindInput(Pair.Key, I))
				if (auto Value = ComfyInterface::FromText(I, Pair.Value, Error)) Values->SetField(Pair.Key, Value);
		}
		Entry->SetObjectField(TEXT("values"), Values);
		List.Add(MakeShared<FJsonValueObject>(Entry));
	}
	if (!List.IsEmpty()) Root->SetArrayField(TEXT("presets"), List);
	return ComfyHttp::JsonToString(Root);
}
