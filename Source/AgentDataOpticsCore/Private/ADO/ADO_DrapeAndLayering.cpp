// Copyright 2026 Solarian Industries LLC. All Rights Reserved.

#include "ADO/ADO_DrapeAndLayering.h"

#if ADO_WITH_DRAPE_AND_LAYERING

#include "ADO/ADO_OpticsShared.h"
#include "ADO/ADO_PngStrip.h"
#include "ADO/ADO_RhiGuards.h"
#include "ADO/ADO_Types.h"

#include "Animation/AnimInstance.h"
#include "Animation/AnimSequenceBase.h"
#include "Animation/AnimSingleNodeInstance.h"
#include "AnimationRuntime.h"
#include "ClothingSystemRuntimeTypes.h"
#include "Components/PrimitiveComponent.h"
#include "Components/SkeletalMeshComponent.h"
#include "Components/SkinnedMeshComponent.h"
#include "Dom/JsonObject.h"
#include "Engine/SkeletalMesh.h"
#include "Engine/SkinnedAsset.h"
#include "Engine/World.h"
#include "GameFramework/Actor.h"
#include "HAL/FileManager.h"
#include "Misc/Paths.h"
#include "Misc/ScopeExit.h"
#include "RenderingThread.h"
#include "Serialization/JsonSerializer.h"
#include "Serialization/JsonWriter.h"
#include "UObject/UnrealType.h"

namespace ADO_NS
{
	namespace DrapeAndLayeringInternal
	{
		static float EvaluateSortedPercentile(TArray<float>& Values, float Percentile01)
		{
			if (Values.Num() == 0)
			{
				return 0.0f;
			}
			Values.Sort();
			const float ClampedP = FMath::Clamp(Percentile01, 0.0f, 1.0f);
			const float ExactIdx = ClampedP * static_cast<float>(Values.Num() - 1);
			const int32 Lo = FMath::Clamp(FMath::FloorToInt(ExactIdx), 0, Values.Num() - 1);
			const int32 Hi = FMath::Clamp(Lo + 1, 0, Values.Num() - 1);
			return FMath::Lerp(Values[Lo], Values[Hi], ExactIdx - static_cast<float>(Lo));
		}

		static void CallZeroArgVoidMethod(UObject* Obj, const TCHAR* FnName)
		{
			if (!IsValid(Obj) || !Obj->GetClass()) return;
			if (UFunction* Fn = Obj->GetClass()->FindFunctionByName(FnName); Fn && Fn->NumParms == 0)
			{
				Obj->ProcessEvent(Fn, nullptr);
			}
		}

		struct FDrapeCrossSectionVizData
		{
			FVector WorldOrigin = FVector::ZeroVector;
			FVector LeftAxis = FVector(1.0, 0.0, 0.0);
			FVector FwdAxis = FVector(0.0, 1.0, 0.0);
			FVector UpAxis = FVector(0.0, 0.0, 1.0);
			double BodyMinElev = 0.0;
			double BodyMaxElev = 170.0;
			double BustSliceElev = 122.0;
			double LipOrCinchSliceElev = 104.0;
			double MidThighSliceElev = 66.0;
			double HalfSpanLatCm = 24.0;
			double HalfSpanFwdCm = 24.0;
			bool bHasBustSlice = false;
			bool bHasCinchBelt = false;
			double BustChordLeftLat = 8.0;
			double BustChordLeftFwd = 12.0;
			double BustChordRightLat = -8.0;
			double BustChordRightFwd = 12.0;
			double ThighChordLeftLat = 10.0;
			double ThighChordLeftFwd = 10.0;
			double ThighChordRightLat = -10.0;
			double ThighChordRightFwd = 10.0;
		};

		static bool ComposeDrapeStripPng(
			const FString& OutputPngPath,
			const FAovFrame& Aov,
			const FActualGpuMeshReadbackData& BodyGeom,
			const FActualGpuMeshReadbackData& GarmentGeom,
			const FActualGpuMeshReadbackData* OptionalBeltGeom,
			const FDrapeCrossSectionVizData& Viz,
			const FDrapeAndLayeringReport& Report)
		{
			const int32 PanelRes = FMath::Clamp(Aov.Width > 0 ? Aov.Width : 384, 128, 1024);
			const int32 HeaderH = 34;
			const int32 FooterH = 68;
			const int32 CanvasW = PanelRes * 4;
			const int32 CanvasH = HeaderH + PanelRes + FooterH;
			TArray<FColor> Canvas;
			Canvas.Init(FColor(18, 21, 26, 255), CanvasW * CanvasH);

			for (int32 Hy = 0; Hy < HeaderH; ++Hy)
			{
				for (int32 Hx = 0; Hx < CanvasW; ++Hx)
				{
					Canvas[Hy * CanvasW + Hx] = FColor(28, 31, 38, 255);
				}
			}

			const FRotationMatrix CamBasis(Aov.CamRot);
			const FVector CamFwd = CamBasis.GetScaledAxis(EAxis::X);
			const FVector CamRight = CamBasis.GetScaledAxis(EAxis::Y);
			const FVector CamUp = CamBasis.GetScaledAxis(EAxis::Z);

			const bool bHasAov = (Aov.Width == PanelRes && Aov.Height == PanelRes &&
				Aov.DepthPixels.Num() == PanelRes * PanelRes && Aov.NormalPixels.Num() == PanelRes * PanelRes);

			for (int32 Py = 0; Py < PanelRes; ++Py)
			{
				for (int32 Px = 0; Px < PanelRes; ++Px)
				{
					FColor LitCol(24, 27, 34, 255);
					FColor ClayCol(24, 27, 34, 255);
					if (bHasAov)
					{
						const int32 SrcIdx = Py * PanelRes + Px;
						const float DepthCm = Aov.DepthPixels[SrcIdx].R;
						if (FMath::IsFinite(DepthCm) && DepthCm > 0.5f && DepthCm < 1600.0f)
						{
							FVector WN(Aov.NormalPixels[SrcIdx].R, Aov.NormalPixels[SrcIdx].G, Aov.NormalPixels[SrcIdx].B);
							if (!WN.Normalize()) WN = -CamFwd;
							ClayCol = ShadeClayNormal(WN, CamFwd, CamRight, CamUp);
							if (Aov.HdrColorPixels.Num() == PanelRes * PanelRes)
							{
								LitCol = TonemapAcesToSrgb(Aov.HdrColorPixels[SrcIdx]);
								// Lift unlit dark shadow side slightly so dark fabric silhouettes remain legible in diagnostic strips
								LitCol.R = static_cast<uint8>(FMath::Max<int32>(LitCol.R, (ClayCol.R * 28) / 100));
								LitCol.G = static_cast<uint8>(FMath::Max<int32>(LitCol.G, (ClayCol.G * 28) / 100));
								LitCol.B = static_cast<uint8>(FMath::Max<int32>(LitCol.B, (ClayCol.B * 28) / 100));
							}
							else if (Aov.BaseColorPixels.Num() == PanelRes * PanelRes)
							{
								const FLinearColor& BC = Aov.BaseColorPixels[SrcIdx];
								const float ClayLum = FMath::Max(static_cast<float>(ClayCol.G) / 215.0f, 0.25f);
								LitCol = FColor(
									LinearToSrgbByte(BC.R * ClayLum),
									LinearToSrgbByte(BC.G * ClayLum),
									LinearToSrgbByte(BC.B * ClayLum),
									255);
							}
							else
							{
								LitCol = ClayCol;
							}
						}
					}
					Canvas[(HeaderH + Py) * CanvasW + Px] = LitCol;
					Canvas[(HeaderH + Py) * CanvasW + (PanelRes + Px)] = ClayCol;
				}
			}

			// Panel 3: 3-tier horizontal cross-sections (Bust Bridge / Drape-Lip or Cinch / Mid-Thigh Curtain)
			// Auto-scale each horizontal slice from its own local vertex footprint (not full outstretched body/limb span!)
			// so torso cross-sections fill ~75% of each tile clearly.
			const int32 P3X0 = PanelRes * 2;
			const int32 SubH = PanelRes / 3;
			const double MaxPlanarSpan = FMath::Max(FMath::Max(Viz.HalfSpanLatCm, Viz.HalfSpanFwdCm) * 1.30, 14.0);

			auto PlotHorizontalSlice = [&](int32 SubIdx, double CenterElevCm, double HalfSlabCm, const FString& Label, bool bDrawBustChord, bool bDrawThighChord)
			{
				const int32 SubTopY = HeaderH + SubIdx * SubH;
				const int32 CX = P3X0 + PanelRes / 2;
				const int32 CY = SubTopY + SubH / 2 + 7;
				DrawRectOutline(Canvas, CanvasW, CanvasH, P3X0 + 4, SubTopY + 3, P3X0 + PanelRes - 5, SubTopY + SubH - 3, FColor(44, 50, 62, 255), 1);
				DrawLineSegment(Canvas, CanvasW, CanvasH, P3X0 + 12, CY, P3X0 + PanelRes - 12, CY, FColor(36, 42, 52, 255), 1);
				DrawLineSegment(Canvas, CanvasW, CanvasH, CX, SubTopY + 16, CX, SubTopY + SubH - 6, FColor(36, 42, 52, 255), 1);

				double LocalSliceMaxCm = 11.0;
				auto MeasureSliceSpan = [&](const FActualGpuMeshReadbackData& Geom)
				{
					for (int32 v = 0; v < Geom.WorldPositions.Num(); ++v)
					{
						if (Geom.ValidSectionVertexMask.IsValidIndex(v) && !Geom.ValidSectionVertexMask[v]) continue;
						const FVector Rel = Geom.WorldPositions[v] - Viz.WorldOrigin;
						if (!FMath::IsFinite(Rel.X) || !FMath::IsFinite(Rel.Y) || !FMath::IsFinite(Rel.Z)) continue;
						if (FMath::Abs(FVector::DotProduct(Rel, Viz.UpAxis) - CenterElevCm) > HalfSlabCm) continue;
						LocalSliceMaxCm = FMath::Max(LocalSliceMaxCm, FMath::Abs(FVector::DotProduct(Rel, Viz.LeftAxis)));
						LocalSliceMaxCm = FMath::Max(LocalSliceMaxCm, FMath::Abs(FVector::DotProduct(Rel, Viz.FwdAxis)));
					}
				};
				MeasureSliceSpan(BodyGeom);
				MeasureSliceSpan(GarmentGeom);
				if (OptionalBeltGeom) MeasureSliceSpan(*OptionalBeltGeom);
				const double LocalSliceScale = static_cast<double>(FMath::Min(PanelRes - 28, SubH - 26)) / (2.0 * FMath::Clamp(LocalSliceMaxCm * 1.18, 12.0, MaxPlanarSpan));

				auto MapLatFwdToPx = [&](double LatCm, double FwdCm, int32& OutX, int32& OutY)
				{
					OutX = FMath::Clamp(CX + FMath::RoundToInt(LatCm * LocalSliceScale), P3X0 + 6, P3X0 + PanelRes - 7);
					OutY = FMath::Clamp(CY + FMath::RoundToInt(FwdCm * LocalSliceScale), SubTopY + 15, SubTopY + SubH - 5);
				};

				auto StampDot = [&](int32 X, int32 Y, const FColor& Col, int32 Rad)
				{
					for (int32 dy = -Rad; dy <= Rad; ++dy)
					{
						const int32 YY = Y + dy;
						if (YY < SubTopY + 4 || YY >= SubTopY + SubH - 3) continue;
						for (int32 dx = -Rad; dx <= Rad; ++dx)
						{
							const int32 XX = X + dx;
							if (XX >= P3X0 + 5 && XX < P3X0 + PanelRes - 5)
							{
								Canvas[YY * CanvasW + XX] = Col;
							}
						}
					}
				};

				auto PlotGeomSlice = [&](const FActualGpuMeshReadbackData& Geom, const FColor& Col, int32 DotRad)
				{
					for (int32 v = 0; v < Geom.WorldPositions.Num(); ++v)
					{
						if (Geom.ValidSectionVertexMask.IsValidIndex(v) && !Geom.ValidSectionVertexMask[v]) continue;
						const FVector Rel = Geom.WorldPositions[v] - Viz.WorldOrigin;
						if (!FMath::IsFinite(Rel.X) || !FMath::IsFinite(Rel.Y) || !FMath::IsFinite(Rel.Z)) continue;
						const double Elev = FVector::DotProduct(Rel, Viz.UpAxis);
						if (FMath::Abs(Elev - CenterElevCm) > HalfSlabCm) continue;
						int32 PX = 0, PY = 0;
						MapLatFwdToPx(FVector::DotProduct(Rel, Viz.LeftAxis), FVector::DotProduct(Rel, Viz.FwdAxis), PX, PY);
						StampDot(PX, PY, Col, DotRad);
					}
				};

				PlotGeomSlice(BodyGeom, FColor(208, 150, 118, 255), 1);
				if (bDrawBustChord && Viz.bHasBustSlice)
				{
					int32 X0 = 0, Y0 = 0, X1 = 0, Y1 = 0;
					MapLatFwdToPx(Viz.BustChordRightLat, Viz.BustChordRightFwd, X0, Y0);
					MapLatFwdToPx(Viz.BustChordLeftLat, Viz.BustChordLeftFwd, X1, Y1);
					DrawLineSegment(Canvas, CanvasW, CanvasH, X0, Y0, X1, Y1, FColor(255, 215, 80, 255), 1);
				}
				if (bDrawThighChord)
				{
					int32 X0 = 0, Y0 = 0, X1 = 0, Y1 = 0;
					MapLatFwdToPx(Viz.ThighChordRightLat, Viz.ThighChordRightFwd, X0, Y0);
					MapLatFwdToPx(Viz.ThighChordLeftLat, Viz.ThighChordLeftFwd, X1, Y1);
					DrawLineSegment(Canvas, CanvasW, CanvasH, X0, Y0, X1, Y1, FColor(255, 215, 80, 255), 1);
				}
				PlotGeomSlice(GarmentGeom, FColor(72, 224, 248, 255), 1);
				if (OptionalBeltGeom)
				{
					PlotGeomSlice(*OptionalBeltGeom, FColor(255, 168, 48, 255), 2);
				}
				DrawBitmapText(Canvas, CanvasW, CanvasH, Label, P3X0 + 10, SubTopY + 6, FColor(225, 232, 242, 255), 1);
			};

			PlotHorizontalSlice(0, Viz.BustSliceElev, 2.2,
				FString::Printf(TEXT("BRIDGE %.2f BOW %.1fMM"), Report.SternumBridgeSpanRatio, Report.SternumBridgeOutwardBowMm),
				true, false);
			PlotHorizontalSlice(1, Viz.LipOrCinchSliceElev, 2.4,
				Viz.bHasCinchBelt
					? FString::Printf(TEXT("CINCH P90 %.1fMM"), Report.CinchHorizonGapP90Mm)
					: FString::Printf(TEXT("DRAPE LIP %.1fDEG"), Report.UnderbustLipDepartureDeg),
				false, false);
			PlotHorizontalSlice(2, Viz.MidThighSliceElev, 2.8,
				FString::Printf(TEXT("THIGH %.1fMM FLUTE %.2f"), Report.InterThighInwardConcavityMm, Report.GoreFluteConvexityScore),
				false, true);

			// Panel 4: Mid-sagittal cutaway
			const int32 P4X0 = PanelRes * 3;
			const double ElevSpan = FMath::Max(Viz.BodyMaxElev - Viz.BodyMinElev, 30.0);
			const double SagMarginTop = 14.0;
			const double SagAvailH = FMath::Max(static_cast<double>(PanelRes) - SagMarginTop - 16.0, 64.0);
			const double SagPxPerCm = FMath::Min(SagAvailH / ElevSpan, static_cast<double>(PanelRes - 36) / (2.4 * MaxPlanarSpan));
			const int32 SagCX = P4X0 + PanelRes / 2;

			auto MapFwdElevToP4 = [&](double FwdCm, double ElevCm, int32& OutX, int32& OutY)
			{
				OutX = FMath::Clamp(SagCX + FMath::RoundToInt(FwdCm * SagPxPerCm), P4X0 + 8, P4X0 + PanelRes - 9);
				const double NormUp = (ElevCm - Viz.BodyMinElev) / ElevSpan;
				OutY = FMath::Clamp(HeaderH + static_cast<int32>(SagMarginTop + (1.0 - NormUp) * (ElevSpan * SagPxPerCm)), HeaderH + 8, HeaderH + PanelRes - 8);
			};

			auto PlotSagittalBand = [&](const FActualGpuMeshReadbackData& Geom, double MaxAbsLatCm, const FColor& Col, int32 Rad)
			{
				for (int32 v = 0; v < Geom.WorldPositions.Num(); ++v)
				{
					if (Geom.ValidSectionVertexMask.IsValidIndex(v) && !Geom.ValidSectionVertexMask[v]) continue;
					const FVector Rel = Geom.WorldPositions[v] - Viz.WorldOrigin;
					if (!FMath::IsFinite(Rel.X) || !FMath::IsFinite(Rel.Y) || !FMath::IsFinite(Rel.Z)) continue;
					if (FMath::Abs(FVector::DotProduct(Rel, Viz.LeftAxis)) > MaxAbsLatCm) continue;
					int32 PX = 0, PY = 0;
					MapFwdElevToP4(FVector::DotProduct(Rel, Viz.FwdAxis), FVector::DotProduct(Rel, Viz.UpAxis), PX, PY);
					for (int32 dy = -Rad; dy <= Rad; ++dy)
					{
						const int32 YY = PY + dy;
						if (YY < HeaderH + 6 || YY >= HeaderH + PanelRes - 4) continue;
						for (int32 dx = -Rad; dx <= Rad; ++dx)
						{
							const int32 XX = PX + dx;
							if (XX >= P4X0 + 5 && XX < P4X0 + PanelRes - 5)
							{
								Canvas[YY * CanvasW + XX] = Col;
							}
						}
					}
				}
			};

			PlotSagittalBand(BodyGeom, FMath::Max(Viz.HalfSpanLatCm * 0.55, 9.5), FColor(125, 92, 74, 255), 1);
			PlotSagittalBand(BodyGeom, 3.2, FColor(220, 162, 128, 255), 1);
			PlotSagittalBand(GarmentGeom, 3.5, FColor(72, 224, 248, 255), 2);
			if (OptionalBeltGeom)
			{
				PlotSagittalBand(*OptionalBeltGeom, FMath::Max(Viz.HalfSpanLatCm * 0.65, 11.0), FColor(255, 168, 48, 255), 2);
			}

			int32 DummyX = 0, BustY = 0, LipY = 0, ThighY = 0;
			MapFwdElevToP4(0.0, Viz.BustSliceElev, DummyX, BustY);
			MapFwdElevToP4(0.0, Viz.LipOrCinchSliceElev, DummyX, LipY);
			MapFwdElevToP4(0.0, Viz.MidThighSliceElev, DummyX, ThighY);
			DrawLineSegment(Canvas, CanvasW, CanvasH, P4X0 + 10, BustY, P4X0 + PanelRes - 10, BustY, FColor(255, 215, 80, 255), 1);
			DrawLineSegment(Canvas, CanvasW, CanvasH, P4X0 + 10, LipY, P4X0 + PanelRes - 10, LipY, FColor(255, 140, 64, 255), 1);
			DrawLineSegment(Canvas, CanvasW, CanvasH, P4X0 + 10, ThighY, P4X0 + PanelRes - 10, ThighY, FColor(120, 220, 140, 255), 1);

			const int32 HdrScale = (PanelRes >= 280) ? 2 : 1;
			for (int32 p = 0; p < 4; ++p)
			{
				DrawRectOutline(Canvas, CanvasW, CanvasH, p * PanelRes, HeaderH, (p + 1) * PanelRes - 1, HeaderH + PanelRes - 1, FColor(58, 66, 82, 255), 2);
			}
			DrawBitmapText(Canvas, CanvasW, CanvasH, TEXT("1: LIT DRAPE"), 10, 10, FColor(240, 244, 250, 255), HdrScale);
			DrawBitmapText(Canvas, CanvasW, CanvasH, TEXT("2: UNLIT CLAY"), PanelRes + 10, 10, FColor(240, 244, 250, 255), HdrScale);
			DrawBitmapText(Canvas, CanvasW, CanvasH, TEXT("3: POLAR SLICES"), PanelRes * 2 + 10, 10, FColor(255, 215, 130, 255), HdrScale);
			DrawBitmapText(Canvas, CanvasW, CanvasH, TEXT("4: SAGITTAL LIP"), PanelRes * 3 + 10, 10, FColor(120, 235, 255, 255), HdrScale);

			const FColor StatusCol = Report.bPassed ? FColor(84, 232, 136, 255) : FColor(255, 96, 96, 255);
			const FString Line1 = FString::Printf(
				TEXT("DRAPE %s (%s) RHI=%s BRIDGE=%.2f BOW=%.1fMM LIP=%.1fDEG THIGH=%.1fMM FLUTE=%.2f"),
				Report.bPassed ? TEXT("PASS") : TEXT("FAIL"),
				Report.FailureCode.IsEmpty() ? TEXT("NONE") : *Report.FailureCode,
				Report.bUsedHardwareRhi ? TEXT("GPU") : TEXT("CPU"),
				Report.SternumBridgeSpanRatio,
				Report.SternumBridgeOutwardBowMm,
				Report.UnderbustLipDepartureDeg,
				Report.InterThighInwardConcavityMm,
				Report.GoreFluteConvexityScore);
			const FString Line2 = FString::Printf(
				TEXT("SWAY=%.1f->%.1fMM(%.2f) CINCH_P90=%.1fMM CINCH_POKE=%d BODY_POKE=%d"),
				Report.BreastLateralSwayExcursionMm,
				Report.BodiceLateralDragMm,
				Report.BodiceLateralDragRatio,
				Report.CinchHorizonGapP90Mm,
				Report.CinchInnerPokeVertexCount,
				Report.BodyPokeThroughVertexCount);
			const int32 Scale1 = (Line1.Len() * 12 + 28 <= CanvasW) ? 2 : 1;
			const int32 Scale2 = (Line2.Len() * 12 + 28 <= CanvasW) ? 2 : 1;
			DrawBitmapText(Canvas, CanvasW, CanvasH, Line1, 14, HeaderH + PanelRes + 12, StatusCol, Scale1);
			DrawBitmapText(Canvas, CanvasW, CanvasH, Line2, 14, HeaderH + PanelRes + 38, FColor(210, 218, 230, 255), Scale2);

			return SaveColorBufferToPng(OutputPngPath, CanvasW, CanvasH, Canvas);
		}
	}

	FDrapeAndLayeringReport RunDrapeAndLayeringDataOptics(
		UPrimitiveComponent* BodyComponent,
		UPrimitiveComponent* GarmentComponent,
		UPrimitiveComponent* OptionalCinchBeltComponent,
		UAnimSequenceBase* OptionalStrideAnimation,
		const FDrapeAndLayeringConfig& Config)
	{
		FDrapeAndLayeringReport Report;
		if (!IsValid(BodyComponent) || !IsValid(GarmentComponent) || BodyComponent == GarmentComponent ||
			BodyComponent->IsTemplate() || GarmentComponent->IsTemplate() ||
			(OptionalCinchBeltComponent != nullptr && (!IsValid(OptionalCinchBeltComponent) || OptionalCinchBeltComponent->IsTemplate() ||
			 OptionalCinchBeltComponent == BodyComponent || OptionalCinchBeltComponent == GarmentComponent)))
		{
			Report.bSuccess = false;
			Report.bPassed = false;
			Report.FailureCode = TEXT("DRAPE_INVALID_INPUT");
			Report.FailureCodes.Add(TEXT("DRAPE_INVALID_INPUT"));
			Report.SummaryLog = TEXT("[AgentDataOptics — Drape] Failed: null, self-aliased, or CDO/template BodyComponent or GarmentComponent.");
			return Report;
		}

		UWorld* World = GarmentComponent->GetWorld() ? GarmentComponent->GetWorld() : BodyComponent->GetWorld();
		if (!IsValid(World))
		{
			Report.bSuccess = false;
			Report.bPassed = false;
			Report.FailureCode = TEXT("DRAPE_INVALID_INPUT");
			Report.FailureCodes.Add(TEXT("DRAPE_INVALID_INPUT"));
			Report.SummaryLog = TEXT("[AgentDataOptics — Drape] Failed: components are not registered in a valid UWorld.");
			return Report;
		}

		Report.BodyComponentName = BodyComponent->GetName();
		Report.GarmentComponentName = GarmentComponent->GetName();
		if (OptionalCinchBeltComponent)
		{
			Report.CinchBeltComponentName = OptionalCinchBeltComponent->GetName();
		}

		USkinnedMeshComponent* BodySkinned = Cast<USkinnedMeshComponent>(BodyComponent);
		USkeletalMeshComponent* BodySkel = Cast<USkeletalMeshComponent>(BodyComponent);
		if (!BodySkel && BodySkinned && BodySkinned->LeaderPoseComponent.IsValid())
		{
			BodySkel = Cast<USkeletalMeshComponent>(BodySkinned->LeaderPoseComponent.Get());
		}
		USkinnedMeshComponent* GarmentSkinned = Cast<USkinnedMeshComponent>(GarmentComponent);
		USkeletalMeshComponent* GarmentSkel = Cast<USkeletalMeshComponent>(GarmentComponent);
		USkinnedMeshComponent* BeltSkinned = Cast<USkinnedMeshComponent>(OptionalCinchBeltComponent);
		USkeletalMeshComponent* BeltSkel = Cast<USkeletalMeshComponent>(OptionalCinchBeltComponent);
		USkinnedMeshComponent* CompanionFaceComp = BodySkinned ? FindCompanionFaceSkinnedComponent(BodySkinned) : nullptr;

		const bool bScrubbingStrideAnim = (OptionalStrideAnimation != nullptr && IsValid(OptionalStrideAnimation) && BodySkel != nullptr);
		TArray<USkeletalMeshComponent*> IntermediateAnimComps;
		USkeletalMeshComponent* AnimDriver = bScrubbingStrideAnim
			? ResolveExternalAnimationDriverComponent(BodySkel, Config.OptionalAnimationDriverComponent, &IntermediateAnimComps)
			: BodySkel;
		const bool bHasExternalDriver = (bScrubbingStrideAnim && IsValid(AnimDriver) && AnimDriver != BodySkel);
		TArray<TWeakObjectPtr<USkeletalMeshComponent>> WeakIntermediateComps;
		TArray<FScopedSkeletalAuditGuard> IntermediateGuards;
		if (bHasExternalDriver)
		{
			FSkeletalAuditGuardOptions IOpts;
			IOpts.bEnableEditorAnimation = true;
			IOpts.bForceEnableAnimation = true;
			for (USkeletalMeshComponent* IC : IntermediateAnimComps)
			{
				if (IsValid(IC) && IC != AnimDriver && IC != BodySkel && IC != GarmentSkel && IC != BeltSkel)
				{
					WeakIntermediateComps.Add(IC);
					IntermediateGuards.Emplace(IC, IOpts);
				}
			}
		}
		const EAnimationMode::Type PrevAnimMode = AnimDriver ? AnimDriver->GetAnimationMode() : EAnimationMode::AnimationBlueprint;
		const FSingleAnimationPlayData PrevAnimData = AnimDriver ? AnimDriver->AnimationData : FSingleAnimationPlayData();
		const bool bPrevEnableAnim = AnimDriver ? static_cast<bool>(AnimDriver->bEnableAnimation) : true;
		const bool bPrevDriverPauseAnims = AnimDriver ? static_cast<bool>(AnimDriver->bPauseAnims) : false;
		const bool bPrevDriverEnableUro = AnimDriver ? static_cast<bool>(AnimDriver->bEnableUpdateRateOptimizations) : false;
		const EVisibilityBasedAnimTickOption PrevDriverVisTick = AnimDriver ? AnimDriver->VisibilityBasedAnimTickOption : EVisibilityBasedAnimTickOption::AlwaysTickPoseAndRefreshBones;
		const bool bHadPrevAnimInst = (AnimDriver && AnimDriver->GetAnimInstance() != nullptr);
		const bool bHadPrevPostProc = (AnimDriver && AnimDriver->GetPostProcessInstance() != nullptr);
		const bool bPrevSuppressNotifies = AnimDriver ? static_cast<bool>(AnimDriver->bSuppressNotifyEventDispatch) : false;
		const bool bPrevAnimInEditor = GetSkelUpdateAnimationInEditor(AnimDriver);
		UAnimSingleNodeInstance* PrevSNI = (AnimDriver && PrevAnimMode == EAnimationMode::AnimationSingleNode) ? AnimDriver->GetSingleNodeInstance() : nullptr;
		const bool bHadPrevSNI = (PrevSNI != nullptr);
		TWeakObjectPtr<UAnimationAsset> PrevSNIAsset = PrevSNI ? PrevSNI->GetCurrentAsset() : PrevAnimData.AnimToPlay.Get();
		const float PrevSNITime = PrevSNI ? PrevSNI->GetCurrentTime() : PrevAnimData.SavedPosition;
		const bool bPrevSNIPlaying = PrevSNI ? PrevSNI->IsPlaying() : PrevAnimData.bSavedPlaying;
		const bool bPrevSNILooping = PrevSNI ? PrevSNI->IsLooping() : PrevAnimData.bSavedLooping;
		const float PrevSNIPlayRate = PrevSNI ? PrevSNI->GetPlayRate() : PrevAnimData.SavedPlayRate;

		const bool bPrevBodyEnableAnimForExt = BodySkel ? static_cast<bool>(BodySkel->bEnableAnimation) : true;
		const bool bPrevBodyPauseAnimsForExt = BodySkel ? static_cast<bool>(BodySkel->bPauseAnims) : false;
		const bool bPrevBodyEnableUroForExt = BodySkel ? static_cast<bool>(BodySkel->bEnableUpdateRateOptimizations) : false;
		const bool bPrevBodySuppressForExt = BodySkel ? static_cast<bool>(BodySkel->bSuppressNotifyEventDispatch) : false;
		const bool bPrevBodyAnimInEditorForExt = GetSkelUpdateAnimationInEditor(BodySkel);
		const EVisibilityBasedAnimTickOption PrevBodyVisTickForExt = BodySkel ? BodySkel->VisibilityBasedAnimTickOption : EVisibilityBasedAnimTickOption::AlwaysTickPoseAndRefreshBones;

		struct FSavedSkelClothState
		{
			TWeakObjectPtr<USkeletalMeshComponent> Comp;
			bool bAnimInEditor = false;
			bool bClothInEditor = false;
			EVisibilityBasedAnimTickOption VisTick = EVisibilityBasedAnimTickOption::AlwaysTickPoseAndRefreshBones;
			bool bWaitParallel = false;
			bool bCreatedTempCloth = false;
			bool bSuppressNotifies = false;
		};
		TArray<FSavedSkelClothState> SavedClothComps;
		auto SaveSkelClothState = [&](USkeletalMeshComponent* SkelC)
		{
			if (!SkelC) return;
			for (const FSavedSkelClothState& E : SavedClothComps)
			{
				if (E.Comp.Get() == SkelC) return;
			}
			SavedClothComps.Add({
				SkelC,
				GetSkelUpdateAnimationInEditor(SkelC),
				GetSkelUpdateClothInEditor(SkelC),
				SkelC->VisibilityBasedAnimTickOption,
				SkelC->bWaitForParallelClothTask != 0,
				false,
				SkelC->bSuppressNotifyEventDispatch != 0
			});
		};
		SaveSkelClothState(BodySkel);
		SaveSkelClothState(GarmentSkel);
		SaveSkelClothState(BeltSkel);

		TArray<TWeakObjectPtr<USkinnedMeshComponent>> SavedChaosClothComps;
		TArray<FScopedChaosClothSimInEditorGuard> ChaosClothSimGuards;
		auto SaveAndPrepChaosClothComp = [&](USkinnedMeshComponent* SkinnedC)
		{
			if (!SkinnedC || !IsChaosClothComponent(SkinnedC) || !SkinnedC->GetSkinnedAsset()) return;
			for (const TWeakObjectPtr<USkinnedMeshComponent>& E : SavedChaosClothComps)
			{
				if (E.Get() == SkinnedC) return;
			}
			SavedChaosClothComps.Add(SkinnedC);
			ChaosClothSimGuards.Emplace(SkinnedC);
		};
		SaveAndPrepChaosClothComp(GarmentSkinned);
		SaveAndPrepChaosClothComp(BeltSkinned);

		FScopedIntCVarOverrides ScopedClothSync(/*bInFlushBeforeAndAfter=*/false);
		ScopedClothSync.OverrideInt(TEXT("p.ChaosCloth.UseTimeStepSmoothing"), 0);
		ScopedClothSync.OverrideInt(TEXT("p.ClothPhysics.WaitForParallelClothTask"), 0);

		TWeakObjectPtr<USkeletalMeshComponent> WeakAnimDriver(AnimDriver);
		TWeakObjectPtr<USkeletalMeshComponent> WeakBodySkel(BodySkel);
		TWeakObjectPtr<UPrimitiveComponent> WeakBodyPrim(BodyComponent);
		TWeakObjectPtr<UPrimitiveComponent> WeakGarmentPrim(GarmentComponent);
		TWeakObjectPtr<UPrimitiveComponent> WeakBeltPrim(OptionalCinchBeltComponent);
		TWeakObjectPtr<USkinnedMeshComponent> WeakCompanionFace(CompanionFaceComp);
		TWeakObjectPtr<USkinnedMeshComponent> WeakGarmentSkinned(GarmentSkinned);
		TWeakObjectPtr<USkinnedMeshComponent> WeakBeltSkinned(BeltSkinned);
		TWeakObjectPtr<UWorld> WeakWorld(World);
		bool bMeasuredBustDomeSway = false;
		FScopedCompanionFaceSync CompanionFaceSync(
			bScrubbingStrideAnim ? BodySkinned : nullptr,
			AnimDriver,
			&IntermediateAnimComps,
			GarmentSkinned);

		ON_SCOPE_EXIT
		{
			if (bScrubbingStrideAnim)
			{
				if (USkeletalMeshComponent* Driver = WeakAnimDriver.Get(); IsValid(Driver))
				{
					if (PrevAnimMode == EAnimationMode::AnimationSingleNode)
					{
						if (Driver->GetAnimationMode() != EAnimationMode::AnimationSingleNode)
						{
							Driver->SetAnimationMode(EAnimationMode::AnimationSingleNode);
						}
						Driver->AnimationData = PrevAnimData;
						Driver->SetAnimation(bHadPrevSNI ? PrevSNIAsset.Get() : PrevAnimData.AnimToPlay.Get());
						Driver->SetPlayRate(PrevSNIPlayRate);
						Driver->SetPosition(PrevSNITime, false);
						if (bPrevSNIPlaying) Driver->Play(bPrevSNILooping);
						else
						{
							Driver->Stop();
							if (UAnimSingleNodeInstance* RestSNI = Driver->GetSingleNodeInstance()) RestSNI->SetLooping(bPrevSNILooping);
						}
					}
					else
					{
						Driver->AnimationData = PrevAnimData;
						Driver->SetAnimationMode(PrevAnimMode);
					}
					// Keep bUpdateAnimationInEditor, bSuppressNotifyEventDispatch, bEnableAnimation & AnimInstances active
					// on Driver until AFTER Body's external-driver restore tick finishes (CopyPose/Retarget PreUpdate reads Driver!).
					Driver->TickAnimation(0.0f, false);
					if (USkeletalMeshComponent* D2 = WeakAnimDriver.Get(); IsValid(D2))
					{
						D2->RefreshBoneTransforms(nullptr);
						if (USkeletalMeshComponent* D3 = WeakAnimDriver.Get(); IsValid(D3))
						{
							FinalizeBoneTransformsAndRefreshFollowers(D3, /*bMarkRenderDirty=*/true);
						}
					}
				}
				if (bHasExternalDriver)
				{
					for (const TWeakObjectPtr<USkeletalMeshComponent>& WeakIC : WeakIntermediateComps)
					{
						if (USkeletalMeshComponent* IC = WeakIC.Get(); IsValid(IC))
						{
							IC->TickAnimation(0.0f, false);
							if (USkeletalMeshComponent* IC2 = WeakIC.Get(); IsValid(IC2))
							{
								IC2->RefreshBoneTransforms(nullptr);
								if (USkeletalMeshComponent* IC3 = WeakIC.Get(); IsValid(IC3))
								{
									FinalizeBoneTransformsAndRefreshFollowers(IC3, /*bMarkRenderDirty=*/true);
								}
							}
						}
					}
					if (USkeletalMeshComponent* Body = WeakBodySkel.Get(); IsValid(Body))
					{
						Body->TickAnimation(0.0f, false);
						if (USkeletalMeshComponent* B2 = WeakBodySkel.Get(); IsValid(B2))
						{
							B2->RefreshBoneTransforms(nullptr);
							if (USkeletalMeshComponent* B3 = WeakBodySkel.Get(); IsValid(B3))
							{
								FinalizeBoneTransformsAndRefreshFollowers(B3, /*bMarkRenderDirty=*/true);
							}
						}
						if (USkeletalMeshComponent* B4 = WeakBodySkel.Get(); IsValid(B4))
						{
							SetSkelUpdateAnimationInEditor(B4, bPrevBodyAnimInEditorForExt);
							B4->bSuppressNotifyEventDispatch = bPrevBodySuppressForExt;
							B4->bEnableUpdateRateOptimizations = bPrevBodyEnableUroForExt;
							B4->bPauseAnims = bPrevBodyPauseAnimsForExt;
							B4->VisibilityBasedAnimTickOption = PrevBodyVisTickForExt;
							B4->bEnableAnimation = bPrevBodyEnableAnimForExt;
						}
					}
				}
				if (USkeletalMeshComponent* DFinal = WeakAnimDriver.Get(); IsValid(DFinal))
				{
					SetSkelUpdateAnimationInEditor(DFinal, bPrevAnimInEditor);
					DFinal->bSuppressNotifyEventDispatch = bPrevSuppressNotifies;
					DFinal->bEnableUpdateRateOptimizations = bPrevDriverEnableUro;
					DFinal->bPauseAnims = bPrevDriverPauseAnims;
					DFinal->VisibilityBasedAnimTickOption = PrevDriverVisTick;
					DFinal->bEnableAnimation = bPrevEnableAnim;
					if (!bPrevEnableAnim && !bHadPrevAnimInst)
					{
						DFinal->ClearAnimScriptInstance();
					}
					if (!bPrevEnableAnim && !bHadPrevPostProc)
					{
						if (UAnimInstance* TempPP = DFinal->GetPostProcessInstance())
						{
							TempPP->UninitializeAnimation();
							if (const FObjectPropertyBase* PPProp = CastField<FObjectPropertyBase>(
								USkeletalMeshComponent::StaticClass()->FindPropertyByName(TEXT("PostProcessAnimInstance"))))
							{
								PPProp->SetObjectPropertyValue_InContainer(DFinal, nullptr);
							}
						}
					}
				}
				// Re-evaluate any non-leader CopyPoseFromMesh garment/belt onto the restored Body BEFORE resetting cloth!
				for (const FSavedSkelClothState& S : SavedClothComps)
				{
					if (USkeletalMeshComponent* C = S.Comp.Get();
						IsValid(C) && C != WeakBodySkel.Get() && C != WeakAnimDriver.Get() &&
						!C->LeaderPoseComponent.IsValid() &&
						(C->GetAnimInstance() != nullptr || C->GetPostProcessInstance() != nullptr))
					{
						C->TickAnimation(0.0f, false);
						if (USkeletalMeshComponent* C2 = S.Comp.Get(); IsValid(C2))
						{
							C2->RefreshBoneTransforms(nullptr);
							if (USkeletalMeshComponent* C3 = S.Comp.Get(); IsValid(C3))
							{
								FinalizeBoneTransformsAndRefreshFollowers(C3, /*bMarkRenderDirty=*/true);
							}
						}
					}
				}
				// Re-sync separate CopyPoseFromMesh companion Face back onto restored Body pose!
				CompanionFaceSync.SyncPoseFromBody(/*bMarkRenderDirty=*/true);
			}
			for (const FSavedSkelClothState& S : SavedClothComps)
			{
				if (USkeletalMeshComponent* C = S.Comp.Get(); IsValid(C))
				{
					C->bSuppressNotifyEventDispatch = S.bSuppressNotifies;
					SetSkelUpdateAnimationInEditor(C, S.bAnimInEditor);
					SetSkelUpdateClothInEditor(C, S.bClothInEditor);
					C->VisibilityBasedAnimTickOption = S.VisTick;
					C->bWaitForParallelClothTask = S.bWaitParallel;
					if (S.bCreatedTempCloth)
					{
						C->RecreateClothingActors();
					}
					else if (bScrubbingStrideAnim)
					{
						ResetClothSimulationAfterPoseRestore(C);
					}
				}
			}
			for (const TWeakObjectPtr<USkinnedMeshComponent>& WeakCC : SavedChaosClothComps)
			{
				if (USkinnedMeshComponent* CC = WeakCC.Get(); IsValid(CC) && bScrubbingStrideAnim)
				{
					ResetClothSimulationAfterPoseRestore(CC);
				}
			}
			if (UWorld* W = WeakWorld.Get(); IsValid(W))
			{
				W->SendAllEndOfFrameUpdates();
			}
		};

		for (FSavedSkelClothState& State : SavedClothComps)
		{
			USkeletalMeshComponent* SkelC = State.Comp.Get();
			if (!IsValid(SkelC) || SkelC->bDisableClothSimulation) continue;
			const USkeletalMesh* SM = SkelC->GetSkeletalMeshAsset();
			if (SkelC->GetClothingSimulationInteractor() != nullptr || (SM && !SM->IsCompiling() && SM->GetMeshClothingAssets().Num() > 0))
			{
				SkelC->bSuppressNotifyEventDispatch = true;
				SkelC->bWaitForParallelClothTask = false;
				SkelC->VisibilityBasedAnimTickOption = EVisibilityBasedAnimTickOption::AlwaysTickPoseAndRefreshBones;
				SetSkelUpdateAnimationInEditor(SkelC, true);
				SetSkelUpdateClothInEditor(SkelC, true);
				if (SkelC->GetClothingSimulationInteractor() == nullptr)
				{
					SkelC->RecreateClothingActors();
					State.bCreatedTempCloth = (SkelC->GetClothingSimulationInteractor() != nullptr);
				}
			}
		}

		auto StepSkelClothComp = [](USkeletalMeshComponent* SkelC, float Dt)
		{
			if (!IsValid(SkelC) || Dt <= 0.0f || SkelC->bDisableClothSimulation || SkelC->GetClothingSimulationInteractor() == nullptr) return;
			SkelC->bWaitForParallelClothTask = false;
			SkelC->TickClothing(Dt, SkelC->ClothTickFunction);
			SkelC->WaitForExistingParallelClothSimulation_GameThread();
		};

		if (bScrubbingStrideAnim && IsValid(BodySkel) && IsValid(AnimDriver))
		{
			AnimDriver->bSuppressNotifyEventDispatch = true;
			AnimDriver->bEnableAnimation = true;
			AnimDriver->bPauseAnims = false;
			AnimDriver->bEnableUpdateRateOptimizations = false;
			AnimDriver->VisibilityBasedAnimTickOption = EVisibilityBasedAnimTickOption::AlwaysTickPoseAndRefreshBones;
			SetSkelUpdateAnimationInEditor(AnimDriver, true);
			AnimDriver->SetAnimationMode(EAnimationMode::AnimationSingleNode);
			if (AnimDriver->GetSingleNodeInstance() == nullptr && AnimDriver->GetSkeletalMeshAsset() != nullptr)
			{
				AnimDriver->InitAnim(/*bForceReinit=*/true);
			}
			AnimDriver->SetAnimation(OptionalStrideAnimation);
			AnimDriver->Stop();
			if (bHasExternalDriver)
			{
				BodySkel->bSuppressNotifyEventDispatch = true;
				BodySkel->bEnableAnimation = true;
				BodySkel->bPauseAnims = false;
				BodySkel->bEnableUpdateRateOptimizations = false;
				BodySkel->VisibilityBasedAnimTickOption = EVisibilityBasedAnimTickOption::AlwaysTickPoseAndRefreshBones;
				SetSkelUpdateAnimationInEditor(BodySkel, true);
			}
			if (BodySkel->GetSkeletalMeshAsset() && BodySkel->GetSkeletalMeshAsset()->GetPostProcessAnimBlueprint())
			{
				if (UAnimInstance* BodyPP = BodySkel->GetPostProcessInstance())
				{
					BodyPP->InitializeAnimation();
				}
			}

			const float ClipLen = FMath::Max(OptionalStrideAnimation->GetPlayLength(), 0.02f);
			const float SafeRateScale = GetSafeAnimRateScale(OptionalStrideAnimation);
			float TargetStrideSec = Config.StrideSampleTimeSec;
			if (TargetStrideSec < 0.0f)
			{
				FHumanoidSkeletonLandmarks PreLM;
				ResolveHumanoidSkeletonLandmarks(BodySkel, PreLM, true);
				FVector EstUp = (PreLM.bHasNeck && PreLM.bHasPelvis) ? (PreLM.NeckLoc - PreLM.PelvisLoc).GetSafeNormal() : BodySkel->GetComponentTransform().GetUnitAxis(EAxis::Z);
				if (EstUp.IsNearlyZero()) EstUp = FVector::UpVector;
				FVector EstLeft = PreLM.bHasClavicles ? (PreLM.ClavicleLLoc - PreLM.ClavicleRLoc).GetSafeNormal() : BodySkel->GetComponentTransform().GetUnitAxis(EAxis::X);
				if (EstLeft.IsNearlyZero()) EstLeft = FVector(1.0, 0.0, 0.0);
				FVector EstFwd = FVector::CrossProduct(EstUp, EstLeft).GetSafeNormal();
				if (EstFwd.IsNearlyZero()) EstFwd = BodySkel->GetComponentTransform().GetUnitAxis(EAxis::Y);

				auto ResolveLegBone = [&](bool bLeft) -> FName
				{
					const TCHAR* CandL[] = { TEXT("calf_l"), TEXT("foot_l"), TEXT("lowerleg_l"), TEXT("LeftLeg"), TEXT("mixamorig:LeftLeg"), TEXT("thigh_l") };
					const TCHAR* CandR[] = { TEXT("calf_r"), TEXT("foot_r"), TEXT("lowerleg_r"), TEXT("RightLeg"), TEXT("mixamorig:RightLeg"), TEXT("thigh_r") };
					const TCHAR* const* Arr = bLeft ? CandL : CandR;
					for (int32 i = 0; i < 6; ++i)
					{
						if (BodySkel->GetBoneIndex(FName(Arr[i])) != INDEX_NONE) return FName(Arr[i]);
					}
					return NAME_None;
				};
				const FName LegL = ResolveLegBone(true);
				const FName LegR = ResolveLegBone(false);
				double BestSagSplit = -1.0;
				TargetStrideSec = ClipLen * 0.25f;
				if (!LegL.IsNone() && !LegR.IsNone())
				{
					for (int32 s = 0; s < 20; ++s)
					{
						const float CandT = (static_cast<float>(s) / 20.0f) * ClipLen;
						if (bHasExternalDriver)
						{
							if (USkeletalMeshComponent* D = WeakAnimDriver.Get(); IsValid(D))
							{
								D->SetPosition(CandT, false);
								D->TickAnimation(0.0f, false);
								if (USkeletalMeshComponent* D2 = WeakAnimDriver.Get(); IsValid(D2))
								{
									D2->RefreshBoneTransforms(nullptr);
									if (USkeletalMeshComponent* D3 = WeakAnimDriver.Get(); IsValid(D3))
									{
										D3->UpdateComponentToWorld();
										D3->FinalizeBoneTransform();
									}
								}
							}
							for (const TWeakObjectPtr<USkeletalMeshComponent>& WeakIC : WeakIntermediateComps)
							{
								if (USkeletalMeshComponent* IC = WeakIC.Get(); IsValid(IC))
								{
									IC->TickAnimation(0.0f, false);
									if (USkeletalMeshComponent* IC2 = WeakIC.Get(); IsValid(IC2))
									{
										IC2->RefreshBoneTransforms(nullptr);
										if (USkeletalMeshComponent* IC3 = WeakIC.Get(); IsValid(IC3))
										{
											IC3->UpdateComponentToWorld();
											IC3->FinalizeBoneTransform();
										}
									}
								}
							}
						}
						USkeletalMeshComponent* BScan = WeakBodySkel.Get();
						if (!IsValid(BScan)) break;
						if (!bHasExternalDriver)
						{
							BScan->SetPosition(CandT, false);
						}
						BScan->TickAnimation(0.0f, false);
						BScan = WeakBodySkel.Get();
						if (!IsValid(BScan)) break;
						BScan->RefreshBoneTransforms(nullptr);
						BScan = WeakBodySkel.Get();
						if (!IsValid(BScan)) break;
						FVector PL = FVector::ZeroVector, PR = FVector::ZeroVector;
						if (TryGetValidBoneWorldLocation(BScan, LegL, PL, false) &&
							TryGetValidBoneWorldLocation(BScan, LegR, PR, false))
						{
							const double Split = FMath::Abs(FVector::DotProduct(PL - PR, EstFwd));
							if (Split > BestSagSplit)
							{
								BestSagSplit = Split;
								TargetStrideSec = CandT;
							}
						}
					}
				}
			}
			else
			{
				TargetStrideSec = FMath::Clamp(TargetStrideSec, 0.0f, ClipLen);
			}

			const float LeadInDuration = (ClipLen >= 0.60f) ? FMath::Min(0.85f, ClipLen * 0.85f) : FMath::Min(0.42f, TargetStrideSec);
			const bool bWrapLoopLeadIn = (ClipLen >= 0.60f && TargetStrideSec < LeadInDuration);
			const float LeadInStartSec = bWrapLoopLeadIn
				? FMath::Fmod(TargetStrideSec - LeadInDuration + ClipLen * 2.0f, ClipLen)
				: FMath::Max(0.0f, TargetStrideSec - LeadInDuration);
			constexpr float SubDt = 1.0f / 120.0f;

			auto AdvanceOneSubstep = [&](float AnimTimeSec)
			{
				if (bHasExternalDriver)
				{
					if (USkeletalMeshComponent* D = WeakAnimDriver.Get(); IsValid(D))
					{
						D->SetPosition(AnimTimeSec, false);
						D->TickAnimation(SubDt, false);
						D = WeakAnimDriver.Get();
						if (!IsValid(D)) return;
						D->RefreshBoneTransforms(nullptr);
						D = WeakAnimDriver.Get();
						if (!IsValid(D)) return;
						D->UpdateComponentToWorld();
						FinalizeBoneTransformsAndRefreshFollowers(D, /*bMarkRenderDirty=*/false);
					}
					for (const TWeakObjectPtr<USkeletalMeshComponent>& WeakIC : WeakIntermediateComps)
					{
						if (USkeletalMeshComponent* IC = WeakIC.Get(); IsValid(IC))
						{
							IC->TickAnimation(SubDt, false);
							if (!WeakIC.IsValid()) return;
							IC->RefreshBoneTransforms(nullptr);
							if (!WeakIC.IsValid()) return;
							IC->UpdateComponentToWorld();
							FinalizeBoneTransformsAndRefreshFollowers(IC, /*bMarkRenderDirty=*/false);
							if (!WeakIC.IsValid()) return;
						}
					}
				}
				USkeletalMeshComponent* Body = WeakBodySkel.Get();
				if (!IsValid(Body)) return;
				if (!bHasExternalDriver)
				{
					Body->SetPosition(AnimTimeSec, false);
				}
				Body->TickAnimation(SubDt, false);
				Body = WeakBodySkel.Get();
				if (!IsValid(Body)) return;
				Body->RefreshBoneTransforms(nullptr);
				Body = WeakBodySkel.Get();
				if (!IsValid(Body)) return;
				Body->UpdateComponentToWorld();
				FinalizeBoneTransformsAndRefreshFollowers(Body, /*bMarkRenderDirty=*/false);
				Body = WeakBodySkel.Get();
				if (!IsValid(Body)) return;
				CompanionFaceSync.SyncPoseFromBody(/*bMarkRenderDirty=*/false);
				Body = WeakBodySkel.Get();
				if (!IsValid(Body)) return;
				TickActorNonSkeletalHelperComponents(Body->GetOwner(), SubDt);
				Body = WeakBodySkel.Get();
				if (!IsValid(Body)) return;
				StepSkelClothComp(Body, SubDt);
				Body = WeakBodySkel.Get();
				if (!IsValid(Body)) return;
				Body->MarkRenderTransformDirty();
				Body->MarkRenderDynamicDataDirty();

				if (USkinnedMeshComponent* GSkinned = WeakGarmentSkinned.Get(); IsValid(GSkinned))
				{
					if (IsChaosClothComponent(GSkinned))
					{
						FScopedIntCVarOverrides LocalWait(/*bInFlushBeforeAndAfter=*/false);
						LocalWait.OverrideInt(TEXT("p.ClothPhysics.WaitForParallelClothTask"), 1);
						static_cast<UActorComponent*>(GSkinned)->TickComponent(SubDt, LEVELTICK_All, nullptr);
					}
					else if (USkeletalMeshComponent* GSkel = Cast<USkeletalMeshComponent>(GSkinned); GSkel && GSkel != Body)
					{
						StepSkelClothComp(GSkel, SubDt);
					}
					if (IsValid(GSkinned))
					{
						GSkinned->UpdateComponentToWorld();
						GSkinned->MarkRenderTransformDirty();
						GSkinned->MarkRenderDynamicDataDirty();
					}
				}
				if (USkinnedMeshComponent* BSkinned = WeakBeltSkinned.Get(); IsValid(BSkinned))
				{
					if (IsChaosClothComponent(BSkinned))
					{
						FScopedIntCVarOverrides LocalWait(/*bInFlushBeforeAndAfter=*/false);
						LocalWait.OverrideInt(TEXT("p.ClothPhysics.WaitForParallelClothTask"), 1);
						static_cast<UActorComponent*>(BSkinned)->TickComponent(SubDt, LEVELTICK_All, nullptr);
					}
					else if (USkeletalMeshComponent* BSkel = Cast<USkeletalMeshComponent>(BSkinned))
					{
						StepSkelClothComp(BSkel, SubDt);
					}
					if (IsValid(BSkinned))
					{
						BSkinned->UpdateComponentToWorld();
						BSkinned->MarkRenderTransformDirty();
						BSkinned->MarkRenderDynamicDataDirty();
					}
				}
			};

			if (USkeletalMeshComponent* GSkel = Cast<USkeletalMeshComponent>(WeakGarmentSkinned.Get()); IsValid(GSkel))
			{
				GSkel->ForceClothNextUpdateTeleportAndReset();
			}
			else if (USkinnedMeshComponent* GChaos = WeakGarmentSkinned.Get(); IsValid(GChaos) && IsChaosClothComponent(GChaos))
			{
				DrapeAndLayeringInternal::CallZeroArgVoidMethod(GChaos, TEXT("ForceNextUpdateTeleportAndReset"));
			}
			if (USkeletalMeshComponent* BSkel = Cast<USkeletalMeshComponent>(WeakBeltSkinned.Get()); IsValid(BSkel))
			{
				BSkel->ForceClothNextUpdateTeleportAndReset();
			}
			else if (USkinnedMeshComponent* BChaos = WeakBeltSkinned.Get(); IsValid(BChaos) && IsChaosClothComponent(BChaos))
			{
				DrapeAndLayeringInternal::CallZeroArgVoidMethod(BChaos, TEXT("ForceNextUpdateTeleportAndReset"));
			}
			for (int32 s = 0; s < 30; ++s)
			{
				AdvanceOneSubstep(LeadInStartSec);
			}

			int32 SwayRibBoneIdx = INDEX_NONE;
			int32 SwayBreastLIdx = INDEX_NONE;
			int32 SwayBreastRIdx = INDEX_NONE;
			FVector SwayRibLeftLocal(1.0, 0.0, 0.0);
			FVector SwayRibFwdLocal(0.0, 1.0, 0.0);
			FVector SwayRibUpLocal(0.0, 0.0, 1.0);
			struct FBodiceSimSample { int32 AssetIdx = 0; int32 ParticleIdx = 0; };
			TArray<FBodiceSimSample> CentralBodiceSimSamples;
			TArray<FBodiceSimSample> LeftDomeSimSamples;
			TArray<FBodiceSimSample> RightDomeSimSamples;
			TArray<FBodiceSimSample> AnteriorBustBandSimSamples;
			TArray<int32> CentralBodiceRenderVerts;
			TArray<int32> LeftDomeRenderVerts;
			TArray<int32> RightDomeRenderVerts;
			TArray<int32> AnteriorBustBandRenderVerts;
			if (USkeletalMeshComponent* Body = WeakBodySkel.Get(); IsValid(Body) && Body->GetSkeletalMeshAsset())
			{
				const FReferenceSkeleton& BRef = Body->GetSkeletalMeshAsset()->GetRefSkeleton();
				SwayRibBoneIdx = BRef.FindRawBoneIndex(TEXT("spine_04"));
				if (SwayRibBoneIdx == INDEX_NONE) SwayRibBoneIdx = BRef.FindRawBoneIndex(TEXT("spine_03"));
				if (SwayRibBoneIdx == INDEX_NONE) SwayRibBoneIdx = BRef.FindRawBoneIndex(TEXT("Spine2"));
				for (int32 Pass = 0; Pass < 2 && (SwayBreastLIdx == INDEX_NONE || SwayBreastRIdx == INDEX_NONE); ++Pass)
				{
					for (int32 b = 0; b < BRef.GetRawBoneNum(); ++b)
					{
						const FString Low = BRef.GetBoneName(b).ToString().ToLower();
						if (Low.Contains(TEXT("nipple")) || Low.Contains(TEXT("areola")) || Low.Contains(TEXT("clavicle_pec"))) continue;
						const bool bIsDynamicPP = Low.StartsWith(TEXT("pp_")) && Low.Contains(TEXT("breast"));
						const bool bIsFallback = (Pass == 1) && Low.Contains(TEXT("breast"));
						if (bIsDynamicPP || bIsFallback)
						{
							if (SwayBreastLIdx == INDEX_NONE && (Low.Contains(TEXT("left")) || Low.EndsWith(TEXT("_l")))) SwayBreastLIdx = b;
							else if (SwayBreastRIdx == INDEX_NONE && (Low.Contains(TEXT("right")) || Low.EndsWith(TEXT("_r")))) SwayBreastRIdx = b;
						}
					}
				}
				FTransform RibW, BLXf, BRXf;
				if (SwayRibBoneIdx != INDEX_NONE && SwayBreastLIdx != INDEX_NONE && SwayBreastRIdx != INDEX_NONE &&
					TryGetValidBoneWorldTransform(Body, SwayRibBoneIdx, RibW, false) &&
					TryGetValidBoneWorldTransform(Body, SwayBreastLIdx, BLXf, false) &&
					TryGetValidBoneWorldTransform(Body, SwayBreastRIdx, BRXf, false))
				{
					const FVector BLW = BLXf.GetLocation();
					const FVector BRW = BRXf.GetLocation();
					const FVector LeftW = (BLW - BRW).GetSafeNormal();
					if (!LeftW.IsNearlyZero())
					{
						SwayRibLeftLocal = RibW.InverseTransformVectorNoScale(LeftW).GetSafeNormal();
					}
					const FVector MidBreastW = 0.5 * (BLW + BRW);
					const FVector UpW = Body->GetComponentTransform().GetUnitAxis(EAxis::Z).GetSafeNormal();
					FVector FwdW = ((MidBreastW - RibW.GetLocation()) - UpW * FVector::DotProduct(MidBreastW - RibW.GetLocation(), UpW)).GetSafeNormal();
					if (FwdW.IsNearlyZero())
					{
						FwdW = FVector::CrossProduct(LeftW.IsNearlyZero() ? FVector::UnitX() : LeftW, UpW).GetSafeNormal();
					}
					if (!FwdW.IsNearlyZero())
					{
						SwayRibFwdLocal = RibW.InverseTransformVectorNoScale(FwdW).GetSafeNormal();
					}
					if (!UpW.IsNearlyZero())
					{
						SwayRibUpLocal = RibW.InverseTransformVectorNoScale(UpW).GetSafeNormal();
					}
					const double HalfSpanCm = FMath::Max(0.45 * FVector::Dist(BLW, BRW), 4.5);
					const double DomeRadCm = FMath::Clamp(HalfSpanCm * 0.65, 3.2, 6.8);

					if (USkinnedMeshComponent* GSkinned = WeakGarmentSkinned.Get(); IsValid(GSkinned))
					{
						TMap<int32, FClothSimulData> SimMap;
						FMatrix LocalToWorldMat = FMatrix::Identity;
						float ClothBlendW = 0.0f;
						GSkinned->GetUpdateClothSimulationData_AnyThread(SimMap, LocalToWorldMat, ClothBlendW);
						if (ClothBlendW > 0.01f)
						{
							for (const auto& SimKV : SimMap)
							{
								const FClothSimulData& SD = SimKV.Value;
								for (int32 pv = 0; pv < SD.Positions.Num(); ++pv)
								{
									const FVector PW = SD.Transform.TransformPosition(FVector(SD.Positions[pv]));
									const FVector Rel = PW - MidBreastW;
									const double RelUp = FVector::DotProduct(Rel, UpW);
									const double RelLat = FVector::DotProduct(Rel, LeftW);
									const double RelFwdRib = FVector::DotProduct(PW - RibW.GetLocation(), FwdW);
									const FVector RelL = PW - BLW;
									const double LatL = FVector::DotProduct(RelL, LeftW);
									const double UpL = FVector::DotProduct(RelL, UpW);
									const bool bInLeftDome = (LatL * LatL + UpL * UpL) <= DomeRadCm * DomeRadCm;
									const FVector RelR = PW - BRW;
									const double LatR = FVector::DotProduct(RelR, LeftW);
									const double UpR = FVector::DotProduct(RelR, UpW);
									const bool bInRightDome = (LatR * LatR + UpR * UpR) <= DomeRadCm * DomeRadCm;
									// Restrict CentralBodice strictly to the sternum / upper-chest anchor DISJOINT from
									// both breast domes so subtracting rigid bodice sway never cancels live dome relief!
									if (!bInLeftDome && !bInRightDome && RelFwdRib > 1.5 &&
										((FMath::Abs(RelUp) <= 6.5 && FMath::Abs(RelLat) <= HalfSpanCm * 0.35) ||
										 (RelUp >= 4.0 && RelUp <= 9.5 && FMath::Abs(RelLat) <= HalfSpanCm * 0.90)))
									{
										CentralBodiceSimSamples.Add({ SimKV.Key, pv });
									}
									if (FMath::Abs(RelUp) <= 10.5 && FMath::Abs(RelLat) <= HalfSpanCm * 2.2 && RelFwdRib > 2.5)
									{
										AnteriorBustBandSimSamples.Add({ SimKV.Key, pv });
									}
									if (RelFwdRib > 2.5)
									{
										if (bInLeftDome)
										{
											LeftDomeSimSamples.Add({ SimKV.Key, pv });
										}
										if (bInRightDome)
										{
											RightDomeSimSamples.Add({ SimKV.Key, pv });
										}
									}
								}
							}
						}
						if (LeftDomeSimSamples.Num() < 2 && RightDomeSimSamples.Num() < 2)
						{
							FActualGpuMeshReadbackData InitGarmGeom;
							if (ExtractActualWorldGeometryForPrimitive(GSkinned, InitGarmGeom))
							{
								for (int32 gv = 0; gv < InitGarmGeom.WorldPositions.Num(); ++gv)
								{
									if (InitGarmGeom.ValidSectionVertexMask.IsValidIndex(gv) && !InitGarmGeom.ValidSectionVertexMask[gv]) continue;
									const FVector& PW = InitGarmGeom.WorldPositions[gv];
									const double RelFwdRib = FVector::DotProduct(PW - RibW.GetLocation(), FwdW);
									if (PW.ContainsNaN() || RelFwdRib <= 2.5) continue;
									const FVector Rel = PW - MidBreastW;
									const double RelUp = FVector::DotProduct(Rel, UpW);
									const double RelLat = FVector::DotProduct(Rel, LeftW);
									const FVector RelL = PW - BLW;
									const double LatL = FVector::DotProduct(RelL, LeftW);
									const double UpL = FVector::DotProduct(RelL, UpW);
									const bool bInLeftDome = (LatL * LatL + UpL * UpL) <= DomeRadCm * DomeRadCm;
									const FVector RelR = PW - BRW;
									const double LatR = FVector::DotProduct(RelR, LeftW);
									const double UpR = FVector::DotProduct(RelR, UpW);
									const bool bInRightDome = (LatR * LatR + UpR * UpR) <= DomeRadCm * DomeRadCm;
									if (!bInLeftDome && !bInRightDome &&
										((FMath::Abs(RelUp) <= 6.5 && FMath::Abs(RelLat) <= HalfSpanCm * 0.35) ||
										 (RelUp >= 4.0 && RelUp <= 9.5 && FMath::Abs(RelLat) <= HalfSpanCm * 0.90)))
									{
										CentralBodiceRenderVerts.Add(gv);
									}
									if (FMath::Abs(RelUp) <= 10.5 && FMath::Abs(RelLat) <= HalfSpanCm * 2.2)
									{
										AnteriorBustBandRenderVerts.Add(gv);
									}
									if (bInLeftDome)
									{
										LeftDomeRenderVerts.Add(gv);
									}
									if (bInRightDome)
									{
										RightDomeRenderVerts.Add(gv);
									}
								}
							}
						}
					}
				}
			}

			double MinBreastLatCm = 1.0e18, MaxBreastLatCm = -1.0e18;
			double MinBodiceLatCm = 1.0e18, MaxBodiceLatCm = -1.0e18;
			double MinLeftDiffFwdCm = 1.0e18, MaxLeftDiffFwdCm = -1.0e18;
			double MinRightDiffFwdCm = 1.0e18, MaxRightDiffFwdCm = -1.0e18;
			double MinLeftDiffLatCm = 1.0e18, MaxLeftDiffLatCm = -1.0e18;
			double MinRightDiffLatCm = 1.0e18, MaxRightDiffLatCm = -1.0e18;
			TArray<FVector> LiveBreastApexTraceRib;
			TArray<FVector> LiveClothDrapePointTraceRib;
			bool bMeasuredDrapePointTracking = false;
			auto SampleRibRelativeLateralSway = [&]()
			{
				USkeletalMeshComponent* Body = WeakBodySkel.Get();
				if (!IsValid(Body) || SwayRibBoneIdx == INDEX_NONE || SwayBreastLIdx == INDEX_NONE || SwayBreastRIdx == INDEX_NONE) return;
				FTransform RibW, BLXf, BRXf;
				if (!TryGetValidBoneWorldTransform(Body, SwayRibBoneIdx, RibW, false) ||
					!TryGetValidBoneWorldTransform(Body, SwayBreastLIdx, BLXf, false) ||
					!TryGetValidBoneWorldTransform(Body, SwayBreastRIdx, BRXf, false))
				{
					return;
				}
				const FVector RibLeftW = RibW.TransformVectorNoScale(SwayRibLeftLocal).GetSafeNormal();
				const FVector RibFwdW = RibW.TransformVectorNoScale(SwayRibFwdLocal).GetSafeNormal();
				const FVector RibUpW = RibW.TransformVectorNoScale(SwayRibUpLocal).GetSafeNormal();
				if (RibLeftW.IsNearlyZero()) return;
				const FVector MidBreastW = 0.5 * (BLXf.GetLocation() + BRXf.GetLocation());
				const FVector MidBreastRel = MidBreastW - RibW.GetLocation();
				const double BreastLat = FVector::DotProduct(MidBreastRel, RibLeftW);
				const FVector BreastApexRib(
					BreastLat,
					FVector::DotProduct(MidBreastRel, RibFwdW),
					FVector::DotProduct(MidBreastRel, RibUpW));
				MinBreastLatCm = FMath::Min(MinBreastLatCm, BreastLat);
				MaxBreastLatCm = FMath::Max(MaxBreastLatCm, BreastLat);

				USkinnedMeshComponent* GSkinned = WeakGarmentSkinned.Get();
				if (!IsValid(GSkinned)) return;
				TMap<int32, FClothSimulData> SimMap;
				FMatrix LocalToWorldMat = FMatrix::Identity;
				float ClothBlendW = 0.0f;
				GSkinned->GetUpdateClothSimulationData_AnyThread(SimMap, LocalToWorldMat, ClothBlendW);
				if (ClothBlendW > 0.01f)
				{
					double CentralMeanFwd = 0.0;
					double CentralMeanLat = 0.0;
					bool bHasCentralMean = false;
					if (CentralBodiceSimSamples.Num() >= 2)
					{
						double BodiceLatSum = 0.0, BodiceFwdSum = 0.0;
						int32 BodiceCnt = 0;
						for (const FBodiceSimSample& Sample : CentralBodiceSimSamples)
						{
							if (const FClothSimulData* SD = SimMap.Find(Sample.AssetIdx); SD && SD->Positions.IsValidIndex(Sample.ParticleIdx))
							{
								const FVector RelR = SD->Transform.TransformPosition(FVector(SD->Positions[Sample.ParticleIdx])) - RibW.GetLocation();
								BodiceLatSum += FVector::DotProduct(RelR, RibLeftW);
								BodiceFwdSum += FVector::DotProduct(RelR, RibFwdW);
								++BodiceCnt;
							}
						}
						if (BodiceCnt >= 2)
						{
							CentralMeanLat = BodiceLatSum / static_cast<double>(BodiceCnt);
							CentralMeanFwd = BodiceFwdSum / static_cast<double>(BodiceCnt);
							bHasCentralMean = true;
							MinBodiceLatCm = FMath::Min(MinBodiceLatCm, CentralMeanLat);
							MaxBodiceLatCm = FMath::Max(MaxBodiceLatCm, CentralMeanLat);
						}
					}

					if (!RibFwdW.IsNearlyZero())
					{
						// Subtract rigid central-bodice rib-relative motion so rigid whole-bodice walk bobbing
						// cancels to 0.0 mm and a truly frozen bust pocket deterministically fires BODICE_DEAD_FROZEN_SWAY_POCKET!
						auto AccumDomeStats = [&](const TArray<FBodiceSimSample>& DomeSamples, double& MinF, double& MaxF, double& MinL, double& MaxL)
						{
							if (DomeSamples.Num() < 2) return;
							double FwdSum = 0.0, LatSum = 0.0;
							int32 Cnt = 0;
							for (const FBodiceSimSample& Sample : DomeSamples)
							{
								if (const FClothSimulData* SD = SimMap.Find(Sample.AssetIdx); SD && SD->Positions.IsValidIndex(Sample.ParticleIdx))
								{
									const FVector RelR = SD->Transform.TransformPosition(FVector(SD->Positions[Sample.ParticleIdx])) - RibW.GetLocation();
									FwdSum += FVector::DotProduct(RelR, RibFwdW);
									LatSum += FVector::DotProduct(RelR, RibLeftW);
									++Cnt;
								}
							}
							if (Cnt >= 2)
							{
								bMeasuredBustDomeSway = true;
								const double MeanF = (FwdSum / static_cast<double>(Cnt)) - (bHasCentralMean ? CentralMeanFwd : 0.0);
								const double MeanL = (LatSum / static_cast<double>(Cnt)) - (bHasCentralMean ? CentralMeanLat : 0.0);
								MinF = FMath::Min(MinF, MeanF);
								MaxF = FMath::Max(MaxF, MeanF);
								MinL = FMath::Min(MinL, MeanL);
								MaxL = FMath::Max(MaxL, MeanL);
							}
						};
						AccumDomeStats(LeftDomeSimSamples, MinLeftDiffFwdCm, MaxLeftDiffFwdCm, MinLeftDiffLatCm, MaxLeftDiffLatCm);
						AccumDomeStats(RightDomeSimSamples, MinRightDiffFwdCm, MaxRightDiffFwdCm, MinRightDiffLatCm, MaxRightDiffLatCm);

						// Track bilateral midpoint of left & right forward-most cloth drape-break peaks in ribcage space
						// (averaging per-side TopK prevents 1 mm torso yaw from whipping a single TopK peak 16-20 cm L<->R!).
						if (AnteriorBustBandSimSamples.Num() >= 6 && !RibUpW.IsNearlyZero())
						{
							struct FDrapePeakCand { FVector RibPt; double Fwd; };
							TArray<FDrapePeakCand> LeftCands, RightCands, AllCands;
							AllCands.Reserve(AnteriorBustBandSimSamples.Num());
							for (const FBodiceSimSample& Sample : AnteriorBustBandSimSamples)
							{
								if (const FClothSimulData* SD = SimMap.Find(Sample.AssetIdx); SD && SD->Positions.IsValidIndex(Sample.ParticleIdx))
								{
									const FVector RelR = SD->Transform.TransformPosition(FVector(SD->Positions[Sample.ParticleIdx])) - RibW.GetLocation();
									const double Lv = FVector::DotProduct(RelR, RibLeftW);
									const double Fv = FVector::DotProduct(RelR, RibFwdW);
									const FDrapePeakCand C{ FVector(Lv, Fv, FVector::DotProduct(RelR, RibUpW)), Fv };
									AllCands.Add(C);
									if (Lv > 0.5) LeftCands.Add(C);
									else if (Lv < -0.5) RightCands.Add(C);
								}
							}
							auto MeanTopK = [](TArray<FDrapePeakCand>& Arr) -> FVector
							{
								Arr.Sort([](const FDrapePeakCand& A, const FDrapePeakCand& B) { return A.Fwd > B.Fwd; });
								const int32 TopK = FMath::Clamp(Arr.Num() / 8, 2, 10);
								FVector Sum = FVector::ZeroVector;
								for (int32 k = 0; k < TopK; ++k) Sum += Arr[k].RibPt;
								return Sum / static_cast<double>(TopK);
							};
							if (LeftCands.Num() >= 3 && RightCands.Num() >= 3)
							{
								const FVector DrapePt = 0.5 * (MeanTopK(LeftCands) + MeanTopK(RightCands));
								LiveBreastApexTraceRib.Add(BreastApexRib);
								LiveClothDrapePointTraceRib.Add(DrapePt);
								bMeasuredDrapePointTracking = true;
							}
							else if (AllCands.Num() >= 6)
							{
								LiveBreastApexTraceRib.Add(BreastApexRib);
								LiveClothDrapePointTraceRib.Add(MeanTopK(AllCands));
								bMeasuredDrapePointTracking = true;
							}
						}
					}
				}
				else if (!RibFwdW.IsNearlyZero() && (LeftDomeRenderVerts.Num() >= 2 || RightDomeRenderVerts.Num() >= 2))
				{
					FActualGpuMeshReadbackData CurGarmGeom;
					if (ExtractActualWorldGeometryForPrimitive(GSkinned, CurGarmGeom))
					{
						double CentralMeanFwd = 0.0, CentralMeanLat = 0.0;
						bool bHasCentralMean = false;
						if (CentralBodiceRenderVerts.Num() >= 2)
						{
							double FSum = 0.0, LSum = 0.0;
							int32 CCnt = 0;
							for (int32 vi : CentralBodiceRenderVerts)
							{
								if (!CurGarmGeom.WorldPositions.IsValidIndex(vi) || CurGarmGeom.WorldPositions[vi].ContainsNaN()) continue;
								const FVector RelR = CurGarmGeom.WorldPositions[vi] - RibW.GetLocation();
								FSum += FVector::DotProduct(RelR, RibFwdW);
								LSum += FVector::DotProduct(RelR, RibLeftW);
								++CCnt;
							}
							if (CCnt >= 2)
							{
								CentralMeanFwd = FSum / static_cast<double>(CCnt);
								CentralMeanLat = LSum / static_cast<double>(CCnt);
								bHasCentralMean = true;
								MinBodiceLatCm = FMath::Min(MinBodiceLatCm, CentralMeanLat);
								MaxBodiceLatCm = FMath::Max(MaxBodiceLatCm, CentralMeanLat);
							}
						}
						auto AccumRenderDome = [&](const TArray<int32>& Verts, double& MinF, double& MaxF, double& MinL, double& MaxL)
						{
							if (Verts.Num() < 2) return;
							double FwdSum = 0.0, LatSum = 0.0;
							int32 Cnt = 0;
							for (int32 vi : Verts)
							{
								if (!CurGarmGeom.WorldPositions.IsValidIndex(vi) || CurGarmGeom.WorldPositions[vi].ContainsNaN()) continue;
								const FVector RelR = CurGarmGeom.WorldPositions[vi] - RibW.GetLocation();
								FwdSum += FVector::DotProduct(RelR, RibFwdW);
								LatSum += FVector::DotProduct(RelR, RibLeftW);
								++Cnt;
							}
							if (Cnt >= 2)
							{
								bMeasuredBustDomeSway = true;
								const double MeanF = (FwdSum / static_cast<double>(Cnt)) - (bHasCentralMean ? CentralMeanFwd : 0.0);
								const double MeanL = (LatSum / static_cast<double>(Cnt)) - (bHasCentralMean ? CentralMeanLat : 0.0);
								MinF = FMath::Min(MinF, MeanF);
								MaxF = FMath::Max(MaxF, MeanF);
								MinL = FMath::Min(MinL, MeanL);
								MaxL = FMath::Max(MaxL, MeanL);
							}
						};
						AccumRenderDome(LeftDomeRenderVerts, MinLeftDiffFwdCm, MaxLeftDiffFwdCm, MinLeftDiffLatCm, MaxLeftDiffLatCm);
						AccumRenderDome(RightDomeRenderVerts, MinRightDiffFwdCm, MaxRightDiffFwdCm, MinRightDiffLatCm, MaxRightDiffLatCm);

						if (AnteriorBustBandRenderVerts.Num() >= 6 && !RibUpW.IsNearlyZero())
						{
							struct FDrapePeakCand { FVector RibPt; double Fwd; };
							TArray<FDrapePeakCand> LeftCands, RightCands, AllCands;
							AllCands.Reserve(AnteriorBustBandRenderVerts.Num());
							for (int32 vi : AnteriorBustBandRenderVerts)
							{
								if (!CurGarmGeom.WorldPositions.IsValidIndex(vi) || CurGarmGeom.WorldPositions[vi].ContainsNaN()) continue;
								const FVector RelR = CurGarmGeom.WorldPositions[vi] - RibW.GetLocation();
								const double Lv = FVector::DotProduct(RelR, RibLeftW);
								const double Fv = FVector::DotProduct(RelR, RibFwdW);
								const FDrapePeakCand C{ FVector(Lv, Fv, FVector::DotProduct(RelR, RibUpW)), Fv };
								AllCands.Add(C);
								if (Lv > 0.5) LeftCands.Add(C);
								else if (Lv < -0.5) RightCands.Add(C);
							}
							auto MeanTopK = [](TArray<FDrapePeakCand>& Arr) -> FVector
							{
								Arr.Sort([](const FDrapePeakCand& A, const FDrapePeakCand& B) { return A.Fwd > B.Fwd; });
								const int32 TopK = FMath::Clamp(Arr.Num() / 8, 2, 10);
								FVector Sum = FVector::ZeroVector;
								for (int32 k = 0; k < TopK; ++k) Sum += Arr[k].RibPt;
								return Sum / static_cast<double>(TopK);
							};
							if (LeftCands.Num() >= 3 && RightCands.Num() >= 3)
							{
								const FVector DrapePt = 0.5 * (MeanTopK(LeftCands) + MeanTopK(RightCands));
								LiveBreastApexTraceRib.Add(BreastApexRib);
								LiveClothDrapePointTraceRib.Add(DrapePt);
								bMeasuredDrapePointTracking = true;
							}
							else if (AllCands.Num() >= 6)
							{
								LiveBreastApexTraceRib.Add(BreastApexRib);
								LiveClothDrapePointTraceRib.Add(MeanTopK(AllCands));
								bMeasuredDrapePointTracking = true;
							}
						}
					}
				}
			};
			SampleRibRelativeLateralSway();

			// Also sample quick multi-phase mid-walk waist pouch (bulge + bottom overhang lip angle) across 4 stride phases
			// Deferred into Section 2b so open-front coats/robes suppress mid-walk waist pouch cleanly too!
			float MidWalkPeakWaistPouchMm = 0.0f;
			float MidWalkPeakWaistLipDeg = 0.0f;
			const float WallLeadInSec = LeadInDuration / SafeRateScale;
			const int32 SweepSteps = FMath::Clamp(FMath::CeilToInt(FMath::Max(WallLeadInSec, SubDt) * 120.0f), 1, 600);
			const int32 WaistSampleStride = FMath::Max(1, SweepSteps / 4);
			for (int32 s = 1; s <= SweepSteps; ++s)
			{
				const float Alpha = static_cast<float>(s) / static_cast<float>(SweepSteps);
				const float EvalSec = bWrapLoopLeadIn
					? FMath::Fmod(LeadInStartSec + Alpha * LeadInDuration, ClipLen)
					: FMath::Lerp(LeadInStartSec, TargetStrideSec, Alpha);
				AdvanceOneSubstep(EvalSec);
				SampleRibRelativeLateralSway();
				if ((s % WaistSampleStride == 0) && OptionalCinchBeltComponent == nullptr && WeakBodySkel.IsValid() && WeakGarmentSkinned.IsValid())
				{
					FActualGpuMeshReadbackData TmpBody, TmpGarm;
					if (ExtractActualWorldGeometryForPrimitive(WeakBodySkel.Get(), TmpBody) &&
						ExtractActualWorldGeometryForPrimitive(WeakGarmentSkinned.Get(), TmpGarm))
					{
						const FIntrinsicCharacterFrame TmpF = DeriveIntrinsicCharacterFrame(WeakBodySkel.Get(), true);
						FAnatomicalBustRegion TmpBust;
						if (ResolveAnatomicalBustRegion(WeakBodySkel.Get(), TmpBody, nullptr, TmpF, TmpBust) && TmpBust.bValid)
						{
							const double WBTop = TmpBust.UnderbustUp - 2.0;
							const double WBBot = TmpBust.PelvisUp - 2.0;
							if (WBTop - WBBot >= 8.0)
							{
								constexpr int32 NW = 8;
								const double WSt = (WBTop - WBBot) / static_cast<double>(NW);
								TArray<float> GFwds[NW], BFwds[NW];
								for (int32 gv = 0; gv < TmpGarm.WorldPositions.Num(); ++gv)
								{
									if (TmpGarm.ValidSectionVertexMask.IsValidIndex(gv) && !TmpGarm.ValidSectionVertexMask[gv]) continue;
									const FVector R = TmpGarm.WorldPositions[gv] - TmpF.Origin;
									const double U = FVector::DotProduct(R, TmpF.UpAxis);
									if (U < WBBot || U > WBTop || FMath::Abs(FVector::DotProduct(R, TmpF.LeftAxis)) > TmpBust.BustApexLatHalfSepCm * 1.25) continue;
									const float Fv = static_cast<float>(FVector::DotProduct(R, TmpF.FwdAxis));
									if (Fv > 0.5f) GFwds[FMath::Clamp(FMath::FloorToInt((WBTop - U) / WSt), 0, NW - 1)].Add(Fv);
								}
								for (int32 bv = 0; bv < TmpBody.WorldPositions.Num(); ++bv)
								{
									if (TmpBody.ValidSectionVertexMask.IsValidIndex(bv) && !TmpBody.ValidSectionVertexMask[bv]) continue;
									const FVector R = TmpBody.WorldPositions[bv] - TmpF.Origin;
									const double U = FVector::DotProduct(R, TmpF.UpAxis);
									if (U < WBBot || U > WBTop || FMath::Abs(FVector::DotProduct(R, TmpF.LeftAxis)) > TmpBust.BustApexLatHalfSepCm * 1.25) continue;
									const float Fv = static_cast<float>(FVector::DotProduct(R, TmpF.FwdAxis));
									if (Fv > 0.5f) BFwds[FMath::Clamp(FMath::FloorToInt((WBTop - U) / WSt), 0, NW - 1)].Add(Fv);
								}
								float GP[NW] = {}, BP[NW] = {};
								bool GOk[NW] = {}, BOk[NW] = {};
								int32 F0 = INDEX_NONE, F1 = INDEX_NONE;
								for (int32 k = 0; k < NW; ++k)
								{
									if (GFwds[k].Num() >= 3) { GP[k] = DrapeAndLayeringInternal::EvaluateSortedPercentile(GFwds[k], 0.85f); GOk[k] = true; if (F0 == INDEX_NONE) F0 = k; F1 = k; }
									if (BFwds[k].Num() >= 3) { BP[k] = DrapeAndLayeringInternal::EvaluateSortedPercentile(BFwds[k], 0.85f); BOk[k] = true; }
								}
								if (F0 != INDEX_NONE && F1 >= F0 + 3)
								{
									for (int32 k = F0 + 1; k < F1; ++k)
									{
										if (!GOk[k]) continue;
										// Require strict local outward peak flanked by deeper valleys above & below (matches Section 2b!)
										int32 MinA = INDEX_NONE;
										for (int32 sa = F0; sa < k; ++sa)
										{
											if (GOk[sa] && (MinA == INDEX_NONE || GP[sa] < GP[MinA])) MinA = sa;
										}
										int32 MinB = INDEX_NONE;
										for (int32 sb = k + 1; sb <= F1; ++sb)
										{
											if (GOk[sb] && (MinB == INDEX_NONE || GP[sb] < GP[MinB])) MinB = sb;
										}
										if (MinA == INDEX_NONE || MinB == INDEX_NONE) continue;
										if (GP[k] <= GP[MinA] + 0.15f || GP[k] <= GP[MinB] + 0.15f) continue;

										const float A = static_cast<float>(k - MinA) / static_cast<float>(MinB - MinA);
										float BMm = FMath::Max(0.0f, (GP[k] - FMath::Lerp(GP[MinA], GP[MinB], A)) * 10.0f);
										if (BOk[k] && BOk[MinA] && BOk[MinB])
										{
											BMm = FMath::Max(0.0f, BMm - FMath::Max(0.0f, (BP[k] - FMath::Lerp(BP[MinA], BP[MinB], A)) * 10.0f));
										}
										if (BMm > MidWalkPeakWaistPouchMm)
										{
											MidWalkPeakWaistPouchMm = BMm;
										}
										if (BMm >= 6.0f)
										{
											for (int32 sj = k + 1; sj <= FMath::Min(k + 2, F1); ++sj)
											{
												if (!GOk[sj]) continue;
												const double DropCm = static_cast<double>(sj - k) * WSt;
												const double InDropCm = static_cast<double>(GP[k] - GP[sj]);
												if (InDropCm > 0.35 && DropCm > 0.5)
												{
													const float LipDeg = static_cast<float>(FMath::RadiansToDegrees(FMath::Atan2(InDropCm, DropCm)));
													MidWalkPeakWaistLipDeg = FMath::Max(MidWalkPeakWaistLipDeg, LipDeg);
												}
											}
										}
									}
								}
							}
						}
					}
				}
			}
			// Store mid-walk peak metrics in Report temporarily; Section 2b enforces !bDetectedOpenVerticalFront before finalizing!
			if (MidWalkPeakWaistPouchMm > Report.WaistPouchOutwardBulgeMm)
			{
				Report.WaistPouchOutwardBulgeMm = MidWalkPeakWaistPouchMm;
			}
			if (MidWalkPeakWaistLipDeg > Report.WaistPouchBottomLipDeg)
			{
				Report.WaistPouchBottomLipDeg = MidWalkPeakWaistLipDeg;
			}
			if (MaxBreastLatCm >= MinBreastLatCm)
			{
				Report.BreastLateralSwayExcursionMm = static_cast<float>((MaxBreastLatCm - MinBreastLatCm) * 10.0);
				if (MaxBodiceLatCm >= MinBodiceLatCm)
				{
					Report.BodiceLateralDragMm = static_cast<float>((MaxBodiceLatCm - MinBodiceLatCm) * 10.0);
					Report.BodiceLateralDragRatio = (Report.BreastLateralSwayExcursionMm >= 1.0f)
						? (Report.BodiceLateralDragMm / Report.BreastLateralSwayExcursionMm)
						: 0.0f;
				}
				double BestDomeTravelCm = 0.0;
				if (MaxLeftDiffFwdCm >= MinLeftDiffFwdCm)
				{
					BestDomeTravelCm = FMath::Max(BestDomeTravelCm,
						FMath::Sqrt(FMath::Square(MaxLeftDiffFwdCm - MinLeftDiffFwdCm) + FMath::Square(MaxLeftDiffLatCm - MinLeftDiffLatCm)));
				}
				if (MaxRightDiffFwdCm >= MinRightDiffFwdCm)
				{
					BestDomeTravelCm = FMath::Max(BestDomeTravelCm,
						FMath::Sqrt(FMath::Square(MaxRightDiffFwdCm - MinRightDiffFwdCm) + FMath::Square(MaxRightDiffLatCm - MinRightDiffLatCm)));
				}
				Report.LocalBustMoundReliefExcursionMm = static_cast<float>(BestDomeTravelCm * 10.0);
				Report.LocalBustMoundReliefRatio = (Report.BreastLateralSwayExcursionMm >= 1.0f)
					? (Report.LocalBustMoundReliefExcursionMm / Report.BreastLateralSwayExcursionMm)
					: 0.0f;
			}
			if (bMeasuredDrapePointTracking && LiveBreastApexTraceRib.Num() >= 4 && LiveClothDrapePointTraceRib.Num() == LiveBreastApexTraceRib.Num())
			{
				const int32 N = LiveBreastApexTraceRib.Num();
				FVector BMin = LiveBreastApexTraceRib[0], BMax = LiveBreastApexTraceRib[0];
				for (int32 i = 1; i < N; ++i)
				{
					BMin = BMin.ComponentMin(LiveBreastApexTraceRib[i]);
					BMax = BMax.ComponentMax(LiveBreastApexTraceRib[i]);
				}
				const double BExcurCm = (BMax - BMin).Size();
				Report.BreastApexDynamicExcursionMm = static_cast<float>(BExcurCm * 10.0);

				// Correlated projection of cloth drape-point travel along live breast displacement trajectory
				FVector BMean = FVector::ZeroVector, CMean = FVector::ZeroVector;
				for (int32 i = 0; i < N; ++i) { BMean += LiveBreastApexTraceRib[i]; CMean += LiveClothDrapePointTraceRib[i]; }
				BMean /= static_cast<double>(N);
				CMean /= static_cast<double>(N);
				double CovSum = 0.0, BVarSum = 0.0;
				const FVector RestRelOffset = LiveClothDrapePointTraceRib[0] - LiveBreastApexTraceRib[0];
				double MaxLagCm = 0.0;
				double CTravelCm = 0.0;
				FVector CMin = LiveClothDrapePointTraceRib[0], CMax = LiveClothDrapePointTraceRib[0];
				for (int32 i = 0; i < N; ++i)
				{
					const FVector DB = LiveBreastApexTraceRib[i] - BMean;
					const FVector DC = LiveClothDrapePointTraceRib[i] - CMean;
					CovSum += FVector::DotProduct(DB, DC);
					BVarSum += DB.SizeSquared();
					const double Lag = ((LiveClothDrapePointTraceRib[i] - LiveBreastApexTraceRib[i]) - RestRelOffset).Size();
					MaxLagCm = FMath::Max(MaxLagCm, Lag);
					CMin = CMin.ComponentMin(LiveClothDrapePointTraceRib[i]);
					CMax = CMax.ComponentMax(LiveClothDrapePointTraceRib[i]);
				}
				CTravelCm = (CMax - CMin).Size();
				Report.ClothDrapePointTravelMm = static_cast<float>(CTravelCm * 10.0);
				Report.PeakDrapePointLagMm = static_cast<float>(MaxLagCm * 10.0);
				if (BVarSum > 1.0e-5)
				{
					Report.DrapePointTrackingRatio = static_cast<float>(FMath::Clamp(CovSum / BVarSum, 0.0, 1.5));
				}
			}
			if (UWorld* W = WeakWorld.Get(); IsValid(W))
			{
				W->SendAllEndOfFrameUpdates();
			}
			FlushRenderingCommands();
		}
		else
		{
			bool bNeedInitialSettle = false;
			bool bNeedBeltSettle = false;
			for (const FSavedSkelClothState& S : SavedClothComps)
			{
				if (S.bCreatedTempCloth && S.Comp.Get() == GarmentSkel) bNeedInitialSettle = true;
				if (S.bCreatedTempCloth && S.Comp.Get() == Cast<USkeletalMeshComponent>(WeakBeltSkinned.Get())) bNeedBeltSettle = true;
			}
			for (const FScopedChaosClothSimInEditorGuard& CG : ChaosClothSimGuards)
			{
				if (CG.DidChangeSimInEditor() && CG.GetComponent() == GarmentSkinned) bNeedInitialSettle = true;
				if (CG.DidChangeSimInEditor() && CG.GetComponent() == WeakBeltSkinned.Get()) bNeedBeltSettle = true;
			}
			if ((bNeedInitialSettle && WeakGarmentSkinned.IsValid()) || (bNeedBeltSettle && WeakBeltSkinned.IsValid()))
			{
				constexpr float SubDt = 1.0f / 120.0f;
				for (int32 s = 0; s < 30; ++s)
				{
					if (bNeedInitialSettle)
					{
						if (USkeletalMeshComponent* LiveGSkel = Cast<USkeletalMeshComponent>(WeakGarmentSkinned.Get()); IsValid(LiveGSkel))
						{
							StepSkelClothComp(LiveGSkel, SubDt);
							LiveGSkel->MarkRenderDynamicDataDirty();
						}
						else if (USkinnedMeshComponent* LiveGChaos = WeakGarmentSkinned.Get(); IsValid(LiveGChaos) && IsChaosClothComponent(LiveGChaos))
						{
							FScopedIntCVarOverrides LocalWait(/*bInFlushBeforeAndAfter=*/false);
							LocalWait.OverrideInt(TEXT("p.ClothPhysics.WaitForParallelClothTask"), 1);
							static_cast<UActorComponent*>(LiveGChaos)->TickComponent(SubDt, LEVELTICK_All, nullptr);
							if (IsValid(LiveGChaos)) LiveGChaos->MarkRenderDynamicDataDirty();
						}
					}
					if (bNeedBeltSettle)
					{
						if (USkeletalMeshComponent* LiveBSkel = Cast<USkeletalMeshComponent>(WeakBeltSkinned.Get()); IsValid(LiveBSkel))
						{
							StepSkelClothComp(LiveBSkel, SubDt);
							LiveBSkel->MarkRenderDynamicDataDirty();
						}
						else if (USkinnedMeshComponent* LiveBChaos = WeakBeltSkinned.Get(); IsValid(LiveBChaos) && IsChaosClothComponent(LiveBChaos))
						{
							FScopedIntCVarOverrides LocalWait(/*bInFlushBeforeAndAfter=*/false);
							LocalWait.OverrideInt(TEXT("p.ClothPhysics.WaitForParallelClothTask"), 1);
							static_cast<UActorComponent*>(LiveBChaos)->TickComponent(SubDt, LEVELTICK_All, nullptr);
							if (IsValid(LiveBChaos)) LiveBChaos->MarkRenderDynamicDataDirty();
						}
					}
				}
				if (UWorld* W = WeakWorld.Get(); IsValid(W))
				{
					W->SendAllEndOfFrameUpdates();
				}
				FlushRenderingCommands();
			}
		}

		World = WeakWorld.Get();
		BodyComponent = WeakBodyPrim.Get();
		GarmentComponent = WeakGarmentPrim.Get();
		OptionalCinchBeltComponent = WeakBeltPrim.Get();
		CompanionFaceComp = WeakCompanionFace.Get();
		BodySkinned = Cast<USkinnedMeshComponent>(BodyComponent);
		GarmentSkinned = Cast<USkinnedMeshComponent>(GarmentComponent);
		if (!IsValid(World) || !IsValid(BodyComponent) || !IsValid(GarmentComponent))
		{
			Report.bSuccess = false;
			Report.bPassed = false;
			Report.FailureCode = TEXT("DRAPE_COMPONENT_DESTROYED");
			Report.FailureCodes.Add(TEXT("DRAPE_COMPONENT_DESTROYED"));
			Report.SummaryLog = TEXT("[AgentDataOptics — Drape] Failed: World, BodyComponent, or GarmentComponent became invalid during simulation substeps.");
			return Report;
		}

		const int32 SafeRes = FMath::Clamp(Config.Resolution, 128, 1024);
		FCaptureSession Session(World, SafeRes);
		TArray<UPrimitiveComponent*> SessionComps;
		SessionComps.Add(BodyComponent);
		if (IsValid(CompanionFaceComp)) SessionComps.AddUnique(CompanionFaceComp);
		SessionComps.AddUnique(GarmentComponent);
		if (IsValid(OptionalCinchBeltComponent)) SessionComps.AddUnique(OptionalCinchBeltComponent);
		Session.PrepareFrameForComponents(SessionComps);

		// Dispatch Body and Face FGPUSkinCache strictly BEFORE Garment and BEFORE CaptureAovFrame so any active
		// GPU UMeshDeformer / FSceneViewExtension on Garment reads fresh current-frame Body/Face VRAM in both
		// numerical metrics and the rendered diagnostic strip AOVs!
		const FActualGpuMeshReadbackData* BodyGpu = nullptr;
		const FActualGpuMeshReadbackData* FaceGpu = nullptr;
		const FActualGpuMeshReadbackData* GarmentGpu = nullptr;
		DispatchAndReadBodyBeforeGarmentGpuGeometry(
			Session,
			BodyComponent,
			GarmentComponent,
			CompanionFaceComp,
			BodyGpu,
			GarmentGpu,
			&FaceGpu,
			/*bPrepareSession=*/false);
		BodyComponent = WeakBodyPrim.Get();
		GarmentComponent = WeakGarmentPrim.Get();
		OptionalCinchBeltComponent = WeakBeltPrim.Get();
		CompanionFaceComp = WeakCompanionFace.Get();
		BodySkinned = Cast<USkinnedMeshComponent>(BodyComponent);
		if (!IsValid(BodyComponent) || !IsValid(GarmentComponent))
		{
			Report.bSuccess = false;
			Report.bPassed = false;
			Report.FailureCode = TEXT("DRAPE_COMPONENT_DESTROYED");
			Report.FailureCodes.Add(TEXT("DRAPE_COMPONENT_DESTROYED"));
			Report.SummaryLog = TEXT("[AgentDataOptics — Drape] Failed: BodyComponent or GarmentComponent became invalid during GPU geometry dispatch.");
			return Report;
		}
		const FActualGpuMeshReadbackData* BeltGpu = IsValid(OptionalCinchBeltComponent) ? Session.GetOrReadGeometry(OptionalCinchBeltComponent) : nullptr;

		// Derive character-intrinsic World axes (Up, Left, Fwd) from skeleton landmarks
		FVector UpAxis = BodyComponent->GetComponentTransform().GetUnitAxis(EAxis::Z).GetSafeNormal();
		FVector LeftAxis = BodyComponent->GetComponentTransform().GetUnitAxis(EAxis::X).GetSafeNormal();
		FVector FwdAxis = BodyComponent->GetComponentTransform().GetUnitAxis(EAxis::Y).GetSafeNormal();
		if (UpAxis.IsNearlyZero()) UpAxis = FVector::UpVector;
		if (LeftAxis.IsNearlyZero()) LeftAxis = FVector::ForwardVector;
		if (FwdAxis.IsNearlyZero()) FwdAxis = FVector::RightVector;
		FVector WorldOrigin = BodyComponent->GetComponentLocation();
		bool bOriginIsPelvis = false;

		if (BodySkinned)
		{
			FHumanoidSkeletonLandmarks LM;
			ResolveHumanoidSkeletonLandmarks(BodySkinned, LM, true);
			if (LM.bHasPelvis)
			{
				WorldOrigin = LM.PelvisLoc;
				bOriginIsPelvis = true;
			}
			if (LM.bHasPelvis && (LM.bHasNeck || LM.bHasSpineTop))
			{
				const FVector TopPt = LM.bHasNeck ? LM.NeckLoc : LM.SpineTopLoc;
				const FVector CandUp = (TopPt - LM.PelvisLoc).GetSafeNormal();
				if (!CandUp.IsNearlyZero()) UpAxis = CandUp;
			}
			if (LM.bHasClavicles || LM.bHasUpperArms)
			{
				const FVector RawLeft = LM.bHasClavicles ? (LM.ClavicleLLoc - LM.ClavicleRLoc) : (LM.UpperArmLLoc - LM.UpperArmRLoc);
				const FVector OrthoLeft = (RawLeft - UpAxis * FVector::DotProduct(RawLeft, UpAxis)).GetSafeNormal();
				if (!OrthoLeft.IsNearlyZero())
				{
					LeftAxis = OrthoLeft;
					const FVector CandFwd = FVector::CrossProduct(UpAxis, LeftAxis).GetSafeNormal();
					if (!CandFwd.IsNearlyZero()) FwdAxis = CandFwd;
				}
			}
		}

		const FBox CombinedBounds = BodyComponent->Bounds.GetBox() + GarmentComponent->Bounds.GetBox();
		const FVector BoundsCenter = CombinedBounds.IsValid ? CombinedBounds.GetCenter() : GarmentComponent->GetComponentLocation();
		const double BoundsRadius = CombinedBounds.IsValid ? FMath::Max(CombinedBounds.GetExtent().Size(), 25.0) : 95.0;
		const FVector ObliqueViewDir = (FwdAxis * 0.93 + LeftAxis * 0.36).GetSafeNormal();
		const double CamDistCm = FMath::Max(BoundsRadius * 2.35, 65.0);
		const FVector CamLoc = BoundsCenter + ObliqueViewDir * CamDistCm + UpAxis * (BoundsRadius * 0.08);
		const FRotator CamRot = (BoundsCenter - CamLoc).Rotation();
		constexpr float CamFovDeg = 36.0f;

		FAovFrame Aov;
		if (Session.HasHardwareRhi())
		{
			Session.CaptureAovFrame(SessionComps, CamLoc, CamRot, /*bOrthographic=*/false, CamFovDeg, /*bCaptureBaseColor=*/true, /*bCaptureHdrColor=*/true, Aov);
		}
		BodyComponent = WeakBodyPrim.Get();
		GarmentComponent = WeakGarmentPrim.Get();
		OptionalCinchBeltComponent = WeakBeltPrim.Get();
		CompanionFaceComp = WeakCompanionFace.Get();
		BodySkinned = Cast<USkinnedMeshComponent>(BodyComponent);
		if (!IsValid(BodyComponent) || !IsValid(GarmentComponent))
		{
			Report.bSuccess = false;
			Report.bPassed = false;
			Report.FailureCode = TEXT("DRAPE_COMPONENT_DESTROYED");
			Report.FailureCodes.Add(TEXT("DRAPE_COMPONENT_DESTROYED"));
			Report.SummaryLog = TEXT("[AgentDataOptics — Drape] Failed: BodyComponent or GarmentComponent became invalid during CaptureAovFrame.");
			return Report;
		}

		if (!BodyGpu || !GarmentGpu || BodyGpu->WorldPositions.Num() < 8 || GarmentGpu->WorldPositions.Num() < 8)
		{
			Report.bSuccess = false;
			Report.bPassed = false;
			Report.FailureCode = TEXT("DRAPE_INVALID_INPUT");
			Report.FailureCodes.Add(TEXT("DRAPE_INVALID_INPUT"));
			Report.SummaryLog = TEXT("[AgentDataOptics — Drape] Failed: unable to read valid Body or Garment GPU/world vertex buffers.");
			return Report;
		}

		if (!Session.HasHardwareRhi() && !Config.OptionalDiagnosticStripPngPath.IsEmpty())
		{
			TArray<const FActualGpuMeshReadbackData*> SoftMeshes = { BodyGpu, GarmentGpu };
			if (FaceGpu) SoftMeshes.Add(FaceGpu);
			if (BeltGpu) SoftMeshes.Add(BeltGpu);
			FCaptureSession::SoftwareRasterizeAovFrame(SoftMeshes, CamLoc, CamRot, /*bOrthographic=*/false, CamFovDeg, SafeRes, Aov);
		}
		else if (Session.HasHardwareRhi())
		{
			// Supplement sheer/translucent drape garments or belts into Aov depth & geometric normals while keeping live GPU HDR
			// and protecting opaque normal-mapped pixels on mixed components with a 0.25 cm bias!
			TArray<const FActualGpuMeshReadbackData*> PureTransDrapeGeoms;
			TArray<const FActualGpuMeshReadbackData*> MixedTransDrapeGeoms;
			auto CollectDrapeTrans = [&](UPrimitiveComponent* Comp, const FActualGpuMeshReadbackData* Geom)
			{
				if (IsValid(Comp) && Geom && Geom->Indices.Num() >= 3 && DoesComponentUseAnyTranslucentMaterial(Comp))
				{
					(IsComponentPurelyTranslucentMaterial(Comp) ? PureTransDrapeGeoms : MixedTransDrapeGeoms).Add(Geom);
				}
			};
			CollectDrapeTrans(GarmentComponent, GarmentGpu);
			CollectDrapeTrans(OptionalCinchBeltComponent, BeltGpu);
			CollectDrapeTrans(BodyComponent, BodyGpu);
			const float MaxDrapeD = static_cast<float>(CamDistCm + BoundsRadius * 4.0);
			if (PureTransDrapeGeoms.Num() > 0)
			{
				MergeSoftwareTranslucentIntoAovFrame(Aov, PureTransDrapeGeoms, CamLoc, CamRot, /*bOrthographic=*/false, CamFovDeg, SafeRes, MaxDrapeD, /*bPreserveExistingHdr=*/true, nullptr, 0.0f);
			}
			if (MixedTransDrapeGeoms.Num() > 0)
			{
				MergeSoftwareTranslucentIntoAovFrame(Aov, MixedTransDrapeGeoms, CamLoc, CamRot, /*bOrthographic=*/false, CamFovDeg, SafeRes, MaxDrapeD, /*bPreserveExistingHdr=*/true, nullptr, 0.25f);
			}
		}

		Report.bSuccess = true;
		Report.bUsedHardwareRhi = Session.HasHardwareRhi() && GarmentGpu->bReadFromGpuVram;

		auto IsValidVert = [](const FActualGpuMeshReadbackData& G, int32 v) -> bool
		{
			if (!G.WorldPositions.IsValidIndex(v)) return false;
			if (G.ValidSectionVertexMask.IsValidIndex(v) && !G.ValidSectionVertexMask[v]) return false;
			const FVector& P = G.WorldPositions[v];
			return FMath::IsFinite(P.X) && FMath::IsFinite(P.Y) && FMath::IsFinite(P.Z) && P.GetAbsMax() < 1.0e7;
		};

		double BodyMinElev = 1.0e18, BodyMaxElev = -1.0e18;
		double BodyMaxAbsLat = 8.0, BodyMaxAbsFwd = 8.0;
		for (int32 bv = 0; bv < BodyGpu->WorldPositions.Num(); ++bv)
		{
			if (!IsValidVert(*BodyGpu, bv)) continue;
			const FVector Rel = BodyGpu->WorldPositions[bv] - WorldOrigin;
			const double Lat = FVector::DotProduct(Rel, LeftAxis);
			const double Fwd = FVector::DotProduct(Rel, FwdAxis);
			const double Elev = FVector::DotProduct(Rel, UpAxis);
			BodyMinElev = FMath::Min(BodyMinElev, Elev);
			BodyMaxElev = FMath::Max(BodyMaxElev, Elev);
			BodyMaxAbsLat = FMath::Max(BodyMaxAbsLat, FMath::Abs(Lat));
			BodyMaxAbsFwd = FMath::Max(BodyMaxAbsFwd, FMath::Abs(Fwd));
		}
		if (FaceGpu)
		{
			for (int32 fv = 0; fv < FaceGpu->WorldPositions.Num(); ++fv)
			{
				if (!IsValidVert(*FaceGpu, fv)) continue;
				const double Elev = FVector::DotProduct(FaceGpu->WorldPositions[fv] - WorldOrigin, UpAxis);
				BodyMaxElev = FMath::Max(BodyMaxElev, Elev);
			}
		}
		if (BodyMinElev > BodyMaxElev)
		{
			BodyMinElev = -80.0;
			BodyMaxElev = 80.0;
		}
		const double BodySpanCm = FMath::Max(BodyMaxElev - BodyMinElev, 20.0);

		double GarmentMinElev = 1.0e18, GarmentMaxElev = -1.0e18;
		double GarmentMaxAbsLat = BodyMaxAbsLat, GarmentMaxAbsFwd = BodyMaxAbsFwd;
		for (int32 gv = 0; gv < GarmentGpu->WorldPositions.Num(); ++gv)
		{
			if (!IsValidVert(*GarmentGpu, gv)) continue;
			const FVector Rel = GarmentGpu->WorldPositions[gv] - WorldOrigin;
			const double Lat = FVector::DotProduct(Rel, LeftAxis);
			const double Fwd = FVector::DotProduct(Rel, FwdAxis);
			const double Elev = FVector::DotProduct(Rel, UpAxis);
			GarmentMinElev = FMath::Min(GarmentMinElev, Elev);
			GarmentMaxElev = FMath::Max(GarmentMaxElev, Elev);
			GarmentMaxAbsLat = FMath::Max(GarmentMaxAbsLat, FMath::Abs(Lat));
			GarmentMaxAbsFwd = FMath::Max(GarmentMaxAbsFwd, FMath::Abs(Fwd));
		}

		// Auto-locate peak anterior chest projection across [0.58..0.85] of BodySpanCm
		double BustElev = BodyMinElev + 0.72 * BodySpanCm;
		double BustMoundSepHalf = FMath::Clamp(BodyMaxAbsLat * 0.32, 5.5, 13.5);
		const double BustLowerRadiusCm = FMath::Clamp(BodySpanCm * 0.032, 3.2, 6.5);
		{
			const double ChestBandLo = BodyMinElev + 0.58 * BodySpanCm;
			const double ChestBandHi = BodyMinElev + 0.85 * BodySpanCm;
			double BestChestFwd = -1.0e18;
			for (int32 bv = 0; bv < BodyGpu->WorldPositions.Num(); ++bv)
			{
				if (!IsValidVert(*BodyGpu, bv)) continue;
				const FVector Rel = BodyGpu->WorldPositions[bv] - WorldOrigin;
				const double Elev = FVector::DotProduct(Rel, UpAxis);
				if (Elev < ChestBandLo || Elev > ChestBandHi) continue;
				const double Lat = FVector::DotProduct(Rel, LeftAxis);
				const double Fwd = FVector::DotProduct(Rel, FwdAxis);
				if (FMath::Abs(Lat) >= 2.0 && FMath::Abs(Lat) <= BodyMaxAbsLat * 0.75 && Fwd > BestChestFwd)
				{
					BestChestFwd = Fwd;
					BustElev = Elev;
					BustMoundSepHalf = FMath::Max(FMath::Abs(Lat), 4.5);
				}
			}
		}

		// Detect open-front coats/vests (zero anterior midline triangles spanning Lat == 0 across chest/waist)
		// and bifurcated trousers (left/right leg vertices present at mid-thigh with zero central bridge triangles).
		double MidThighElev = BodyMinElev + 0.36 * BodySpanCm;
		double ThighHalfSepCm = FMath::Clamp(BodyMaxAbsLat * 0.42, 6.5, 14.0);
		FVector ThighLeftCenter = WorldOrigin + LeftAxis * ThighHalfSepCm - UpAxis * (0.14 * BodySpanCm);
		FVector ThighRightCenter = WorldOrigin - LeftAxis * ThighHalfSepCm - UpAxis * (0.14 * BodySpanCm);
		if (BodySkinned)
		{
			FVector HipL = FVector::ZeroVector, HipR = FVector::ZeroVector, KneeL = FVector::ZeroVector, KneeR = FVector::ZeroVector;
			const bool bGotHipL = TryGetValidBoneWorldLocation(BodySkinned, TEXT("thigh_l"), HipL, true) ||
				TryGetValidBoneWorldLocation(BodySkinned, TEXT("LeftUpLeg"), HipL, true);
			const bool bGotHipR = TryGetValidBoneWorldLocation(BodySkinned, TEXT("thigh_r"), HipR, true) ||
				TryGetValidBoneWorldLocation(BodySkinned, TEXT("RightUpLeg"), HipR, true);
			const bool bGotKneeL = TryGetValidBoneWorldLocation(BodySkinned, TEXT("calf_l"), KneeL, true) ||
				TryGetValidBoneWorldLocation(BodySkinned, TEXT("LeftLeg"), KneeL, true);
			const bool bGotKneeR = TryGetValidBoneWorldLocation(BodySkinned, TEXT("calf_r"), KneeR, true) ||
				TryGetValidBoneWorldLocation(BodySkinned, TEXT("RightLeg"), KneeR, true);
			if (bGotHipL && bGotHipR && bGotKneeL && bGotKneeR)
			{
				ThighLeftCenter = FMath::Lerp(HipL, KneeL, 0.46f);
				ThighRightCenter = FMath::Lerp(HipR, KneeR, 0.46f);
				MidThighElev = 0.5 * (FVector::DotProduct(ThighLeftCenter - WorldOrigin, UpAxis) + FVector::DotProduct(ThighRightCenter - WorldOrigin, UpAxis));
				ThighHalfSepCm = FMath::Max(0.5 * FMath::Abs(FVector::DotProduct(ThighLeftCenter - ThighRightCenter, LeftAxis)), 5.5);
			}
		}

		{
			int32 ChestMidCrossingTris = 0;
			int32 ChestSideAnteriorTris = 0;
			int32 ThighCentralCurtainTris = 0;
			int32 ThighLateralLegTris = 0;
			for (int32 t = 0; t + 2 < GarmentGpu->Indices.Num(); t += 3)
			{
				const int32 I0 = static_cast<int32>(GarmentGpu->Indices[t]);
				const int32 I1 = static_cast<int32>(GarmentGpu->Indices[t + 1]);
				const int32 I2 = static_cast<int32>(GarmentGpu->Indices[t + 2]);
				if (!IsValidVert(*GarmentGpu, I0) || !IsValidVert(*GarmentGpu, I1) || !IsValidVert(*GarmentGpu, I2)) continue;
				const FVector R0 = GarmentGpu->WorldPositions[I0] - WorldOrigin;
				const FVector R1 = GarmentGpu->WorldPositions[I1] - WorldOrigin;
				const FVector R2 = GarmentGpu->WorldPositions[I2] - WorldOrigin;
				const FVector Cent = (R0 + R1 + R2) / 3.0;
				const double Elev = FVector::DotProduct(Cent, UpAxis);
				const double Fwd = FVector::DotProduct(Cent, FwdAxis);
				const double L0 = FVector::DotProduct(R0, LeftAxis);
				const double L1 = FVector::DotProduct(R1, LeftAxis);
				const double L2 = FVector::DotProduct(R2, LeftAxis);
				const double MinL = FMath::Min3(L0, L1, L2);
				const double MaxL = FMath::Max3(L0, L1, L2);
				if (FMath::Abs(Elev - BustElev) <= 6.0 && Fwd > 0.5)
				{
					if (FMath::Abs(FVector::DotProduct(Cent, LeftAxis)) >= BustMoundSepHalf * 0.45) ++ChestSideAnteriorTris;
					if (MinL <= 0.8 && MaxL >= -0.8 && (MaxL - MinL) <= BustMoundSepHalf * 1.4) ++ChestMidCrossingTris;
				}
				if (FMath::Abs(Elev - MidThighElev) <= 4.5)
				{
					const double CentAbsLat = FMath::Abs(FVector::DotProduct(Cent, LeftAxis));
					if (CentAbsLat >= ThighHalfSepCm * 0.45) ++ThighLateralLegTris;
					if (CentAbsLat <= ThighHalfSepCm * 0.22 && FMath::Abs(Fwd) >= ThighHalfSepCm * 0.30) ++ThighCentralCurtainTris;
				}
			}
			Report.bDetectedOpenVerticalFront = (ChestSideAnteriorTris >= 8 && ChestMidCrossingTris == 0);
			Report.bDetectedBifurcatedLowerGarment = (ThighLateralLegTris >= 16 && ThighCentralCurtainTris == 0);
		}

		// 1. Two-Sided Woven Sternum Bridge (Vacuum Cleft < MinExpected AND Outward Convex Bow > MaxAllowed)
		const double BustSlabHalfCm = FMath::Clamp(BodySpanCm * 0.024, 1.8, 3.8);
		TArray<float> BodySternumFwds, BodyLeftMoundFwds, BodyRightMoundFwds;
		for (int32 bv = 0; bv < BodyGpu->WorldPositions.Num(); ++bv)
		{
			if (!IsValidVert(*BodyGpu, bv)) continue;
			if (BodyGpu->WorldNormals.IsValidIndex(bv) && FVector::DotProduct(BodyGpu->WorldNormals[bv], FwdAxis) < 0.05) continue;
			const FVector Rel = BodyGpu->WorldPositions[bv] - WorldOrigin;
			const double Elev = FVector::DotProduct(Rel, UpAxis);
			if (FMath::Abs(Elev - BustElev) > BustSlabHalfCm) continue;
			const double Lat = FVector::DotProduct(Rel, LeftAxis);
			const float Fwd = static_cast<float>(FVector::DotProduct(Rel, FwdAxis));
			if (FMath::Abs(Lat) <= BustMoundSepHalf * 0.30) BodySternumFwds.Add(Fwd);
			else if (Lat >= BustMoundSepHalf * 0.55 && Lat <= BustMoundSepHalf * 1.45) BodyLeftMoundFwds.Add(Fwd);
			else if (Lat <= -BustMoundSepHalf * 0.55 && Lat >= -BustMoundSepHalf * 1.45) BodyRightMoundFwds.Add(Fwd);
		}

		DrapeAndLayeringInternal::FDrapeCrossSectionVizData Viz;
		Viz.WorldOrigin = WorldOrigin;
		Viz.LeftAxis = LeftAxis;
		Viz.FwdAxis = FwdAxis;
		Viz.UpAxis = UpAxis;
		Viz.BodyMinElev = BodyMinElev;
		Viz.BodyMaxElev = BodyMaxElev;
		Viz.BustSliceElev = BustElev;
		Viz.MidThighSliceElev = MidThighElev;
		Viz.HalfSpanLatCm = FMath::Min(GarmentMaxAbsLat, BodyMaxAbsLat * 1.65);
		Viz.HalfSpanFwdCm = FMath::Min(GarmentMaxAbsFwd, FMath::Max(BodyMaxAbsFwd * 1.85, 16.0));

		bool bFailedWovenSternumCleft = false;
		bool bFailedSternumOutwardBow = false;
		if (BodyLeftMoundFwds.Num() >= 2 && BodyRightMoundFwds.Num() >= 2)
		{
			const float BodyPeakL = DrapeAndLayeringInternal::EvaluateSortedPercentile(BodyLeftMoundFwds, 0.92f);
			const float BodyPeakR = DrapeAndLayeringInternal::EvaluateSortedPercentile(BodyRightMoundFwds, 0.92f);
			const float BodySternumFwd = (BodySternumFwds.Num() > 0)
				? DrapeAndLayeringInternal::EvaluateSortedPercentile(BodySternumFwds, 0.70f)
				: (0.5f * (BodyPeakL + BodyPeakR) - 2.5f);
			const float BodyValleyDepthCm = 0.5f * (BodyPeakL + BodyPeakR) - BodySternumFwd;

			TArray<float> ClothCenterFwds, ClothLeftFwds, ClothRightFwds;
			TArray<float> ClothUpperBridgeFwds, ClothMidBridgeFwds, ClothLowerBridgeFwds;
			for (int32 gv = 0; gv < GarmentGpu->WorldPositions.Num(); ++gv)
			{
				if (!IsValidVert(*GarmentGpu, gv)) continue;
				if (GarmentGpu->WorldNormals.IsValidIndex(gv) && FVector::DotProduct(GarmentGpu->WorldNormals[gv], FwdAxis) < 0.05) continue;
				const FVector Rel = GarmentGpu->WorldPositions[gv] - WorldOrigin;
				const double Elev = FVector::DotProduct(Rel, UpAxis);
				const double Lat = FVector::DotProduct(Rel, LeftAxis);
				const float Fwd = static_cast<float>(FVector::DotProduct(Rel, FwdAxis));
				if (Fwd < BodySternumFwd - 2.0f) continue;

				if (FMath::Abs(Lat) <= BustMoundSepHalf * 0.32)
				{
					const double DE = Elev - BustElev;
					if (FMath::Abs(DE) <= BustSlabHalfCm) ClothCenterFwds.Add(Fwd);
					if (DE >= BustSlabHalfCm * 0.45 && DE <= BustSlabHalfCm * 1.45) ClothUpperBridgeFwds.Add(Fwd);
					else if (FMath::Abs(DE) <= BustSlabHalfCm * 0.45) ClothMidBridgeFwds.Add(Fwd);
					else if (DE <= -BustSlabHalfCm * 0.45 && DE >= -BustSlabHalfCm * 1.45) ClothLowerBridgeFwds.Add(Fwd);
				}
				if (FMath::Abs(Elev - BustElev) <= BustSlabHalfCm)
				{
					if (Lat >= BustMoundSepHalf * 0.55 && Lat <= BustMoundSepHalf * 1.45) ClothLeftFwds.Add(Fwd);
					else if (Lat <= -BustMoundSepHalf * 0.55 && Lat >= -BustMoundSepHalf * 1.45) ClothRightFwds.Add(Fwd);
				}
			}

			if (BodyValleyDepthCm >= 1.10f && ClothCenterFwds.Num() >= 2 && ClothLeftFwds.Num() >= 2 && ClothRightFwds.Num() >= 2)
			{
				const float ClothCrestL = DrapeAndLayeringInternal::EvaluateSortedPercentile(ClothLeftFwds, 0.90f);
				const float ClothCrestR = DrapeAndLayeringInternal::EvaluateSortedPercentile(ClothRightFwds, 0.90f);
				const float CrestChordFwd = 0.5f * (ClothCrestL + ClothCrestR);
				const float ClothCenterFwd = DrapeAndLayeringInternal::EvaluateSortedPercentile(ClothCenterFwds, 0.55f);
				const float ClothCenterP90Fwd = DrapeAndLayeringInternal::EvaluateSortedPercentile(ClothCenterFwds, 0.90f);
				const float Denom = FMath::Max(CrestChordFwd - BodySternumFwd, 0.60f);
				Report.SternumBridgeSpanRatio = FMath::Clamp((ClothCenterFwd - BodySternumFwd) / Denom, 0.0f, 1.60f);
				Report.SternumBridgeOutwardBowMm = FMath::Max(0.0f, (ClothCenterP90Fwd - CrestChordFwd) * 10.0f);

				if (ClothUpperBridgeFwds.Num() >= 1 && ClothMidBridgeFwds.Num() >= 1 && ClothLowerBridgeFwds.Num() >= 1)
				{
					const float UpF = DrapeAndLayeringInternal::EvaluateSortedPercentile(ClothUpperBridgeFwds, 0.75f);
					const float MidF = DrapeAndLayeringInternal::EvaluateSortedPercentile(ClothMidBridgeFwds, 0.75f);
					const float LoF = DrapeAndLayeringInternal::EvaluateSortedPercentile(ClothLowerBridgeFwds, 0.75f);
					Report.SternumBridgeMidSaddleMm = FMath::Max(0.0f, (0.5f * (UpF + LoF) - MidF) * 10.0f);
				}

				Viz.bHasBustSlice = true;
				Viz.BustChordLeftLat = BustMoundSepHalf;
				Viz.BustChordLeftFwd = ClothCrestL;
				Viz.BustChordRightLat = -BustMoundSepHalf;
				Viz.BustChordRightFwd = ClothCrestR;

				if (!Report.bDetectedOpenVerticalFront)
				{
					if (Config.MinExpectedWovenSternumBridgeRatio > 0.0f &&
						Report.SternumBridgeSpanRatio < Config.MinExpectedWovenSternumBridgeRatio)
					{
						bFailedWovenSternumCleft = true;
					}
					if (Config.MaxAllowedSternumBridgeSpanRatio > 0.0f &&
						(Report.SternumBridgeSpanRatio > Config.MaxAllowedSternumBridgeSpanRatio ||
						 (Config.MaxAllowedSternumBridgeOutwardBowMm > 0.0f &&
						  Report.SternumBridgeOutwardBowMm > Config.MaxAllowedSternumBridgeOutwardBowMm &&
						  Report.SternumBridgeSpanRatio > 1.02f)))
					{
						bFailedSternumOutwardBow = true;
					}
				}
			}
		}

		// 2. Underbust Drape-Lip Departure Angle
		const double DrapeLipElev = BustElev - BustLowerRadiusCm * 0.55;
		Viz.LipOrCinchSliceElev = DrapeLipElev - 3.0;
		bool bFailedUnderbustShrinkWrap = false;
		if (GarmentMaxElev >= BustElev && GarmentMinElev <= DrapeLipElev - 8.0)
		{
			TArray<float> LipUpperFwds, LipLowerFwds;
			double UpperElevSum = 0.0, LowerElevSum = 0.0;
			for (int32 gv = 0; gv < GarmentGpu->WorldPositions.Num(); ++gv)
			{
				if (!IsValidVert(*GarmentGpu, gv)) continue;
				if (GarmentGpu->WorldNormals.IsValidIndex(gv) && FVector::DotProduct(GarmentGpu->WorldNormals[gv], FwdAxis) < 0.10) continue;
				const FVector Rel = GarmentGpu->WorldPositions[gv] - WorldOrigin;
				const double Lat = FVector::DotProduct(Rel, LeftAxis);
				if (FMath::Abs(Lat) > BustMoundSepHalf * 1.25) continue;
				const double Elev = FVector::DotProduct(Rel, UpAxis);
				const float Fwd = static_cast<float>(FVector::DotProduct(Rel, FwdAxis));
				if (Fwd <= 0.0f) continue;
				if (Elev >= DrapeLipElev - 1.5 && Elev <= DrapeLipElev + 0.8)
				{
					LipUpperFwds.Add(Fwd);
					UpperElevSum += Elev;
				}
				else if (Elev >= DrapeLipElev - 6.8 && Elev <= DrapeLipElev - 4.0)
				{
					LipLowerFwds.Add(Fwd);
					LowerElevSum += Elev;
				}
			}
			if (LipUpperFwds.Num() >= 4 && LipLowerFwds.Num() >= 4)
			{
				const double MeanUpperE = UpperElevSum / static_cast<double>(LipUpperFwds.Num());
				const double MeanLowerE = LowerElevSum / static_cast<double>(LipLowerFwds.Num());
				const float UpperP85 = DrapeAndLayeringInternal::EvaluateSortedPercentile(LipUpperFwds, 0.85f);
				const float LowerP85 = DrapeAndLayeringInternal::EvaluateSortedPercentile(LipLowerFwds, 0.85f);
				const double DropZ = FMath::Max(MeanUpperE - MeanLowerE, 3.0);
				const double InwardTuckCm = FMath::Max(0.0, static_cast<double>(UpperP85 - LowerP85));
				Report.UnderbustLipDepartureDeg = static_cast<float>(FMath::RadiansToDegrees(FMath::Atan2(InwardTuckCm, DropZ)));

				if (OptionalCinchBeltComponent == nullptr && !Report.bDetectedOpenVerticalFront &&
					Config.MaxAllowedUnbeltedLipDepartureDeg > 0.0f &&
					Report.UnderbustLipDepartureDeg > Config.MaxAllowedUnbeltedLipDepartureDeg)
				{
					bFailedUnderbustShrinkWrap = true;
				}
			}
		}

		// 2a. Sub-Apex Flat Overextension Wedge, Break-Off Corner & Upper-Bust Silhouette Faceting Scan
		// Uses world-gravity-plumb forward axis (PlumbFwd perpendicular to WorldZ) so natural 5-6 deg forward
		// walking torso lean never false-fires as forward sub-apex overextension, and requires >= 3 samples per
		// overlapping vertical slab to reject single-vertex outlier noise!
		bool bFailedSubApexFlatWedge = false;
		if (!Report.bDetectedOpenVerticalFront && GarmentMaxElev >= BustElev + 2.0 && GarmentMinElev <= BustElev - 8.0)
		{
			const FVector PlumbUp = FVector::UpVector;
			FVector PlumbFwd = (FwdAxis - PlumbUp * FVector::DotProduct(FwdAxis, PlumbUp)).GetSafeNormal();
			if (PlumbFwd.IsNearlyZero()) PlumbFwd = FwdAxis;

			const double MeridianStepCm = 1.0;
			const double SliceHalfHeightCm = 1.35; // overlapping slab guarantees >= 3 samples even on 2.5 cm coarse rings
			constexpr int32 NumMeridSlices = 14; // [BustElev + 5.0 cm .. BustElev - 9.0 cm]
			const double MeridTopElev = BustElev + 5.0;
			const int32 ApexSliceIdx = 5; // slice centered right at BustElev
			for (int32 Side = 0; Side < 2; ++Side)
			{
				const double TargetLat = (Side == 0) ? BustMoundSepHalf : -BustMoundSepHalf;
				TArray<float> GSliceFwds[NumMeridSlices];
				TArray<float> BSliceFwds[NumMeridSlices];
				for (int32 gv = 0; gv < GarmentGpu->WorldPositions.Num(); ++gv)
				{
					if (!IsValidVert(*GarmentGpu, gv)) continue;
					if (GarmentGpu->WorldNormals.IsValidIndex(gv) && FVector::DotProduct(GarmentGpu->WorldNormals[gv], FwdAxis) < 0.08) continue;
					const FVector Rel = GarmentGpu->WorldPositions[gv] - WorldOrigin;
					if (FMath::Abs(FVector::DotProduct(Rel, LeftAxis) - TargetLat) > 3.0) continue;
					const double Elev = FVector::DotProduct(Rel, UpAxis);
					if (Elev > MeridTopElev + SliceHalfHeightCm || Elev < MeridTopElev - NumMeridSlices * MeridianStepCm - SliceHalfHeightCm) continue;
					const float Fwd = static_cast<float>(FVector::DotProduct(Rel, PlumbFwd));
					if (Fwd <= 0.5f) continue;
					for (int32 s = 0; s < NumMeridSlices; ++s)
					{
						const double CenterE = MeridTopElev - (static_cast<double>(s) + 0.5) * MeridianStepCm;
						if (FMath::Abs(Elev - CenterE) <= SliceHalfHeightCm)
						{
							GSliceFwds[s].Add(Fwd);
						}
					}
				}
				for (int32 bv = 0; bv < BodyGpu->WorldPositions.Num(); ++bv)
				{
					if (!IsValidVert(*BodyGpu, bv)) continue;
					if (BodyGpu->WorldNormals.IsValidIndex(bv) && FVector::DotProduct(BodyGpu->WorldNormals[bv], FwdAxis) < 0.08) continue;
					const FVector Rel = BodyGpu->WorldPositions[bv] - WorldOrigin;
					if (FMath::Abs(FVector::DotProduct(Rel, LeftAxis) - TargetLat) > 3.0) continue;
					const double Elev = FVector::DotProduct(Rel, UpAxis);
					if (Elev > MeridTopElev + SliceHalfHeightCm || Elev < MeridTopElev - NumMeridSlices * MeridianStepCm - SliceHalfHeightCm) continue;
					const float Fwd = static_cast<float>(FVector::DotProduct(Rel, PlumbFwd));
					if (Fwd <= 0.5f) continue;
					for (int32 s = 0; s < NumMeridSlices; ++s)
					{
						const double CenterE = MeridTopElev - (static_cast<double>(s) + 0.5) * MeridianStepCm;
						if (FMath::Abs(Elev - CenterE) <= SliceHalfHeightCm)
						{
							BSliceFwds[s].Add(Fwd);
						}
					}
				}

				float GFwd[NumMeridSlices] = {}, BFwd[NumMeridSlices] = {};
				bool GOk[NumMeridSlices] = {}, BOk[NumMeridSlices] = {};
				for (int32 s = 0; s < NumMeridSlices; ++s)
				{
					if (GSliceFwds[s].Num() >= 3) { GFwd[s] = DrapeAndLayeringInternal::EvaluateSortedPercentile(GSliceFwds[s], 0.90f); GOk[s] = true; }
					if (BSliceFwds[s].Num() >= 3) { BFwd[s] = DrapeAndLayeringInternal::EvaluateSortedPercentile(BSliceFwds[s], 0.90f); BOk[s] = true; }
				}

				// Locate true live body meridian peak (in case BustElev is slightly offset from this breast's peak)
				int32 BodyPeakS = ApexSliceIdx;
				float BestBodyPeakF = -1.0e9f;
				for (int32 s = 2; s <= 7; ++s)
				{
					if (BOk[s] && BFwd[s] > BestBodyPeakF) { BestBodyPeakF = BFwd[s]; BodyPeakS = s; }
				}
				if (!GOk[BodyPeakS] || !BOk[BodyPeakS]) continue;
				const float ApexGarmentFwd = GFwd[BodyPeakS];
				const float ApexStandoffCm = GFwd[BodyPeakS] - BFwd[BodyPeakS];

				// Upper bust silhouette polygon faceting check above BodyPeakS
				for (int32 s = 1; s < BodyPeakS; ++s)
				{
					if (!GOk[s - 1] || !GOk[s] || !GOk[s + 1]) continue;
					const FVector2D V0(GFwd[s] - GFwd[s - 1], -MeridianStepCm);
					const FVector2D V1(GFwd[s + 1] - GFwd[s], -MeridianStepCm);
					const double D = FMath::Clamp(FVector2D::DotProduct(V0.GetSafeNormal(), V1.GetSafeNormal()), -1.0, 1.0);
					const float TurnDeg = static_cast<float>(FMath::RadiansToDegrees(FMath::Acos(D)));
					Report.UpperBustSilhouetteFacetMaxDeg = FMath::Max(Report.UpperBustSilhouetteFacetMaxDeg, TurnDeg);
				}

				// Sub-apex forward overextension & sharp inward break-off corner directly below BodyPeakS (<= 6.0 cm)
				float SideBestOverExtMm = 0.0f;
				float SideBestRampMm = 0.0f;
				float SideBestCornerDeg = 0.0f;
				int32 WorstCornerS = BodyPeakS;
				for (int32 s = BodyPeakS + 1; s < NumMeridSlices - 1; ++s)
				{
					if (!GOk[s]) continue;
					const double BelowCm = static_cast<double>(s - BodyPeakS) * MeridianStepCm;
					if (BelowCm > 6.0) break;
					// Forward extension past the apex itself while body is already curving back inward!
					const float OverExtMm = FMath::Max(0.0f, (GFwd[s] - ApexGarmentFwd) * 10.0f);
					SideBestOverExtMm = FMath::Max(SideBestOverExtMm, OverExtMm);
					if (BOk[s] && BFwd[s] < BestBodyPeakF - 0.35f)
					{
						const float CurStandoffCm = GFwd[s] - BFwd[s];
						const float RampMm = FMath::Max(0.0f, (CurStandoffCm - ApexStandoffCm) * 10.0f);
						SideBestRampMm = FMath::Max(SideBestRampMm, RampMm);
					}
					// Sharp inward break-off corner: cloth goes straight/forward into s, then snaps abruptly backward at s+1!
					if (GOk[s - 1] && GOk[s + 1])
					{
						const float SlopeIn = GFwd[s] - GFwd[s - 1];
						const float SlopeOut = GFwd[s + 1] - GFwd[s];
						if (SlopeIn >= -0.15f && SlopeOut < -0.35f)
						{
							const FVector2D VIn(SlopeIn, -MeridianStepCm);
							const FVector2D VOut(SlopeOut, -MeridianStepCm);
							const double D = FMath::Clamp(FVector2D::DotProduct(VIn.GetSafeNormal(), VOut.GetSafeNormal()), -1.0, 1.0);
							const float CornerDeg = static_cast<float>(FMath::RadiansToDegrees(FMath::Acos(D)));
							if (CornerDeg > SideBestCornerDeg)
							{
								SideBestCornerDeg = CornerDeg;
								WorstCornerS = s;
							}
						}
					}
				}
				Report.SubApexForwardOverextensionMm = FMath::Max(Report.SubApexForwardOverextensionMm, SideBestOverExtMm);
				Report.SubApexWedgeStandoffRampMm = FMath::Max(Report.SubApexWedgeStandoffRampMm, SideBestRampMm);
				Report.SubApexBreakOffCornerDeg = FMath::Max(Report.SubApexBreakOffCornerDeg, SideBestCornerDeg);

				const bool bOverExtTripped = (Config.MaxAllowedSubApexOverextensionMm > 0.0f && SideBestOverExtMm > Config.MaxAllowedSubApexOverextensionMm);
				const bool bWedgeCornerTripped = (OptionalCinchBeltComponent == nullptr &&
					Config.MaxAllowedSubApexBreakCornerDeg > 0.0f && SideBestRampMm >= 8.0f && SideBestCornerDeg > Config.MaxAllowedSubApexBreakCornerDeg);
				if (bOverExtTripped || bWedgeCornerTripped)
				{
					bFailedSubApexFlatWedge = true;
					FOpticsVertexOffender Off;
					Off.IssueType = TEXT("SUB_APEX_FLAT_WEDGE");
					Off.RegionName = (Side == 0) ? TEXT("LeftBustSubApex") : TEXT("RightBustSubApex");
					const double CornerElev = MeridTopElev - (static_cast<double>(WorstCornerS) + 0.5) * MeridianStepCm;
					Off.LocationCm = WorldOrigin + LeftAxis * TargetLat + UpAxis * CornerElev + PlumbFwd * static_cast<double>(GFwd[WorstCornerS]);
					Off.SeverityMm = FMath::Max(SideBestOverExtMm, SideBestRampMm);
					Off.SecondaryMetricMm = SideBestCornerDeg;
					Off.Detail = FString::Printf(
						TEXT("%s OverExt=%.1fmm StandoffRamp=%.1fmm BreakCorner=%.1fdeg UpperFacet=%.1fdeg"),
						*Off.RegionName, SideBestOverExtMm, SideBestRampMm, SideBestCornerDeg, Report.UpperBustSilhouetteFacetMaxDeg);
					Report.TopOffenders.Add(MoveTemp(Off));
				}
			}
		}

		// 2b. Anterior Waist / Abdomen Outward Pouch Buckle & Lower Overhang Fold-Lip Scan
		// Catches horizontal protruding midriff pouches with sharp backward folds above the lower belly (which
		// UnderbustLipDepartureDeg clamps to 0 deg because pouch LowerFwd > UpperFwd!).
		bool bFailedWaistPouchBuckle = false;
		if (OptionalCinchBeltComponent != nullptr || Report.bDetectedOpenVerticalFront)
		{
			// Clear any mid-walk sampled waist pouch telemetry on belted or open-front garments
			Report.WaistPouchOutwardBulgeMm = 0.0f;
			Report.WaistPouchBottomLipDeg = 0.0f;
		}
		const double PelvisElev = bOriginIsPelvis ? 0.0 : (BodyMinElev + 0.50 * BodySpanCm);
		const double WaistBandTop = BustElev - FMath::Max(BustLowerRadiusCm * 1.65, 5.5);
		const double WaistBandBot = FMath::Max(BodyMinElev + 2.0, FMath::Min(PelvisElev - 4.0, WaistBandTop - 18.0));
		if (OptionalCinchBeltComponent == nullptr && !Report.bDetectedOpenVerticalFront &&
			GarmentMaxElev >= BustElev && GarmentMinElev <= WaistBandBot + 6.0 &&
			WaistBandTop - WaistBandBot >= 10.0)
		{
			{
				constexpr int32 NumWaistSlices = 12;
				const double SliceStepCm = (WaistBandTop - WaistBandBot) / static_cast<double>(NumWaistSlices);
				TArray<TArray<float>> WaistSliceFwds;
				WaistSliceFwds.SetNum(NumWaistSlices);
				for (int32 gv = 0; gv < GarmentGpu->WorldPositions.Num(); ++gv)
				{
					if (!IsValidVert(*GarmentGpu, gv)) continue;
					if (GarmentGpu->WorldNormals.IsValidIndex(gv) && FVector::DotProduct(GarmentGpu->WorldNormals[gv], FwdAxis) < 0.05) continue;
					const FVector Rel = GarmentGpu->WorldPositions[gv] - WorldOrigin;
					const double Lat = FVector::DotProduct(Rel, LeftAxis);
					if (FMath::Abs(Lat) > BustMoundSepHalf * 1.25) continue;
					const double Elev = FVector::DotProduct(Rel, UpAxis);
					if (Elev < WaistBandBot || Elev > WaistBandTop) continue;
					const float Fwd = static_cast<float>(FVector::DotProduct(Rel, FwdAxis));
					if (Fwd <= 0.0f) continue;
					const int32 SIdx = FMath::Clamp(FMath::FloorToInt((WaistBandTop - Elev) / SliceStepCm), 0, NumWaistSlices - 1);
					WaistSliceFwds[SIdx].Add(Fwd);
				}

				TArray<float> SliceP85;
				TArray<bool> SliceValid;
				SliceP85.Init(0.0f, NumWaistSlices);
				SliceValid.Init(false, NumWaistSlices);
				for (int32 si = 0; si < NumWaistSlices; ++si)
				{
					if (WaistSliceFwds[si].Num() >= 3)
					{
						SliceP85[si] = DrapeAndLayeringInternal::EvaluateSortedPercentile(WaistSliceFwds[si], 0.85f);
						SliceValid[si] = true;
					}
				}

				// Also measure anterior Body abdomen profile in the same slices so skin-tight shirts over natural
				// rounded/stout body anatomy never false-fire as excess cloth waist pouching!
				TArray<TArray<float>> BodyWaistSliceFwds;
				BodyWaistSliceFwds.SetNum(NumWaistSlices);
				for (int32 bv = 0; bv < BodyGpu->WorldPositions.Num(); ++bv)
				{
					if (!IsValidVert(*BodyGpu, bv)) continue;
					if (BodyGpu->WorldNormals.IsValidIndex(bv) && FVector::DotProduct(BodyGpu->WorldNormals[bv], FwdAxis) < 0.05) continue;
					const FVector Rel = BodyGpu->WorldPositions[bv] - WorldOrigin;
					if (FMath::Abs(FVector::DotProduct(Rel, LeftAxis)) > BustMoundSepHalf * 1.25) continue;
					const double Elev = FVector::DotProduct(Rel, UpAxis);
					if (Elev < WaistBandBot || Elev > WaistBandTop) continue;
					const float Fwd = static_cast<float>(FVector::DotProduct(Rel, FwdAxis));
					if (Fwd <= 0.0f) continue;
					const int32 SIdx = FMath::Clamp(FMath::FloorToInt((WaistBandTop - Elev) / SliceStepCm), 0, NumWaistSlices - 1);
					BodyWaistSliceFwds[SIdx].Add(Fwd);
				}
				TArray<float> BodySliceP85;
				TArray<bool> BodySliceValid;
				BodySliceP85.Init(0.0f, NumWaistSlices);
				BodySliceValid.Init(false, NumWaistSlices);
				for (int32 si = 0; si < NumWaistSlices; ++si)
				{
					if (BodyWaistSliceFwds[si].Num() >= 3)
					{
						BodySliceP85[si] = DrapeAndLayeringInternal::EvaluateSortedPercentile(BodyWaistSliceFwds[si], 0.85f);
						BodySliceValid[si] = true;
					}
				}

				int32 FirstValid = INDEX_NONE, LastValid = INDEX_NONE;
				for (int32 si = 0; si < NumWaistSlices; ++si)
				{
					if (SliceValid[si])
					{
						if (FirstValid == INDEX_NONE) FirstValid = si;
						LastValid = si;
					}
				}
				if (FirstValid != INDEX_NONE && LastValid >= FirstValid + 3)
				{
					for (int32 si = FirstValid + 1; si < LastValid; ++si)
					{
						if (!SliceValid[si]) continue;
						// Find nearest-valley minimum above and below si so a true protruding waist pouch is measured
						// cleanly even when upper bust or lower hip curves differ in baseline projection, while smooth
						// monotonic drapes from bust to waist always score 0 mm!
						int32 MinAboveIdx = INDEX_NONE;
						for (int32 sa = FirstValid; sa < si; ++sa)
						{
							if (SliceValid[sa] && (MinAboveIdx == INDEX_NONE || SliceP85[sa] < SliceP85[MinAboveIdx]))
							{
								MinAboveIdx = sa;
							}
						}
						int32 MinBelowIdx = INDEX_NONE;
						for (int32 sb = si + 1; sb <= LastValid; ++sb)
						{
							if (SliceValid[sb] && (MinBelowIdx == INDEX_NONE || SliceP85[sb] < SliceP85[MinBelowIdx]))
							{
								MinBelowIdx = sb;
							}
						}
						if (MinAboveIdx == INDEX_NONE || MinBelowIdx == INDEX_NONE) continue;
						if (SliceP85[si] <= SliceP85[MinAboveIdx] + 0.15f || SliceP85[si] <= SliceP85[MinBelowIdx] + 0.15f)
						{
							continue;
						}
						const float Alpha = static_cast<float>(si - MinAboveIdx) / static_cast<float>(MinBelowIdx - MinAboveIdx);
						const float ChordFwd = FMath::Lerp(SliceP85[MinAboveIdx], SliceP85[MinBelowIdx], Alpha);
						float OutBulgeMm = FMath::Max(0.0f, (SliceP85[si] - ChordFwd) * 10.0f);
						// Subtract any matching natural body-belly prominence so fitted garments over a rounded abdomen do not false-fire!
						if (BodySliceValid[si] && BodySliceValid[MinAboveIdx] && BodySliceValid[MinBelowIdx])
						{
							const float BodyChord = FMath::Lerp(BodySliceP85[MinAboveIdx], BodySliceP85[MinBelowIdx], Alpha);
							const float BodyBellyMm = FMath::Max(0.0f, (BodySliceP85[si] - BodyChord) * 10.0f);
							OutBulgeMm = FMath::Max(0.0f, OutBulgeMm - BodyBellyMm);
						}
						if (OutBulgeMm > Report.WaistPouchOutwardBulgeMm)
						{
							Report.WaistPouchOutwardBulgeMm = OutBulgeMm;
						}
						// Measure sharpest inward drop right beneath a protruding waist peak (over 1..2 slices downward)
						for (int32 sj = si + 1; sj <= FMath::Min(si + 2, LastValid); ++sj)
						{
							if (!SliceValid[sj]) continue;
							const double DropCm = static_cast<double>(sj - si) * SliceStepCm;
							const double InwardDropCm = static_cast<double>(SliceP85[si] - SliceP85[sj]);
							if (InwardDropCm > 0.35 && DropCm > 0.5)
							{
								const float LipDeg = static_cast<float>(FMath::RadiansToDegrees(FMath::Atan2(InwardDropCm, DropCm)));
								if (OutBulgeMm >= 6.0f)
								{
									Report.WaistPouchBottomLipDeg = FMath::Max(Report.WaistPouchBottomLipDeg, LipDeg);
								}
							}
						}
					}
				}

				// Also count anterior waist/abdomen downward/backward-folded overhang lip triangles (double-wall filtered via 2 cm spatial hash!)
				struct FWaistTriSample { FVector P0, P1, P2; FVector Cent; FVector Norm; };
				TArray<FWaistTriSample> OutwardWaistTris;
				TArray<FWaistTriSample> FoldCandidateTris;
				for (int32 t = 0; t + 2 < GarmentGpu->Indices.Num(); t += 3)
				{
					const int32 I0 = static_cast<int32>(GarmentGpu->Indices[t]);
					const int32 I1 = static_cast<int32>(GarmentGpu->Indices[t + 1]);
					const int32 I2 = static_cast<int32>(GarmentGpu->Indices[t + 2]);
					if (!IsValidVert(*GarmentGpu, I0) || !IsValidVert(*GarmentGpu, I1) || !IsValidVert(*GarmentGpu, I2)) continue;
					const FVector& P0 = GarmentGpu->WorldPositions[I0];
					const FVector& P1 = GarmentGpu->WorldPositions[I1];
					const FVector& P2 = GarmentGpu->WorldPositions[I2];
					const FVector Cent = (P0 + P1 + P2) / 3.0;
					const FVector Rel = Cent - WorldOrigin;
					const double Elev = FVector::DotProduct(Rel, UpAxis);
					if (Elev < WaistBandBot - 2.0 || Elev > WaistBandTop + 2.0) continue;
					const double Fwd = FVector::DotProduct(Rel, FwdAxis);
					const double LatAbs = FMath::Abs(FVector::DotProduct(Rel, LeftAxis));
					if (Fwd <= 0.5 || LatAbs > BustMoundSepHalf * 1.20) continue;
					const FVector TriN = FVector::CrossProduct(P2 - P0, P1 - P0).GetSafeNormal();
					if (TriN.IsNearlyZero()) continue;
					if (FVector::DotProduct(TriN, FwdAxis) > 0.15)
					{
						OutwardWaistTris.Add({ P0, P1, P2, Cent, TriN });
					}
					else if (Elev >= WaistBandBot && Elev <= WaistBandTop &&
						FVector::DotProduct(TriN, FwdAxis) < -0.25 &&
						(FVector::DotProduct(TriN, UpAxis) < -0.35 || FVector::DotProduct(TriN, UpAxis) > 0.25))
					{
						FoldCandidateTris.Add({ P0, P1, P2, Cent, TriN });
					}
				}
				if (FoldCandidateTris.Num() > 0)
				{
					constexpr double WaistCellCm = 2.0;
					TMap<FInt64Vector, TArray<int32>> OutwardWaistGrid;
					for (int32 oi = 0; oi < OutwardWaistTris.Num(); ++oi)
					{
						const FVector& OC = OutwardWaistTris[oi].Cent;
						OutwardWaistGrid.FindOrAdd(FInt64Vector(
							FMath::FloorToInt64((OC.X - WorldOrigin.X) / WaistCellCm),
							FMath::FloorToInt64((OC.Y - WorldOrigin.Y) / WaistCellCm),
							FMath::FloorToInt64((OC.Z - WorldOrigin.Z) / WaistCellCm))).Add(oi);
					}
					for (const FWaistTriSample& Cand : FoldCandidateTris)
					{
						bool bDoubleWallBacked = false;
						const FInt64Vector CK(
							FMath::FloorToInt64((Cand.Cent.X - WorldOrigin.X) / WaistCellCm),
							FMath::FloorToInt64((Cand.Cent.Y - WorldOrigin.Y) / WaistCellCm),
							FMath::FloorToInt64((Cand.Cent.Z - WorldOrigin.Z) / WaistCellCm));
						for (int64 dz = -1; dz <= 1 && !bDoubleWallBacked; ++dz)
						{
							for (int64 dy = -1; dy <= 1 && !bDoubleWallBacked; ++dy)
							{
								for (int64 dx = -1; dx <= 1 && !bDoubleWallBacked; ++dx)
								{
									const TArray<int32>* Bucket = OutwardWaistGrid.Find(CK + FInt64Vector(dx, dy, dz));
									if (!Bucket) continue;
									for (int32 oi : *Bucket)
									{
										const FWaistTriSample& OutT = OutwardWaistTris[oi];
										if (FVector::DotProduct(Cand.Norm, OutT.Norm) > -0.45) continue;
										const FVector ClosestOnOut = FMath::ClosestPointOnTriangleToPoint(Cand.Cent, OutT.P0, OutT.P1, OutT.P2);
										const FVector Delta = ClosestOnOut - Cand.Cent;
										const double Along = FVector::DotProduct(Delta, OutT.Norm);
										if (Along >= -0.05 && Along <= 0.85)
										{
											const double TangSq = FMath::Max(0.0, Delta.SizeSquared() - Along * Along);
											if (TangSq <= 0.50 * 0.50)
											{
												bDoubleWallBacked = true;
												break;
											}
										}
									}
								}
							}
						}
						if (!bDoubleWallBacked)
						{
							++Report.WaistPouchFoldTriCount;
						}
					}
				}

				const bool bWaistPouchEnabled = (Config.MaxAllowedWaistPouchBulgeMm > 0.0f || Config.MaxAllowedWaistPouchLipDeg > 0.0f);
				const bool bBulgeAndLip =
					(Config.MaxAllowedWaistPouchBulgeMm > 0.0f && Report.WaistPouchOutwardBulgeMm > Config.MaxAllowedWaistPouchBulgeMm) &&
					(Config.MaxAllowedWaistPouchLipDeg <= 0.0f || Report.WaistPouchBottomLipDeg > Config.MaxAllowedWaistPouchLipDeg || Report.WaistPouchFoldTriCount >= 3);
				if (bWaistPouchEnabled && (bBulgeAndLip || Report.WaistPouchFoldTriCount >= 5))
				{
					bFailedWaistPouchBuckle = true;
				}
			}
		}

		// 3. Inter-Thigh Inward Curtain Concavity & 4. Gore-Flute Convexity
		bool bFailedInterThighSuction = false;
		if (!Report.bDetectedBifurcatedLowerGarment && GarmentMinElev <= MidThighElev - 4.0 && GarmentMaxElev >= MidThighElev + 6.0)
		{
			const double ThighSlabHalfCm = FMath::Clamp(BodySpanCm * 0.032, 2.4, 5.5);
			const double LatL = FVector::DotProduct(ThighLeftCenter - WorldOrigin, LeftAxis);
			const double LatR = FVector::DotProduct(ThighRightCenter - WorldOrigin, LeftAxis);
			const double MidCanyonCenterLat = 0.5 * (LatL + LatR);
			const double MidCanyonHalfLat = FMath::Max(ThighHalfSepCm * 0.48, 3.2);
			constexpr double ColWidthCm = 1.6;
			const double MinColLat = FMath::Min(LatR, LatL) - 3.2;
			const double MaxColLat = FMath::Max(LatR, LatL) + 3.2;
			const int32 NumLatCols = FMath::Max(5, FMath::CeilToInt((MaxColLat - MinColLat) / ColWidthCm));

			TArray<TArray<float>> FrontColFwds, RearColFwds;
			FrontColFwds.SetNum(NumLatCols);
			RearColFwds.SetNum(NumLatCols);

			constexpr int32 NumAzBins = 36;
			TArray<float> AzBinMaxRad;
			AzBinMaxRad.Init(-1.0f, NumAzBins);
			FVector2D SliceCentroid(0.0, 0.0);
			int32 SliceCount = 0;
			TArray<FVector2D> AllPlanarSlicePts;

			for (int32 gv = 0; gv < GarmentGpu->WorldPositions.Num(); ++gv)
			{
				if (!IsValidVert(*GarmentGpu, gv)) continue;
				const FVector Rel = GarmentGpu->WorldPositions[gv] - WorldOrigin;
				const double Elev = FVector::DotProduct(Rel, UpAxis);
				if (FMath::Abs(Elev - MidThighElev) > ThighSlabHalfCm) continue;

				const double Lat = FVector::DotProduct(Rel, LeftAxis);
				const double Fwd = FVector::DotProduct(Rel, FwdAxis);
				const double NormFwd = GarmentGpu->WorldNormals.IsValidIndex(gv)
					? FVector::DotProduct(GarmentGpu->WorldNormals[gv], FwdAxis)
					: (Fwd >= 0.0 ? 1.0 : -1.0);

				AllPlanarSlicePts.Add(FVector2D(Lat, Fwd));
				SliceCentroid += FVector2D(Lat, Fwd);
				++SliceCount;

				if (Lat >= MinColLat && Lat <= MaxColLat)
				{
					const int32 CIdx = FMath::Clamp(FMath::FloorToInt((Lat - MinColLat) / ColWidthCm), 0, NumLatCols - 1);
					if (Fwd >= 0.0 && NormFwd >= 0.18) FrontColFwds[CIdx].Add(static_cast<float>(Fwd));
					else if (Fwd < 0.0 && NormFwd <= -0.18) RearColFwds[CIdx].Add(static_cast<float>(Fwd));
				}
			}

			bool bMeasuredAnyCurtain = false;
			float WorstConcavityMm = 0.0f;
			const double SagittalThighSplitCm = FMath::Abs(FVector::DotProduct(ThighLeftCenter - ThighRightCenter, FwdAxis));
			const float FrontCoplanarWeight = FMath::Lerp(1.0f, 0.28f, static_cast<float>(FMath::SmoothStep(8.0, 22.0, SagittalThighSplitCm)));
			const double ThighCrestHalfWindow = FMath::Max(2.2, ThighHalfSepCm * 0.26);

			{
				TArray<float> LeftColEnv, RightColEnv;
				struct FColSample { double Lat; double Fwd; };
				TArray<FColSample> InteriorCols;
				for (int32 c = 0; c < NumLatCols; ++c)
				{
					if (FrontColFwds[c].Num() < 1) continue;
					const double ColLat = MinColLat + (static_cast<double>(c) + 0.5) * ColWidthCm;
					const float ColOuterFwd = DrapeAndLayeringInternal::EvaluateSortedPercentile(FrontColFwds[c], 0.75f);
					if (FMath::Abs(ColLat - LatL) <= ThighCrestHalfWindow) LeftColEnv.Add(ColOuterFwd);
					if (FMath::Abs(ColLat - LatR) <= ThighCrestHalfWindow) RightColEnv.Add(ColOuterFwd);
					if (FMath::Abs(ColLat - MidCanyonCenterLat) <= MidCanyonHalfLat) InteriorCols.Add({ ColLat, static_cast<double>(ColOuterFwd) });
				}
				if (LeftColEnv.Num() >= 1 && RightColEnv.Num() >= 1 && InteriorCols.Num() >= 1)
				{
					const double CrestFwdL = DrapeAndLayeringInternal::EvaluateSortedPercentile(LeftColEnv, 0.55f);
					const double CrestFwdR = DrapeAndLayeringInternal::EvaluateSortedPercentile(RightColEnv, 0.55f);
					Viz.ThighChordLeftLat = LatL;
					Viz.ThighChordLeftFwd = CrestFwdL;
					Viz.ThighChordRightLat = LatR;
					Viz.ThighChordRightFwd = CrestFwdR;

					for (const FColSample& CS : InteriorCols)
					{
						const double LatSpan = LatL - LatR;
						const double Alpha = (FMath::Abs(LatSpan) > 1.0e-3) ? FMath::Clamp((CS.Lat - LatR) / LatSpan, 0.0, 1.0) : 0.5;
						const double ChordFwd = FMath::Lerp(CrestFwdR, CrestFwdL, Alpha);
						WorstConcavityMm = FMath::Max(WorstConcavityMm, static_cast<float>((ChordFwd - CS.Fwd) * 10.0) * FrontCoplanarWeight);
					}
					bMeasuredAnyCurtain = true;
				}
			}

			const float RearCoplanarWeight = static_cast<float>(1.0 - FMath::SmoothStep(6.0, 14.0, SagittalThighSplitCm));
			if (!Report.bDetectedOpenVerticalFront && RearCoplanarWeight > 0.02f)
			{
				TArray<float> RearLeftEnv, RearRightEnv;
				struct FColSample { double Lat; double Fwd; };
				TArray<FColSample> RearInteriorCols;
				for (int32 c = 0; c < NumLatCols; ++c)
				{
					if (RearColFwds[c].Num() < 1) continue;
					const double ColLat = MinColLat + (static_cast<double>(c) + 0.5) * ColWidthCm;
					const float ColOuterFwd = DrapeAndLayeringInternal::EvaluateSortedPercentile(RearColFwds[c], 0.25f);
					if (FMath::Abs(ColLat - LatL) <= ThighCrestHalfWindow) RearLeftEnv.Add(ColOuterFwd);
					if (FMath::Abs(ColLat - LatR) <= ThighCrestHalfWindow) RearRightEnv.Add(ColOuterFwd);
					if (FMath::Abs(ColLat - MidCanyonCenterLat) <= MidCanyonHalfLat) RearInteriorCols.Add({ ColLat, static_cast<double>(ColOuterFwd) });
				}
				if (RearLeftEnv.Num() >= 1 && RearRightEnv.Num() >= 1 && RearInteriorCols.Num() >= 1)
				{
					const double RearCrestL = DrapeAndLayeringInternal::EvaluateSortedPercentile(RearLeftEnv, 0.45f);
					const double RearCrestR = DrapeAndLayeringInternal::EvaluateSortedPercentile(RearRightEnv, 0.45f);
					for (const FColSample& CS : RearInteriorCols)
					{
						const double LatSpan = LatL - LatR;
						const double Alpha = (FMath::Abs(LatSpan) > 1.0e-3) ? FMath::Clamp((CS.Lat - LatR) / LatSpan, 0.0, 1.0) : 0.5;
						const double RearChord = FMath::Lerp(RearCrestR, RearCrestL, Alpha);
						WorstConcavityMm = FMath::Max(WorstConcavityMm, static_cast<float>((CS.Fwd - RearChord) * 10.0) * RearCoplanarWeight);
					}
					bMeasuredAnyCurtain = true;
				}
			}

			if (bMeasuredAnyCurtain)
			{
				Report.InterThighInwardConcavityMm = WorstConcavityMm;
				if (Config.MaxAllowedInterThighConcavityMm > 0.0f &&
					Report.InterThighInwardConcavityMm > Config.MaxAllowedInterThighConcavityMm)
				{
					bFailedInterThighSuction = true;
				}
			}

			if (SliceCount >= 16)
			{
				SliceCentroid /= static_cast<double>(SliceCount);
				for (const FVector2D& P2 : AllPlanarSlicePts)
				{
					const FVector2D D = P2 - SliceCentroid;
					const float R = static_cast<float>(D.Size());
					if (R < 1.0f) continue;
					double Ang = FMath::Atan2(D.Y, D.X);
					if (Ang < 0.0) Ang += 2.0 * PI;
					const int32 Bin = FMath::Clamp(FMath::FloorToInt((Ang / (2.0 * PI)) * NumAzBins), 0, NumAzBins - 1);
					AzBinMaxRad[Bin] = FMath::Max(AzBinMaxRad[Bin], R);
				}
				int32 ValidBins = 0;
				float MaxInwardRelativeCusp = 0.0f;
				float SumConvexScore = 0.0f;
				for (int32 b = 0; b < NumAzBins; ++b)
				{
					const float RCur = AzBinMaxRad[b];
					const float RPrev = AzBinMaxRad[(b + NumAzBins - 2) % NumAzBins];
					const float RNext = AzBinMaxRad[(b + 2) % NumAzBins];
					if (RCur <= 0.0f || RPrev <= 0.0f || RNext <= 0.0f) continue;
					const float ChordR = 0.5f * (RPrev + RNext);
					const float RelDip = FMath::Max(0.0f, (ChordR - RCur) / FMath::Max(ChordR, 2.0f));
					MaxInwardRelativeCusp = FMath::Max(MaxInwardRelativeCusp, RelDip);
					SumConvexScore += (1.0f - FMath::SmoothStep(0.02f, 0.16f, RelDip));
					++ValidBins;
				}
				if (ValidBins >= 8)
				{
					const float MeanBinScore = SumConvexScore / static_cast<float>(ValidBins);
					const float WorstCuspScore = 1.0f - FMath::SmoothStep(0.03f, 0.22f, MaxInwardRelativeCusp);
					Report.GoreFluteConvexityScore = FMath::Clamp(0.55f * MeanBinScore + 0.45f * WorstCuspScore, 0.0f, 1.0f);
				}
			}
		}

		// 5. Optional Cinch Belt Flushness & Inner-Garment Poke-Through
		bool bFailedCinchPoke = false;
		bool bFailedCinchFloating = false;
		if (BeltGpu && BeltGpu->WorldPositions.Num() >= 8)
		{
			FVector RawBeltCenter = FVector::ZeroVector;
			double MinBeltElev = 1.0e18, MaxBeltElev = -1.0e18;
			int32 BeltValidCnt = 0;
			for (int32 v = 0; v < BeltGpu->WorldPositions.Num(); ++v)
			{
				if (!IsValidVert(*BeltGpu, v)) continue;
				const FVector PW = BeltGpu->WorldPositions[v];
				RawBeltCenter += PW;
				const double E = FVector::DotProduct(PW - WorldOrigin, UpAxis);
				MinBeltElev = FMath::Min(MinBeltElev, E);
				MaxBeltElev = FMath::Max(MaxBeltElev, E);
				++BeltValidCnt;
			}
			if (BeltValidCnt >= 8)
			{
				RawBeltCenter /= static_cast<double>(BeltValidCnt);
				TArray<FVector> BeltLoopPts;
				if ((MaxBeltElev - MinBeltElev) > 16.0)
				{
					double BestSlabE = FVector::DotProduct(RawBeltCenter - WorldOrigin, UpAxis);
					int32 BestAzBits = -1;
					int32 BestSlabCnt = 0;
					for (double CandE = MinBeltElev + 2.0; CandE <= MaxBeltElev - 2.0; CandE += 2.0)
					{
						uint32 Mask = 0u;
						int32 Cnt = 0;
						for (int32 v = 0; v < BeltGpu->WorldPositions.Num(); ++v)
						{
							if (!IsValidVert(*BeltGpu, v)) continue;
							const FVector Rel = BeltGpu->WorldPositions[v] - WorldOrigin;
							if (FMath::Abs(FVector::DotProduct(Rel, UpAxis) - CandE) <= 3.2)
							{
								++Cnt;
								double Ang = FMath::Atan2(FVector::DotProduct(Rel, FwdAxis), FVector::DotProduct(Rel, LeftAxis));
								if (Ang < 0.0) Ang += 2.0 * PI;
								const int32 Sec = FMath::Clamp(FMath::FloorToInt((Ang / (2.0 * PI)) * 24.0), 0, 23);
								Mask |= (1u << Sec);
							}
						}
						const int32 Bits = static_cast<int32>(FMath::CountBits(Mask));
						if (Bits > BestAzBits || (Bits == BestAzBits && Cnt > BestSlabCnt))
						{
							BestAzBits = Bits;
							BestSlabCnt = Cnt;
							BestSlabE = CandE;
						}
					}
					for (int32 v = 0; v < BeltGpu->WorldPositions.Num(); ++v)
					{
						if (!IsValidVert(*BeltGpu, v)) continue;
						const FVector PW = BeltGpu->WorldPositions[v];
						if (FMath::Abs(FVector::DotProduct(PW - WorldOrigin, UpAxis) - BestSlabE) <= 5.5)
						{
							BeltLoopPts.Add(PW);
						}
					}
				}
				if (BeltLoopPts.Num() < 8)
				{
					for (int32 v = 0; v < BeltGpu->WorldPositions.Num(); ++v)
					{
						if (IsValidVert(*BeltGpu, v)) BeltLoopPts.Add(BeltGpu->WorldPositions[v]);
					}
				}

				FVector BeltCenter = FVector::ZeroVector;
				for (const FVector& PW : BeltLoopPts) BeltCenter += PW;
				BeltCenter /= static_cast<double>(BeltLoopPts.Num());
				Viz.bHasCinchBelt = true;
				Viz.LipOrCinchSliceElev = FVector::DotProduct(BeltCenter - WorldOrigin, UpAxis);

				FVector BeltAxisN = UpAxis;
				{
					double M[3][3] = { { 0.0, 0.0, 0.0 }, { 0.0, 0.0, 0.0 }, { 0.0, 0.0, 0.0 } };
					for (const FVector& PW : BeltLoopPts)
					{
						const FVector D = PW - BeltCenter;
						M[0][0] += D.X * D.X; M[0][1] += D.X * D.Y; M[0][2] += D.X * D.Z;
						M[1][1] += D.Y * D.Y; M[1][2] += D.Y * D.Z; M[2][2] += D.Z * D.Z;
					}
					M[1][0] = M[0][1]; M[2][0] = M[0][2]; M[2][1] = M[1][2];
					double V[3][3] = { { 1.0, 0.0, 0.0 }, { 0.0, 1.0, 0.0 }, { 0.0, 0.0, 1.0 } };
					for (int32 Iter = 0; Iter < 16; ++Iter)
					{
						int32 p = 0, q = 1;
						if (FMath::Abs(M[0][2]) > FMath::Abs(M[p][q])) { p = 0; q = 2; }
						if (FMath::Abs(M[1][2]) > FMath::Abs(M[p][q])) { p = 1; q = 2; }
						if (FMath::Abs(M[p][q]) < 1.0e-11) break;
						const double Diff = M[q][q] - M[p][p];
						const double TanPhi = (FMath::Abs(Diff) < 1.0e-12)
							? 1.0
							: ((Diff >= 0.0 ? 1.0 : -1.0) / (FMath::Abs(Diff) / (2.0 * M[p][q]) + FMath::Sqrt(1.0 + FMath::Square(Diff / (2.0 * M[p][q])))));
						const double CosP = 1.0 / FMath::Sqrt(1.0 + TanPhi * TanPhi);
						const double SinP = TanPhi * CosP;
						M[p][p] -= TanPhi * M[p][q];
						M[q][q] += TanPhi * M[p][q];
						M[p][q] = M[q][p] = 0.0;
						const int32 r = 3 - p - q;
						const double Arp = CosP * M[r][p] - SinP * M[r][q];
						const double Arq = SinP * M[r][p] + CosP * M[r][q];
						M[r][p] = M[p][r] = Arp;
						M[r][q] = M[q][r] = Arq;
						for (int32 k = 0; k < 3; ++k)
						{
							const double Vkp = CosP * V[k][p] - SinP * V[k][q];
							const double Vkq = SinP * V[k][p] + CosP * V[k][q];
							V[k][p] = Vkp; V[k][q] = Vkq;
						}
					}
					int32 MinEigCol = 0;
					if (M[1][1] < M[MinEigCol][MinEigCol]) MinEigCol = 1;
					if (M[2][2] < M[MinEigCol][MinEigCol]) MinEigCol = 2;
					FVector CandAxis = FVector(V[0][MinEigCol], V[1][MinEigCol], V[2][MinEigCol]).GetSafeNormal();
					if (!CandAxis.IsNearlyZero())
					{
						if (FVector::DotProduct(CandAxis, UpAxis) < 0.0) CandAxis = -CandAxis;
						BeltAxisN = CandAxis;
					}
				}

				double MinBeltAx = 1.0e18, MaxBeltAx = -1.0e18;
				TArray<float> BeltPlanarRadii;
				BeltPlanarRadii.Reserve(BeltLoopPts.Num());
				for (const FVector& PW : BeltLoopPts)
				{
					const FVector Rel = PW - BeltCenter;
					const double Ax = FVector::DotProduct(Rel, BeltAxisN);
					MinBeltAx = FMath::Min(MinBeltAx, Ax);
					MaxBeltAx = FMath::Max(MaxBeltAx, Ax);
					BeltPlanarRadii.Add(static_cast<float>((Rel - BeltAxisN * Ax).Size()));
				}
				const double BeltHalfWidthCm = FMath::Clamp(0.5 * (MaxBeltAx - MinBeltAx), 0.75, 8.0);
				const float BeltHoopRadP65 = (BeltPlanarRadii.Num() > 0) ? DrapeAndLayeringInternal::EvaluateSortedPercentile(BeltPlanarRadii, 0.65f) : 16.0f;
				const double MaxTorsoCinchRadCm = static_cast<double>(BeltHoopRadP65) * 1.25;

				struct FBeltTri { FVector P0, P1, P2; };
				TArray<FBeltTri> BeltTris;
				constexpr double BeltGridCellCm = 3.0;
				TMap<FIntVector, TArray<int32, TInlineAllocator<8>>> BeltTriGrid;
				for (int32 t = 0; t + 2 < BeltGpu->Indices.Num(); t += 3)
				{
					const int32 I0 = static_cast<int32>(BeltGpu->Indices[t]);
					const int32 I1 = static_cast<int32>(BeltGpu->Indices[t + 1]);
					const int32 I2 = static_cast<int32>(BeltGpu->Indices[t + 2]);
					if (!IsValidVert(*BeltGpu, I0) || !IsValidVert(*BeltGpu, I1) || !IsValidVert(*BeltGpu, I2)) continue;
					const FVector& A = BeltGpu->WorldPositions[I0];
					const FVector& B = BeltGpu->WorldPositions[I1];
					const FVector& C = BeltGpu->WorldPositions[I2];
					const FVector Mid = (A + B + C) / 3.0 - BeltCenter;
					const double MidAx = FVector::DotProduct(Mid, BeltAxisN);
					const double MidR = (Mid - BeltAxisN * MidAx).Size();
					if (FMath::Abs(MidAx) > BeltHalfWidthCm * 1.35 || MidR > MaxTorsoCinchRadCm) continue;
					const FBox Box = (FBox(ForceInit) + A + B + C).ExpandBy(0.15);
					const FVector MinR = Box.Min - BeltCenter;
					const FVector MaxR = Box.Max - BeltCenter;
					const FIntVector C0(FMath::FloorToInt(MinR.X / BeltGridCellCm), FMath::FloorToInt(MinR.Y / BeltGridCellCm), FMath::FloorToInt(MinR.Z / BeltGridCellCm));
					const FIntVector C1(FMath::FloorToInt(MaxR.X / BeltGridCellCm), FMath::FloorToInt(MaxR.Y / BeltGridCellCm), FMath::FloorToInt(MaxR.Z / BeltGridCellCm));
					if ((C1.X - C0.X) > 32 || (C1.Y - C0.Y) > 32 || (C1.Z - C0.Z) > 32) continue;
					const int32 TI = BeltTris.Add({ A, B, C });
					for (int32 cz = C0.Z; cz <= C1.Z; ++cz)
						for (int32 cy = C0.Y; cy <= C1.Y; ++cy)
							for (int32 cx = C0.X; cx <= C1.X; ++cx)
								BeltTriGrid.FindOrAdd(FIntVector(cx, cy, cz)).Add(TI);
				}

				auto RaycastBeltTri = [](const FVector& Orig, const FVector& Dir, const FBeltTri& Tri, double& OutT) -> bool
				{
					const FVector E1 = Tri.P1 - Tri.P0;
					const FVector E2 = Tri.P2 - Tri.P0;
					const FVector PVec = FVector::CrossProduct(Dir, E2);
					const double Det = FVector::DotProduct(E1, PVec);
					if (FMath::Abs(Det) < 1.0e-8) return false;
					const double InvDet = 1.0 / Det;
					const FVector TVec = Orig - Tri.P0;
					const double U = FVector::DotProduct(TVec, PVec) * InvDet;
					if (U < -1.0e-4 || U > 1.0001) return false;
					const FVector QVec = FVector::CrossProduct(TVec, E1);
					const double V = FVector::DotProduct(Dir, QVec) * InvDet;
					if (V < -1.0e-4 || (U + V) > 1.0001) return false;
					OutT = FVector::DotProduct(E2, QVec) * InvDet;
					return true;
				};

				TArray<float> CinchGapsMm;
				TSet<int32> SeenBeltTris;
				for (int32 gv = 0; gv < GarmentGpu->WorldPositions.Num(); ++gv)
				{
					if (!IsValidVert(*GarmentGpu, gv)) continue;
					const FVector GP = GarmentGpu->WorldPositions[gv];
					const FVector Rel = GP - BeltCenter;
					const double Ax = FVector::DotProduct(Rel, BeltAxisN);
					if (FMath::Abs(Ax) > BeltHalfWidthCm * 0.55) continue;
					const FVector PlanarVec = Rel - BeltAxisN * Ax;
					const double PlanarLen = PlanarVec.Size();
					if (PlanarLen < 2.0 || PlanarLen > MaxTorsoCinchRadCm) continue;
					const FVector RadialOut = PlanarVec / PlanarLen;

					SeenBeltTris.Reset();
					bool bHitBeltAlongRay = false;
					double MinHitT = 1.0e9;
					double MaxHitT = -1.0e9;
					for (int32 step = -2; step <= 4; ++step)
					{
						const FVector SampleRel = (GP + RadialOut * (static_cast<double>(step) * 1.15)) - BeltCenter;
						const FIntVector Cell(
							FMath::FloorToInt(SampleRel.X / BeltGridCellCm),
							FMath::FloorToInt(SampleRel.Y / BeltGridCellCm),
							FMath::FloorToInt(SampleRel.Z / BeltGridCellCm));
						for (int32 dz = -1; dz <= 1; ++dz)
						{
							for (int32 dy = -1; dy <= 1; ++dy)
							{
								for (int32 dx = -1; dx <= 1; ++dx)
								{
									if (const auto* Bucket = BeltTriGrid.Find(Cell + FIntVector(dx, dy, dz)))
									{
										for (const int32 TI : *Bucket)
										{
											bool bAlready = false;
											SeenBeltTris.Add(TI, &bAlready);
											if (bAlready) continue;
											double HitT = 0.0;
											if (RaycastBeltTri(GP, RadialOut, BeltTris[TI], HitT) && HitT >= -2.0 && HitT <= 5.0)
											{
												bHitBeltAlongRay = true;
												MinHitT = FMath::Min(MinHitT, HitT);
												MaxHitT = FMath::Max(MaxHitT, HitT);
											}
										}
									}
								}
							}
						}
					}
					if (!bHitBeltAlongRay) continue;
					if (MaxHitT < -0.045 && MaxHitT >= -1.80)
					{
						++Report.CinchInnerPokeVertexCount;
					}
					CinchGapsMm.Add(FMath::Max(0.0f, static_cast<float>(MinHitT * 10.0)));
				}
				if (CinchGapsMm.Num() > 0)
				{
					CinchGapsMm.Sort();
					const int32 ActiveHoopCount = FMath::Max(1, FMath::RoundToInt(static_cast<float>(CinchGapsMm.Num()) * 0.85f));
					TArray<float> ActiveCinchHoopMm(CinchGapsMm.GetData(), ActiveHoopCount);
					Report.CinchHorizonGapP90Mm = DrapeAndLayeringInternal::EvaluateSortedPercentile(ActiveCinchHoopMm, 0.90f);
				}
				if (Report.CinchInnerPokeVertexCount > 0)
				{
					bFailedCinchPoke = true;
				}
				if (Config.MaxAllowedCinchHorizonGapP90Mm > 0.0f && Report.CinchHorizonGapP90Mm > Config.MaxAllowedCinchHorizonGapP90Mm)
				{
					bFailedCinchFloating = true;
				}
			}
		}

		// 6. Open-Cuff & Double-Wall Fold-Rim Safe Garment-Over-Body Poke-Through Check
		bool bFailedBodyPoke = false;
		{
			constexpr double WeldCellCm = 0.025;
			constexpr double WeldTolSq = 0.025 * 0.025;
			TMap<FInt64Vector, TArray<int32, TInlineAllocator<4>>> WeldGrid;
			TArray<FVector> CanonGPos;
			TArray<int32> GVertToCanon;
			GVertToCanon.Init(INDEX_NONE, GarmentGpu->WorldPositions.Num());
			for (int32 gv = 0; gv < GarmentGpu->WorldPositions.Num(); ++gv)
			{
				if (!IsValidVert(*GarmentGpu, gv)) continue;
				const FVector P = GarmentGpu->WorldPositions[gv];
				const FVector Rel = P - WorldOrigin;
				const FInt64Vector Cell(
					FMath::FloorToInt64(Rel.X / WeldCellCm),
					FMath::FloorToInt64(Rel.Y / WeldCellCm),
					FMath::FloorToInt64(Rel.Z / WeldCellCm));
				int32 FoundC = INDEX_NONE;
				double BestD2 = WeldTolSq;
				for (int64 dz = -1; dz <= 1; ++dz)
					for (int64 dy = -1; dy <= 1; ++dy)
						for (int64 dx = -1; dx <= 1; ++dx)
							if (const auto* Bucket = WeldGrid.Find(FInt64Vector(Cell.X + dx, Cell.Y + dy, Cell.Z + dz)))
								for (const int32 CandC : *Bucket)
								{
									const double D2 = FVector::DistSquared(P, CanonGPos[CandC]);
									if (D2 <= BestD2) { BestD2 = D2; FoundC = CandC; }
								}
				if (FoundC == INDEX_NONE)
				{
					FoundC = CanonGPos.Add(P);
					WeldGrid.FindOrAdd(Cell).Add(FoundC);
				}
				GVertToCanon[gv] = FoundC;
			}

			struct FCanonEdgeRimInfo
			{
				int32 Uses = 0;
				FVector FirstAltDir = FVector::ZeroVector;
				bool bDoubleWallFoldRim = false;
			};
			TMap<uint64, FCanonEdgeRimInfo> CanonEdgeUses;
			for (int32 t = 0; t + 2 < GarmentGpu->Indices.Num(); t += 3)
			{
				const int32 I0 = static_cast<int32>(GarmentGpu->Indices[t]);
				const int32 I1 = static_cast<int32>(GarmentGpu->Indices[t + 1]);
				const int32 I2 = static_cast<int32>(GarmentGpu->Indices[t + 2]);
				if (!GVertToCanon.IsValidIndex(I0) || !GVertToCanon.IsValidIndex(I1) || !GVertToCanon.IsValidIndex(I2)) continue;
				const int32 C[3] = { GVertToCanon[I0], GVertToCanon[I1], GVertToCanon[I2] };
				if (C[0] < 0 || C[1] < 0 || C[2] < 0) continue;
				for (int32 e = 0; e < 3; ++e)
				{
					const int32 CA = C[e], CB = C[(e + 1) % 3], COpp = C[(e + 2) % 3];
					if (CA == CB || CA == COpp || CB == COpp) continue;
					const int32 Lo = FMath::Min(CA, CB), Hi = FMath::Max(CA, CB);
					const uint64 Key = (static_cast<uint64>(Hi) << 32) | static_cast<uint64>(Lo);
					const FVector& PA = CanonGPos[Lo];
					const FVector& PB = CanonGPos[Hi];
					const FVector EdgeDir = (PB - PA).GetSafeNormal();
					FVector AltDir = FVector::ZeroVector;
					if (!EdgeDir.IsNearlyZero())
					{
						const FVector ToOpp = CanonGPos[COpp] - PA;
						AltDir = (ToOpp - EdgeDir * FVector::DotProduct(ToOpp, EdgeDir)).GetSafeNormal();
					}
					FCanonEdgeRimInfo& Info = CanonEdgeUses.FindOrAdd(Key);
					if (Info.Uses == 0) Info.FirstAltDir = AltDir;
					else if (!Info.FirstAltDir.IsNearlyZero() && !AltDir.IsNearlyZero() && FVector::DotProduct(Info.FirstAltDir, AltDir) > 0.78)
					{
						Info.bDoubleWallFoldRim = true;
					}
					++Info.Uses;
				}
			}

			constexpr double BorderCellCm = 2.0;
			TMap<FIntVector, TArray<FVector, TInlineAllocator<8>>> OpenBorderGrid;
			for (const auto& EKV : CanonEdgeUses)
			{
				if (EKV.Value.Uses == 1 || EKV.Value.bDoubleWallFoldRim)
				{
					const int32 CA = static_cast<int32>(EKV.Key & 0xFFFFFFFFull);
					const int32 CB = static_cast<int32>(EKV.Key >> 32);
					const FVector Mid = 0.5 * (CanonGPos[CA] + CanonGPos[CB]);
					const FVector Rel = Mid - WorldOrigin;
					const FIntVector BC(FMath::FloorToInt(Rel.X / BorderCellCm), FMath::FloorToInt(Rel.Y / BorderCellCm), FMath::FloorToInt(Rel.Z / BorderCellCm));
					OpenBorderGrid.FindOrAdd(BC).Add(Mid);
				}
			}

			auto IsNearOpenGarmentBorder = [&](const FVector& WorldPt, double MarginCm) -> bool
			{
				const FVector Rel = WorldPt - WorldOrigin;
				const FIntVector BC(FMath::FloorToInt(Rel.X / BorderCellCm), FMath::FloorToInt(Rel.Y / BorderCellCm), FMath::FloorToInt(Rel.Z / BorderCellCm));
				const double MarginSq = MarginCm * MarginCm;
				const int32 RadC = FMath::Clamp(FMath::CeilToInt(MarginCm / BorderCellCm), 1, 3);
				for (int32 dz = -RadC; dz <= RadC; ++dz)
					for (int32 dy = -RadC; dy <= RadC; ++dy)
						for (int32 dx = -RadC; dx <= RadC; ++dx)
							if (const auto* Pts = OpenBorderGrid.Find(BC + FIntVector(dx, dy, dz)))
								for (const FVector& BP : *Pts)
									if (FVector::DistSquared(WorldPt, BP) <= MarginSq) return true;
				return false;
			};

			struct FGarmentShellTri { FVector P0, P1, P2, OutN; };
			TArray<FGarmentShellTri> ShellTris;
			constexpr double TriCellCm = 3.0;
			TMap<FIntVector, TArray<int32, TInlineAllocator<8>>> ShellTriGrid;
			for (int32 t = 0; t + 2 < GarmentGpu->Indices.Num(); t += 3)
			{
				const int32 I0 = static_cast<int32>(GarmentGpu->Indices[t]);
				const int32 I1 = static_cast<int32>(GarmentGpu->Indices[t + 1]);
				const int32 I2 = static_cast<int32>(GarmentGpu->Indices[t + 2]);
				if (!IsValidVert(*GarmentGpu, I0) || !IsValidVert(*GarmentGpu, I1) || !IsValidVert(*GarmentGpu, I2)) continue;
				const FVector& P0 = GarmentGpu->WorldPositions[I0];
				const FVector& P1 = GarmentGpu->WorldPositions[I1];
				const FVector& P2 = GarmentGpu->WorldPositions[I2];
				FVector FN = FVector::CrossProduct(P2 - P0, P1 - P0).GetSafeNormal();
				if (FN.IsNearlyZero()) continue;
				if (GarmentGpu->WorldNormals.IsValidIndex(I0) && GarmentGpu->WorldNormals.IsValidIndex(I1) && GarmentGpu->WorldNormals.IsValidIndex(I2))
				{
					const FVector AvgVN = (GarmentGpu->WorldNormals[I0] + GarmentGpu->WorldNormals[I1] + GarmentGpu->WorldNormals[I2]).GetSafeNormal();
					if (!AvgVN.IsNearlyZero() && FVector::DotProduct(FN, AvgVN) < 0.0) FN = -FN;
				}
				const FBox TriBox = (FBox(ForceInit) + P0 + P1 + P2).ExpandBy(0.2);
				const FVector MinRel = TriBox.Min - WorldOrigin;
				const FVector MaxRel = TriBox.Max - WorldOrigin;
				const FIntVector CMin(FMath::FloorToInt(MinRel.X / TriCellCm), FMath::FloorToInt(MinRel.Y / TriCellCm), FMath::FloorToInt(MinRel.Z / TriCellCm));
				const FIntVector CMax(FMath::FloorToInt(MaxRel.X / TriCellCm), FMath::FloorToInt(MaxRel.Y / TriCellCm), FMath::FloorToInt(MaxRel.Z / TriCellCm));
				if ((CMax.X - CMin.X) > 32 || (CMax.Y - CMin.Y) > 32 || (CMax.Z - CMin.Z) > 32) continue;
				const int32 TriIdx = ShellTris.Add({ P0, P1, P2, FN });
				for (int32 cz = CMin.Z; cz <= CMax.Z; ++cz)
					for (int32 cy = CMin.Y; cy <= CMax.Y; ++cy)
						for (int32 cx = CMin.X; cx <= CMax.X; ++cx)
							ShellTriGrid.FindOrAdd(FIntVector(cx, cy, cz)).Add(TriIdx);
			}

			auto RaycastShellTri = [](const FVector& Orig, const FVector& Dir, const FGarmentShellTri& Tri, double& OutT) -> bool
			{
				const FVector E1 = Tri.P1 - Tri.P0;
				const FVector E2 = Tri.P2 - Tri.P0;
				const FVector PVec = FVector::CrossProduct(Dir, E2);
				const double Det = FVector::DotProduct(E1, PVec);
				if (FMath::Abs(Det) < 1.0e-8) return false;
				const double InvDet = 1.0 / Det;
				const FVector TVec = Orig - Tri.P0;
				const double U = FVector::DotProduct(TVec, PVec) * InvDet;
				if (U < -1.0e-4 || U > 1.0001) return false;
				const FVector QVec = FVector::CrossProduct(TVec, E1);
				const double V = FVector::DotProduct(Dir, QVec) * InvDet;
				if (V < -1.0e-4 || (U + V) > 1.0001) return false;
				OutT = FVector::DotProduct(E2, QVec) * InvDet;
				return true;
			};

			auto AuditBodyGeomPoke = [&](const FActualGpuMeshReadbackData* BGeom)
			{
				if (!BGeom) return;
				TSet<int32> TestedTris;
				for (int32 bv = 0; bv < BGeom->WorldPositions.Num(); ++bv)
				{
					if (!IsValidVert(*BGeom, bv) || !BGeom->WorldNormals.IsValidIndex(bv)) continue;
					const FVector BP = BGeom->WorldPositions[bv];
					const double Elev = FVector::DotProduct(BP - WorldOrigin, UpAxis);
					if (Elev < GarmentMinElev + 1.2 || Elev > GarmentMaxElev - 1.2) continue;
					if (IsNearOpenGarmentBorder(BP, 2.25)) continue;
					const FVector BN = BGeom->WorldNormals[bv].GetSafeNormal();
					if (BN.IsNearlyZero()) continue;

					TestedTris.Reset();
					bool bHasOuterWallOutsideSkin = false;
					bool bHasSubmergedOuterWallUnderSkin = false;
					for (int32 step = -1; step <= 2; ++step)
					{
						const FVector SampleRel = (BP + BN * (static_cast<double>(step) * 1.35)) - WorldOrigin;
						const FIntVector Cell(
							FMath::FloorToInt(SampleRel.X / TriCellCm),
							FMath::FloorToInt(SampleRel.Y / TriCellCm),
							FMath::FloorToInt(SampleRel.Z / TriCellCm));
						for (int32 dz = -1; dz <= 1; ++dz)
						{
							for (int32 dy = -1; dy <= 1; ++dy)
							{
								for (int32 dx = -1; dx <= 1; ++dx)
								{
									if (const auto* Bucket = ShellTriGrid.Find(Cell + FIntVector(dx, dy, dz)))
									{
										for (const int32 TIdx : *Bucket)
										{
											bool bAlready = false;
											TestedTris.Add(TIdx, &bAlready);
											if (bAlready) continue;
											const FGarmentShellTri& GT = ShellTris[TIdx];
											if (FVector::DotProduct(GT.OutN, BN) < 0.55) continue;
											double HitT = 0.0;
											if (!RaycastShellTri(BP, BN, GT, HitT)) continue;
											// -0.10 cm (-1.0 mm) parity with GarmentFit & Ablation so coarse trapezius triangles
											// at -0.45 mm grazing never false-fire GARMENT_BODY_POKE_THROUGH!
											if (HitT >= -0.10 && HitT <= 4.50) bHasOuterWallOutsideSkin = true;
											else if (HitT < -0.10 && HitT >= -1.40) bHasSubmergedOuterWallUnderSkin = true;
										}
									}
								}
							}
						}
						if (bHasOuterWallOutsideSkin) break;
					}
					if (bHasSubmergedOuterWallUnderSkin && !bHasOuterWallOutsideSkin)
					{
						++Report.BodyPokeThroughVertexCount;
						if (Report.TopOffenders.Num() < 24)
						{
							FOpticsVertexOffender Off;
							Off.VertexIndex = bv;
							Off.IssueType = TEXT("BODY_POKE");
							Off.RegionName = (Elev > BustElev + 6.0) ? TEXT("ShoulderOrUpperChest") : ((Elev < BustElev - 12.0) ? TEXT("LowerBody") : TEXT("Bust"));
							Off.LocationCm = BP;
							Off.SeverityMm = 1.5f;
							Off.Detail = FString::Printf(TEXT("BodyV=%d Elev=%.1fcm World=(%.1f,%.1f,%.1f) Norm=(%.2f,%.2f,%.2f)"), bv, Elev, BP.X, BP.Y, BP.Z, BN.X, BN.Y, BN.Z);
							Report.TopOffenders.Add(MoveTemp(Off));
						}
					}
				}
			};
			AuditBodyGeomPoke(BodyGpu);
			AuditBodyGeomPoke(FaceGpu);
			if (Report.BodyPokeThroughVertexCount > 0)
			{
				bFailedBodyPoke = true;
			}
		}

		const bool bFailedBodiceLateralGlue = (OptionalCinchBeltComponent == nullptr) &&
			!Report.bDetectedOpenVerticalFront &&
			(Report.BreastLateralSwayExcursionMm >= 6.0f) &&
			(Config.MaxAllowedBodiceLateralDragRatio > 0.0f) &&
			(Report.BodiceLateralDragRatio > Config.MaxAllowedBodiceLateralDragRatio);

		// Two-sided Medieval Sway gate: low global bodice drag must NOT be achieved by freezing the bust pocket
		// rigid in mid-air with zero local mound-crest surface relief while breasts sway >= 6 mm underneath.
		const bool bFailedDeadFrozenSwayPocket = (OptionalCinchBeltComponent == nullptr) &&
			!Report.bDetectedOpenVerticalFront &&
			bMeasuredBustDomeSway &&
			(Report.BreastLateralSwayExcursionMm >= 6.0f) &&
			(Config.MinExpectedLocalBustSwayReliefMm > 0.0f) &&
			(Report.LocalBustMoundReliefExcursionMm < Config.MinExpectedLocalBustSwayReliefMm);

		// Dynamic drape-point tracking gate: cloth silhouette break point must realign with live moving breasts
		// rather than staying pinned to static ref-pose spine_04 via excessive AnimDriveStiffness!
		const bool bFailedStaticDrapePoint = (OptionalCinchBeltComponent == nullptr) &&
			!Report.bDetectedOpenVerticalFront &&
			(Report.BreastApexDynamicExcursionMm >= 4.0f) &&
			(Config.MinExpectedDrapePointTrackingRatio > 0.0f) &&
			(Report.DrapePointTrackingRatio < Config.MinExpectedDrapePointTrackingRatio) &&
			(Report.PeakDrapePointLagMm >= 3.5f);

		if (bFailedBodyPoke) Report.FailureCodes.Add(TEXT("GARMENT_BODY_POKE_THROUGH"));
		if (bFailedCinchPoke) Report.FailureCodes.Add(TEXT("CINCH_INNER_POKE_THROUGH"));
		if (bFailedCinchFloating) Report.FailureCodes.Add(TEXT("CINCH_FLOATING_BAND"));
		if (bFailedInterThighSuction) Report.FailureCodes.Add(TEXT("SKIRT_INTER_THIGH_SUCTION"));
		if (bFailedWovenSternumCleft) Report.FailureCodes.Add(TEXT("WOVEN_BUST_VACUUM_CLEFT"));
		if (bFailedSternumOutwardBow) Report.FailureCodes.Add(TEXT("STERNUM_BRIDGE_OUTWARD_BOW"));
		if (bFailedUnderbustShrinkWrap) Report.FailureCodes.Add(TEXT("UNBELTED_IMF_SHRINK_WRAP"));
		if (bFailedWaistPouchBuckle) Report.FailureCodes.Add(TEXT("WAIST_POUCH_BUCKLE_OVERHANG"));
		if (bFailedSubApexFlatWedge) Report.FailureCodes.Add(TEXT("SUB_APEX_FLAT_WEDGE_OVEREXTENSION"));
		if (bFailedStaticDrapePoint) Report.FailureCodes.Add(TEXT("STATIC_DRAPE_POINT_PINNED_TO_SPINE"));
		if (bFailedBodiceLateralGlue) Report.FailureCodes.Add(TEXT("BODICE_LATERAL_SWAY_GLUE"));
		if (bFailedDeadFrozenSwayPocket) Report.FailureCodes.Add(TEXT("BODICE_DEAD_FROZEN_SWAY_POCKET"));

		Report.FailureCode = (Report.FailureCodes.Num() > 0) ? Report.FailureCodes[0] : TEXT("NONE");
		Report.bPassed = (Report.FailureCodes.Num() == 0);
		if (Report.TopOffenders.Num() > 8) Report.TopOffenders.SetNum(8);

		{
			TSharedRef<FJsonObject> JRoot = MakeShared<FJsonObject>();
			JRoot->SetBoolField(TEXT("passed"), Report.bPassed);
			JRoot->SetStringField(TEXT("failure_code"), Report.FailureCode);
			TArray<TSharedPtr<FJsonValue>> JCodes;
			for (const FString& C : Report.FailureCodes) JCodes.Add(MakeShared<FJsonValueString>(C));
			JRoot->SetArrayField(TEXT("failure_codes"), JCodes);
			JRoot->SetNumberField(TEXT("sternum_bridge_span_ratio"), Report.SternumBridgeSpanRatio);
			JRoot->SetNumberField(TEXT("sternum_bridge_outward_bow_mm"), Report.SternumBridgeOutwardBowMm);
			JRoot->SetNumberField(TEXT("underbust_lip_departure_deg"), Report.UnderbustLipDepartureDeg);
			JRoot->SetNumberField(TEXT("waist_pouch_outward_bulge_mm"), Report.WaistPouchOutwardBulgeMm);
			JRoot->SetNumberField(TEXT("waist_pouch_bottom_lip_deg"), Report.WaistPouchBottomLipDeg);
			JRoot->SetNumberField(TEXT("sub_apex_forward_overextension_mm"), Report.SubApexForwardOverextensionMm);
			JRoot->SetNumberField(TEXT("sub_apex_wedge_standoff_ramp_mm"), Report.SubApexWedgeStandoffRampMm);
			JRoot->SetNumberField(TEXT("sub_apex_break_off_corner_deg"), Report.SubApexBreakOffCornerDeg);
			JRoot->SetNumberField(TEXT("upper_bust_silhouette_facet_max_deg"), Report.UpperBustSilhouetteFacetMaxDeg);
			JRoot->SetNumberField(TEXT("breast_apex_dynamic_excursion_mm"), Report.BreastApexDynamicExcursionMm);
			JRoot->SetNumberField(TEXT("cloth_drape_point_travel_mm"), Report.ClothDrapePointTravelMm);
			JRoot->SetNumberField(TEXT("drape_point_tracking_ratio"), Report.DrapePointTrackingRatio);
			JRoot->SetNumberField(TEXT("peak_drape_point_lag_mm"), Report.PeakDrapePointLagMm);
			JRoot->SetNumberField(TEXT("bodice_lateral_drag_ratio"), Report.BodiceLateralDragRatio);
			JRoot->SetNumberField(TEXT("local_bust_mound_relief_excursion_mm"), Report.LocalBustMoundReliefExcursionMm);
			JRoot->SetNumberField(TEXT("body_poke_through_vertex_count"), Report.BodyPokeThroughVertexCount);
			TArray<TSharedPtr<FJsonValue>> JOffs;
			for (const FOpticsVertexOffender& Off : Report.TopOffenders)
			{
				TSharedRef<FJsonObject> JO = MakeShared<FJsonObject>();
				JO->SetNumberField(TEXT("vertex_index"), Off.VertexIndex);
				JO->SetStringField(TEXT("issue_type"), Off.IssueType);
				JO->SetStringField(TEXT("region"), Off.RegionName);
				JO->SetNumberField(TEXT("severity_mm"), Off.SeverityMm);
				JO->SetNumberField(TEXT("secondary_metric_mm"), Off.SecondaryMetricMm);
				JO->SetNumberField(TEXT("x_cm"), Off.LocationCm.X);
				JO->SetNumberField(TEXT("y_cm"), Off.LocationCm.Y);
				JO->SetNumberField(TEXT("z_cm"), Off.LocationCm.Z);
				JO->SetStringField(TEXT("detail"), Off.Detail);
				JOffs.Add(MakeShared<FJsonValueObject>(JO));
			}
			JRoot->SetArrayField(TEXT("top_offenders"), JOffs);
			TSharedRef<TJsonWriter<>> JWriter = TJsonWriterFactory<>::Create(&Report.SummaryJson);
			FJsonSerializer::Serialize(JRoot, JWriter);
		}

		if (!Config.OptionalDiagnosticStripPngPath.IsEmpty())
		{
			const FString FullPngPath = FPaths::ConvertRelativePathToFull(Config.OptionalDiagnosticStripPngPath);
			IFileManager::Get().MakeDirectory(*FPaths::GetPath(FullPngPath), true);
			if (DrapeAndLayeringInternal::ComposeDrapeStripPng(FullPngPath, Aov, *BodyGpu, *GarmentGpu, BeltGpu, Viz, Report))
			{
				Report.DiagnosticStripPngPath = FullPngPath;
			}
		}

		Report.SummaryLog = FString::Printf(
			TEXT("[AgentDataOptics — Drape & Layering] %s (%s) RHI=%s | SternumBridge=%.2f (Bow=%.1f mm, Saddle=%.1f mm) | LipDeparture=%.1f deg | SubApexWedge(OverExt=%.1f mm, Ramp=%.1f mm, Corner=%.1f deg, Facet=%.1f deg) | DrapeTrack=%.2f(Lag=%.1f mm, Excur=%.1f mm) | WaistPouch=%.1f mm (Lip=%.1f deg, Folds=%d) | InterThighDip=%.2f mm | GoreFlute=%.2f | BreastSlip=%.1f->%.1f mm (ratio=%.2f, LocalRelief=%.1f mm) | CinchGapP90=%.2f mm (CinchPoke=%d) | BodyPoke=%d"),
			Report.bPassed ? TEXT("PASS") : TEXT("FAIL"),
			*Report.FailureCode,
			Report.bUsedHardwareRhi ? TEXT("HardwareGPU") : TEXT("SoftwareCPU"),
			Report.SternumBridgeSpanRatio,
			Report.SternumBridgeOutwardBowMm,
			Report.SternumBridgeMidSaddleMm,
			Report.UnderbustLipDepartureDeg,
			Report.SubApexForwardOverextensionMm,
			Report.SubApexWedgeStandoffRampMm,
			Report.SubApexBreakOffCornerDeg,
			Report.UpperBustSilhouetteFacetMaxDeg,
			Report.DrapePointTrackingRatio,
			Report.PeakDrapePointLagMm,
			Report.BreastApexDynamicExcursionMm,
			Report.WaistPouchOutwardBulgeMm,
			Report.WaistPouchBottomLipDeg,
			Report.WaistPouchFoldTriCount,
			Report.InterThighInwardConcavityMm,
			Report.GoreFluteConvexityScore,
			Report.BreastLateralSwayExcursionMm,
			Report.BodiceLateralDragMm,
			Report.BodiceLateralDragRatio,
			Report.LocalBustMoundReliefExcursionMm,
			Report.CinchHorizonGapP90Mm,
			Report.CinchInnerPokeVertexCount,
			Report.BodyPokeThroughVertexCount);
		return Report;
	}
}

#endif // ADO_WITH_DRAPE_AND_LAYERING
