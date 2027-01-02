// Copyright 2026 Solarian Industries LLC. All Rights Reserved.

#include "ADO/ADO_SceneLabels.h"

#if ADO_WITH_SCENE_LABELS && ADO_WITH_UMG_HUD

#include "ADO/ADO_OpticsShared.h"
#include "ADO/ADO_PngStrip.h"
#include "Camera/CameraComponent.h"
#include "Camera/PlayerCameraManager.h"
#include "CollisionQueryParams.h"
#include "Components/PrimitiveComponent.h"
#include "Components/SceneCaptureComponent2D.h"
#include "DynamicRHI.h"
#include "Engine/GameViewportClient.h"
#include "Engine/HitResult.h"
#include "Engine/LocalPlayer.h"
#include "Engine/TextureRenderTarget2D.h"
#include "Engine/World.h"
#include "GameFramework/Actor.h"
#include "GameFramework/PlayerController.h"
#include "HAL/FileManager.h"
#include "HAL/IConsoleManager.h"
#include "Misc/App.h"
#include "Misc/Paths.h"
#include "Misc/ScopeExit.h"
#include "RenderingThread.h"
#include "SceneView.h"
#include "ShowFlags.h"
#include "TextureResource.h"
#include "UObject/StrongObjectPtr.h"
#include "UnrealClient.h"

namespace ADO_NS
{
	namespace SceneLabelsInternal
	{
		constexpr int32 MaxLabels = 64;

		FString LabelOf(const AActor* Actor)
		{
			if (!Actor) return TEXT("(no actor)");
#if WITH_EDITOR
			return Actor->GetActorLabel();
#else
			return Actor->GetName();
#endif
		}

		bool Touches(const FBox2f& A, const FBox2f& B)
		{
			return A.Min.X < B.Max.X && B.Min.X < A.Max.X && A.Min.Y < B.Max.Y && B.Min.Y < A.Max.Y;
		}

		/** Takes pictures and depth from one view, with chosen components left out or alone. */
		class FLabelCamera
		{
		public:
			FLabelCamera(UWorld* World, FIntPoint InSize)
				: Size(InSize)
				, ColorTarget(MakeTarget(RTF_RGBA16f))
				, DepthTarget(MakeTarget(RTF_R32f))
				, Capture(NewObject<USceneCaptureComponent2D>(World, NAME_None, RF_Transient))
			{
				Capture->bCaptureEveryFrame = false;
				Capture->bCaptureOnMovement = false;
				// With a view of its own, and a cut for each new moment, exposure settles at once as on a camera cut in the game.
				Capture->bAlwaysPersistRenderingState = true;
				Capture->bUseRayTracingIfEnabled = true;
				Capture->ShowFlags = FEngineShowFlags(ESFIM_Game);
				Capture->ShowFlags.SetMotionBlur(false);
				Capture->ShowFlags.SetAntiAliasing(false);
				Capture->RegisterComponentWithWorld(World);
			}

			~FLabelCamera()
			{
				if (IsValid(Capture.Get()))
				{
					Capture->TextureTarget = nullptr;
					Capture->DestroyComponent();
				}
				ColorTarget->ReleaseResource();
				DepthTarget->ReleaseResource();
				FlushRenderingCommands();
			}

			void Aim(const FLabelView& View, const FPostProcessSettings* PlayerLook, float LookWeight)
			{
				Capture->SetWorldLocationAndRotation(View.Location, View.Rotation);
				Capture->FOVAngle = View.FovDeg;
				FPostProcessSettings Look;
				if (PlayerLook && LookWeight > 0.5f) Look = *PlayerLook;
				// Captures leave out indirect light and reflections unless asked, which makes what is behind a label too dark.
				static const IConsoleVariable* GiMethod = IConsoleManager::Get().FindConsoleVariable(TEXT("r.DynamicGlobalIlluminationMethod"));
				static const IConsoleVariable* ReflectionMethod = IConsoleManager::Get().FindConsoleVariable(TEXT("r.ReflectionMethod"));
				if (!Look.bOverride_DynamicGlobalIlluminationMethod && GiMethod)
				{
					Look.bOverride_DynamicGlobalIlluminationMethod = true;
					Look.DynamicGlobalIlluminationMethod = static_cast<EDynamicGlobalIlluminationMethod::Type>(GiMethod->GetInt());
				}
				if (!Look.bOverride_ReflectionMethod && ReflectionMethod)
				{
					Look.bOverride_ReflectionMethod = true;
					Look.ReflectionMethod = static_cast<EReflectionMethod::Type>(ReflectionMethod->GetInt());
				}
				Capture->PostProcessSettings = Look;
				Capture->PostProcessBlendWeight = 1.0f;
				bCut = true;
			}

			/** Indirect light builds up over a few frames after a cut. */
			void Settle()
			{
				TArray<FLinearColor> Unused;
				for (int32 i = 0; i < 4; ++i) TakeColor({}, Unused);
			}

			bool TakeColor(const TArray<UPrimitiveComponent*>& Without, TArray<FLinearColor>& Out)
			{
				SetHidden(Without);
				return Shoot(ColorTarget.Get(), ESceneCaptureSource::SCS_FinalToneCurveHDR, Out);
			}

			bool TakeDepth(const TArray<UPrimitiveComponent*>& Without, TArray<FLinearColor>& Out)
			{
				SetHidden(Without);
				return Shoot(DepthTarget.Get(), ESceneCaptureSource::SCS_SceneDepth, Out);
			}

			bool TakeDepthOfOnly(const TArray<UPrimitiveComponent*>& Only, TArray<FLinearColor>& Out)
			{
				Capture->PrimitiveRenderMode = ESceneCapturePrimitiveRenderMode::PRM_UseShowOnlyList;
				Capture->HiddenComponents.Reset();
				Capture->ShowOnlyComponents.Reset();
				for (UPrimitiveComponent* Comp : Only) Capture->ShowOnlyComponents.Add(Comp);
				return Shoot(DepthTarget.Get(), ESceneCaptureSource::SCS_SceneDepth, Out);
			}

		private:
			const FIntPoint Size;
			bool bCut = true;
			TStrongObjectPtr<UTextureRenderTarget2D> ColorTarget;
			TStrongObjectPtr<UTextureRenderTarget2D> DepthTarget;
			TStrongObjectPtr<USceneCaptureComponent2D> Capture;

			TStrongObjectPtr<UTextureRenderTarget2D> MakeTarget(ETextureRenderTargetFormat Format) const
			{
				TStrongObjectPtr<UTextureRenderTarget2D> Target(NewObject<UTextureRenderTarget2D>(GetTransientPackage(), NAME_None, RF_Transient));
				Target->RenderTargetFormat = Format;
				Target->ClearColor = FLinearColor::Black;
				Target->bAutoGenerateMips = false;
				Target->InitAutoFormat(Size.X, Size.Y);
				Target->UpdateResourceImmediate(true);
				return Target;
			}

			void SetHidden(const TArray<UPrimitiveComponent*>& Without)
			{
				Capture->PrimitiveRenderMode = ESceneCapturePrimitiveRenderMode::PRM_RenderScenePrimitives;
				Capture->ShowOnlyComponents.Reset();
				Capture->HiddenComponents.Reset();
				for (UPrimitiveComponent* Comp : Without) Capture->HiddenComponents.Add(Comp);
			}

			bool Shoot(UTextureRenderTarget2D* Target, ESceneCaptureSource Source, TArray<FLinearColor>& Out)
			{
				Capture->TextureTarget = Target;
				Capture->CaptureSource = Source;
				Capture->bCameraCutThisFrame = bCut;
				bCut = false;
				Capture->CaptureScene();
				FlushRenderingCommands();
				FTextureRenderTargetResource* Resource = Target->GameThread_GetRenderTargetResource();
				return Resource && Resource->ReadLinearColorPixels(Out, FReadSurfaceDataFlags(RCM_MinMax, CubeFace_MAX)) && Out.Num() == Size.X * Size.Y;
			}
		};

		float Luminance(const FLinearColor& C)
		{
			return 0.2126f * FMath::Clamp(C.R, 0.0f, 1.0f) + 0.7152f * FMath::Clamp(C.G, 0.0f, 1.0f) + 0.0722f * FMath::Clamp(C.B, 0.0f, 1.0f);
		}

		float Contrast(const FLinearColor& A, const FLinearColor& B)
		{
			const float LA = Luminance(A), LB = Luminance(B);
			return (FMath::Max(LA, LB) + 0.05f) / (FMath::Min(LA, LB) + 0.05f);
		}

		struct FLabelMoment
		{
			bool bOnScreen = false;
			FBox2f Rect = FBox2f(ForceInit);
			float TextPx = 0.0f;
			float HiddenShare = 0.0f;
			FVector HiddenPoint = FVector::ZeroVector;
			/** What all but a fifth of the letters reach. */
			float Contrast = -1.0f;
			float DimShare = 0.0f;
		};
	}

	bool FLabelView::Project(const FVector& World, FVector2f& OutPixel) const
	{
		const FVector Local = Rotation.UnrotateVector(World - Location); // X ahead, Y right, Z up
		if (Local.X < 1.0) return false;
		const double Focal = 0.5 * Size.X / FMath::Tan(FMath::DegreesToRadians(FMath::Clamp(FovDeg, 1.0f, 170.0f) * 0.5));
		OutPixel = FVector2f(
			static_cast<float>(0.5 * Size.X + Focal * Local.Y / Local.X),
			static_cast<float>(0.5 * Size.Y - Focal * Local.Z / Local.X));
		return true;
	}

	FBox2f FLabelView::ProjectBox(const FBox& LocalBox, const FTransform& ToWorld) const
	{
		FBox2f Out(ForceInit);
		if (!LocalBox.IsValid) return Out;
		// Points through the box, not just its corners, so a box that reaches behind the camera still counts.
		constexpr int32 Steps = 4;
		for (int32 i = 0; i < (Steps + 1) * (Steps + 1) * (Steps + 1); ++i)
		{
			const FVector T(i % (Steps + 1), (i / (Steps + 1)) % (Steps + 1), i / ((Steps + 1) * (Steps + 1)));
			FVector2f Pixel;
			if (Project(ToWorld.TransformPosition(LocalBox.Min + LocalBox.GetSize() * T / Steps), Pixel)) Out += Pixel;
		}
		return Out;
	}

	bool GetPlayerView(UWorld* World, FLabelView& OutView)
	{
		if (!IsValid(World) || !World->IsGameWorld()) return false;
		APlayerController* Player = World->GetFirstPlayerController();
		const ULocalPlayer* Local = Player ? Player->GetLocalPlayer() : nullptr;
		if (!Local || !Local->ViewportClient || !Local->ViewportClient->Viewport) return false;
		FViewport* Viewport = Local->ViewportClient->Viewport;
		if (Viewport->GetSizeXY().GetMin() <= 0) return false;

		Player->GetPlayerViewPoint(OutView.Location, OutView.Rotation);
		OutView.Size = Viewport->GetSizeXY();
		OutView.FovDeg = Player->PlayerCameraManager ? Player->PlayerCameraManager->GetFOVAngle() : 90.0f;
		// The real projection knows which of width and height the game keeps its field of view for.
		FSceneViewProjectionData Projection;
		if (Local->GetProjectionData(Viewport, Projection) && Projection.ProjectionMatrix.M[0][0] > 1.0e-3)
		{
			OutView.FovDeg = static_cast<float>(FMath::RadiansToDegrees(2.0 * FMath::Atan(1.0 / Projection.ProjectionMatrix.M[0][0])));
			OutView.Location = Projection.ViewOrigin;
		}
		return true;
	}

	FLabelView GetActorView(AActor& Actor)
	{
		FLabelView View;
		const UCameraComponent* Camera = Actor.FindComponentByClass<UCameraComponent>();
		View.Location = Camera ? Camera->GetComponentLocation() : Actor.GetActorLocation();
		View.Rotation = Camera ? Camera->GetComponentRotation() : Actor.GetActorRotation();
		if (Camera)
		{
			View.FovDeg = Camera->FieldOfView;
			// A camera that insists on its own shape is shown in that shape, so its field of view stays the horizontal one.
			if (Camera->bConstrainAspectRatio) View.Size.X = FMath::Clamp(FMath::RoundToInt(View.Size.Y * Camera->AspectRatio), 64, 7680);
		}
		return View;
	}

	TArray<FHudCoveredActor> FindActorsBehindHud(const TArray<AActor*>& Actors, const TArray<FHudPanel>& HudPanels, const FLabelView& View)
	{
		TArray<FHudCoveredActor> Out;
		const FBox2f Screen(FVector2f::ZeroVector, FVector2f(View.Size));
		for (const AActor* Actor : Actors)
		{
			if (!IsValid(Actor)) continue;
			FHudCoveredActor& A = Out.AddDefaulted_GetRef();
			A.ActorLabel = SceneLabelsInternal::LabelOf(Actor);
			// Only what the player sees: an editor icon or a trigger volume can be far bigger than the object.
			FBox Box(ForceInit);
			Actor->ForEachComponent<UPrimitiveComponent>(/*bIncludeFromChildActors=*/true, [&Box](const UPrimitiveComponent* Comp)
			{
				if (Comp->IsRegistered() && Comp->IsVisible() && !Comp->bHiddenInGame && !Comp->IsEditorOnly()) Box += Comp->Bounds.GetBox();
			});
			if (!Box.IsValid) Box = Actor->GetComponentsBoundingBox(/*bNonColliding=*/true);
			A.Rect = View.ProjectBox(Box, FTransform::Identity);
			if (!A.Rect.bIsValid || !SceneLabelsInternal::Touches(A.Rect, Screen)) continue;
			A.Rect = A.Rect.Overlap(Screen);
			A.bOnScreen = true;
			A.CoveredShare = HudCoverShare(HudPanels, A.Rect, &A.Panels);
		}
		Out.StableSort([](const FHudCoveredActor& A, const FHudCoveredActor& B) { return A.CoveredShare > B.CoveredShare; });
		return Out;
	}

	FSceneLabelReport RunSceneLabelOptics(
		UWorld* World,
		const TArray<FSceneLabelInput>& Labels,
		const FSceneLabelConfig& Config)
	{
		using namespace SceneLabelsInternal;
		FSceneLabelReport Report;
		auto Fail = [&Report](const TCHAR* Code, const FString& Why)
		{
			Report.bPassed = false;
			Report.FailureCode = Code;
			Report.FailureCodes = { Code };
			Report.SummaryLog = TEXT("[AgentDataOptics — SceneLabels] ") + Why;
			return Report;
		};
		if (!IsValid(World)) return Fail(TEXT("LABELS_INVALID_WORLD"), TEXT("No valid world."));
		if (Labels.IsEmpty()) return Fail(TEXT("LABELS_NONE_FOUND"), TEXT("No visible 3D text was found to check."));
		const bool bFromActor = Config.Camera.IsValid();
		FLabelView View;
		if (bFromActor)
		{
			View = GetActorView(*Config.Camera);
		}
		else if (!GetPlayerView(World, View))
		{
			return Fail(TEXT("LABELS_NO_VIEW"), TEXT("No local player's view. Start Play, or give a camera."));
		}
		View.Size = FIntPoint(FMath::Clamp(View.Size.X, 64, 7680), FMath::Clamp(View.Size.Y, 64, 4320));
		const int32 LabelCount = FMath::Min(Labels.Num(), MaxLabels);
		const bool bCanRender = !GUsingNullRHI && GDynamicRHI != nullptr && FApp::CanEverRender() && World->Scene != nullptr;

		Report.ViewSize = View.Size;
		Report.Labels.SetNum(LabelCount);
		for (int32 i = 0; i < LabelCount; ++i)
		{
			FSceneLabelResult& R = Report.Labels[i];
			R.ActorLabel = Labels[i].ActorLabel;
			R.ComponentName = Labels[i].Component.IsValid() ? Labels[i].Component->GetName() : FString();
			R.Text = Labels[i].Text;
		}

		const TWeakObjectPtr<UWorld> WeakWorld(World);
		FScopedPlayStepper Stepper;
		const int32 WantedSamples = FMath::Clamp(Config.SampleCount, 1, 60);
		const bool bStep = WantedSamples > 1 && Config.SampleSeconds > 0.0f && Stepper.Begin(World);
		const int32 Samples = bStep ? WantedSamples : 1;
		const float FrameSec = 1.0f / 30.0f;
		const int32 FramesBetween = bStep ? FMath::Max(1, FMath::RoundToInt(FMath::Min(Config.SampleSeconds, 60.0f) / (Samples - 1) / FrameSec)) : 0;

		// The picture kept for the report: the sample with the most labels in trouble.
		TArray<FColor> WorstPicture;
		TArray<FBox2f> WorstRects;
		int32 WorstTrouble = -1;
		const float To1080p = 1080.0f / View.Size.Y;
		const FBox2f Screen(FVector2f::ZeroVector, FVector2f(View.Size));
		{
			TUniquePtr<FLabelCamera> Camera;
			if (bCanRender) Camera = MakeUnique<FLabelCamera>(World, View.Size);

			for (int32 Sample = 0; Sample < Samples; ++Sample)
			{
				for (int32 f = 0; Sample > 0 && f < FramesBetween && Stepper.IsActive(); ++f) Stepper.StepFrame(FrameSec);
				if (!WeakWorld.IsValid() || (bStep && !Stepper.IsActive())) break;
				const FPostProcessSettings* PlayerLook = nullptr;
				float LookWeight = 0.0f;
				FMinimalViewInfo PlayerCamera;
				TArray<FHudPanel> HudPanels;
				const FIntPoint Size = View.Size;
				if (bFromActor)
				{
					AActor* From = Config.Camera.Get();
					if (!IsValid(From)) break;
					View = GetActorView(*From);
					if (UCameraComponent* Lens = From->FindComponentByClass<UCameraComponent>())
					{
						PlayerLook = &Lens->PostProcessSettings;
						LookWeight = Lens->PostProcessBlendWeight;
					}
				}
				else
				{
					if (!GetPlayerView(World, View)) break;
					if (const APlayerController* Player = World->GetFirstPlayerController(); Player && Player->PlayerCameraManager)
					{
						PlayerCamera = Player->PlayerCameraManager->GetCameraCacheView();
						PlayerLook = &PlayerCamera.PostProcessSettings;
						LookWeight = PlayerCamera.PostProcessBlendWeight;
					}
					if (Config.GetHudPanels) HudPanels = Config.GetHudPanels(Size);
				}
				View.Size = Size;
				++Report.SampleCount;

				TArray<FLabelMoment> Moments;
				Moments.SetNum(LabelCount);
				TArray<UPrimitiveComponent*> AllLabels;
				for (const FSceneLabelInput& L : Labels)
				{
					if (UPrimitiveComponent* Comp = L.Component.Get(); IsValid(Comp) && Comp->IsRegistered()) AllLabels.Add(Comp);
				}
				TArray<int32> OnScreen;
				for (int32 i = 0; i < LabelCount; ++i)
				{
					UPrimitiveComponent* Comp = Labels[i].Component.Get();
					if (!IsValid(Comp) || !Comp->IsRegistered() || !Comp->IsVisible() || Comp->bHiddenInGame || (Comp->GetOwner() && Comp->GetOwner()->IsHidden())) continue;
					FLabelMoment& M = Moments[i];
					// Where it is drawn: text leaves its alignment out of its bounds and component transform.
					const FBox LocalBox = Comp->CalcLocalBounds().GetBox();
					const FTransform Drawn(Comp->GetRenderMatrix());
					const FBox2f Whole = View.ProjectBox(LocalBox, Drawn);
					if (!Whole.bIsValid || !Touches(Whole, Screen)) continue;
					M.Rect = Whole.Overlap(Screen);
					if (M.Rect.GetArea() < 0.5f * Whole.GetArea()) continue; // sliding off the edge, which a player expects
					const FVector Center = Drawn.TransformPosition(LocalBox.GetCenter());
					FVector2f Low, High;
					if (!View.Project(Center, Low) || !View.Project(Center + Comp->GetUpVector() * Labels[i].TextHeightCm, High)) continue;
					M.TextPx = FVector2f::Distance(Low, High) * To1080p;
					M.bOnScreen = true;
					OnScreen.Add(i);
				}

				TArray<FLinearColor> With, Without, SceneDepth;
				const bool bPicture = Camera && !OnScreen.IsEmpty();
				if (bPicture)
				{
					Camera->Aim(View, PlayerLook, LookWeight);
					if (!Report.bPictureMeasured && Camera->TakeColor({}, With))
					{
						// The first picture asks for the shaders it needs, and shows stand-ins for any that aren't ready.
						WaitForShaders(30.0f);
					}
					Camera->Settle();
				}
				if (bPicture && Camera->TakeColor({}, With) && Camera->TakeColor(AllLabels, Without) && Camera->TakeDepth(AllLabels, SceneDepth))
				{
					Report.bPictureMeasured = true;
					// Labels that don't touch on screen share one picture of their letters.
					TArray<int32> Left = OnScreen;
					while (!Left.IsEmpty())
					{
						TArray<int32> Group;
						for (const int32 i : Left)
						{
							if (!Group.ContainsByPredicate([&](int32 g) { return Touches(Moments[g].Rect, Moments[i].Rect); })) Group.Add(i);
						}
						Left.RemoveAll([&Group](int32 i) { return Group.Contains(i); });

						TArray<UPrimitiveComponent*> Only;
						for (const int32 i : Group) Only.Add(Labels[i].Component.Get());
						TArray<FLinearColor> LabelDepth;
						if (!Camera->TakeDepthOfOnly(Only, LabelDepth)) continue;

						for (const int32 i : Group)
						{
							FLabelMoment& M = Moments[i];
							UPrimitiveComponent* Comp = Labels[i].Component.Get();
							const FVector Ahead = View.Rotation.Vector();
							const double CenterDepth = FVector::DotProduct(Comp->Bounds.Origin - View.Location, Ahead);
							const double FarDepth = CenterDepth + 2.0 * Comp->Bounds.SphereRadius + 10.0;
							const int32 X0 = FMath::Max(0, FMath::FloorToInt(M.Rect.Min.X)), X1 = FMath::Min(View.Size.X, FMath::CeilToInt(M.Rect.Max.X));
							const int32 Y0 = FMath::Max(0, FMath::FloorToInt(M.Rect.Min.Y)), Y1 = FMath::Min(View.Size.Y, FMath::CeilToInt(M.Rect.Max.Y));

							int32 Letters = 0;
							for (int32 y = Y0; y < Y1; ++y)
							{
								for (int32 x = X0; x < X1; ++x)
								{
									const float D = LabelDepth[y * View.Size.X + x].R;
									Letters += D > 0.0f && D < FarDepth ? 1 : 0;
								}
							}
							// See-through text writes no depth, so its whole box has to stand in for the letters.
							const bool bKnowsLetters = Letters > 0;
							int32 Total = 0, Hidden = 0;
							FVector2f HiddenSum = FVector2f::ZeroVector;
							TArray<float> Contrasts;
							// Cells about one letter wide and one line high, so that a few bright letters can't make up for the rest.
							const float LetterPx = M.TextPx / To1080p;
							const int32 CellW = FMath::Max(4, FMath::RoundToInt(0.6f * LetterPx)), CellH = FMath::Max(6, FMath::RoundToInt(LetterPx));
							TMap<int32, TArray<float>> Cells;
							for (int32 y = Y0; y < Y1; ++y)
							{
								for (int32 x = X0; x < X1; ++x)
								{
									const int32 P = y * View.Size.X + x;
									const float D = bKnowsLetters ? LabelDepth[P].R : static_cast<float>(CenterDepth);
									if (!(D > 0.0f && D < FarDepth)) continue;
									++Total;
									const float Slack = FMath::Max(2.0f, 0.005f * D) + (bKnowsLetters ? 0.0f : static_cast<float>(Comp->Bounds.SphereRadius));
									if (SceneDepth[P].R > 0.0f && SceneDepth[P].R < D - Slack)
									{
										++Hidden;
										HiddenSum += FVector2f(x, y);
									}
									else
									{
										const float C = Contrast(With[P], Without[P]);
										Contrasts.Add(C);
										if (bKnowsLetters) Cells.FindOrAdd((y - Y0) / CellH * 10000 + (x - X0) / CellW).Add(C);
									}
								}
							}
							if (Total == 0) continue;
							M.HiddenShare = static_cast<float>(Hidden) / Total;
							if (Hidden > 0)
							{
								// Towards the middle of the hidden part, to ask what is in the way.
								const FVector2f Mid = HiddenSum / Hidden;
								const double Focal = 0.5 * View.Size.X / FMath::Tan(FMath::DegreesToRadians(View.FovDeg * 0.5));
								M.HiddenPoint = View.Location + View.Rotation.RotateVector(FVector(1.0, (Mid.X - 0.5 * View.Size.X) / Focal, (0.5 * View.Size.Y - Mid.Y) / Focal)) * CenterDepth;
							}
							if (!Labels[i].bMeasureContrast) continue;
							if (!Labels[i].TextBoxes.IsEmpty())
							{
								// Letters on a panel: the brightest and darkest parts of each text's box are the letters and what they are on.
								for (const FBox& TextBox : Labels[i].TextBoxes)
								{
									const FBox2f Whole = View.ProjectBox(TextBox, FTransform(Comp->GetRenderMatrix()));
									if (!Whole.bIsValid || !Touches(Whole, Screen)) continue;
									const FBox2f Box = Whole.Overlap(Screen);
									TArray<float> Lums;
									for (int32 y = FMath::CeilToInt(Box.Min.Y); y < FMath::FloorToInt(Box.Max.Y); ++y)
									{
										for (int32 x = FMath::CeilToInt(Box.Min.X); x < FMath::FloorToInt(Box.Max.X); ++x)
										{
											const int32 P = y * View.Size.X + x;
											const bool bBehind = SceneDepth[P].R > 0.0f && SceneDepth[P].R < CenterDepth - Comp->Bounds.SphereRadius - 2.0;
											if (!bBehind) Lums.Add(Luminance(With[P]));
										}
									}
									if (Lums.Num() < 30) continue;
									Lums.Sort();
									const int32 Edge = Lums.Num() * 3 / 100;
									const float TextContrast = (Lums[Lums.Num() - 1 - Edge] + 0.05f) / (Lums[Edge] + 0.05f);
									M.Contrast = M.Contrast < 0.0f ? TextContrast : FMath::Min(M.Contrast, TextContrast);
								}
							}
							else if (bKnowsLetters)
							{
								struct FCell { float Contrast; int32 Pixels; };
								TArray<FCell> Judged;
								int32 Pixels = 0, DimPixels = 0;
								for (TPair<int32, TArray<float>>& Pair : Cells)
								{
									TArray<float>& C = Pair.Value;
									if (C.Num() < 4) continue;
									C.Sort(); // letter edges blend into the background, so read near the strong end
									const float Value = C[FMath::Min(C.Num() - 1, C.Num() * 3 / 4)];
									Judged.Add({ Value, C.Num() });
									Pixels += C.Num();
									DimPixels += Value < Config.MinContrast ? C.Num() : 0;
								}
								Judged.Sort([](const FCell& A, const FCell& B) { return A.Contrast < B.Contrast; });
								int32 Seen = 0;
								for (const FCell& Cell : Judged)
								{
									M.Contrast = Cell.Contrast;
									Seen += Cell.Pixels;
									if (Seen > 0.2f * Pixels) break;
								}
								M.DimShare = Pixels > 0 ? static_cast<float>(DimPixels) / Pixels : 0.0f;
							}
							else if (Contrasts.Num() >= 8)
							{
								// Most of the box is background, so look at the strongest few.
								Contrasts.Sort();
								M.Contrast = Contrasts[FMath::Min(Contrasts.Num() - 1, static_cast<int32>(Contrasts.Num() * 0.97f))];
							}
						}
					}
				}

				int32 Trouble = 0;
				for (const int32 i : OnScreen)
				{
					const FLabelMoment& M = Moments[i];
					FSceneLabelResult& R = Report.Labels[i];
					R.SmallestTextPxAt1080p = R.OnScreenSamples == 0 ? M.TextPx : FMath::Min(R.SmallestTextPxAt1080p, M.TextPx);
					++R.OnScreenSamples;
					bool bTrouble = M.TextPx < Config.MinTextPxAt1080p;
					if (M.Contrast >= 0.0f)
					{
						R.LowestContrast = R.bContrastMeasured ? FMath::Min(R.LowestContrast, M.Contrast) : M.Contrast;
						R.bContrastMeasured = true;
						R.MostDimShare = FMath::Max(R.MostDimShare, M.DimShare);
						bTrouble |= M.Contrast < Config.MinContrast;
					}
					if (M.HiddenShare > Config.MaxHiddenShare)
					{
						bTrouble = true;
						R.HiddenSampleShare += 1.0f; // a count until the end
					}
					if (M.HiddenShare > R.MostHiddenShare)
					{
						R.MostHiddenShare = M.HiddenShare;
						FHitResult Hit;
						FCollisionQueryParams Query(SCENE_QUERY_STAT(ADOSceneLabel), /*bTraceComplex=*/true, Labels[i].Component->GetOwner());
						if (World->LineTraceSingleByChannel(Hit, View.Location, M.HiddenPoint, ECC_Visibility, Query)) R.HiddenBy = LabelOf(Hit.GetActor());
					}
					for (const int32 j : OnScreen)
					{
						if (j == i || !Touches(M.Rect, Moments[j].Rect)) continue;
						const float Share = M.Rect.Overlap(Moments[j].Rect).GetArea() / FMath::Max(1.0f, FMath::Min(M.Rect.GetArea(), Moments[j].Rect.GetArea()));
						bTrouble |= Share > Config.MaxOverlapShare;
						if (Share > R.MostOverlapShare)
						{
							R.MostOverlapShare = Share;
							R.OverlapsWith = Report.Labels[j].ActorLabel;
						}
					}
					TArray<FString> Panels;
					const float HudShare = HudCoverShare(HudPanels, M.Rect, &Panels);
					bTrouble |= HudShare > Config.MaxHudCoveredShare;
					if (HudShare > R.MostHudCoveredShare)
					{
						R.MostHudCoveredShare = HudShare;
						R.HudPanel = Panels.IsEmpty() ? FString() : Panels[0];
					}
					Trouble += bTrouble ? 1 : 0;
				}
				if (Trouble > WorstTrouble && With.Num() == View.Size.X * View.Size.Y && !Config.OptionalPngPath.IsEmpty())
				{
					WorstTrouble = Trouble;
					WorstPicture.SetNumUninitialized(With.Num());
					for (int32 p = 0; p < With.Num(); ++p)
					{
						WorstPicture[p] = With[p].ToFColor(/*bSRGB=*/true);
						WorstPicture[p].A = 255;
					}
					WorstRects.Init(FBox2f(ForceInit), LabelCount);
					for (const int32 i : OnScreen) WorstRects[i] = Moments[i].Rect;
				}
			}
		}

		FUiLayoutReport Marked; // for the picture and its key
		TArray<FString> Lines;
		int32 Judged = 0;
		for (int32 i = 0; i < LabelCount; ++i)
		{
			FSceneLabelResult& R = Report.Labels[i];
			if (R.OnScreenSamples == 0) continue;
			++Judged;
			if (!Labels[i].bMeasureContrast) Lines.Add(FString::Printf(TEXT("Not measured: %s is on a curved panel, so look at the contrast of its text yourself."), *R.ActorLabel));
			R.HiddenSampleShare /= R.OnScreenSamples;
			auto Add = [&](const TCHAR* Code, const FString& Message, float Measured, float Limit)
			{
				R.FailureCodes.Add(Code);
				Report.FailureCodes.AddUnique(Code);
				Lines.Add(FString::Printf(TEXT("%s: %s %s"), Code, *R.ActorLabel, *Message));
				FUiLayoutFinding F;
				F.Code = Code;
				F.Severity = EUiFindingSeverity::Problem;
				F.WidgetName = R.ActorLabel;
				F.Message = Message;
				F.Measured = Measured;
				F.Limit = Limit;
				if (WorstRects.IsValidIndex(i)) F.Rect = WorstRects[i];
				Marked.Findings.Add(MoveTemp(F));
			};
			if (R.SmallestTextPxAt1080p < Config.MinTextPxAt1080p)
			{
				Add(TEXT("LABEL_TOO_SMALL"), FString::Printf(TEXT("has letters %.0f px high at 1080p; %.0f is the least that reads comfortably."), R.SmallestTextPxAt1080p, Config.MinTextPxAt1080p),
					R.SmallestTextPxAt1080p, Config.MinTextPxAt1080p);
			}
			if (R.bContrastMeasured && R.LowestContrast < Config.MinContrast)
			{
				Add(TEXT("LABEL_LOW_CONTRAST"), R.MostDimShare > 0.0f && R.MostDimShare < 0.9f
					? FString::Printf(TEXT("has up to %.0f%% of its letters too close to what is behind them, at a contrast of %.1f to 1 or less; aim for %.1f."), R.MostDimShare * 100.0f, R.LowestContrast, Config.MinContrast)
					: FString::Printf(TEXT("has a contrast of only %.1f to 1 with what is behind it; aim for %.1f."), R.LowestContrast, Config.MinContrast),
					R.LowestContrast, Config.MinContrast);
			}
			if (R.MostHiddenShare > Config.MaxHiddenShare)
			{
				Add(TEXT("LABEL_HIDDEN_BY_OBJECT"), FString::Printf(TEXT("is up to %.0f%% hidden%s, and too hidden to read in %.0f%% of the samples."), R.MostHiddenShare * 100.0f,
					R.HiddenBy.IsEmpty() ? TEXT("") : *FString::Printf(TEXT(" by %s"), *R.HiddenBy), R.HiddenSampleShare * 100.0f),
					R.MostHiddenShare, Config.MaxHiddenShare);
			}
			if (R.MostOverlapShare > Config.MaxOverlapShare)
			{
				Add(TEXT("LABELS_OVERLAP"), FString::Printf(TEXT("overlaps %s by up to %.0f%%."), *R.OverlapsWith, R.MostOverlapShare * 100.0f), R.MostOverlapShare, Config.MaxOverlapShare);
			}
			if (R.MostHudCoveredShare > Config.MaxHudCoveredShare)
			{
				Add(TEXT("LABEL_BEHIND_HUD"), FString::Printf(TEXT("is up to %.0f%% behind the HUD's %s."), R.MostHudCoveredShare * 100.0f, *R.HudPanel), R.MostHudCoveredShare, Config.MaxHudCoveredShare);
			}
		}
		if (Stepper.GetStats().bStoppedEarly) Report.FailureCodes.Insert(TEXT("PLAY_STOPPED_EARLY"), 0);
		if (Judged == 0) Report.FailureCodes.Add(TEXT("LABELS_NONE_ON_SCREEN"));
		else if (!Report.bPictureMeasured) Report.FailureCodes.Add(TEXT("LABELS_REQUIRES_HARDWARE_RHI"));
		Report.bPassed = Report.FailureCodes.IsEmpty();
		Report.FailureCode = Report.bPassed ? TEXT("NONE") : Report.FailureCodes[0];

		if (!WorstPicture.IsEmpty())
		{
			int32 PictureH = View.Size.Y;
			DrawUiLayoutFindings(WorstPicture, View.Size.X, PictureH, Marked);
			const FString FullPath = FPaths::ConvertRelativePathToFull(Config.OptionalPngPath);
			IFileManager::Get().MakeDirectory(*FPaths::GetPath(FullPath), /*Tree=*/true);
			if (SaveColorBufferToPng(FullPath, View.Size.X, PictureH, WorstPicture)) Report.PngPath = FullPath;
		}
		Report.Labels.StableSort([](const FSceneLabelResult& A, const FSceneLabelResult& B) { return A.FailureCodes.Num() > B.FailureCodes.Num(); });

		Report.SummaryLog = FString::Printf(TEXT("[AgentDataOptics — SceneLabels] %s (%s) | %d of %d labels on screen, %d samples, %dx%d"),
			Report.bPassed ? TEXT("PASS") : TEXT("FAIL"), *Report.FailureCode, Judged, LabelCount, Report.SampleCount, View.Size.X, View.Size.Y);
		if (Labels.Num() > MaxLabels) Report.SummaryLog += FString::Printf(TEXT(" | only the first %d of %d labels were checked"), MaxLabels, Labels.Num());
		if (!Report.bPictureMeasured && Judged > 0) Report.SummaryLog += TEXT(" | contrast and hidden parts need a graphics card and were not measured");
		for (const FString& Line : Lines) Report.SummaryLog += TEXT("\n  ") + Line;
		return Report;
	}
}

#endif // ADO_WITH_SCENE_LABELS && ADO_WITH_UMG_HUD
