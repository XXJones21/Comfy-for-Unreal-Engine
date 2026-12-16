// Copyright Comfy Org. All Rights Reserved.

#include "ComfyBackend.h"
#include "ComfyJob.h"
#include "ComfyWorkflow.h"
#include "Dom/JsonObject.h"
#include "Dom/JsonValue.h"
#include "HAL/FileManager.h"
#include "Misc/FileHelper.h"
#include "Misc/Paths.h"

namespace ComfyBackendShared
{
	void ReadCatalog(const TSharedPtr<FJsonObject>& Info, FComfyBackendStatus& Status)
	{
		Status.bCatalogChecked = Info.IsValid();
		Status.NodeClasses.Reset();
		Status.PartnerNodeClasses.Reset();
		Status.InputOptions.Reset();
		if (!Info.IsValid()) return;
		for (const auto& Pair : Info->Values)
		{
			const TSharedPtr<FJsonObject>* Node = nullptr;
			if (!Pair.Value.IsValid() || !Pair.Value->TryGetObject(Node) || !Node || !Node->IsValid()) continue;
			if ((*Node)->HasField(TEXT("api_node")) && !(*Node)->HasTypedField<EJson::Boolean>(TEXT("api_node"))) continue;
			const FString Class(Pair.Key);
			Status.NodeClasses.Add(Class);
			bool bPartner = false;
			if ((*Node)->TryGetBoolField(TEXT("api_node"), bPartner) && bPartner)
			{
				Status.PartnerNodeClasses.Add(Class);
			}
		}
		ComfyTypes::ReadInputOptions(Info, Status.InputOptions);
	}

	bool ReadId(const TSharedPtr<FJsonObject>& Object, const TCHAR* Key, FString& Id)
	{
		FString Value;
		if (!Object || !Object->HasTypedField<EJson::String>(Key) || !Object->TryGetStringField(Key, Value)
			|| Value.IsEmpty() || Value == TEXT(".") || Value == TEXT("..")) return false;
		for (TCHAR C : Value)
		{
			if (C <= 32 || C == 127 || C == TEXT('/') || C == TEXT('\\')) return false;
		}
		Id = MoveTemp(Value);
		return true;
	}

	FString SafeFileName(const FString& Name)
	{
		FString File = FPaths::GetCleanFilename(Name.Replace(TEXT("\\"), TEXT("/"))).TrimStartAndEnd();
		for (TCHAR& C : File)
		{
			if (C < 32 || FCString::Strchr(TEXT("<>:\"/\\|?*"), C)) C = TEXT('_');
		}
		while (File.EndsWith(TEXT(".")) || File.EndsWith(TEXT(" "))) File.LeftChopInline(1, EAllowShrinking::No);
		if (File.IsEmpty()) return TEXT("output");

		// Win32 device names still denote devices with an extension, even inside the job directory.
		int32 Dot;
		const FString Base = (File.FindChar(TEXT('.'), Dot) ? File.Left(Dot) : File).TrimEnd().ToUpper();
		const bool bDevice = Base == TEXT("CON") || Base == TEXT("PRN") || Base == TEXT("AUX") || Base == TEXT("NUL")
			|| (Base.Len() == 4 && (Base.StartsWith(TEXT("COM")) || Base.StartsWith(TEXT("LPT"))) && FChar::IsDigit(Base[3]));
		if (bDevice || File.Equals(TEXT("job.json"), ESearchCase::IgnoreCase) || File.Equals(TEXT("result.json"), ESearchCase::IgnoreCase))
		{
			File = TEXT("output_") + File;
		}
		return File;
	}

	void BindOutputs(UComfyJob* Job, TArray<FComfyOutputFile>& Files)
	{
		const FString Directory = Job->GetOutputDirectory();
		TSet<FString> Used;
		for (FComfyOutputFile& File : Files)
		{
			const FString Leaf = SafeFileName(File.FileName);
			File.FileName = Leaf;
			for (int32 Suffix = 2; Used.Contains(File.FileName.ToLower()); ++Suffix)
			{
				File.FileName = FString::Printf(TEXT("%s_%d%s"), *FPaths::GetBaseFilename(Leaf), Suffix, *FPaths::GetExtension(Leaf, true));
			}
			Used.Add(File.FileName.ToLower());
			File.LocalPath = Directory / File.FileName;
			if (File.Kind == EComfyOutputKind::File) File.Kind = ComfyTypes::KindFromFileName(File.FileName);
			const FComfyWorkflowOutput* Output = Job->Workflow ? Job->Workflow->FindOutputForNode(File.NodeId) : nullptr;
			File.Name = Output ? Output->Name : (File.NodeId.IsEmpty() ? File.FileName : File.NodeId);
			if (Output)
			{
				File.ImportRule = Output->ImportRule;
				File.Role = Output->Role;
				if (File.Kind == EComfyOutputKind::File) File.Kind = Output->Kind;
			}
		}
	}

	void SaveText(const FComfyOutputFile& File, IComfyBackend::FResultCallback Callback)
	{
		IFileManager::Get().MakeDirectory(*FPaths::GetPath(File.LocalPath), true);
		const bool bSaved = FFileHelper::SaveStringToFile(File.InlineText.GetValue(), *File.LocalPath, FFileHelper::EEncodingOptions::ForceUTF8WithoutBOM);
		Callback(bSaved, bSaved ? FString() : FString::Printf(TEXT("Couldn't write %s."), *File.LocalPath));
	}
}
