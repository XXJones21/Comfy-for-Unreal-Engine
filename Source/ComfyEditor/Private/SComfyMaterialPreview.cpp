// Copyright Comfy Org. All Rights Reserved.

#include "SComfyMaterialPreview.h"
#include "ComfyTatamiGraph.h"

#include "Async/Async.h"
#include "Components/DirectionalLightComponent.h"
#include "Components/StaticMeshComponent.h"
#include "Editor.h"
#include "Engine/StaticMesh.h"
#include "Engine/Texture2D.h"
#include "Engine/TextureCube.h"
#include "ImageCore.h"
#include "ImageUtils.h"
#include "Materials/Material.h"
#include "Materials/MaterialInstanceDynamic.h"
#include "MeshDescription.h"
#include "Misc/App.h"
#include "PreviewScene.h"
#include "RHI.h"
#include "SEditorViewport.h"
#include "StaticMeshAttributes.h"
#include "UObject/StrongObjectPtr.h"

namespace ComfyPreview
{
	// A small bevel catches the rim light and keeps the texture continuous around the edges.
	// Build only the two shapes that the stock sharp-edged primitives can't represent.
	static UStaticMesh* BuildRoundedMesh(bool bCylinder)
	{
		FMeshDescription Description;
		FStaticMeshAttributes Attributes(Description);
		Attributes.Register();
		auto Positions = Attributes.GetVertexPositions();
		auto Normals = Attributes.GetVertexInstanceNormals();
		auto Tangents = Attributes.GetVertexInstanceTangents();
		auto Signs = Attributes.GetVertexInstanceBinormalSigns();
		auto UVs = Attributes.GetVertexInstanceUVs();
		UVs.SetNumChannels(1);
		const FPolygonGroupID Group = Description.CreatePolygonGroup();
		const FName Slot(TEXT("Material"));
		Attributes.GetPolygonGroupMaterialSlotNames()[Group] = Slot;

		auto Vertex = [&](FVector P, FVector N, FVector U, double X, double Y)
		{
			const FVertexID Id = Description.CreateVertex();
			Positions[Id] = FVector3f(P);
			const FVertexInstanceID Corner = Description.CreateVertexInstance(Id);
			Normals[Corner] = FVector3f(N);
			Tangents[Corner] = FVector3f((U - N * (N | U)).GetSafeNormal());
			Signs[Corner] = 1.f;
			UVs.Set(Corner, 0, FVector2f(float(X), float(Y)));
			return Corner;
		};
		auto Triangle = [&](FVertexInstanceID A, FVertexInstanceID B, FVertexInstanceID C)
		{
			const FVertexInstanceID Corners[] = { A, B, C };
			Description.CreateTriangle(Group, Corners);
		};
		auto Grid = [&](int32 Columns, int32 Rows, auto At)
		{
			TArray<FVertexInstanceID> Previous;
			Previous.SetNum(Columns + 1);
			for (int32 Row = 0; Row <= Rows; ++Row)
			{
				FVertexInstanceID Left, UpperLeft;
				for (int32 Column = 0; Column <= Columns; ++Column)
				{
					const FVertexInstanceID Point = At(Column, Row);
					if (Row && Column)
					{
						Triangle(UpperLeft, Left, Point);
						Triangle(UpperLeft, Point, Previous[Column]);
					}
					UpperLeft = Previous[Column];
					Previous[Column] = Left = Point;
				}
			}
		};

		if (bCylinder)
		{
			constexpr int32 Steps = 128, ArcSteps = 8;
			constexpr double Radius = 46., Half = 50., Bevel = 5.;
			constexpr double Period = 2. * UE_DOUBLE_PI * Radius / 3.;
			constexpr double ArcLength = UE_DOUBLE_PI * Bevel * 0.5;
			auto Radial = [](int32 Index)
			{
				const double Angle = -2. * UE_DOUBLE_PI * Index / Steps;
				return FVector(FMath::Cos(Angle), FMath::Sin(Angle), 0.);
			};
			Grid(Steps, 2 * ArcSteps + 1, [&](int32 X, int32 Y)
			{
				const double Side = Y <= ArcSteps ? 1. : -1.;
				const double Angle = UE_DOUBLE_PI * .5 * FMath::Min(Y, 2 * ArcSteps + 1 - Y) / ArcSteps;
				const FVector Out = Radial(X);
				const FVector N = Out * FMath::Sin(Angle) + FVector::UpVector * (Side * FMath::Cos(Angle));
				const FVector Point = Out * (Radius - Bevel) + FVector::UpVector * (Side * (Half - Bevel)) + N * Bevel;
				const double V = (Side > 0. ? 0. : 2. * (Half - Bevel + ArcLength)) + Side * Angle * Bevel;
				return Vertex(Point, N, FVector(Out.Y, -Out.X, 0.), 3. * X / Steps, V / Period);
			});
			for (double Side : { -1., 1. })
			{
				const FVector N = FVector::UpVector * Side;
				const auto Center = Vertex(N * Half, N, FVector::ForwardVector, .5, .5);
				FVertexInstanceID Previous;
				for (int32 X = 0; X <= Steps; ++X)
				{
					const FVector P = Radial(X) * (Radius - Bevel) + N * Half;
					const auto Rim = Vertex(P, N, FVector::ForwardVector, .5 + P.X / Period, .5 + Side * P.Y / Period);
					if (X) Triangle(Center, Side > 0. ? Previous : Rim, Side > 0. ? Rim : Previous);
					Previous = Rim;
				}
			}
		}
		else
		{
			// Project each face onto a rounded box. Concentrate the subdivisions on the edges.
			constexpr double Core = 40., Bevel = 10.;
			constexpr int32 Steps = 8;
			auto Axis = [](int32 I) { return I <= Steps ? -50. + Bevel * I / Steps : 40. + Bevel * (I - Steps - 1) / Steps; };
			for (FVector N : { FVector::ForwardVector, FVector::RightVector, FVector::UpVector })
			{
				for (double Side : { -1., 1. })
				{
					const FVector U = N.Z ? FVector::ForwardVector : (N ^ FVector::UpVector) * Side;
					const FVector V = (N * Side) ^ U;
					Grid(2 * Steps + 1, 2 * Steps + 1, [&](int32 X, int32 Y)
					{
						const double A = Axis(X), B = Axis(Y);
						const FVector Center = N * (Core * Side) + U * FMath::Clamp(A, -Core, Core) + V * FMath::Clamp(B, -Core, Core);
						const FVector Normal = (N * (50. * Side) + U * A + V * B - Center).GetSafeNormal();
						return Vertex(Center + Normal * Bevel, Normal, U, .5 + A / 100., .5 + B / 100.);
					});
				}
			}
		}
		UStaticMesh* Mesh = NewObject<UStaticMesh>(GetTransientPackage(), NAME_None, RF_Transient);
		Mesh->GetStaticMaterials().Emplace(nullptr, Slot, Slot);
		UStaticMesh::FBuildMeshDescriptionsParams Build;
		Build.bFastBuild = true;
		Build.bCommitMeshDescription = false;
		Build.bMarkPackageDirty = false;
		return Mesh->BuildFromMeshDescriptions({ &Description }, Build) ? Mesh : nullptr;
	}

	struct FChannel
	{
		const TCHAR* Role;
		const TCHAR* Parameter;
		TextureCompressionSettings Compression;
		FColor Default;
	};
	static const FChannel Channels[] = {
		{ TEXT("basecolor"), TEXT("BaseColor"), TC_Default, FColor(118,118,118) },
		{ TEXT("normal"), TEXT("Normal"), TC_Normalmap, FColor(128,128,255) },
		{ TEXT("roughness"), TEXT("Roughness"), TC_Grayscale, FColor(128,128,128) },
		{ TEXT("ao"), TEXT("AmbientOcclusion"), TC_Grayscale, FColor::White },
		{ TEXT("height"), TEXT("Height"), TC_Grayscale, FColor(128,128,128) }
	};

	static UTexture2D* MakeTexture(const FChannel& Channel, const FImage& Source)
	{
		UTexture2D* Texture = NewObject<UTexture2D>(GetTransientPackage(), NAME_None, RF_Transient);
		Texture->Source.Init(Source);
		Texture->SRGB = Channel.Compression == TC_Default;
		Texture->CompressionSettings = Channel.Compression;
		Texture->NeverStream = true;
		if (Channel.Compression == TC_Normalmap)
		{
			Texture->LODGroup = TEXTUREGROUP_WorldNormalMap;
			Texture->bFlipGreenChannel = true;
		}
		Texture->PostEditChange();
		return Texture;
	}

	static FImage Decode(const FString& Path, TextureCompressionSettings Compression)
	{
		FImage Image;
		if (!FImageUtils::LoadImage(*Path, Image) || Image.NumSlices != 1 || Image.SizeX <= 0 || Image.SizeY <= 0) return {};
		// Normal, roughness, AO and height carry raw values even when the PNG has an sRGB tag.
		if (Compression != TC_Default) Image.GammaSpace = EGammaSpace::Linear;
		const int32 Largest = FMath::Max(Image.SizeX, Image.SizeY);
		if (Largest > 2048)
		{
			// Limit only the transient viewport copy. Import and export use the original files.
			FImageCore::ResizeImageInPlace(Image, FMath::Max(1, Image.SizeX * 2048 / Largest),
				FMath::Max(1, Image.SizeY * 2048 / Largest));
		}
		// The color sampler expects an RGB texture, including for a solo G16 height inspection.
		if (Compression == TC_Default && (Image.Format == ERawImageFormat::G16 || Image.Format == ERawImageFormat::G8))
			Image.ChangeFormat(ERawImageFormat::BGRA8, EGammaSpace::sRGB);
		return Image;
	}

	class FClient final : public FEditorViewportClient
	{
	public:
		FClient(FPreviewScene* Scene, const TSharedRef<SEditorViewport>& Owner)
			: FEditorViewportClient(nullptr, Scene, Owner)
		{
			SetViewMode(VMI_Lit);
			DrawHelper.bDrawGrid = DrawHelper.bDrawPivot = DrawHelper.bDrawWorldBox = DrawHelper.bDrawKillZ = false;
			EngineShowFlags.SetGrid(false);
			EngineShowFlags.SetModeWidgets(false);
			EngineShowFlags.SetMotionBlur(false);
			EngineShowFlags.SetSelectionOutline(false);
			bDrawAxes = bDrawAxesGame = bSetListenerPosition = false;
			ExposureSettings.bFixed = true;
			ExposureSettings.FixedEV100 = 0.f;
			OverrideNearClipPlane(1.f);
		}
		virtual FLinearColor GetBackgroundColor() const override { return FLinearColor(0.014f, 0.014f, 0.015f); }
	};
}

class SComfyTextureViewport final : public SEditorViewport
{
public:
	SLATE_BEGIN_ARGS(SComfyTextureViewport) {}
	SLATE_END_ARGS()

	void Construct(const FArguments& InArgs)
	{
		using namespace ComfyPreview;
		Scene = MakeUnique<FPreviewScene>(FPreviewScene::ConstructionValues()
			.SetCreatePhysicsScene(false).SetTransactional(false).SetForceMipsResident(false)
			.SetLightRotation(FRotator(-35., 36., 0.)).SetLightBrightness(3.2f).SetSkyBrightness(0.65f));
		// Give the key light precedence over the fill and rim in forward shading.
		Scene->DirectionalLight->SetForwardShadingPriority(2);
		Scene->SetLightColor(FColor(255, 247, 239));
		Scene->SetSkyCubemap(LoadObject<UTextureCube>(nullptr, TEXT("/Engine/EditorMaterials/AssetViewer/T_GreyAmbient.T_GreyAmbient")));
		auto AddLight = [&](FRotator Rotation, FColor Color, float Intensity)
		{
			auto* Light = NewObject<UDirectionalLightComponent>(GetTransientPackage(), NAME_None, RF_Transient);
			Light->SetMobility(EComponentMobility::Movable);
			Light->SetCastShadows(false);
			Light->SetLightColor(FLinearColor::FromSRGBColor(Color));
			Light->SetIntensity(Intensity);
			Scene->AddComponent(Light, FTransform(Rotation));
		};
		AddLight(FRotator(-10., -64., 0.), FColor(212, 229, 255), .95f);
		AddLight(FRotator(-27., -164., 0.), FColor::White, 1.5f);
		Component = NewObject<UStaticMeshComponent>(GetTransientPackage(), NAME_None, RF_Transient);
		Component->SetMobility(EComponentMobility::Movable);
		Component->SetCollisionEnabled(ECollisionEnabled::NoCollision);
		Component->SetCastShadow(false);
		Scene->AddComponent(Component, FTransform::Identity);

		// The graph always has five inputs. Use neutral parameter defaults for disabled
		// channels so toggles, strength changes and new results only update the MID.
		TMap<FString, UTexture2D*> Placeholders;
		for (const auto& Channel : Channels)
		{
			const bool bGray = Channel.Compression == TC_Grayscale;
			FImage Image(4, 4, bGray ? ERawImageFormat::G8 : ERawImageFormat::BGRA8,
				Channel.Compression == TC_Default ? EGammaSpace::sRGB : EGammaSpace::Linear);
			if (bGray)
			{
				for (uint8& Pixel : Image.AsG8()) Pixel = Channel.Default.R;
			}
			else
			{
				for (FColor& Pixel : Image.AsBGRA8()) Pixel = Channel.Default;
			}
			Placeholders.Add(Channel.Role, MakeTexture(Channel, Image));
		}
		UMaterial* Parent = NewObject<UMaterial>(GetTransientPackage(), NAME_None, RF_Transient);
		FString Error;
		if (ComfyEditorPrivate::BuildTatamiGraph(Parent, Placeholders, Error))
		{
			Instance = UMaterialInstanceDynamic::Create(Parent, Component);
			Component->SetMaterial(0, Instance);
			Defaults = MoveTemp(Placeholders);
		}

		SEditorViewport::Construct(SEditorViewport::FArguments());
		// Pointer gestures below control only this component, never editor selection.
		SetVisibility(EVisibility::Visible);
		ChildSlot.GetWidget()->SetVisibility(EVisibility::HitTestInvisible);
		SetCursor(EMouseCursor::GrabHand);
	}

	void SetMesh(const FString& Shape)
	{
		if (ShapeName == Shape) return;
		UStaticMesh* Mesh = nullptr;
		if (Shape == TEXT("cube") || Shape == TEXT("cylinder"))
		{
			auto& Cached = Meshes.FindOrAdd(Shape);
			if (!Cached.IsValid()) Cached.Reset(ComfyPreview::BuildRoundedMesh(Shape == TEXT("cylinder")));
			Mesh = Cached.Get();
		}
		else if (Shape == TEXT("plane"))
		{
			Mesh = LoadObject<UStaticMesh>(nullptr, TEXT("/Engine/BasicShapes/Plane.Plane"));
		}
		else
		{
			Mesh = LoadObject<UStaticMesh>(nullptr, TEXT("/Engine/EditorMeshes/EditorSphere.EditorSphere"));
		}
		if (!Mesh) return;
		Component->SetStaticMesh(Mesh);
		Component->SetMaterial(0, Instance);
		ShapeName = Shape;
		ResetView();
	}

	void SetMaps(const TMap<FString, FString>& Paths)
	{
		if (!Instance) return;
		using namespace ComfyPreview;
		for (const FChannel& Channel : Channels)
		{
			FString Path = Paths.FindRef(Channel.Role);
			if (Path.IsEmpty() && Channel.Compression == TC_Default) Path = Paths.FindRef(TEXT("texture"));
			if (Path.IsEmpty() && Channel.Compression == TC_Default && Paths.Num() == 1)
				Path = Paths.FindRef(TEXT("height"));
			FMap& Map = Loaded.FindOrAdd(Channel.Role);
			Map.bVisible = !Path.IsEmpty();
			if (Map.bVisible && Path != Map.Path)
			{
				Map.Path = Path;
				Map.Texture.Reset();
				// A newer future supersedes an old decode without carrying any Slate/UObject references.
				Map.Pending = Async(EAsyncExecution::ThreadPool, [Path, Format = Channel.Compression]()
				{
					return Decode(Path, Format);
				});
			}
			Instance->SetTextureParameterValue(Channel.Parameter, Map.bVisible && Map.Texture.IsValid()
				? Map.Texture.Get() : Defaults.FindRef(Channel.Role));
		}
		RefreshPreview();
	}

	void SetScalar(FName Parameter, float Value)
	{
		if (Instance)
		{
			Instance->SetScalarParameterValue(Parameter, Value);
			RefreshPreview();
		}
	}

private:
	void RefreshPreview()
	{
		// The viewport is non-realtime. Wake Slate and request pixels without regenerating hit proxies.
		Invalidate();
		Client->Invalidate(false, false);
	}

	virtual TSharedRef<FEditorViewportClient> MakeEditorViewportClient() override
	{
		return MakeShared<ComfyPreview::FClient>(Scene.Get(), SharedThis(this));
	}

	void ResetView()
	{
		Yaw = ShapeName == TEXT("cube") ? 28. : 0.;
		Pitch = ShapeName == TEXT("plane") ? 51. : (ShapeName == TEXT("sphere") ? 13. : 17.);
		Zoom = 1.;
		UpdateTransform();
	}

	void UpdateTransform()
	{
		if (!Component->GetStaticMesh()) return;
		const FQuat Spin = FQuat(FVector::RightVector, FMath::DegreesToRadians(-Pitch)) *
			FQuat(FVector::UpVector, FMath::DegreesToRadians(-Yaw));
		const FBoxSphereBounds Bounds = Component->GetStaticMesh()->GetBounds();
		const double Size = ShapeName == TEXT("cube") ? 39. : 50.;
		const double Scale = Size / FMath::Max(1., Bounds.BoxExtent.GetMax());
		Component->SetWorldTransform(FTransform(Spin, Spin.RotateVector(-Bounds.Origin * Scale), FVector(Scale)));
		// Use the same focal length on the shorter side at any editor panel aspect ratio.
		const double Aspect = FMath::Max(1., PanelSize.X) / FMath::Max(1., PanelSize.Y);
		Client->AspectRatio = float(Aspect);
		Client->ViewFOV = Client->FOVAngle = float(2. * FMath::RadiansToDegrees(FMath::Atan(.31 * FMath::Max(1., Aspect))));
		Client->SetViewLocation(FVector(-269. / Zoom, 0., 0.));
		Client->SetViewRotation(FRotator::ZeroRotator);
		RefreshPreview();
	}

	virtual void Tick(const FGeometry& Geometry, double Time, float Delta) override
	{
		SEditorViewport::Tick(Geometry, Time, Delta);
		if (!Scene->IsInitialized() || !Instance) return;
		Scene->UpdateCaptureContents();
		bool bWaiting = Instance->GetMaterial()->IsCompiling();
		for (const auto& Channel : ComfyPreview::Channels)
		{
			FMap* Map = Loaded.Find(Channel.Role);
			if (!Map) continue;
			if (Map->Pending.IsReady())
			{
				const FImage Image = Map->Pending.Consume();
				if (!Image.RawData.IsEmpty())
				{
					Map->Texture.Reset(ComfyPreview::MakeTexture(Channel, Image));
					if (Map->bVisible) Instance->SetTextureParameterValue(Channel.Parameter, Map->Texture.Get());
				}
				else
				{
					UE_LOG(LogTemp, Warning, TEXT("Comfy could not preview the %s image."), Channel.Role);
					Map->Path.Reset();
				}
				RefreshPreview();
			}
			bWaiting |= Map->Pending.IsValid() || (Map->Texture.IsValid() && Map->Texture->IsCompiling());
		}
		if (bWaiting || bWasWaiting) RefreshPreview();
		bWasWaiting = bWaiting;

		const FVector2D Size = Geometry.GetLocalSize();
		const bool bResize = !PanelSize.Equals(Size);
		PanelSize = Size;
		if (bRotate && !Loaded.IsEmpty() && !bWaiting)
		{
			SpinTime += FMath::Min(Delta, .1f);
			if (SpinTime >= 1. / 30.)
			{
				Yaw = FRotator::NormalizeAxis(Yaw + SpinTime * 14.);
				SpinTime = 0.;
				UpdateTransform();
			}
		}
		if (bResize) UpdateTransform();
	}

	virtual FReply OnMouseButtonDown(const FGeometry&, const FPointerEvent& Event) override
	{
		if (Event.GetEffectingButton() != EKeys::LeftMouseButton) return FReply::Unhandled();
		bRotate = false;
		return FReply::Handled().CaptureMouse(SharedThis(this));
	}

	virtual FReply OnMouseMove(const FGeometry&, const FPointerEvent& Event) override
	{
		if (!HasMouseCapture()) return FReply::Unhandled();
		const FVector2D Delta = Event.GetCursorDelta();
		Yaw = FRotator::NormalizeAxis(Yaw + Delta.X * .45);
		Pitch = FMath::Clamp(Pitch + Delta.Y * .45, ShapeName == TEXT("plane") ? 3. : -83., 89.);
		UpdateTransform();
		return FReply::Handled();
	}

	virtual FReply OnMouseButtonUp(const FGeometry&, const FPointerEvent& Event) override
	{
		if (!HasMouseCapture() || Event.GetEffectingButton() != EKeys::LeftMouseButton) return FReply::Unhandled();
		return FReply::Handled().ReleaseMouseCapture();
	}

	virtual FReply OnMouseWheel(const FGeometry&, const FPointerEvent& Event) override
	{
		Zoom = FMath::Clamp(Zoom * FMath::Exp(Event.GetWheelDelta() * .13), .6, 2.25);
		UpdateTransform();
		return FReply::Handled();
	}

	virtual FReply OnMouseButtonDoubleClick(const FGeometry&, const FPointerEvent& Event) override
	{
		if (Event.GetEffectingButton() != EKeys::LeftMouseButton) return FReply::Unhandled();
		ResetView();
		return FReply::Handled();
	}

	struct FMap
	{
		FString Path;
		TFuture<FImage> Pending;
		TStrongObjectPtr<UTexture2D> Texture;
		bool bVisible = false;
	};
	TUniquePtr<FPreviewScene> Scene;
	// The preview scene retains the component, its material and the material's default textures.
	UStaticMeshComponent* Component = nullptr;
	UMaterialInstanceDynamic* Instance = nullptr;
	TMap<FString, UTexture2D*> Defaults;
	TMap<FString, FMap> Loaded;
	TMap<FString, TStrongObjectPtr<UStaticMesh>> Meshes;
	FString ShapeName;
	FVector2D PanelSize = FVector2D(1., 1.);
	double Yaw = 0., Pitch = 17., Zoom = 1., SpinTime = 0.;
	bool bRotate = true;
	bool bWasWaiting = false;
};

void SComfyMaterialPreview::Construct(const FArguments& InArgs)
{
	Parameters.Add(TEXT("Tiling"), 2.f);
	Parameters.Add(TEXT("HeightRatio"), .03f);
}

void SComfyMaterialPreview::SetMaps(const TMap<FString, FString>& MapPaths)
{
	if (!Surface)
	{
		if (MapPaths.IsEmpty() || !GEditor || IsRunningCommandlet() || GUsingNullRHI || !FApp::CanEverRender()) return;
		ChildSlot[SAssignNew(Surface, SComfyTextureViewport)];
		Surface->SetMesh(Shape);
	}
	bUseHeight = MapPaths.Num() > 1 && !MapPaths.FindRef(TEXT("height")).IsEmpty();
	bUseRoughness = !MapPaths.FindRef(TEXT("roughness")).IsEmpty();
	Surface->SetMaps(MapPaths);
	for (const auto& Pair : Parameters) ApplyParameter(Pair.Key, Pair.Value);
}

void SComfyMaterialPreview::SetMesh(const FString& Name)
{
	Shape = Name.ToLower();
	if (Surface) Surface->SetMesh(Shape);
}

void SComfyMaterialPreview::SetRepeat(float Repeat)
{
	SetParameter(TEXT("Tiling"), FMath::Clamp(Repeat, 1.f, 8.f));
}

void SComfyMaterialPreview::SetStrength(const FString& Role, float Value)
{
	if (Role == TEXT("normal")) SetParameter(TEXT("NormalStrength"), FMath::Clamp(Value, 0.f, 2.f));
	else if (Role == TEXT("height")) SetParameter(TEXT("HeightRatio"), FMath::Clamp(Value, 0.f, .08f));
	else if (Role == TEXT("roughness")) SetParameter(TEXT("RoughnessScale"), FMath::Clamp(Value, 0.f, 2.f));
	else if (Role == TEXT("ao")) SetParameter(TEXT("AmbientOcclusionStrength"), FMath::Clamp(Value, 0.f, 1.f));
}

void SComfyMaterialPreview::SetParameter(FName Name, float Value)
{
	Parameters.Add(Name, Value);
	if (Surface) ApplyParameter(Name, Value);
}

void SComfyMaterialPreview::ApplyParameter(FName Name, float Value)
{
	// Keep the user's settings while disabled. Neutral placeholders must stay neutral.
	if (!bUseHeight && Name == TEXT("HeightRatio")) Value = 0.f;
	if (!bUseRoughness && Name == TEXT("RoughnessScale")) Value = 1.f;
	Surface->SetScalar(Name, Value);
}
