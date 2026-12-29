// Copyright 2026 Solarian Industries LLC. All Rights Reserved.

#include "ADO/ADO_BodyGloveOptics.h"

#if ADO_WITH_BODY_GLOVE_OPTICS

#include "ADO/ADO_OpticsShared.h"
#include "ADO/ADO_PngStrip.h"
#include "ADO/ADO_RhiGuards.h"

#include "Animation/MorphTarget.h"
#include "AnimationRuntime.h"
#include "Components/PrimitiveComponent.h"
#include "Components/SkeletalMeshComponent.h"
#include "Components/SkinnedMeshComponent.h"
#include "Components/StaticMeshComponent.h"
#include "Dom/JsonObject.h"
#include "Engine/SkeletalMesh.h"
#include "Engine/StaticMesh.h"
#include "Engine/Texture2D.h"
#include "Engine/World.h"
#include "GameFramework/Actor.h"
#include "HAL/FileManager.h"
#include "ImageCore.h"
#include "Materials/MaterialInterface.h"
#include "Misc/Paths.h"
#include "Misc/ScopeExit.h"
#include "PreviewScene.h"
#include "Rendering/SkeletalMeshRenderData.h"
#include "Serialization/JsonSerializer.h"
#include "Serialization/JsonWriter.h"
#include "UObject/UnrealType.h"
#if WITH_EDITOR
#include "TextureCompiler.h"
#endif

namespace ADO_NS
{
	namespace BodyGloveOpticsInternal
	{
		static float AngleBetweenDeg(const FVector& A, const FVector& B)
		{
			const FVector NA = A.GetSafeNormal();
			const FVector NB = B.GetSafeNormal();
			if (NA.IsNearlyZero() || NB.IsNearlyZero()) return 0.0f;
			return static_cast<float>(FMath::RadiansToDegrees(FMath::Acos(FMath::Clamp(FVector::DotProduct(NA, NB), -1.0, 1.0))));
		}

		static UMorphTarget* FindMorphTargetSafe(USkeletalMesh* Mesh, FName MorphName)
		{
			if (!IsValid(Mesh) || MorphName.IsNone()) return nullptr;
			if (UMorphTarget* Found = Mesh->FindMorphTarget(MorphName))
			{
				return Found;
			}
			// Fallback linear scan when RegisterMorphTarget(..., false) skipped InitMorphTargets()
			for (UMorphTarget* MT : Mesh->GetMorphTargets())
			{
				if (IsValid(MT) && MT->GetFName() == MorphName)
				{
					return MT;
				}
			}
			return nullptr;
		}

		static void ApplyMorphWeightAndFlush(
			USkeletalMeshComponent* SkelComp,
			const TMap<FName, float>& SavedCurves,
			FName MorphName,
			float Weight,
			FCaptureSession& Session)
		{
			if (!IsValid(SkelComp)) return;
			SkelComp->ClearMorphTargets();
			for (const TPair<FName, float>& KVP : SavedCurves)
			{
				if (KVP.Key != MorphName)
				{
					SkelComp->SetMorphTarget(KVP.Key, KVP.Value, false);
				}
			}
			if (!MorphName.IsNone())
			{
				SkelComp->SetMorphTarget(MorphName, Weight, false);
			}
			// Preserve explicit SetMorphTarget weights without calling RefreshBoneTransforms()->RefreshCurves(),
			// flip editable space bases cleanly, and propagate updated morph curves to LeaderPose followers.
			RefreshComponentMorphCurvesWithoutAnimEval(SkelComp, /*bAlsoRefreshLeaderFollowers=*/true, /*bFlushEndOfFrame=*/true);
			Session.InvalidateComponentCache(SkelComp);
		}

		struct FRoiTri
		{
			int32 TriIdx = 0;
			int32 I0 = 0;
			int32 I1 = 0;
			int32 I2 = 0;
			FVector FaceNormal = FVector::UpVector;
			double AreaCm2 = 0.0;
		};

		static void GatherRoiTriangles(
			const FActualGpuMeshReadbackData& Mesh,
			const FVector& FocusCenter,
			double RoiRadiusCm,
			const FVector& HintOutwardNormal,
			TArray<FRoiTri>& OutTris)
		{
			OutTris.Reset();
			const int32 NumV = Mesh.WorldPositions.Num();
			const int32 NumTris = Mesh.Indices.Num() / 3;
			const double RadSq = (RoiRadiusCm * 1.25) * (RoiRadiusCm * 1.25);

			for (int32 t = 0; t < NumTris; ++t)
			{
				const uint32 U0 = Mesh.Indices[t * 3 + 0];
				const uint32 U1 = Mesh.Indices[t * 3 + 1];
				const uint32 U2 = Mesh.Indices[t * 3 + 2];
				if (U0 >= static_cast<uint32>(NumV) || U1 >= static_cast<uint32>(NumV) || U2 >= static_cast<uint32>(NumV)) continue;
				if (Mesh.ValidSectionVertexMask.Num() >= NumV &&
					(!Mesh.ValidSectionVertexMask[U0] || !Mesh.ValidSectionVertexMask[U1] || !Mesh.ValidSectionVertexMask[U2]))
				{
					continue;
				}
				const FVector& P0 = Mesh.WorldPositions[U0];
				const FVector& P1 = Mesh.WorldPositions[U1];
				const FVector& P2 = Mesh.WorldPositions[U2];
				if (!FMath::IsFinite(P0.X) || !FMath::IsFinite(P0.Y) || !FMath::IsFinite(P0.Z) ||
					!FMath::IsFinite(P1.X) || !FMath::IsFinite(P1.Y) || !FMath::IsFinite(P1.Z) ||
					!FMath::IsFinite(P2.X) || !FMath::IsFinite(P2.Y) || !FMath::IsFinite(P2.Z))
				{
					continue;
				}
				const FVector Cent = (P0 + P1 + P2) / 3.0;
				if (FVector::DistSquared(Cent, FocusCenter) > RadSq)
				{
					const double RoiR = RoiRadiusCm * 1.25;
					const FBox TriBox = (FBox(ForceInit) + P0 + P1 + P2);
					if (!TriBox.ExpandBy(RoiR).IsInside(FocusCenter)) continue;
					if (FVector::DistSquared(ClosestPointOnTriangle3D(FocusCenter, P0, P1, P2), FocusCenter) > RadSq) continue;
				}

				FVector Cross = FVector::CrossProduct(P2 - P0, P1 - P0);
				const double Len = Cross.Size();
				if (Len <= 1.0e-8) continue;
				FVector FN = Cross / Len;
				if (Mesh.WorldNormals.Num() >= NumV)
				{
					const FVector AvgVN = Mesh.WorldNormals[U0] + Mesh.WorldNormals[U1] + Mesh.WorldNormals[U2];
					if (!AvgVN.IsNearlyZero() && FVector::DotProduct(FN, AvgVN) < 0.0)
					{
						FN = -FN;
					}
				}
				// Reject opposite-side back/torso-rear triangles facing > 105 deg away from the apex outward direction
				if (!HintOutwardNormal.IsNearlyZero() && FVector::DotProduct(FN, HintOutwardNormal) < -0.25)
				{
					continue;
				}

				FRoiTri RT;
				RT.TriIdx = t;
				RT.I0 = static_cast<int32>(U0);
				RT.I1 = static_cast<int32>(U1);
				RT.I2 = static_cast<int32>(U2);
				RT.FaceNormal = FN;
				RT.AreaCm2 = 0.5 * Len;
				OutTris.Add(RT);
			}
		}

		struct FMacroRasterLayer
		{
			TArray<uint8> Hit;
			TArray<float> DepthCm;
			TArray<FVector> Normal;
			TArray<float> HeightCm;
		};

		static void RasterizeMacroLayer(
			const FActualGpuMeshReadbackData& Mesh,
			const TArray<FRoiTri>& RoiTris,
			const FVector& CamLoc,
			const FVector& CamFwd,
			const FVector& CamRight,
			const FVector& CamUp,
			double HalfOrthoCm,
			const FVector& BaseOrigin,
			const FVector& ApexNormal,
			int32 Res,
			FMacroRasterLayer& OutLayer,
			TArray<TPair<FIntPoint, FIntPoint>>* OutOptionalWireEdges = nullptr)
		{
			const int32 N = Res * Res;
			OutLayer.Hit.Init(0, N);
			OutLayer.DepthCm.Init(1.0e9f, N);
			OutLayer.Normal.Init(FVector::ZeroVector, N);
			OutLayer.HeightCm.Init(0.0f, N);
			if (OutOptionalWireEdges) OutOptionalWireEdges->Reset();

			auto Project = [&](const FVector& WP) -> FVector
			{
				const FVector Rel = WP - CamLoc;
				const double U = FVector::DotProduct(Rel, CamRight) / HalfOrthoCm;
				const double V = FVector::DotProduct(Rel, CamUp) / HalfOrthoCm;
				const double D = FVector::DotProduct(Rel, CamFwd);
				return FVector(
					0.5 * (U + 1.0) * static_cast<double>(Res),
					0.5 * (1.0 - V) * static_cast<double>(Res),
					D);
			};

			for (const FRoiTri& T : RoiTris)
			{
				const FVector& P0 = Mesh.WorldPositions[T.I0];
				const FVector& P1 = Mesh.WorldPositions[T.I1];
				const FVector& P2 = Mesh.WorldPositions[T.I2];
				const FVector S0 = Project(P0);
				const FVector S1 = Project(P1);
				const FVector S2 = Project(P2);
				if (S0.Z <= 0.01 && S1.Z <= 0.01 && S2.Z <= 0.01) continue;

				if (OutOptionalWireEdges)
				{
					const FIntPoint A(FMath::RoundToInt(S0.X), FMath::RoundToInt(S0.Y));
					const FIntPoint B(FMath::RoundToInt(S1.X), FMath::RoundToInt(S1.Y));
					const FIntPoint C(FMath::RoundToInt(S2.X), FMath::RoundToInt(S2.Y));
					OutOptionalWireEdges->Add(TPair<FIntPoint, FIntPoint>(A, B));
					OutOptionalWireEdges->Add(TPair<FIntPoint, FIntPoint>(B, C));
					OutOptionalWireEdges->Add(TPair<FIntPoint, FIntPoint>(C, A));
				}

				const int32 MinX = FMath::Clamp(FMath::FloorToInt(FMath::Min3(S0.X, S1.X, S2.X)), 0, Res - 1);
				const int32 MaxX = FMath::Clamp(FMath::CeilToInt(FMath::Max3(S0.X, S1.X, S2.X)), 0, Res - 1);
				const int32 MinY = FMath::Clamp(FMath::FloorToInt(FMath::Min3(S0.Y, S1.Y, S2.Y)), 0, Res - 1);
				const int32 MaxY = FMath::Clamp(FMath::CeilToInt(FMath::Max3(S0.Y, S1.Y, S2.Y)), 0, Res - 1);
				const double Area2 = (S1.X - S0.X) * (S2.Y - S0.Y) - (S2.X - S0.X) * (S1.Y - S0.Y);
				if (FMath::Abs(Area2) < 1.0e-6) continue;
				const double InvArea2 = 1.0 / Area2;

				const FVector N0 = Mesh.WorldNormals.IsValidIndex(T.I0) ? Mesh.WorldNormals[T.I0] : T.FaceNormal;
				const FVector N1 = Mesh.WorldNormals.IsValidIndex(T.I1) ? Mesh.WorldNormals[T.I1] : T.FaceNormal;
				const FVector N2 = Mesh.WorldNormals.IsValidIndex(T.I2) ? Mesh.WorldNormals[T.I2] : T.FaceNormal;

				for (int32 py = MinY; py <= MaxY; ++py)
				{
					const double SY = static_cast<double>(py) + 0.5;
					for (int32 px = MinX; px <= MaxX; ++px)
					{
						const double SX = static_cast<double>(px) + 0.5;
						const double W0 = ((S1.X - SX) * (S2.Y - SY) - (S2.X - SX) * (S1.Y - SY)) * InvArea2;
						const double W1 = ((S2.X - SX) * (S0.Y - SY) - (S0.X - SX) * (S2.Y - SY)) * InvArea2;
						const double W2 = 1.0 - W0 - W1;
						if (W0 < -1.0e-4 || W1 < -1.0e-4 || W2 < -1.0e-4) continue;
						const float D = static_cast<float>(W0 * S0.Z + W1 * S1.Z + W2 * S2.Z);
						const int32 pi = py * Res + px;
						if (D <= 0.01f || D >= OutLayer.DepthCm[pi]) continue;

						const FVector WP = P0 * W0 + P1 * W1 + P2 * W2;
						OutLayer.Hit[pi] = 1;
						OutLayer.DepthCm[pi] = D;
						OutLayer.Normal[pi] = (N0 * W0 + N1 * W1 + N2 * W2).GetSafeNormal();
						OutLayer.HeightCm[pi] = static_cast<float>(FVector::DotProduct(WP - BaseOrigin, ApexNormal));
					}
				}
			}
		}

		static bool ComposeBodyGloveDiagnosticStripPng(
			const FString& OutputPath,
			int32 PanelRes,
			const FMacroRasterLayer& SurfALayer,
			const FMacroRasterLayer& SurfBLayer,
			const FMacroRasterLayer& BodyBLayer,
			bool bHasDistinctGarment,
			const TArray<TPair<FIntPoint, FIntPoint>>& SurfBWireEdges,
			const FVector& CamFwd,
			const FVector& CamRight,
			const FVector& CamUp,
			float MaxAllowedAirPocketMm,
			const FBodyGloveOpticsReport& Report)
		{
			const int32 HeaderH = 34;
			const int32 FooterH = 38;
			const int32 CanvasW = PanelRes * 4;
			const int32 CanvasH = HeaderH + PanelRes + FooterH;
			TArray<FColor> Canvas;
			Canvas.Init(FColor(18, 20, 25, 255), CanvasW * CanvasH);

			for (int32 y = 0; y < HeaderH; ++y)
			{
				for (int32 x = 0; x < CanvasW; ++x)
				{
					Canvas[y * CanvasW + x] = FColor(28, 31, 38, 255);
				}
			}
			const int32 HdrScale = (PanelRes >= 300) ? 2 : 1;
			const int32 HdrY = (HdrScale == 2) ? 10 : 13;
			DrawBitmapText(Canvas, CanvasW, CanvasH, TEXT("1: STATE-A BASE CLAY"), 10, HdrY, FColor(220, 228, 240, 255), HdrScale);
			DrawBitmapText(Canvas, CanvasW, CanvasH, TEXT("2: STATE-B CLAY + WIRE"), PanelRes + 10, HdrY, FColor(220, 228, 240, 255), HdrScale);
			DrawBitmapText(Canvas, CanvasW, CanvasH, TEXT("3: RELIEF GAIN & SLACK"), PanelRes * 2 + 10, HdrY, FColor(255, 215, 130, 255), HdrScale);
			DrawBitmapText(Canvas, CanvasW, CanvasH, TEXT("4: DIGITAL SHEER X-RAY"), PanelRes * 3 + 10, HdrY, FColor(120, 235, 255, 255), HdrScale);

			// Panel 1: State A Clay
			for (int32 y = 0; y < PanelRes; ++y)
			{
				for (int32 x = 0; x < PanelRes; ++x)
				{
					const int32 pi = y * PanelRes + x;
					const int32 Dst = (HeaderH + y) * CanvasW + x;
					Canvas[Dst] = SurfALayer.Hit[pi]
						? ShadeClayNormal(SurfALayer.Normal[pi], CamFwd, CamRight, CamUp)
						: FColor(22, 24, 30, 255);
				}
			}

			// Panel 2: State B Clay + Wireframe (exposes <4-edge origami faceting & bottle-cap crown plateaus)
			for (int32 y = 0; y < PanelRes; ++y)
			{
				for (int32 x = 0; x < PanelRes; ++x)
				{
					const int32 pi = y * PanelRes + x;
					const int32 Dst = (HeaderH + y) * CanvasW + (PanelRes + x);
					Canvas[Dst] = SurfBLayer.Hit[pi]
						? ShadeClayNormal(SurfBLayer.Normal[pi], CamFwd, CamRight, CamUp)
						: FColor(22, 24, 30, 255);
				}
			}
			for (const TPair<FIntPoint, FIntPoint>& E : SurfBWireEdges)
			{
				if (E.Key.X >= 0 && E.Key.X < PanelRes && E.Key.Y >= 0 && E.Key.Y < PanelRes &&
					E.Value.X >= 0 && E.Value.X < PanelRes && E.Value.Y >= 0 && E.Value.Y < PanelRes)
				{
					DrawLineSegment(Canvas, CanvasW, CanvasH,
						PanelRes + E.Key.X, HeaderH + E.Key.Y,
						PanelRes + E.Value.X, HeaderH + E.Value.Y,
						FColor(45, 52, 65, 255), 1);
				}
			}

			// Panel 3: State A -> State B Millimeter Relief Heatmap
			const float ReliefScaleMm = FMath::Max(Report.StateBApexReliefGainMm * 1.15f, 6.0f);
			for (int32 y = 0; y < PanelRes; ++y)
			{
				for (int32 x = 0; x < PanelRes; ++x)
				{
					const int32 pi = y * PanelRes + x;
					const int32 Dst = (HeaderH + y) * CanvasW + (PanelRes * 2 + x);
					if (!SurfBLayer.Hit[pi])
					{
						Canvas[Dst] = FColor(20, 22, 28, 255);
						continue;
					}
					const float DeltaMm = SurfALayer.Hit[pi]
						? FMath::Max(0.0f, (SurfBLayer.HeightCm[pi] - SurfALayer.HeightCm[pi]) * 10.0f)
						: FMath::Max(0.0f, SurfBLayer.HeightCm[pi] * 10.0f);
					Canvas[Dst] = ColorFromMillimetersRamp(DeltaMm, ReliefScaleMm);
				}
			}

			// Panel 4: "Digital Sheer X-Ray" (Warm Terracotta Body Clay + 45% Translucent Ice-Cyan Garment + Midline Cutaway Profile)
			const int32 P4X = PanelRes * 3;
			const FMacroRasterLayer& UnderLayer = bHasDistinctGarment ? BodyBLayer : SurfALayer;
			for (int32 y = 0; y < PanelRes; ++y)
			{
				for (int32 x = 0; x < PanelRes; ++x)
				{
					const int32 pi = y * PanelRes + x;
					const int32 Dst = (HeaderH + y) * CanvasW + (P4X + x);
					FColor BaseCol(20, 22, 28, 255);

					if (UnderLayer.Hit[pi])
					{
						const FColor Clay = ShadeClayNormal(UnderLayer.Normal[pi], CamFwd, CamRight, CamUp);
						BaseCol = FColor(
							static_cast<uint8>(FMath::Clamp((Clay.R * 235) / 255, 0, 255)),
							static_cast<uint8>(FMath::Clamp((Clay.G * 158) / 255, 0, 255)),
							static_cast<uint8>(FMath::Clamp((Clay.B * 124) / 255, 0, 255)),
							255);
					}

					if (SurfBLayer.Hit[pi])
					{
						const FColor GClay = ShadeClayNormal(SurfBLayer.Normal[pi], CamFwd, CamRight, CamUp);
						FColor SheerTint(
							static_cast<uint8>(FMath::Clamp((GClay.R * 115) / 255, 0, 255)),
							static_cast<uint8>(FMath::Clamp((GClay.G * 220) / 255, 0, 255)),
							static_cast<uint8>(FMath::Clamp((GClay.B * 250) / 255, 0, 255)),
							255);

						if (bHasDistinctGarment && UnderLayer.Hit[pi])
						{
							const float GapMm = (SurfBLayer.HeightCm[pi] - UnderLayer.HeightCm[pi]) * 10.0f;
							if (GapMm < -0.35f)
							{
								// Poke-through highlight: vivid crimson
								SheerTint = FColor(255, 55, 70, 255);
							}
							else if (GapMm > MaxAllowedAirPocketMm)
							{
								// Floating air-pocket / tenting ledge: warm amber-gold
								SheerTint = FColor(255, 195, 55, 255);
							}
						}

						// 45% alpha blend over underlying terracotta body silhouette
						BaseCol = FColor(
							static_cast<uint8>((BaseCol.R * 55 + SheerTint.R * 45) / 100),
							static_cast<uint8>((BaseCol.G * 55 + SheerTint.G * 45) / 100),
							static_cast<uint8>((BaseCol.B * 55 + SheerTint.B * 45) / 100),
							255);
					}
					Canvas[Dst] = BaseCol;
				}
			}

			// Draw central horizontal 1:1 cross-section profile overlay at bottom of Panel 4 (Body = warm gold, Garment = ice cyan)
			const int32 MidRow = PanelRes / 2;
			float MinProfH = 1.0e9f, MaxProfH = -1.0e9f;
			int32 ValidProfCols = 0;
			for (int32 x = 8; x < PanelRes - 8; ++x)
			{
				const int32 pi = MidRow * PanelRes + x;
				if (UnderLayer.Hit[pi])
				{
					MinProfH = FMath::Min(MinProfH, UnderLayer.HeightCm[pi]);
					MaxProfH = FMath::Max(MaxProfH, UnderLayer.HeightCm[pi]);
					++ValidProfCols;
				}
				if (SurfBLayer.Hit[pi])
				{
					MinProfH = FMath::Min(MinProfH, SurfBLayer.HeightCm[pi]);
					MaxProfH = FMath::Max(MaxProfH, SurfBLayer.HeightCm[pi]);
					++ValidProfCols;
				}
			}
			if (ValidProfCols >= 12 && MaxProfH > MinProfH + 0.02f)
			{
				const int32 StripTop = HeaderH + PanelRes - 86;
				const int32 StripBot = HeaderH + PanelRes - 10;
				for (int32 py = StripTop - 4; py <= StripBot + 4; ++py)
				{
					for (int32 px = P4X + 6; px < P4X + PanelRes - 6; ++px)
					{
						FColor& C = Canvas[py * CanvasW + px];
						C = FColor(static_cast<uint8>(C.R / 3), static_cast<uint8>(C.G / 3), static_cast<uint8>(C.B / 3), 255);
					}
				}
				DrawBitmapText(Canvas, CanvasW, CanvasH, TEXT("MIDLINE X-RAY (GOLD=BODY CYAN=GARMENT)"), P4X + 8, StripTop - 2, FColor(220, 230, 245, 255), 1);

				const float SpanH = FMath::Max(MaxProfH - MinProfH, 0.4f);
				auto MapY = [&](float HCm) -> int32
				{
					const float Norm = FMath::Clamp((HCm - MinProfH) / SpanH, 0.0f, 1.0f);
					return StripBot - FMath::RoundToInt(Norm * static_cast<float>(StripBot - (StripTop + 12)));
				};

				int32 PrevBodyX = -1, PrevBodyY = -1;
				int32 PrevGarmX = -1, PrevGarmY = -1;
				for (int32 x = 10; x < PanelRes - 10; ++x)
				{
					const int32 pi = MidRow * PanelRes + x;
					if (UnderLayer.Hit[pi])
					{
						const int32 CurY = MapY(UnderLayer.HeightCm[pi]);
						if (PrevBodyX >= 0 && FMath::Abs(x - PrevBodyX) <= 3)
						{
							DrawLineSegment(Canvas, CanvasW, CanvasH, P4X + PrevBodyX, PrevBodyY, P4X + x, CurY, FColor(255, 190, 95, 255), 2);
						}
						PrevBodyX = x; PrevBodyY = CurY;
					}
					if (SurfBLayer.Hit[pi])
					{
						const int32 CurY = MapY(SurfBLayer.HeightCm[pi]);
						if (PrevGarmX >= 0 && FMath::Abs(x - PrevGarmX) <= 3)
						{
							DrawLineSegment(Canvas, CanvasW, CanvasH, P4X + PrevGarmX, PrevGarmY, P4X + x, CurY, FColor(95, 235, 255, 255), 2);
						}
						PrevGarmX = x; PrevGarmY = CurY;
					}
				}
			}

			for (int32 p = 1; p < 4; ++p)
			{
				DrawLineSegment(Canvas, CanvasW, CanvasH, PanelRes * p, 0, PanelRes * p, HeaderH + PanelRes, FColor(55, 62, 75, 255), 2);
			}

			const FString Footer = FString::Printf(
				TEXT("ADO BODY-GLOVE X-RAY | Relief=+%.2fmm AirGap=%.2fmm Slack=%dw/%.2fmm Plat=%.2f Edges=%d Undercut=%.0fdeg NormGain=%.2f | %s"),
				Report.StateBApexReliefGainMm,
				Report.TipAirPocketGapMm,
				Report.RadialSlackWedgeWaveCount,
				Report.MaxRadialSlackAmplitudeMm,
				Report.CrownPlateauFlatnessRatio,
				Report.ApexSpanningEdgeCount,
				Report.MaxBaseUndercutAngleDeg,
				Report.NormalToGeoTiltGainRatio,
				Report.bPassed ? TEXT("PASS") : *Report.FailureCode);
			const int32 FooterScale = (Footer.Len() * 12 + 28 <= CanvasW) ? 2 : 1;
			DrawBitmapText(Canvas, CanvasW, CanvasH, Footer, 12, HeaderH + PanelRes + 11,
				Report.bPassed ? FColor(135, 240, 170, 255) : FColor(255, 125, 125, 255), FooterScale);

			return SaveColorBufferToPng(OutputPath, CanvasW, CanvasH, Canvas);
		}
	}

	FBodyGloveOpticsReport RunTransitionalGarmentConformityOptics(
		UObject* BodyMeshOrComponent,
		UObject* OptionalGarmentMeshOrComponent,
		UObject* OptionalStateBGarmentOverride,
		const FBodyGloveOpticsConfig& Config)
	{
		using namespace BodyGloveOpticsInternal;

		FBodyGloveOpticsReport Report;
		if (!IsValid(BodyMeshOrComponent) ||
			BodyMeshOrComponent->HasAnyFlags(RF_ClassDefaultObject | RF_ArchetypeObject))
		{
			Report.FailureCode = TEXT("CONFORM_INVALID_INPUT");
			Report.FailureCodes.Add(Report.FailureCode);
			Report.SummaryLog = TEXT("[ADO BodyGloveOptics] Invalid or null BodyMeshOrComponent.");
			return Report;
		}

		TUniquePtr<FPreviewScene> TempPreviewScene;
		auto EnsurePreviewScene = [&]() -> FPreviewScene&
		{
			if (!TempPreviewScene.IsValid())
			{
				TempPreviewScene = MakeUnique<FPreviewScene>(FPreviewScene::ConstructionValues().SetCreateDefaultLighting(false));
			}
			return *TempPreviewScene;
		};

		auto ResolveToPrim = [&](UObject* Obj, bool& bOutSpawnedTemp, bool bPreferOuterGarmentOnActor) -> UPrimitiveComponent*
		{
			bOutSpawnedTemp = false;
			if (!IsValid(Obj) || Obj->HasAnyFlags(RF_ClassDefaultObject | RF_ArchetypeObject)) return nullptr;
			if (UPrimitiveComponent* P = Cast<UPrimitiveComponent>(Obj)) return P;
			if (AActor* Act = Cast<AActor>(Obj))
			{
				TArray<UPrimitiveComponent*> Prims;
				CollectActorHierarchyPrimitiveComponents(Act, Prims, true);
				UPrimitiveComponent* BestRank0 = nullptr;
				UPrimitiveComponent* BestOuter = nullptr;
				for (UPrimitiveComponent* P : Prims)
				{
					if (!IsValid(P) || !P->IsVisible()) continue;
					const USkinnedMeshComponent* Sk = Cast<USkinnedMeshComponent>(P);
					const UStaticMeshComponent* St = Cast<UStaticMeshComponent>(P);
					if (Sk && !Sk->GetSkinnedAsset()) continue;
					if (St && !St->GetStaticMesh()) continue;
					if (!Sk && !St) continue;
					if (ClassifyComponentLayerRank(P) > 0)
					{
						if (!BestOuter) BestOuter = P;
					}
					else if (!BestRank0)
					{
						BestRank0 = P;
					}
				}
				return bPreferOuterGarmentOnActor ? (BestOuter ? BestOuter : BestRank0) : (BestRank0 ? BestRank0 : BestOuter);
			}
			if (USkeletalMesh* SkMesh = Cast<USkeletalMesh>(Obj))
			{
				FPreviewScene& Scene = EnsurePreviewScene();
				USkeletalMeshComponent* Comp = NewObject<USkeletalMeshComponent>(GetTransientPackage(), NAME_None, RF_Transient);
				Comp->SetSkeletalMesh(SkMesh);
				Scene.AddComponent(Comp, FTransform::Identity);
				Comp->RefreshBoneTransforms(nullptr);
				bOutSpawnedTemp = true;
				return Comp;
			}
			if (UStaticMesh* StMesh = Cast<UStaticMesh>(Obj))
			{
				FPreviewScene& Scene = EnsurePreviewScene();
				UStaticMeshComponent* Comp = NewObject<UStaticMeshComponent>(GetTransientPackage(), NAME_None, RF_Transient);
				Comp->SetStaticMesh(StMesh);
				Scene.AddComponent(Comp, FTransform::Identity);
				bOutSpawnedTemp = true;
				return Comp;
			}
			return nullptr;
		};

		bool bBodyTemp = false, bGarmentTemp = false, bOverrideBTemp = false;
		UPrimitiveComponent* BodyPrim = ResolveToPrim(BodyMeshOrComponent, bBodyTemp, /*bPreferOuterGarmentOnActor=*/false);
		UPrimitiveComponent* GarmentPrim = OptionalGarmentMeshOrComponent
			? ResolveToPrim(OptionalGarmentMeshOrComponent, bGarmentTemp, /*bPreferOuterGarmentOnActor=*/true)
			: (Cast<AActor>(BodyMeshOrComponent) ? ResolveToPrim(BodyMeshOrComponent, bGarmentTemp, /*bPreferOuterGarmentOnActor=*/true) : nullptr);
		UPrimitiveComponent* OverrideBPrim = OptionalStateBGarmentOverride
			? ResolveToPrim(OptionalStateBGarmentOverride, bOverrideBTemp, /*bPreferOuterGarmentOnActor=*/true)
			: nullptr;

		if (!BodyPrim)
		{
			Report.FailureCode = TEXT("CONFORM_INVALID_INPUT");
			Report.FailureCodes.Add(Report.FailureCode);
			Report.SummaryLog = TEXT("[ADO BodyGloveOptics] Could not resolve BodyMeshOrComponent to a mesh primitive.");
			return Report;
		}
		if (OptionalGarmentMeshOrComponent != nullptr && !GarmentPrim)
		{
			Report.FailureCode = TEXT("CONFORM_INVALID_INPUT");
			Report.FailureCodes.Add(Report.FailureCode);
			Report.SummaryLog = TEXT("[ADO BodyGloveOptics] Could not resolve OptionalGarmentMeshOrComponent to a mesh primitive.");
			return Report;
		}
		if (OptionalStateBGarmentOverride != nullptr && !OverrideBPrim)
		{
			Report.FailureCode = TEXT("CONFORM_INVALID_INPUT");
			Report.FailureCodes.Add(Report.FailureCode);
			Report.SummaryLog = TEXT("[ADO BodyGloveOptics] Could not resolve OptionalStateBGarmentOverride to a mesh primitive.");
			return Report;
		}
		if (GarmentPrim == BodyPrim)
		{
			GarmentPrim = nullptr;
		}
		const bool bHasDistinctGarment = (GarmentPrim != nullptr || OverrideBPrim != nullptr);

		Report.BodyTargetName = BodyPrim->GetName();
		Report.GarmentTargetName = GarmentPrim ? GarmentPrim->GetName() : (OverrideBPrim ? OverrideBPrim->GetName() : Report.BodyTargetName);

		USkeletalMeshComponent* BodySkel = Cast<USkeletalMeshComponent>(BodyPrim);
		USkeletalMeshComponent* GarmentSkel = Cast<USkeletalMeshComponent>(GarmentPrim);

		// Snapshot live morph curves & guard notify/cloth flags so evaluation is 100% non-destructive
		TMap<FName, float> SavedBodyMorphs;
		TMap<FName, float> SavedGarmentMorphs;
		if (BodySkel && !bBodyTemp) SavedBodyMorphs = BodySkel->GetMorphTargetCurves();
		if (GarmentSkel && !bGarmentTemp) SavedGarmentMorphs = GarmentSkel->GetMorphTargetCurves();
		TWeakObjectPtr<USkeletalMeshComponent> WeakBodySkel = (!bBodyTemp) ? BodySkel : nullptr;
		TWeakObjectPtr<USkeletalMeshComponent> WeakGarmentSkel = (!bGarmentTemp) ? GarmentSkel : nullptr;
		const bool bMutatesMorphs = !Config.OptionalTransitionMorphName.IsNone();

		const bool bGarmentHasClothSim = (GarmentSkel != nullptr && !GarmentSkel->bDisableClothSimulation &&
			(GarmentSkel->GetClothingSimulationInteractor() != nullptr ||
				(GarmentSkel->GetSkeletalMeshAsset() != nullptr &&
				 !GarmentSkel->GetSkeletalMeshAsset()->IsCompiling() &&
				 GarmentSkel->GetSkeletalMeshAsset()->GetMeshClothingAssets().Num() > 0)));

		// Outer EOF flush runs LAST (C++ LIFO) AFTER GarmentAuditGuard & BodyAuditGuard restore flags & RecreateClothingActors!
		ON_SCOPE_EXIT
		{
			if (!bMutatesMorphs) return;
			if (UWorld* W = WeakBodySkel.IsValid() ? WeakBodySkel->GetWorld() : (WeakGarmentSkel.IsValid() ? WeakGarmentSkel->GetWorld() : nullptr); IsValid(W))
			{
				W->SendAllEndOfFrameUpdates();
			}
		};

		FSkeletalAuditGuardOptions BodyGuardOpts;
		BodyGuardOpts.bEnableEditorAnimation = true;
		BodyGuardOpts.bSuppressNotifies = true;
		BodyGuardOpts.bDisableURO = false;
		BodyGuardOpts.bUnpauseAnims = false;
		BodyGuardOpts.bForceAlwaysTickPose = false;
		FScopedSkeletalAuditGuard BodyAuditGuard((bMutatesMorphs && !bBodyTemp) ? BodySkel : nullptr, BodyGuardOpts);

		FSkeletalAuditGuardOptions GarmentGuardOpts = BodyGuardOpts;
		GarmentGuardOpts.bEnableEditorCloth = bGarmentHasClothSim;
		GarmentGuardOpts.bForceAlwaysTickPose = bGarmentHasClothSim;
		GarmentGuardOpts.bCreateTempClothActorsIfNeeded = bGarmentHasClothSim;
		GarmentGuardOpts.bRecreateClothOnRestore = (bGarmentHasClothSim && !bGarmentTemp);
		FScopedSkeletalAuditGuard GarmentAuditGuard(bMutatesMorphs ? GarmentSkel : nullptr, GarmentGuardOpts);
		FScopedChaosClothSimInEditorGuard ChaosSimEditorGuard(bMutatesMorphs ? Cast<USkinnedMeshComponent>(GarmentPrim) : nullptr);
		TWeakObjectPtr<UPrimitiveComponent> WeakBodyPrim(BodyPrim);
		TWeakObjectPtr<UPrimitiveComponent> WeakGarmentPrim(GarmentPrim);
		TWeakObjectPtr<USkinnedMeshComponent> WeakGarmentSkinned(Cast<USkinnedMeshComponent>(GarmentPrim));
		TWeakObjectPtr<UWorld> WeakAuditWorld(BodyPrim->GetWorld());

		ON_SCOPE_EXIT
		{
			if (!bMutatesMorphs) return;
			auto RestoreComp = [](USkeletalMeshComponent* Comp, const TMap<FName, float>& Curves)
			{
				if (!IsValid(Comp)) return;
				Comp->ClearMorphTargets();
				for (const TPair<FName, float>& KVP : Curves)
				{
					Comp->SetMorphTarget(KVP.Key, KVP.Value, false);
				}
				RefreshComponentMorphCurvesWithoutAnimEval(Comp, /*bAlsoRefreshLeaderFollowers=*/true, /*bFlushEndOfFrame=*/false);
			};
			if (WeakBodySkel.IsValid()) RestoreComp(WeakBodySkel.Get(), SavedBodyMorphs);
			if (WeakGarmentSkel.IsValid()) RestoreComp(WeakGarmentSkel.Get(), SavedGarmentMorphs);
			if (UPrimitiveComponent* BP = WeakBodyPrim.Get(); IsValid(BP))
			{
				TickActorNonSkeletalHelperComponents(BP->GetOwner(), 1.0f / 60.0f);
			}
			if (USkinnedMeshComponent* GReset = WeakGarmentSkinned.Get(); IsValid(GReset) && IsChaosClothComponent(GReset))
			{
				ResetClothSimulationAfterPoseRestore(GReset);
			}
			if (UWorld* W = WeakAuditWorld.Get(); IsValid(W))
			{
				W->SendAllEndOfFrameUpdates();
			}
		};

		const int32 SafeRes = FMath::Clamp(Config.Resolution, 128, 1024);
		FCaptureSession Session(BodyPrim->GetWorld(), SafeRes, /*bInEnableHardwareRhi=*/true);
		Report.bUsedHardwareRhi = Session.HasHardwareRhi();

		// Cross-LOD MorphLODModels survival check
		if (bMutatesMorphs)
		{
			USkeletalMesh* MorphAuditMesh = (GarmentSkel && GarmentSkel->GetSkeletalMeshAsset())
				? GarmentSkel->GetSkeletalMeshAsset()
				: (BodySkel ? BodySkel->GetSkeletalMeshAsset() : nullptr);
			if (UMorphTarget* MT = FindMorphTargetSafe(MorphAuditMesh, Config.OptionalTransitionMorphName))
			{
				const FSkeletalMeshRenderData* RD = MorphAuditMesh ? MorphAuditMesh->GetResourceForRendering() : nullptr;
				const int32 TotalMeshLods = RD ? RD->LODRenderData.Num() : MT->GetMorphLODModels().Num();
				const TArray<FMorphTargetLODModel>& Models = MT->GetMorphLODModels();
				float Lod0MaxDelta = 0.0f;
				if (Models.IsValidIndex(0))
				{
					for (const FMorphTargetDelta& D : Models[0].Vertices)
					{
						Lod0MaxDelta = FMath::Max(Lod0MaxDelta, D.PositionDelta.Size());
					}
				}
				if (TotalMeshLods >= 2 && Lod0MaxDelta >= 0.05f)
				{
					for (int32 LodIdx = 1; LodIdx < TotalMeshLods; ++LodIdx)
					{
						if (!Models.IsValidIndex(LodIdx) || Models[LodIdx].Vertices.Num() == 0)
						{
							Report.CollapsedOrExplodedMorphLodCount++;
							continue;
						}
						float LodMaxDelta = 0.0f;
						for (const FMorphTargetDelta& D : Models[LodIdx].Vertices)
						{
							LodMaxDelta = FMath::Max(LodMaxDelta, D.PositionDelta.Size());
						}
						if (LodMaxDelta < 0.12f * Lod0MaxDelta || LodMaxDelta > 3.5f * Lod0MaxDelta)
						{
							Report.CollapsedOrExplodedMorphLodCount++;
						}
					}
				}
			}
		}

		USkinnedMeshComponent* CompanionFace = FindCompanionFaceSkinnedComponent(BodyPrim);
		TWeakObjectPtr<USkinnedMeshComponent> WeakCompanionFace(CompanionFace);

		// Read State A (weight = 0 when morph transition requested)
		if (bMutatesMorphs)
		{
			if (USkeletalMeshComponent* LiveBodySkel = WeakBodySkel.Get(); IsValid(LiveBodySkel))
			{
				ApplyMorphWeightAndFlush(LiveBodySkel, SavedBodyMorphs, Config.OptionalTransitionMorphName, 0.0f, Session);
			}
			if (UPrimitiveComponent* LiveBodyP = WeakBodyPrim.Get(); IsValid(LiveBodyP))
			{
				TickActorNonSkeletalHelperComponents(LiveBodyP->GetOwner(), 1.0f / 60.0f);
			}
			if (USkeletalMeshComponent* LiveGarmSkel = WeakGarmentSkel.Get(); IsValid(LiveGarmSkel))
			{
				ApplyMorphWeightAndFlush(LiveGarmSkel, SavedGarmentMorphs, Config.OptionalTransitionMorphName, 0.0f, Session);
				if (bGarmentHasClothSim && WeakGarmentSkel.IsValid())
				{
					LiveGarmSkel = WeakGarmentSkel.Get();
					// Reset & settle cloth at State A (0.0) so non-zero pre-audit State-B morph weights don't bleed into State A!
					LiveGarmSkel->RecreateClothingActors();
					LiveGarmSkel->UpdateClothTransform();
					StepSkeletalClothSimulationSync(LiveGarmSkel, 6, 1.0f / 60.0f);
					if (USkeletalMeshComponent* LiveGarmSkel2 = WeakGarmentSkel.Get(); IsValid(LiveGarmSkel2))
					{
						if (UWorld* W = LiveGarmSkel2->GetWorld(); IsValid(W))
						{
							W->SendAllEndOfFrameUpdates();
						}
						if (WeakGarmentSkel.IsValid()) Session.InvalidateComponentCache(WeakGarmentSkel.Get());
					}
				}
			}
			else if (USkinnedMeshComponent* GarmentChaos = WeakGarmentSkinned.Get();
				IsValid(GarmentChaos) && IsChaosClothComponent(GarmentChaos))
			{
				ResetClothSimulationAfterPoseRestore(GarmentChaos);
				for (int32 s = 0; s < 6; ++s)
				{
					if (USkinnedMeshComponent* LiveChaos = WeakGarmentSkinned.Get(); IsValid(LiveChaos))
					{
						StepChaosClothComponentSync(LiveChaos, 1.0f / 60.0f);
					}
				}
				if (USkinnedMeshComponent* LiveChaos2 = WeakGarmentSkinned.Get(); IsValid(LiveChaos2))
				{
					if (UWorld* W = LiveChaos2->GetWorld(); IsValid(W))
					{
						W->SendAllEndOfFrameUpdates();
					}
					if (WeakGarmentSkinned.IsValid()) Session.InvalidateComponentCache(WeakGarmentSkinned.Get());
				}
			}
		}

		BodyPrim = WeakBodyPrim.Get();
		GarmentPrim = WeakGarmentPrim.Get();
		BodySkel = WeakBodySkel.Get();
		GarmentSkel = WeakGarmentSkel.Get();
		CompanionFace = WeakCompanionFace.Get();
		if (!IsValid(BodyPrim))
		{
			Report.FailureCode = TEXT("CONFORM_INVALID_INPUT");
			Report.FailureCodes.Add(Report.FailureCode);
			Report.SummaryLog = TEXT("[ADO BodyGloveOptics] Body component invalidated during State-A transition.");
			return Report;
		}
		const FActualGpuMeshReadbackData* PtrBodyA = nullptr;
		const FActualGpuMeshReadbackData* PtrGarmA = nullptr;
		if (IsValid(GarmentPrim))
		{
			DispatchAndReadBodyBeforeGarmentGpuGeometry(Session, BodyPrim, GarmentPrim, CompanionFace, PtrBodyA, PtrGarmA, nullptr, /*bPrepareSession=*/true);
		}
		else
		{
			TArray<UPrimitiveComponent*> StateAPrims = { BodyPrim };
			if (IsValid(CompanionFace) && CompanionFace != BodyPrim) StateAPrims.Add(CompanionFace);
			Session.PrepareFrameForComponents(StateAPrims);
			PtrBodyA = Session.GetOrReadGeometry(BodyPrim);
		}
		if (!PtrBodyA || PtrBodyA->WorldPositions.Num() < 3 || PtrBodyA->Indices.Num() < 3)
		{
			Report.FailureCode = TEXT("CONFORM_INVALID_INPUT");
			Report.FailureCodes.Add(Report.FailureCode);
			Report.SummaryLog = TEXT("[ADO BodyGloveOptics] Failed to read State-A geometry.");
			return Report;
		}
		if (GarmentPrim && (!PtrGarmA || PtrGarmA->WorldPositions.Num() < 3 || PtrGarmA->Indices.Num() < 3))
		{
			Report.FailureCode = TEXT("CONFORM_INVALID_INPUT");
			Report.FailureCodes.Add(Report.FailureCode);
			Report.SummaryLog = TEXT("[ADO BodyGloveOptics] Failed to read State-A geometry for OptionalGarmentMeshOrComponent.");
			return Report;
		}
		FActualGpuMeshReadbackData BodyGeomA = *PtrBodyA;
		FActualGpuMeshReadbackData GarmentGeomA = PtrGarmA ? *PtrGarmA : BodyGeomA;

		// Read State B (StateBMorphWeight or OptionalStateBGarmentOverride)
		FActualGpuMeshReadbackData BodyGeomB = BodyGeomA;
		FActualGpuMeshReadbackData GarmentGeomB = GarmentGeomA;
		UPrimitiveComponent* StateBEvalPrim = GarmentPrim ? GarmentPrim : BodyPrim;

		if (bMutatesMorphs)
		{
			if (USkeletalMeshComponent* LiveBodySkel = WeakBodySkel.Get(); IsValid(LiveBodySkel))
			{
				ApplyMorphWeightAndFlush(LiveBodySkel, SavedBodyMorphs, Config.OptionalTransitionMorphName, Config.StateBMorphWeight, Session);
			}
			if (UPrimitiveComponent* LiveBodyP = WeakBodyPrim.Get(); IsValid(LiveBodyP))
			{
				TickActorNonSkeletalHelperComponents(LiveBodyP->GetOwner(), 1.0f / 60.0f);
			}
			if (USkeletalMeshComponent* LiveGarmSkel = WeakGarmentSkel.Get(); IsValid(LiveGarmSkel))
			{
				ApplyMorphWeightAndFlush(LiveGarmSkel, SavedGarmentMorphs, Config.OptionalTransitionMorphName, Config.StateBMorphWeight, Session);
				if (bGarmentHasClothSim && WeakGarmentSkel.IsValid())
				{
					LiveGarmSkel = WeakGarmentSkel.Get();
					LiveGarmSkel->UpdateClothTransform();
					StepSkeletalClothSimulationSync(LiveGarmSkel, 12, 1.0f / 60.0f);
					if (USkeletalMeshComponent* LiveGarmSkel2 = WeakGarmentSkel.Get(); IsValid(LiveGarmSkel2))
					{
						if (UWorld* W = LiveGarmSkel2->GetWorld(); IsValid(W))
						{
							W->SendAllEndOfFrameUpdates();
						}
						if (WeakGarmentSkel.IsValid()) Session.InvalidateComponentCache(WeakGarmentSkel.Get());
					}
				}
			}
			else if (USkinnedMeshComponent* GarmentChaos = WeakGarmentSkinned.Get();
				IsValid(GarmentChaos) && IsChaosClothComponent(GarmentChaos))
			{
				for (int32 s = 0; s < 12; ++s)
				{
					if (USkinnedMeshComponent* LiveChaos = WeakGarmentSkinned.Get(); IsValid(LiveChaos))
					{
						StepChaosClothComponentSync(LiveChaos, 1.0f / 60.0f);
					}
				}
				if (USkinnedMeshComponent* LiveChaos2 = WeakGarmentSkinned.Get(); IsValid(LiveChaos2))
				{
					if (UWorld* W = LiveChaos2->GetWorld(); IsValid(W))
					{
						W->SendAllEndOfFrameUpdates();
					}
					if (WeakGarmentSkinned.IsValid()) Session.InvalidateComponentCache(WeakGarmentSkinned.Get());
				}
			}
			BodyPrim = WeakBodyPrim.Get();
			GarmentPrim = WeakGarmentPrim.Get();
			CompanionFace = WeakCompanionFace.Get();
			if (!IsValid(BodyPrim))
			{
				Report.FailureCode = TEXT("CONFORM_INVALID_INPUT");
				Report.FailureCodes.Add(Report.FailureCode);
				Report.SummaryLog = TEXT("[ADO BodyGloveOptics] Body component invalidated during State-B transition.");
				return Report;
			}
			StateBEvalPrim = IsValid(GarmentPrim) ? GarmentPrim : BodyPrim;
			if (IsValid(BodyPrim) && IsValid(GarmentPrim))
			{
				const FActualGpuMeshReadbackData* PB = nullptr;
				const FActualGpuMeshReadbackData* PG = nullptr;
				if (DispatchAndReadBodyBeforeGarmentGpuGeometry(Session, BodyPrim, GarmentPrim, CompanionFace, PB, PG, nullptr, /*bPrepareSession=*/true))
				{
					BodyGeomB = *PB;
					GarmentGeomB = *PG;
				}
			}
			else if (IsValid(BodyPrim))
			{
				TArray<UPrimitiveComponent*> StateBPrims = { BodyPrim };
				if (IsValid(CompanionFace) && CompanionFace != BodyPrim) StateBPrims.Add(CompanionFace);
				Session.PrepareFrameForComponents(StateBPrims);
				if (const FActualGpuMeshReadbackData* PB = Session.GetOrReadGeometry(BodyPrim))
				{
					BodyGeomB = *PB;
					GarmentGeomB = BodyGeomB;
				}
			}
		}

		if (OverrideBPrim)
		{
			const FActualGpuMeshReadbackData* POvBody = nullptr;
			const FActualGpuMeshReadbackData* POv = nullptr;
			DispatchAndReadBodyBeforeGarmentGpuGeometry(Session, BodyPrim, OverrideBPrim, CompanionFace, POvBody, POv, nullptr, /*bPrepareSession=*/true);
			if (!POv || POv->WorldPositions.Num() < 3 || POv->Indices.Num() < 3)
			{
				Report.FailureCode = TEXT("CONFORM_INVALID_INPUT");
				Report.FailureCodes.Add(Report.FailureCode);
				Report.SummaryLog = TEXT("[ADO BodyGloveOptics] OptionalStateBGarmentOverride geometry readback failed or returned an empty mesh.");
				return Report;
			}
			GarmentGeomB = *POv;
			StateBEvalPrim = OverrideBPrim;
			if (!GarmentPrim)
			{
				// Single-mesh StateA vs OverrideB comparison unless distinct GarmentPrim was also supplied
				GarmentGeomA = BodyGeomA;
			}
		}

		const FActualGpuMeshReadbackData& SurfA = bHasDistinctGarment ? GarmentGeomA : BodyGeomA;
		const FActualGpuMeshReadbackData& SurfB = bHasDistinctGarment ? GarmentGeomB : BodyGeomB;

		// Resolve initial focus center & outward normal
		const double RoiRadiusCm = FMath::Max(static_cast<double>(Config.FocusRadiusCm), 1.5);
		FVector SeedFocus = Config.FocusCenterWorld;
		bool bHasExplicitSeed = !SeedFocus.IsNearlyZero();
		if (!Config.OptionalFocusBoneName.IsNone())
		{
			if (const USkinnedMeshComponent* Sk = Cast<USkinnedMeshComponent>(BodyPrim))
			{
				FTransform BoneXf;
				const int32 BIdx = Sk->GetBoneIndex(Config.OptionalFocusBoneName);
				if (BIdx != INDEX_NONE && TryGetValidBoneWorldTransform(Sk, BIdx, BoneXf, true))
				{
					SeedFocus = BoneXf.GetLocation() + Config.FocusCenterWorld;
					bHasExplicitSeed = true;
				}
			}
		}

		// Measure peak State A -> State B displacement to auto-locate apex (or refine within ROI)
		double BestNormalDispCm = 0.0;
		int32 BestDispVert = INDEX_NONE;
		bool bBestDispFromBody = false;
		if (BodyGeomA.WorldPositions.Num() == BodyGeomB.WorldPositions.Num())
		{
			for (int32 v = 0; v < BodyGeomB.WorldPositions.Num(); ++v)
			{
				if (BodyGeomB.ValidSectionVertexMask.IsValidIndex(v) && !BodyGeomB.ValidSectionVertexMask[v]) continue;
				const FVector& PA = BodyGeomA.WorldPositions[v];
				const FVector& PB = BodyGeomB.WorldPositions[v];
				if (bHasExplicitSeed && FVector::DistSquared(PB, SeedFocus) > RoiRadiusCm * RoiRadiusCm) continue;
				const FVector Delta = PB - PA;
				const FVector NA = BodyGeomA.WorldNormals.IsValidIndex(v) ? BodyGeomA.WorldNormals[v].GetSafeNormal() : Delta.GetSafeNormal();
				const double OutDisp = !NA.IsNearlyZero() ? FVector::DotProduct(Delta, NA) : Delta.Size();
				if (OutDisp > BestNormalDispCm)
				{
					BestNormalDispCm = OutDisp;
					BestDispVert = v;
					bBestDispFromBody = true;
				}
			}
		}
		if (BestNormalDispCm < 0.02 && SurfA.WorldPositions.Num() == SurfB.WorldPositions.Num())
		{
			for (int32 v = 0; v < SurfB.WorldPositions.Num(); ++v)
			{
				if (SurfB.ValidSectionVertexMask.IsValidIndex(v) && !SurfB.ValidSectionVertexMask[v]) continue;
				const FVector& PA = SurfA.WorldPositions[v];
				const FVector& PB = SurfB.WorldPositions[v];
				if (bHasExplicitSeed && FVector::DistSquared(PB, SeedFocus) > RoiRadiusCm * RoiRadiusCm) continue;
				const FVector Delta = PB - PA;
				const FVector NA = SurfA.WorldNormals.IsValidIndex(v) ? SurfA.WorldNormals[v].GetSafeNormal() : Delta.GetSafeNormal();
				const double OutDisp = !NA.IsNearlyZero() ? FVector::DotProduct(Delta, NA) : Delta.Size();
				if (OutDisp > BestNormalDispCm)
				{
					BestNormalDispCm = OutDisp;
					BestDispVert = v;
					bBestDispFromBody = false;
				}
			}
		}

		FVector ApexNormal = FVector::ZeroVector;
		if (BestDispVert != INDEX_NONE && BestNormalDispCm >= 0.02)
		{
			if (bBestDispFromBody && BodyGeomB.WorldPositions.IsValidIndex(BestDispVert))
			{
				Report.EvaluatedApexWorld = BodyGeomB.WorldPositions[BestDispVert];
				ApexNormal = BodyGeomA.WorldNormals.IsValidIndex(BestDispVert)
					? BodyGeomA.WorldNormals[BestDispVert].GetSafeNormal()
					: (BodyGeomB.WorldNormals.IsValidIndex(BestDispVert) ? BodyGeomB.WorldNormals[BestDispVert].GetSafeNormal() : FVector::ZeroVector);
			}
			else if (SurfB.WorldPositions.IsValidIndex(BestDispVert))
			{
				Report.EvaluatedApexWorld = SurfB.WorldPositions[BestDispVert];
				ApexNormal = SurfA.WorldNormals.IsValidIndex(BestDispVert)
					? SurfA.WorldNormals[BestDispVert].GetSafeNormal()
					: (SurfB.WorldNormals.IsValidIndex(BestDispVert) ? SurfB.WorldNormals[BestDispVert].GetSafeNormal() : FVector::ZeroVector);
			}
			Report.StateBApexReliefGainMm = static_cast<float>(BestNormalDispCm * 10.0);
		}
		else
		{
			// Single-state geometry fallback: anchor to skeleton-verified anatomical bust ROI via intrinsic character frame
			// when available (immune to headless MetaHuman truncation & rotated/Mixamo rigs), otherwise use mesh bounds center.
			const USkinnedMeshComponent* BodySkinned = Cast<USkinnedMeshComponent>(BodyPrim);
			FIntrinsicCharacterFrame CharFrame;
			if (BodySkinned)
			{
				CharFrame = DeriveIntrinsicCharacterFrame(BodySkinned, /*bAllowRefPoseFallback=*/true);
			}
			else if (BodyPrim && BodyPrim->GetOwner())
			{
				CharFrame = DeriveActorLookdevFrame(BodyPrim->GetOwner());
			}
			const FVector FallbackFwd = !CharFrame.FwdAxis.IsNearlyZero() ? CharFrame.FwdAxis : FVector(0.0, 1.0, 0.0);

			if (!bHasExplicitSeed)
			{
				const FActualGpuMeshReadbackData* FaceGeomForBust = IsValid(CompanionFace) ? Session.GetOrReadGeometry(CompanionFace) : nullptr;
				FAnatomicalBustRegion BustRegion;
				if (BodySkinned && ResolveAnatomicalBustRegion(BodySkinned, BodyGeomB, FaceGeomForBust, CharFrame, BustRegion) &&
					BustRegion.bValid && BustRegion.bDerivedFromSkeleton)
				{
					const double ApexLat = BustRegion.bHasBilateralApex ? BustRegion.LeftApexLat : BustRegion.BustApexLatHalfSepCm;
					const double ApexFwd = BustRegion.bHasBilateralApex ? BustRegion.LeftApexFwd : BustRegion.BodySternumFwd;
					SeedFocus = CharFrame.Origin +
						CharFrame.UpAxis * BustRegion.BustApexUp +
						CharFrame.LeftAxis * ApexLat +
						CharFrame.FwdAxis * ApexFwd;
				}
				else
				{
					FBox Bounds(ForceInit);
					for (int32 v = 0; v < BodyGeomB.WorldPositions.Num(); ++v)
					{
						if (BodyGeomB.ValidSectionVertexMask.IsValidIndex(v) && !BodyGeomB.ValidSectionVertexMask[v]) continue;
						const FVector& PV = BodyGeomB.WorldPositions[v];
						if (FMath::IsFinite(PV.X) && FMath::IsFinite(PV.Y) && FMath::IsFinite(PV.Z))
						{
							Bounds += PV;
						}
					}
					SeedFocus = Bounds.IsValid ? Bounds.GetCenter() : FVector::ZeroVector;
				}
			}
			FVector NormalAccum = FVector::ZeroVector;
			int32 NearCount = 0;
			for (int32 v = 0; v < BodyGeomB.WorldPositions.Num(); ++v)
			{
				if (BodyGeomB.ValidSectionVertexMask.IsValidIndex(v) && !BodyGeomB.ValidSectionVertexMask[v]) continue;
				if (FVector::DistSquared(BodyGeomB.WorldPositions[v], SeedFocus) <= RoiRadiusCm * RoiRadiusCm)
				{
					if (BodyGeomB.WorldNormals.IsValidIndex(v)) NormalAccum += BodyGeomB.WorldNormals[v];
					++NearCount;
				}
			}
			ApexNormal = NormalAccum.GetSafeNormal();
			if (ApexNormal.IsNearlyZero()) ApexNormal = FallbackFwd;

			double BestH = -1.0e18;
			Report.EvaluatedApexWorld = SeedFocus;
			for (int32 v = 0; v < BodyGeomB.WorldPositions.Num(); ++v)
			{
				if (BodyGeomB.ValidSectionVertexMask.IsValidIndex(v) && !BodyGeomB.ValidSectionVertexMask[v]) continue;
				const FVector& P = BodyGeomB.WorldPositions[v];
				if (FVector::DistSquared(P, SeedFocus) > RoiRadiusCm * RoiRadiusCm) continue;
				const double H = FVector::DotProduct(P - SeedFocus, ApexNormal);
				if (H > BestH)
				{
					BestH = H;
					Report.EvaluatedApexWorld = P;
				}
			}
		}

		if (ApexNormal.IsNearlyZero())
		{
			if (const USkinnedMeshComponent* BodySk = Cast<USkinnedMeshComponent>(BodyPrim))
			{
				const FIntrinsicCharacterFrame FallbackFrame = DeriveIntrinsicCharacterFrame(BodySk, /*bAllowRefPoseFallback=*/true);
				ApexNormal = !FallbackFrame.FwdAxis.IsNearlyZero() ? FallbackFrame.FwdAxis : FVector(0.0, 1.0, 0.0);
			}
			else
			{
				ApexNormal = FVector(0.0, 1.0, 0.0);
			}
		}

		// Build orthonormal polar tangent plane (TangentU, TangentV, ApexNormal)
		FVector RefUp(0.0, 0.0, 1.0);
		if (FMath::Abs(FVector::DotProduct(ApexNormal, RefUp)) > 0.92)
		{
			RefUp = FVector(1.0, 0.0, 0.0);
		}
		const FVector TangentU = FVector::CrossProduct(RefUp, ApexNormal).GetSafeNormal();
		const FVector TangentV = FVector::CrossProduct(ApexNormal, TangentU).GetSafeNormal();

		TArray<FRoiTri> SurfATris, SurfBTris, BodyBTris;
		GatherRoiTriangles(SurfA, Report.EvaluatedApexWorld, RoiRadiusCm, ApexNormal, SurfATris);
		GatherRoiTriangles(SurfB, Report.EvaluatedApexWorld, RoiRadiusCm, ApexNormal, SurfBTris);
		GatherRoiTriangles(BodyGeomB, Report.EvaluatedApexWorld, RoiRadiusCm, ApexNormal, BodyBTris);

		if (SurfBTris.Num() < 2)
		{
			Report.FailureCode = TEXT("CONFORM_INVALID_INPUT");
			Report.FailureCodes.Add(Report.FailureCode);
			Report.SummaryLog = FString::Printf(TEXT("[ADO BodyGloveOptics] Insufficient triangles (%d) within FocusRadiusCm=%.2f of apex."), SurfBTris.Num(), RoiRadiusCm);
			return Report;
		}

		// Collect unique ROI vertices on SurfB and compute polar coordinates (r, theta, h)
		TSet<int32> RoiVertSet;
		for (const FRoiTri& T : SurfBTris)
		{
			RoiVertSet.Add(T.I0);
			RoiVertSet.Add(T.I1);
			RoiVertSet.Add(T.I2);
		}

		struct FPolarSample
		{
			int32 VertIdx = 0;
			double U = 0.0;
			double V = 0.0;
			double R = 0.0;
			double Theta = 0.0;
			double H = 0.0;
		};
		TArray<FPolarSample> SamplesB;
		SamplesB.Reserve(RoiVertSet.Num());
		double PeakCrownH = -1.0e18;
		TArray<double> OuterRingHeights;

		for (int32 VIdx : RoiVertSet)
		{
			const FVector Rel = SurfB.WorldPositions[VIdx] - Report.EvaluatedApexWorld;
			FPolarSample S;
			S.VertIdx = VIdx;
			S.U = FVector::DotProduct(Rel, TangentU);
			S.V = FVector::DotProduct(Rel, TangentV);
			S.R = FMath::Sqrt(S.U * S.U + S.V * S.V);
			if (S.R > RoiRadiusCm) continue;
			S.Theta = FMath::Atan2(S.V, S.U);
			S.H = FVector::DotProduct(Rel, ApexNormal);
			if (S.R <= RoiRadiusCm * 0.25)
			{
				PeakCrownH = FMath::Max(PeakCrownH, S.H);
			}
			if (S.R >= RoiRadiusCm * 0.62 && S.R <= RoiRadiusCm * 0.98)
			{
				OuterRingHeights.Add(S.H);
			}
			SamplesB.Add(S);
		}

		if (PeakCrownH < -1.0e15) PeakCrownH = 0.0;
		OuterRingHeights.Sort();
		const double PerimeterBaseH = (OuterRingHeights.Num() > 0)
			? OuterRingHeights[OuterRingHeights.Num() / 2]
			: -0.4;
		const double StaticProminenceCm = FMath::Max(0.0, PeakCrownH - PerimeterBaseH);
		if (Report.StateBApexReliefGainMm < 0.1f)
		{
			Report.StateBApexReliefGainMm = static_cast<float>(StaticProminenceCm * 10.0);
		}
		const float EffectiveReliefMm = FMath::Max(Report.StateBApexReliefGainMm, static_cast<float>(StaticProminenceCm * 10.0));

		// Detect effective apex feature radius (where elevation drops to 22% of crown prominence above perimeter baseline)
		constexpr int32 NumRadialBins = 24;
		double DetectedRadCm = RoiRadiusCm * 0.40;
		if (StaticProminenceCm >= 0.15)
		{
			const double ThresholdH = PerimeterBaseH + 0.22 * StaticProminenceCm;
			for (int32 b = 2; b < NumRadialBins; ++b)
			{
				const double RLo = (static_cast<double>(b) / NumRadialBins) * RoiRadiusCm;
				const double RHi = (static_cast<double>(b + 1) / NumRadialBins) * RoiRadiusCm;
				double SumH = 0.0;
				int32 Cnt = 0;
				for (const FPolarSample& S : SamplesB)
				{
					if (S.R >= RLo && S.R < RHi)
					{
						SumH += S.H;
						++Cnt;
					}
				}
				if (Cnt >= 3 && (SumH / Cnt) <= ThresholdH)
				{
					DetectedRadCm = 0.5 * (RLo + RHi);
					break;
				}
			}
		}
		DetectedRadCm = FMath::Clamp(DetectedRadCm, 0.35, RoiRadiusCm * 0.80);
		Report.DetectedApexRadiusCm = static_cast<float>(DetectedRadCm);

		// 1. Circumferential Radial Slack-Wedge Bunching (subtract m=0,1,2 elliptic tilt baseline across 24 angular sectors)
		{
			constexpr int32 NumSectors = 24;
			const double SkirtRLo = DetectedRadCm * 0.45;
			const double SkirtRHi = FMath::Min(RoiRadiusCm * 0.96, DetectedRadCm * 1.45);
			TArray<double> SectorVals[NumSectors];
			for (const FPolarSample& S : SamplesB)
			{
				if (S.R < SkirtRLo || S.R > SkirtRHi) continue;
				const double NormAng = (S.Theta + PI) / (2.0 * PI);
				const int32 Sec = FMath::Clamp(FMath::FloorToInt(NormAng * NumSectors), 0, NumSectors - 1);
				// Use StateA->StateB normal displacement when dual-state, otherwise static height
				double ValCm = S.H;
				if (SurfA.WorldPositions.Num() == SurfB.WorldPositions.Num() && BestNormalDispCm >= 0.02)
				{
					ValCm = FVector::DotProduct(SurfB.WorldPositions[S.VertIdx] - SurfA.WorldPositions[S.VertIdx], ApexNormal);
				}
				SectorVals[Sec].Add(ValCm);
			}

			double SectorMean[NumSectors];
			bool SectorValid[NumSectors];
			int32 PopulatedSectors = 0;
			for (int32 s = 0; s < NumSectors; ++s)
			{
				if (SectorVals[s].Num() > 0)
				{
					SectorVals[s].Sort();
					SectorMean[s] = SectorVals[s][SectorVals[s].Num() / 2];
					SectorValid[s] = true;
					++PopulatedSectors;
				}
				else
				{
					SectorMean[s] = 0.0;
					SectorValid[s] = false;
				}
			}

			if (PopulatedSectors >= 16)
			{
				// Fill sparse single-sector gaps by circular neighbor average
				for (int32 s = 0; s < NumSectors; ++s)
				{
					if (!SectorValid[s])
					{
						int32 Prev = (s + NumSectors - 1) % NumSectors;
						int32 Next = (s + 1) % NumSectors;
						while (!SectorValid[Prev] && Prev != s) Prev = (Prev + NumSectors - 1) % NumSectors;
						while (!SectorValid[Next] && Next != s) Next = (Next + 1) % NumSectors;
						SectorMean[s] = 0.5 * (SectorMean[Prev] + SectorMean[Next]);
					}
				}

				// Fit and subtract m = 0, 1, 2 Fourier harmonics (natural chest slope & oval ellipticity)
				double A0 = 0.0, A1 = 0.0, B1 = 0.0, A2 = 0.0, B2 = 0.0;
				for (int32 s = 0; s < NumSectors; ++s)
				{
					const double Ang = -PI + (static_cast<double>(s) + 0.5) * (2.0 * PI / NumSectors);
					A0 += SectorMean[s];
					A1 += SectorMean[s] * FMath::Cos(Ang);
					B1 += SectorMean[s] * FMath::Sin(Ang);
					A2 += SectorMean[s] * FMath::Cos(2.0 * Ang);
					B2 += SectorMean[s] * FMath::Sin(2.0 * Ang);
				}
				A0 /= NumSectors;
				A1 *= (2.0 / NumSectors); B1 *= (2.0 / NumSectors);
				A2 *= (2.0 / NumSectors); B2 *= (2.0 / NumSectors);

				double ResidualMm[NumSectors];
				double MinResMm = 1.0e9, MaxResMm = -1.0e9;
				for (int32 s = 0; s < NumSectors; ++s)
				{
					const double Ang = -PI + (static_cast<double>(s) + 0.5) * (2.0 * PI / NumSectors);
					const double Smooth = A0 + A1 * FMath::Cos(Ang) + B1 * FMath::Sin(Ang) + A2 * FMath::Cos(2.0 * Ang) + B2 * FMath::Sin(2.0 * Ang);
					ResidualMm[s] = (SectorMean[s] - Smooth) * 10.0;
					MinResMm = FMath::Min(MinResMm, ResidualMm[s]);
					MaxResMm = FMath::Max(MaxResMm, ResidualMm[s]);
				}

				int32 WavePeaks = 0;
				for (int32 s = 0; s < NumSectors; ++s)
				{
					const double Prev = ResidualMm[(s + NumSectors - 1) % NumSectors];
					const double Cur = ResidualMm[s];
					const double Next = ResidualMm[(s + 1) % NumSectors];
					if (Cur > 0.25 && Cur >= Prev && Cur > Next)
					{
						++WavePeaks;
					}
				}
				Report.RadialSlackWedgeWaveCount = WavePeaks;
				Report.MaxRadialSlackAmplitudeMm = static_cast<float>(0.5 * (MaxResMm - MinResMm));
			}
		}

		// 2. Garment-to-Body 3D Tip Air-Pocket Gap & Medial Overhang Tenting Ledge
		if (bHasDistinctGarment && BodyBTris.Num() >= 2)
		{
			TArray<int32> BodyBTriIdxList;
			BodyBTriIdxList.SetNumUninitialized(BodyBTris.Num());
			for (int32 ti = 0; ti < BodyBTris.Num(); ++ti)
			{
				BodyBTriIdxList[ti] = ti;
			}
			auto GetBodyBTri = [&](int32 TriIdx, FVector& OutP0, FVector& OutP1, FVector& OutP2, FVector& OutUnitN) -> bool
			{
				if (!BodyBTris.IsValidIndex(TriIdx)) return false;
				const FRoiTri& BT = BodyBTris[TriIdx];
				OutP0 = BodyGeomB.WorldPositions[BT.I0];
				OutP1 = BodyGeomB.WorldPositions[BT.I1];
				OutP2 = BodyGeomB.WorldPositions[BT.I2];
				OutUnitN = BT.FaceNormal;
				return !OutUnitN.IsNearlyZero();
			};

			// Prefer same-hemisphere body triangles (Dot >= -0.25) so tight cleavage/axilla overhangs never jump
			// across an air gap onto an opposing body wall; confirm negative interior signs via signed ray winding.
			auto QuerySignedClearanceToBodyMm = [&](const FVector& GarmentPt, const FVector* ExpectedOutwardN, FVector* OutBodyTriNormal = nullptr) -> double
			{
				double SameHemiBestD2 = DBL_MAX;
				FVector SameHemiBestCP = GarmentPt;
				FVector SameHemiBestN = ApexNormal;

				double AnyBestD2 = DBL_MAX;
				FVector AnyBestCP = GarmentPt;
				FVector AnyBestN = ApexNormal;

				const bool bFilterNormal = (ExpectedOutwardN != nullptr && !ExpectedOutwardN->IsNearlyZero());
				const FVector UnitExpectedN = bFilterNormal ? ExpectedOutwardN->GetSafeNormal() : FVector::ZeroVector;

				for (const FRoiTri& BT : BodyBTris)
				{
					const FVector CP = ClosestPointOnTriangle3D(
						GarmentPt,
						BodyGeomB.WorldPositions[BT.I0],
						BodyGeomB.WorldPositions[BT.I1],
						BodyGeomB.WorldPositions[BT.I2]);
					const double D2 = FVector::DistSquared(GarmentPt, CP);
					if (D2 < AnyBestD2)
					{
						AnyBestD2 = D2;
						AnyBestCP = CP;
						AnyBestN = BT.FaceNormal;
					}
					if (bFilterNormal && FVector::DotProduct(BT.FaceNormal, UnitExpectedN) >= -0.25 && D2 < SameHemiBestD2)
					{
						SameHemiBestD2 = D2;
						SameHemiBestCP = CP;
						SameHemiBestN = BT.FaceNormal;
					}
				}
				const bool bUseSameHemi = (bFilterNormal && SameHemiBestD2 < DBL_MAX);
				const double ChosenD2 = bUseSameHemi ? SameHemiBestD2 : AnyBestD2;
				const FVector& ChosenCP = bUseSameHemi ? SameHemiBestCP : AnyBestCP;
				const FVector& ChosenN = bUseSameHemi ? SameHemiBestN : AnyBestN;
				if (OutBodyTriNormal) *OutBodyTriNormal = ChosenN;
				const FVector Diff = GarmentPt - ChosenCP;
				double Sign = (FVector::DotProduct(Diff, ChosenN) >= 0.0) ? 1.0 : -1.0;
				if (Sign < 0.0 && ChosenD2 > 0.01 * 0.01 && BodyBTris.Num() >= 4)
				{
					FVector RayDir = (ChosenCP - GarmentPt).GetSafeNormal();
					if (RayDir.IsNearlyZero()) RayDir = ChosenN;
					const bool bConfirmedInterior = ConfirmInteriorPointBySignedRayWinding(
						GarmentPt, RayDir, RoiRadiusCm * 2.0, BodyBTriIdxList, GetBodyBTri);
					if (!bConfirmedInterior)
					{
						Sign = 1.0;
					}
				}
				return Sign * FMath::Sqrt(ChosenD2) * 10.0;
			};

			// Crown tip air-pocket gap (r <= 0.35 * DetectedRadCm)
			const double TipCapR = FMath::Max(0.25, DetectedRadCm * 0.38);
			TArray<double> TipGapsMm;
			for (const FPolarSample& S : SamplesB)
			{
				if (S.R <= TipCapR)
				{
					const FVector* VertN = SurfB.WorldNormals.IsValidIndex(S.VertIdx) ? &SurfB.WorldNormals[S.VertIdx] : &ApexNormal;
					TipGapsMm.Add(QuerySignedClearanceToBodyMm(SurfB.WorldPositions[S.VertIdx], VertN));
				}
			}
			// Also sample triangle centroids near the crown so coarse single-triangle tent caps bridging across the tip are caught!
			for (const FRoiTri& GT : SurfBTris)
			{
				const FVector Cent = (SurfB.WorldPositions[GT.I0] + SurfB.WorldPositions[GT.I1] + SurfB.WorldPositions[GT.I2]) / 3.0;
				const FVector Rel = Cent - Report.EvaluatedApexWorld;
				const double U = FVector::DotProduct(Rel, TangentU);
				const double V = FVector::DotProduct(Rel, TangentV);
				if (U * U + V * V <= TipCapR * TipCapR)
				{
					TipGapsMm.Add(QuerySignedClearanceToBodyMm(Cent, &GT.FaceNormal));
				}
			}
			if (TipGapsMm.Num() > 0)
			{
				TipGapsMm.Sort();
				// Surface poke-through if minimum < -0.5 mm, otherwise report P75 tip air-pocket gap
				if (TipGapsMm[0] < -0.50)
				{
					Report.TipAirPocketGapMm = static_cast<float>(TipGapsMm[0]);
				}
				else
				{
					Report.TipAirPocketGapMm = static_cast<float>(TipGapsMm[FMath::Clamp(FMath::FloorToInt(TipGapsMm.Num() * 0.75), 0, TipGapsMm.Num() - 1)]);
				}
			}

			// Medial / peripheral overhang tenting ledge slope divergence
			float MaxLedgeSlopeDeg = 0.0f;
			for (const FRoiTri& GT : SurfBTris)
			{
				const FVector Cent = (SurfB.WorldPositions[GT.I0] + SurfB.WorldPositions[GT.I1] + SurfB.WorldPositions[GT.I2]) / 3.0;
				const FVector Rel = Cent - Report.EvaluatedApexWorld;
				const double R = FVector2D(FVector::DotProduct(Rel, TangentU), FVector::DotProduct(Rel, TangentV)).Size();
				if (R < DetectedRadCm * 0.45 || R > DetectedRadCm * 1.55) continue;

				FVector BodyN = ApexNormal;
				const double GapMm = QuerySignedClearanceToBodyMm(Cent, &GT.FaceNormal, &BodyN);
				if (GapMm >= 1.5)
				{
					MaxLedgeSlopeDeg = FMath::Max(MaxLedgeSlopeDeg, AngleBetweenDeg(GT.FaceNormal, BodyN));
				}
			}
			Report.MedialOverhangLedgeSlopeDeg = MaxLedgeSlopeDeg;
		}

		// 3. Bottle-Cap Crown Plateau, 4. <4-Edge Origami Faceting, and 5. >75-deg Vacuum-Button Base Undercut
		{
			const double CrownMinH = PerimeterBaseH + 0.55 * StaticProminenceCm;
			const double DomeEdgeMinH = PerimeterBaseH + 0.35 * StaticProminenceCm;
			double TotalCrownArea = 0.0;
			double FlatCrownArea = 0.0;
			int32 CrownTriCount = 0;

			// O(N) 27-neighbor canonical vertex IDs so UV seams don't double-count spanning edges
			TMap<int32, int32> LocalCanon;
			TArray<int32> RoiVertList = RoiVertSet.Array();
			TArray<FVector> RoiVertPositions;
			RoiVertPositions.Reserve(RoiVertList.Num());
			for (int32 Vi : RoiVertList)
			{
				RoiVertPositions.Add(SurfB.WorldPositions[Vi]);
			}
			TArray<int32> RoiVertToCanon;
			TArray<FVector> RoiCanonPos;
			BuildWeldedVertexClusters27(RoiVertPositions, nullptr, 0.02, RoiVertToCanon, RoiCanonPos);
			LocalCanon.Reserve(RoiVertList.Num());
			for (int32 i = 0; i < RoiVertList.Num(); ++i)
			{
				const int32 CanonId = (RoiVertToCanon.IsValidIndex(i) && RoiVertToCanon[i] != INDEX_NONE)
					? RoiVertToCanon[i]
					: i;
				LocalCanon.Add(RoiVertList[i], CanonId);
			}

			TSet<uint64> DomeEdges;
			TArray<float> WallTurnAnglesDeg;

			for (const FRoiTri& T : SurfBTris)
			{
				const FVector& P0 = SurfB.WorldPositions[T.I0];
				const FVector& P1 = SurfB.WorldPositions[T.I1];
				const FVector& P2 = SurfB.WorldPositions[T.I2];
				const FVector Cent = (P0 + P1 + P2) / 3.0;
				const FVector Rel = Cent - Report.EvaluatedApexWorld;
				const double R = FVector2D(FVector::DotProduct(Rel, TangentU), FVector::DotProduct(Rel, TangentV)).Size();
				const double H = FVector::DotProduct(Rel, ApexNormal);
				const float SlopeFromApexDeg = AngleBetweenDeg(T.FaceNormal, ApexNormal);

				if (R <= DetectedRadCm * 0.82 && H >= CrownMinH)
				{
					TotalCrownArea += T.AreaCm2;
					++CrownTriCount;
					if (SlopeFromApexDeg <= 6.0f)
					{
						FlatCrownArea += T.AreaCm2;
					}
				}

				// Count interior/dome spanning edges across the elevated dome (r <= 0.85 * DetectedRadCm)
				auto AddDomeEdgeIfInside = [&](int32 Va, int32 Vb)
				{
					const FVector Mid = 0.5 * (SurfB.WorldPositions[Va] + SurfB.WorldPositions[Vb]);
					const FVector MRel = Mid - Report.EvaluatedApexWorld;
					const double MR = FVector2D(FVector::DotProduct(MRel, TangentU), FVector::DotProduct(MRel, TangentV)).Size();
					const double MH = FVector::DotProduct(MRel, ApexNormal);
					if (MR <= DetectedRadCm * 0.85 && MH >= DomeEdgeMinH)
					{
						const int32 CA = LocalCanon.FindRef(Va);
						const int32 CB = LocalCanon.FindRef(Vb);
						if (CA != CB)
						{
							const uint32 Lo = static_cast<uint32>(FMath::Min(CA, CB));
							const uint32 Hi = static_cast<uint32>(FMath::Max(CA, CB));
							DomeEdges.Add((static_cast<uint64>(Lo) << 32) | static_cast<uint64>(Hi));
						}
					}
				};
				AddDomeEdgeIfInside(T.I0, T.I1);
				AddDomeEdgeIfInside(T.I1, T.I2);
				AddDomeEdgeIfInside(T.I2, T.I0);

				// Sulcus / transition wall undercut angle relative to local baseline surface normal
				// (subtracts underlying chest/torso curvature so curved mounds don't false-fire CONFORM_VACUUM_BUTTON_BASE_UNDERCUT)
				if (R >= DetectedRadCm * 0.38 && R <= DetectedRadCm * 1.35 && H >= PerimeterBaseH + 0.08 * StaticProminenceCm)
				{
					FVector LocalBaseNormal = ApexNormal;
					if (SurfA.WorldPositions.Num() == SurfB.WorldPositions.Num() &&
						SurfA.Indices.Num() == SurfB.Indices.Num() &&
						Report.StateBApexReliefGainMm >= 0.8f)
					{
						FVector CrossBase = FVector::CrossProduct(
							SurfA.WorldPositions[T.I2] - SurfA.WorldPositions[T.I0],
							SurfA.WorldPositions[T.I1] - SurfA.WorldPositions[T.I0]);
						if (CrossBase.SizeSquared() > 1.0e-12)
						{
							LocalBaseNormal = CrossBase.GetSafeNormal();
							if (FVector::DotProduct(LocalBaseNormal, ApexNormal) < 0.0) LocalBaseNormal = -LocalBaseNormal;
						}
					}
					WallTurnAnglesDeg.Add(AngleBetweenDeg(T.FaceNormal, LocalBaseNormal));
				}
			}

			Report.ApexSpanningEdgeCount = DomeEdges.Num();
			if (CrownTriCount >= 3 && TotalCrownArea > 1.0e-6)
			{
				Report.CrownPlateauFlatnessRatio = static_cast<float>(FlatCrownArea / TotalCrownArea);
			}
			if (WallTurnAnglesDeg.Num() > 0)
			{
				WallTurnAnglesDeg.Sort();
				const int32 P95Idx = FMath::Clamp(FMath::FloorToInt(WallTurnAnglesDeg.Num() * 0.95f), 0, WallTurnAnglesDeg.Num() - 1);
				Report.MaxBaseUndercutAngleDeg = WallTurnAnglesDeg[P95Idx];
			}
		}

		// 6. State A -> State B 3D Geometric Slope Gain vs Shading Normal Tilt Gain
		if (SurfA.WorldPositions.Num() == SurfB.WorldPositions.Num() &&
			SurfA.Indices.Num() == SurfB.Indices.Num() &&
			Report.StateBApexReliefGainMm >= 1.2f)
		{
			TArray<float> GeoGains;
			TArray<float> ShadeGains;
			for (const FRoiTri& TB : SurfBTris)
			{
				const FVector CentB = (SurfB.WorldPositions[TB.I0] + SurfB.WorldPositions[TB.I1] + SurfB.WorldPositions[TB.I2]) / 3.0;
				const FVector Rel = CentB - Report.EvaluatedApexWorld;
				const double R = FVector2D(FVector::DotProduct(Rel, TangentU), FVector::DotProduct(Rel, TangentV)).Size();
				if (R < DetectedRadCm * 0.18 || R > DetectedRadCm * 1.15) continue;

				FVector CrossA = FVector::CrossProduct(
					SurfA.WorldPositions[TB.I2] - SurfA.WorldPositions[TB.I0],
					SurfA.WorldPositions[TB.I1] - SurfA.WorldPositions[TB.I0]);
				if (CrossA.SizeSquared() <= 1.0e-12) continue;
				FVector GeoNA = CrossA.GetSafeNormal();
				if (FVector::DotProduct(GeoNA, TB.FaceNormal) < 0.0) GeoNA = -GeoNA;

				GeoGains.Add(AngleBetweenDeg(GeoNA, TB.FaceNormal));

				if (SurfA.WorldNormals.Num() >= SurfA.WorldPositions.Num() && SurfB.WorldNormals.Num() >= SurfB.WorldPositions.Num())
				{
					const float S0 = AngleBetweenDeg(SurfA.WorldNormals[TB.I0], SurfB.WorldNormals[TB.I0]);
					const float S1 = AngleBetweenDeg(SurfA.WorldNormals[TB.I1], SurfB.WorldNormals[TB.I1]);
					const float S2 = AngleBetweenDeg(SurfA.WorldNormals[TB.I2], SurfB.WorldNormals[TB.I2]);
					ShadeGains.Add(FMath::Max3(S0, S1, S2));
				}
			}
			if (GeoGains.Num() >= 3 && ShadeGains.Num() >= 3)
			{
				GeoGains.Sort();
				ShadeGains.Sort();
				Report.GeometricSlopeGainDeg = GeoGains[FMath::Clamp(FMath::FloorToInt(GeoGains.Num() * 0.85f), 0, GeoGains.Num() - 1)];
				Report.ShadingNormalTiltGainDeg = ShadeGains[FMath::Clamp(FMath::FloorToInt(ShadeGains.Num() * 0.85f), 0, ShadeGains.Num() - 1)];
				Report.NormalToGeoTiltGainRatio = (Report.GeometricSlopeGainDeg >= 4.0f)
					? (Report.ShadingNormalTiltGainDeg / Report.GeometricSlopeGainDeg)
					: 1.0f;
			}
		}

		// 7. Macro Ortho G-Buffer BaseColor Pigment-Ring to 3D Sulcus Radial Drift
		const float MacroOrthoWidth = static_cast<float>(RoiRadiusCm * 2.0);
		const FVector MacroCamLoc = Report.EvaluatedApexWorld + ApexNormal * FMath::Max(RoiRadiusCm * 4.0, 25.0);
		const FRotator MacroCamRot = FRotationMatrix::MakeFromXZ(-ApexNormal, TangentV).Rotator();
		const FRotationMatrix MacroRMat(MacroCamRot);
		const FVector CamFwd = MacroRMat.GetScaledAxis(EAxis::X);
		const FVector CamRight = MacroRMat.GetScaledAxis(EAxis::Y);
		const FVector CamUp = MacroRMat.GetScaledAxis(EAxis::Z);

		{
			TArray<FLinearColor> MacroBaseColors;
			TArray<uint8> MacroColorValid;
			const int32 N = SafeRes * SafeRes;
			MacroBaseColors.Init(FLinearColor::Black, N);
			MacroColorValid.Init(0, N);
			bool bGotMacroColors = false;

			if (Session.HasHardwareRhi())
			{
				TArray<UPrimitiveComponent*> ShowB = { StateBEvalPrim };
				Session.WarmupVirtualTextures(ShowB, MacroCamLoc, MacroCamRot, true, MacroOrthoWidth, 2);
				FAovFrame MacroAov;
				if (Session.CaptureAovFrame(ShowB, MacroCamLoc, MacroCamRot, true, MacroOrthoWidth, true, false, MacroAov) &&
					MacroAov.BaseColorPixels.Num() == N)
				{
					for (int32 pi = 0; pi < N; ++pi)
					{
						const float D = MacroAov.DepthPixels[pi].R;
						if (FMath::IsFinite(D) && D > 0.05f && D < 45000.0f)
						{
							MacroBaseColors[pi] = MacroAov.BaseColorPixels[pi];
							MacroColorValid[pi] = 1;
							bGotMacroColors = true;
						}
					}
				}
			}
#if WITH_EDITOR
			if (!bGotMacroColors && StateBEvalPrim && StateBEvalPrim->GetNumMaterials() > 0)
			{
				// CPU TextureSource UV0 fallback for -NullRHI pigment-to-sulcus checks
				UTexture2D* FoundAlbedoTex = nullptr;
				if (UMaterialInterface* Mat = StateBEvalPrim->GetMaterial(0))
				{
					TArray<FMaterialParameterInfo> TInfos;
					TArray<FGuid> TIds;
					Mat->GetAllTextureParameterInfo(TInfos, TIds);
					for (const FMaterialParameterInfo& Info : TInfos)
					{
						UTexture* RawT = nullptr;
						if (Mat->GetTextureParameterValue(FHashedMaterialParameterInfo(Info), RawT))
						{
							if (UTexture2D* T2D = Cast<UTexture2D>(RawT))
							{
								if (T2D->SRGB && T2D->CompressionSettings != TC_Normalmap)
								{
									FoundAlbedoTex = T2D;
									break;
								}
							}
						}
					}
					if (!FoundAlbedoTex)
					{
						TArray<UTexture*> Used;
						Mat->GetUsedTextures(Used);
						for (UTexture* RawT : Used)
						{
							if (UTexture2D* T2D = Cast<UTexture2D>(RawT))
							{
								if (T2D->SRGB && T2D->CompressionSettings != TC_Normalmap && !T2D->GetName().Contains(TEXT("Default")))
								{
									FoundAlbedoTex = T2D;
									break;
								}
							}
						}
					}
				}
				if (FoundAlbedoTex)
				{
					FTextureCompilingManager::Get().FinishCompilation({ FoundAlbedoTex });
				}
				if (FoundAlbedoTex && FoundAlbedoTex->Source.IsValid())
				{
					FImage RawImg, LinImg;
					if (FoundAlbedoTex->Source.GetMipImage(RawImg, 0, 0, 0) && RawImg.SizeX > 0 && RawImg.SizeY > 0)
					{
						RawImg.GammaSpace = FoundAlbedoTex->SRGB ? EGammaSpace::sRGB : EGammaSpace::Linear;
						RawImg.CopyTo(LinImg, ERawImageFormat::RGBA32F, EGammaSpace::Linear);
						const TArrayView64<FLinearColor> View = FImageView(LinImg).AsRGBA32F();
						const double HalfO = 0.5 * static_cast<double>(MacroOrthoWidth);
						TArray<float> ZBuf;
						ZBuf.Init(1.0e9f, N);

						for (const FRoiTri& T : SurfBTris)
						{
							const bool bPerVertUV = (SurfB.bVerticesInRenderOrder && SurfB.UVs0.Num() == SurfB.WorldPositions.Num());
							const bool bCornerUV = (!bPerVertUV && SurfB.CornerUVs0.Num() == SurfB.Indices.Num() && (T.TriIdx * 3 + 2) < SurfB.CornerUVs0.Num());
							if (!bPerVertUV && !bCornerUV) continue;
							const FVector2f TUV0 = bPerVertUV ? SurfB.UVs0[T.I0] : SurfB.CornerUVs0[T.TriIdx * 3 + 0];
							const FVector2f TUV1 = bPerVertUV ? SurfB.UVs0[T.I1] : SurfB.CornerUVs0[T.TriIdx * 3 + 1];
							const FVector2f TUV2 = bPerVertUV ? SurfB.UVs0[T.I2] : SurfB.CornerUVs0[T.TriIdx * 3 + 2];
							const FVector& P0 = SurfB.WorldPositions[T.I0];
							const FVector& P1 = SurfB.WorldPositions[T.I1];
							const FVector& P2 = SurfB.WorldPositions[T.I2];
							auto Proj = [&](const FVector& WP) -> FVector
							{
								const FVector Rel = WP - MacroCamLoc;
								return FVector(
									0.5 * (FVector::DotProduct(Rel, CamRight) / HalfO + 1.0) * SafeRes,
									0.5 * (1.0 - FVector::DotProduct(Rel, CamUp) / HalfO) * SafeRes,
									FVector::DotProduct(Rel, CamFwd));
							};
							const FVector S0 = Proj(P0), S1 = Proj(P1), S2 = Proj(P2);
							const double Area2 = (S1.X - S0.X) * (S2.Y - S0.Y) - (S2.X - S0.X) * (S1.Y - S0.Y);
							if (FMath::Abs(Area2) < 1.0e-6) continue;
							const double InvA = 1.0 / Area2;
							const int32 X0 = FMath::Clamp(FMath::FloorToInt(FMath::Min3(S0.X, S1.X, S2.X)), 0, SafeRes - 1);
							const int32 X1 = FMath::Clamp(FMath::CeilToInt(FMath::Max3(S0.X, S1.X, S2.X)), 0, SafeRes - 1);
							const int32 Y0 = FMath::Clamp(FMath::FloorToInt(FMath::Min3(S0.Y, S1.Y, S2.Y)), 0, SafeRes - 1);
							const int32 Y1 = FMath::Clamp(FMath::CeilToInt(FMath::Max3(S0.Y, S1.Y, S2.Y)), 0, SafeRes - 1);
							for (int32 py = Y0; py <= Y1; ++py)
							{
								for (int32 px = X0; px <= X1; ++px)
								{
									const double SX = px + 0.5, SY = py + 0.5;
									const double W0 = ((S1.X - SX) * (S2.Y - SY) - (S2.X - SX) * (S1.Y - SY)) * InvA;
									const double W1 = ((S2.X - SX) * (S0.Y - SY) - (S0.X - SX) * (S2.Y - SY)) * InvA;
									const double W2 = 1.0 - W0 - W1;
									if (W0 < -1e-4 || W1 < -1e-4 || W2 < -1e-4) continue;
									const float D = static_cast<float>(W0 * S0.Z + W1 * S1.Z + W2 * S2.Z);
									const int32 pi = py * SafeRes + px;
									if (D <= 0.01f || D >= ZBuf[pi]) continue;
									ZBuf[pi] = D;
									const FVector2f UV = TUV0 * static_cast<float>(W0) +
										TUV1 * static_cast<float>(W1) +
										TUV2 * static_cast<float>(W2);
									float U = UV.X - FMath::FloorToFloat(UV.X);
									float V = UV.Y - FMath::FloorToFloat(UV.Y);
									if (U < 0.0f) U += 1.0f;
									if (V < 0.0f) V += 1.0f;
									const int32 TX = FMath::Clamp(FMath::FloorToInt(U * LinImg.SizeX), 0, LinImg.SizeX - 1);
									const int32 TY = FMath::Clamp(FMath::FloorToInt(V * LinImg.SizeY), 0, LinImg.SizeY - 1);
									MacroBaseColors[pi] = View[static_cast<int64>(TY) * LinImg.SizeX + TX];
									MacroColorValid[pi] = 1;
									bGotMacroColors = true;
								}
							}
						}
					}
				}
			}
#endif // WITH_EDITOR

			if (bGotMacroColors && StaticProminenceCm >= 0.15)
			{
				constexpr int32 PigmentBins = 32;
				const double MaxSearchR = FMath::Min(RoiRadiusCm * 0.92, DetectedRadCm * 2.2);
				FLinearColor BinColorSum[PigmentBins];
				int32 BinCounts[PigmentBins] = { 0 };
				for (int32 b = 0; b < PigmentBins; ++b) BinColorSum[b] = FLinearColor(0, 0, 0, 0);

				const double HalfO = 0.5 * static_cast<double>(MacroOrthoWidth);
				for (int32 py = 0; py < SafeRes; ++py)
				{
					const double V = (1.0 - (2.0 * (py + 0.5) / SafeRes)) * HalfO;
					for (int32 px = 0; px < SafeRes; ++px)
					{
						const int32 pi = py * SafeRes + px;
						if (!MacroColorValid[pi]) continue;
						const double U = ((2.0 * (px + 0.5) / SafeRes) - 1.0) * HalfO;
						const double R = FMath::Sqrt(U * U + V * V);
						if (R >= MaxSearchR) continue;
						const int32 BIdx = FMath::Clamp(FMath::FloorToInt((R / MaxSearchR) * PigmentBins), 0, PigmentBins - 1);
						BinColorSum[BIdx] += MacroBaseColors[pi];
						BinCounts[BIdx]++;
					}
				}

				float BestGrad = 0.0f;
				double BestPigmentRadCm = -1.0;
				for (int32 b = 1; b < PigmentBins - 1; ++b)
				{
					if (BinCounts[b - 1] < 4 || BinCounts[b + 1] < 4) continue;
					const FLinearColor CPrev = BinColorSum[b - 1] / static_cast<float>(BinCounts[b - 1]);
					const FLinearColor CNext = BinColorSum[b + 1] / static_cast<float>(BinCounts[b + 1]);
					const float DR = CNext.R - CPrev.R;
					const float DG = CNext.G - CPrev.G;
					const float DB = CNext.B - CPrev.B;
					const float Step = FMath::Sqrt(DR * DR + DG * DG + DB * DB);
					if (Step > BestGrad)
					{
						BestGrad = Step;
						BestPigmentRadCm = ((static_cast<double>(b) + 0.5) / PigmentBins) * MaxSearchR;
					}
				}

				if (BestGrad >= 0.08f && BestPigmentRadCm > 0.0)
				{
					Report.PigmentToSulcusDriftMm = static_cast<float>(FMath::Abs(BestPigmentRadCm - DetectedRadCm) * 10.0);
				}
			}
		}

		// Evaluate failure gates
		auto AddFailure = [&](const TCHAR* Code)
		{
			Report.FailureCodes.AddUnique(Code);
			if (Report.FailureCode == TEXT("NONE"))
			{
				Report.FailureCode = Code;
			}
		};

		if (Report.RadialSlackWedgeWaveCount >= 3 &&
			Report.MaxRadialSlackAmplitudeMm > Config.MaxAllowedRadialSlackAmplitudeMm)
		{
			AddFailure(TEXT("CONFORM_RADIAL_SLACK_WEDGE_BUNCHING"));
		}
		if (bHasDistinctGarment &&
			(Report.TipAirPocketGapMm > Config.MaxAllowedTipAirPocketMm ||
			 Report.TipAirPocketGapMm < -0.50f ||
			 (Report.TipAirPocketGapMm > 1.2f && Report.MedialOverhangLedgeSlopeDeg > 38.0f)))
		{
			AddFailure(TEXT("CONFORM_APEX_TIP_AIR_POCKET_OR_LEDGE"));
		}
		if (EffectiveReliefMm >= 3.0f && Report.ApexSpanningEdgeCount < 4)
		{
			AddFailure(TEXT("CONFORM_COARSE_ORIGAMI_APEX_FACETING"));
		}
		if (EffectiveReliefMm >= 2.5f && Report.ApexSpanningEdgeCount >= 4 && Report.CrownPlateauFlatnessRatio > 0.68f)
		{
			AddFailure(TEXT("CONFORM_BOTTLE_CAP_CROWN_PLATEAU"));
		}
		if (EffectiveReliefMm >= 2.5f && Report.MaxBaseUndercutAngleDeg > 75.0f)
		{
			AddFailure(TEXT("CONFORM_VACUUM_BUTTON_BASE_UNDERCUT"));
		}
		if (Report.GeometricSlopeGainDeg >= 8.0f && Report.NormalToGeoTiltGainRatio < 0.25f)
		{
			AddFailure(TEXT("CONFORM_UNROTATED_SHADING_NORMALS"));
		}
		if (Report.CollapsedOrExplodedMorphLodCount > 0)
		{
			AddFailure(TEXT("CONFORM_MORPH_LOD_REMAP_COLLAPSE"));
		}
		if (Config.MaxAllowedPigmentToSulcusDriftMm > 0.0f &&
			Report.PigmentToSulcusDriftMm > Config.MaxAllowedPigmentToSulcusDriftMm)
		{
			AddFailure(TEXT("CONFORM_PIGMENT_TO_SULCUS_DRIFT"));
		}

		Report.bPassed = (Report.FailureCodes.Num() == 0);

		{
			auto PushGloveOff = [&](const TCHAR* Issue, const TCHAR* Region, float Sev, float Sec, const FString& Detail)
			{
				FOpticsVertexOffender Off;
				Off.IssueType = Issue;
				Off.RegionName = Region;
				Off.LocationCm = Report.EvaluatedApexWorld;
				Off.SeverityMm = Sev;
				Off.SecondaryMetricMm = Sec;
				Off.Detail = Detail;
				Report.TopOffenders.Add(MoveTemp(Off));
			};
			if (Report.FailureCodes.Contains(TEXT("CONFORM_APEX_TIP_AIR_POCKET_OR_LEDGE")))
			{
				PushGloveOff(TEXT("CONFORM_APEX_TIP_AIR_POCKET_OR_LEDGE"), TEXT("ApexTip"), FMath::Abs(Report.TipAirPocketGapMm), Report.TipAirPocketGapMm,
					FString::Printf(TEXT("Apex tip gap=%.2f mm, medial overhang ledge=%.1f deg."), Report.TipAirPocketGapMm, Report.MedialOverhangLedgeSlopeDeg));
			}
			if (Report.FailureCodes.Contains(TEXT("CONFORM_RADIAL_SLACK_WEDGE_BUNCHING")))
			{
				PushGloveOff(TEXT("CONFORM_RADIAL_SLACK_WEDGE_BUNCHING"), TEXT("AnnularSkirt"), Report.MaxRadialSlackAmplitudeMm, static_cast<float>(Report.RadialSlackWedgeWaveCount),
					FString::Printf(TEXT("%d radial slack-wedge waves (amp=%.2f mm)."), Report.RadialSlackWedgeWaveCount, Report.MaxRadialSlackAmplitudeMm));
			}
			if (Report.FailureCodes.Contains(TEXT("CONFORM_BOTTLE_CAP_CROWN_PLATEAU")))
			{
				PushGloveOff(TEXT("CONFORM_BOTTLE_CAP_CROWN_PLATEAU"), TEXT("ApexCrown"), Report.CrownPlateauFlatnessRatio * 100.0f, 68.0f,
					FString::Printf(TEXT("Crown plateau flatness=%.2f (> 0.68)."), Report.CrownPlateauFlatnessRatio));
			}
			if (Report.FailureCodes.Contains(TEXT("CONFORM_COARSE_ORIGAMI_APEX_FACETING")))
			{
				PushGloveOff(TEXT("CONFORM_COARSE_ORIGAMI_APEX_FACETING"), TEXT("ApexCrown"), static_cast<float>(FMath::Max(0, 4 - Report.ApexSpanningEdgeCount)) * 10.0f, static_cast<float>(Report.ApexSpanningEdgeCount),
					FString::Printf(TEXT("Coarse origami apex faceting: only %d spanning edges (< 4)."), Report.ApexSpanningEdgeCount));
			}
			if (Report.FailureCodes.Contains(TEXT("CONFORM_VACUUM_BUTTON_BASE_UNDERCUT")))
			{
				PushGloveOff(TEXT("CONFORM_VACUUM_BUTTON_BASE_UNDERCUT"), TEXT("BaseSulcus"), Report.MaxBaseUndercutAngleDeg, 75.0f,
					FString::Printf(TEXT("Vacuum-button base undercut angle=%.1f deg (> 75 deg)."), Report.MaxBaseUndercutAngleDeg));
			}
			if (Report.FailureCodes.Contains(TEXT("CONFORM_UNROTATED_SHADING_NORMALS")))
			{
				PushGloveOff(TEXT("CONFORM_UNROTATED_SHADING_NORMALS"), TEXT("ApexNormals"), Report.GeometricSlopeGainDeg - Report.ShadingNormalTiltGainDeg, Report.NormalToGeoTiltGainRatio,
					FString::Printf(TEXT("Shading normal tilt gain=%.1f deg vs geo gain=%.1f deg (ratio=%.2f)."), Report.ShadingNormalTiltGainDeg, Report.GeometricSlopeGainDeg, Report.NormalToGeoTiltGainRatio));
			}
			if (Report.FailureCodes.Contains(TEXT("CONFORM_MORPH_LOD_REMAP_COLLAPSE")))
			{
				PushGloveOff(TEXT("CONFORM_MORPH_LOD_REMAP_COLLAPSE"), TEXT("MorphLODs"), static_cast<float>(Report.CollapsedOrExplodedMorphLodCount) * 10.0f, 0.0f,
					FString::Printf(TEXT("%d higher LODs collapsed/exploded MorphLODModels."), Report.CollapsedOrExplodedMorphLodCount));
			}
			if (Report.FailureCodes.Contains(TEXT("CONFORM_PIGMENT_TO_SULCUS_DRIFT")))
			{
				PushGloveOff(TEXT("CONFORM_PIGMENT_TO_SULCUS_DRIFT"), TEXT("PigmentRing"), Report.PigmentToSulcusDriftMm, Config.MaxAllowedPigmentToSulcusDriftMm,
					FString::Printf(TEXT("Pigment-to-sulcus drift=%.2f mm."), Report.PigmentToSulcusDriftMm));
			}
			FinalizeTopOpticsOffenders(Report.TopOffenders, 16);
			const FOpticsJsonMetric Metrics[] = {
				FOpticsJsonMetric::Str(TEXT("bodyTargetName"), Report.BodyTargetName),
				FOpticsJsonMetric::Str(TEXT("garmentTargetName"), Report.GarmentTargetName),
				FOpticsJsonMetric::Bool(TEXT("usedHardwareRhi"), Report.bUsedHardwareRhi),
				FOpticsJsonMetric::Number(TEXT("stateBApexReliefGainMm"), Report.StateBApexReliefGainMm),
				FOpticsJsonMetric::Number(TEXT("detectedApexRadiusCm"), Report.DetectedApexRadiusCm),
				FOpticsJsonMetric::Number(TEXT("tipAirPocketGapMm"), Report.TipAirPocketGapMm),
				FOpticsJsonMetric::Number(TEXT("medialOverhangLedgeSlopeDeg"), Report.MedialOverhangLedgeSlopeDeg),
				FOpticsJsonMetric::Number(TEXT("radialSlackWedgeWaveCount"), Report.RadialSlackWedgeWaveCount),
				FOpticsJsonMetric::Number(TEXT("maxRadialSlackAmplitudeMm"), Report.MaxRadialSlackAmplitudeMm),
				FOpticsJsonMetric::Number(TEXT("crownPlateauFlatnessRatio"), Report.CrownPlateauFlatnessRatio),
				FOpticsJsonMetric::Number(TEXT("apexSpanningEdgeCount"), Report.ApexSpanningEdgeCount),
				FOpticsJsonMetric::Number(TEXT("maxBaseUndercutAngleDeg"), Report.MaxBaseUndercutAngleDeg),
				FOpticsJsonMetric::Number(TEXT("normalToGeoTiltGainRatio"), Report.NormalToGeoTiltGainRatio),
				FOpticsJsonMetric::Number(TEXT("collapsedOrExplodedMorphLodCount"), Report.CollapsedOrExplodedMorphLodCount),
				FOpticsJsonMetric::Number(TEXT("pigmentToSulcusDriftMm"), Report.PigmentToSulcusDriftMm)
			};
			Report.SummaryJson = BuildOpticsSummaryJson(
				TEXT("RunTransitionalGarmentConformityOptics"),
				Report.bPassed,
				Report.FailureCode,
				Report.FailureCodes,
				Metrics,
				Report.TopOffenders,
				16);
		}

		if (!Config.OptionalDiagnosticStripPngPath.IsEmpty())
		{
			const double HalfO = 0.5 * static_cast<double>(MacroOrthoWidth);
			const FVector BaseOrigin = Report.EvaluatedApexWorld + ApexNormal * PerimeterBaseH;
			FMacroRasterLayer LayerA, LayerB, LayerBodyB;
			TArray<TPair<FIntPoint, FIntPoint>> WireEdgesB;
			RasterizeMacroLayer(SurfA, SurfATris, MacroCamLoc, CamFwd, CamRight, CamUp, HalfO, BaseOrigin, ApexNormal, SafeRes, LayerA, nullptr);
			RasterizeMacroLayer(SurfB, SurfBTris, MacroCamLoc, CamFwd, CamRight, CamUp, HalfO, BaseOrigin, ApexNormal, SafeRes, LayerB, &WireEdgesB);
			if (bHasDistinctGarment)
			{
				RasterizeMacroLayer(BodyGeomB, BodyBTris, MacroCamLoc, CamFwd, CamRight, CamUp, HalfO, BaseOrigin, ApexNormal, SafeRes, LayerBodyB, nullptr);
			}

			if (ComposeBodyGloveDiagnosticStripPng(
				Config.OptionalDiagnosticStripPngPath,
				SafeRes,
				LayerA,
				LayerB,
				bHasDistinctGarment ? LayerBodyB : LayerA,
				bHasDistinctGarment,
				WireEdgesB,
				CamFwd,
				CamRight,
				CamUp,
				Config.MaxAllowedTipAirPocketMm,
				Report))
			{
				Report.DiagnosticStripPngPath = Config.OptionalDiagnosticStripPngPath;
			}
		}

		Report.SummaryLog = FString::Printf(
			TEXT("[ADO BodyGloveOptics] Body=%s Garment=%s (HardwareRHI=%s): %s | ReliefGain=%.2f mm ApexRad=%.2f cm | AirGap=%.2f mm Ledge=%.1f deg | Slack=%d waves / %.2f mm | Plateau=%.2f Edges=%d Undercut=%.1f deg | GeoGain=%.1f deg NormGain=%.1f deg (Ratio=%.2f) | CollapsedMorphLODs=%d PigmentDrift=%.2f mm"),
			*Report.BodyTargetName,
			*Report.GarmentTargetName,
			Report.bUsedHardwareRhi ? TEXT("true") : TEXT("false"),
			Report.bPassed ? TEXT("PASS") : *FString::Join(Report.FailureCodes, TEXT("+")),
			Report.StateBApexReliefGainMm,
			Report.DetectedApexRadiusCm,
			Report.TipAirPocketGapMm,
			Report.MedialOverhangLedgeSlopeDeg,
			Report.RadialSlackWedgeWaveCount,
			Report.MaxRadialSlackAmplitudeMm,
			Report.CrownPlateauFlatnessRatio,
			Report.ApexSpanningEdgeCount,
			Report.MaxBaseUndercutAngleDeg,
			Report.GeometricSlopeGainDeg,
			Report.ShadingNormalTiltGainDeg,
			Report.NormalToGeoTiltGainRatio,
			Report.CollapsedOrExplodedMorphLodCount,
			Report.PigmentToSulcusDriftMm);

		return Report;
	}

	namespace DressedProtrusionInternal
	{
		struct FReflectedControlHandle
		{
			TWeakObjectPtr<UActorComponent> TargetComp;
			const FProperty* Prop = nullptr;
			UFunction* SetterFn = nullptr;
			bool bIsBool = false;
			double SavedValue = 0.0;
			bool bValid = false;

			bool ApplyValue(float Val) const
			{
				UActorComponent* C = TargetComp.Get();
				if (!bValid || !IsValid(C)) return false;
				if (Prop)
				{
					if (const FBoolProperty* BP = CastField<FBoolProperty>(Prop))
					{
						BP->SetPropertyValue_InContainer(C, Val >= 0.5f);
						return true;
					}
					if (const FNumericProperty* NP = CastField<FNumericProperty>(Prop))
					{
						if (NP->IsFloatingPoint())
						{
							NP->SetFloatingPointPropertyValue(Prop->ContainerPtrToValuePtr<void>(C), static_cast<double>(Val));
							return true;
						}
						if (NP->IsInteger())
						{
							NP->SetIntPropertyValue(Prop->ContainerPtrToValuePtr<void>(C), static_cast<int64>(FMath::RoundToInt(Val)));
							return true;
						}
					}
				}
				const FProperty* SetterRetProp = SetterFn ? SetterFn->GetReturnProperty() : nullptr;
				const bool bSetterReturnSafePod = (SetterRetProp == nullptr || CastField<FBoolProperty>(SetterRetProp) != nullptr || CastField<FNumericProperty>(SetterRetProp) != nullptr);
				if (SetterFn && SetterFn->ParmsSize > 0 && bSetterReturnSafePod)
				{
					TArray<uint8> Parms;
					Parms.SetNumZeroed(SetterFn->ParmsSize);
					bool bWroteArg = false;
					for (TFieldIterator<FProperty> It(SetterFn); It; ++It)
					{
						if (!It->HasAnyPropertyFlags(CPF_Parm) || It->HasAnyPropertyFlags(CPF_OutParm | CPF_ReturnParm)) continue;
						if (const FBoolProperty* BP = CastField<FBoolProperty>(*It))
						{
							BP->SetPropertyValue_InContainer(Parms.GetData(), Val >= 0.5f);
							bWroteArg = true;
							break;
						}
						if (const FNumericProperty* NP = CastField<FNumericProperty>(*It))
						{
							if (NP->IsFloatingPoint()) NP->SetFloatingPointPropertyValue(It->ContainerPtrToValuePtr<void>(Parms.GetData()), static_cast<double>(Val));
							else if (NP->IsInteger()) NP->SetIntPropertyValue(It->ContainerPtrToValuePtr<void>(Parms.GetData()), static_cast<int64>(FMath::RoundToInt(Val)));
							bWroteArg = true;
							break;
						}
					}
					if (!bWroteArg) return false;
					C->ProcessEvent(SetterFn, Parms.GetData());
					return true;
				}
				return false;
			}
		};

		static bool FindReflectedActorControl(AActor* OwnerActor, FName ControlName, FReflectedControlHandle& OutHandle)
		{
			OutHandle = FReflectedControlHandle();
			if (!IsValid(OwnerActor) || ControlName.IsNone()) return false;
			const FString CtrlStr = ControlName.ToString();
			const bool bHasUEBoolPrefix = (CtrlStr.Len() >= 2 && CtrlStr[0] == TEXT('b') && FChar::IsUpper(CtrlStr[1]));
			const FString BareCtrlStr = bHasUEBoolPrefix ? CtrlStr.Mid(1) : FString();
			const FName PrefixedBoolName(*FString::Printf(TEXT("b%s"), *CtrlStr));

			TArray<UActorComponent*> RegisteredComps;
			for (UActorComponent* Comp : OwnerActor->GetComponents())
			{
				if (IsValid(Comp) && Comp->IsRegistered())
				{
					RegisteredComps.Add(Comp);
				}
			}

			// Pass 1: Prefer Set<ControlName>(scalar/bool) UFunction FIRST (and Set<BareName>(bool) when ControlName
			// carries UE's C++ b<Upper> bool prefix) so setter side effects (morph/deformer synchronization) are never
			// bypassed by a raw UPROPERTY write. Permits void or trivially destructible POD scalar/bool return values,
			// and requires a type-matched readable pre-audit state so exit restoration NEVER writes a bogus 0.0.
			bool bSawNonBoolSetter = false;
			auto TryBindSetter = [&](UActorComponent* Comp, const FString& StemStr, bool bRequireBoolOnly) -> bool
			{
				UFunction* Fn = Comp->FindFunction(FName(*FString::Printf(TEXT("Set%s"), *StemStr)));
				if (!Fn || Fn->ParmsSize == 0) return false;
				const FProperty* RetProp = Fn->GetReturnProperty();
				if (RetProp && !CastField<FBoolProperty>(RetProp) && !CastField<FNumericProperty>(RetProp)) return false;

				int32 InputParms = 0;
				bool bAllParmsPlainPodScalar = true;
				bool bHasOutParm = false;
				bool bSetterTakesBool = false;
				for (TFieldIterator<FProperty> It(Fn); It; ++It)
				{
					if (!It->HasAnyPropertyFlags(CPF_Parm)) continue; // Ignore Blueprint local variables (offsets >= ParmsSize!)
					if (*It == RetProp) continue; // Plain-POD return value is safe in TArray<uint8> Parms
					if (It->HasAnyPropertyFlags(CPF_OutParm | CPF_ReturnParm))
					{
						bHasOutParm = true;
						continue;
					}
					++InputParms;
					if (CastField<FBoolProperty>(*It))
					{
						bSetterTakesBool = true;
					}
					else if (!CastField<FNumericProperty>(*It))
					{
						bAllParmsPlainPodScalar = false;
					}
				}
				if (InputParms != 1 || bHasOutParm || !bAllParmsPlainPodScalar) return false;
				if (bRequireBoolOnly && !bSetterTakesBool) return false;
				if (!bRequireBoolOnly && !bSetterTakesBool)
				{
					bSawNonBoolSetter = true;
				}

				auto TryReadGetter = [&](const FString& GetFnName, double& OutSavedVal) -> bool
				{
					UFunction* GetFn = Comp->FindFunction(FName(*GetFnName));
					if (!GetFn || GetFn->ParmsSize == 0) return false;
					const FProperty* GetRetProp = GetFn->GetReturnProperty();
					if (!GetRetProp) return false;
					const FBoolProperty* RetBP = CastField<FBoolProperty>(GetRetProp);
					const FNumericProperty* RetNP = CastField<FNumericProperty>(GetRetProp);
					if (bSetterTakesBool ? (RetBP == nullptr) : (RetNP == nullptr)) return false;
					for (TFieldIterator<FProperty> It(GetFn); It; ++It)
					{
						if (!It->HasAnyPropertyFlags(CPF_Parm)) continue;
						if (*It != GetRetProp) return false; // Must be strictly 0-input + 1 scalar return
					}
					TArray<uint8> RetParms;
					RetParms.SetNumZeroed(GetFn->ParmsSize);
					Comp->ProcessEvent(GetFn, RetParms.GetData());
					if (RetBP)
					{
						OutSavedVal = RetBP->GetPropertyValue_InContainer(RetParms.GetData()) ? 1.0 : 0.0;
						return true;
					}
					OutSavedVal = RetNP->IsFloatingPoint()
						? RetNP->GetFloatingPointPropertyValue(GetRetProp->ContainerPtrToValuePtr<void>(RetParms.GetData()))
						: static_cast<double>(RetNP->GetSignedIntPropertyValue(GetRetProp->ContainerPtrToValuePtr<void>(RetParms.GetData())));
					return true;
				};
				auto TryReadBackingProp = [&](double& OutSavedVal) -> bool
				{
					if (const FProperty* ExactProp = Comp->GetClass()->FindPropertyByName(ControlName))
					{
						if (bSetterTakesBool)
						{
							if (const FBoolProperty* BP = CastField<FBoolProperty>(ExactProp))
							{
								OutSavedVal = BP->GetPropertyValue_InContainer(Comp) ? 1.0 : 0.0;
								return true;
							}
						}
						else if (const FNumericProperty* NP = CastField<FNumericProperty>(ExactProp))
						{
							OutSavedVal = NP->IsFloatingPoint()
								? NP->GetFloatingPointPropertyValue(ExactProp->ContainerPtrToValuePtr<void>(Comp))
								: static_cast<double>(NP->GetSignedIntPropertyValue(ExactProp->ContainerPtrToValuePtr<void>(Comp)));
							return true;
						}
					}
					if (bSetterTakesBool)
					{
						const FName BoolFallbackName = bRequireBoolOnly ? FName(*StemStr) : PrefixedBoolName;
						if (const FBoolProperty* FallbackBP = CastField<FBoolProperty>(Comp->GetClass()->FindPropertyByName(BoolFallbackName)))
						{
							OutSavedVal = FallbackBP->GetPropertyValue_InContainer(Comp) ? 1.0 : 0.0;
							return true;
						}
					}
					return false;
				};

				const FString GetterStr = FString::Printf(TEXT("Get%s"), *StemStr);
				const FString IsGetterStr = FString::Printf(TEXT("Is%s"), *StemStr);
				double ReadVal = 0.0;
				if (TryReadGetter(GetterStr, ReadVal) ||
					TryReadGetter(IsGetterStr, ReadVal) ||
					TryReadBackingProp(ReadVal))
				{
					OutHandle.TargetComp = Comp;
					OutHandle.SetterFn = Fn;
					OutHandle.bIsBool = bSetterTakesBool;
					OutHandle.SavedValue = ReadVal;
					OutHandle.bValid = true;
					return true;
				}
				return false;
			};

			for (UActorComponent* Comp : RegisteredComps)
			{
				if (TryBindSetter(Comp, CtrlStr, /*bRequireBoolOnly=*/false))
				{
					return true;
				}
				if (bHasUEBoolPrefix && TryBindSetter(Comp, BareCtrlStr, /*bRequireBoolOnly=*/true))
				{
					return true;
				}
			}

			// Pass 2: Exact property lookup (ControlName) when no restorable Set<ControlName> UFunction exists.
			for (UActorComponent* Comp : RegisteredComps)
			{
				if (const FProperty* Prop = Comp->GetClass()->FindPropertyByName(ControlName))
				{
					if (const FBoolProperty* BP = CastField<FBoolProperty>(Prop))
					{
						OutHandle.TargetComp = Comp;
						OutHandle.Prop = Prop;
						OutHandle.bIsBool = true;
						OutHandle.SavedValue = BP->GetPropertyValue_InContainer(Comp) ? 1.0 : 0.0;
						OutHandle.bValid = true;
						return true;
					}
					if (const FNumericProperty* NP = CastField<FNumericProperty>(Prop))
					{
						OutHandle.TargetComp = Comp;
						OutHandle.Prop = Prop;
						OutHandle.SavedValue = NP->IsFloatingPoint()
							? NP->GetFloatingPointPropertyValue(Prop->ContainerPtrToValuePtr<void>(Comp))
							: static_cast<double>(NP->GetSignedIntPropertyValue(Prop->ContainerPtrToValuePtr<void>(Comp)));
						OutHandle.bValid = true;
						return true;
					}
				}
			}

			// Pass 3: Python-style stripped-'b' fallback — strictly FBoolProperty ONLY (never shadows setters,
			// never probes bb* on already-b-prefixed names, and skipped when a numeric Set<Name> already existed).
			if (!bSawNonBoolSetter && !bHasUEBoolPrefix)
			{
				for (UActorComponent* Comp : RegisteredComps)
				{
					if (const FBoolProperty* PrefixedBP = CastField<FBoolProperty>(Comp->GetClass()->FindPropertyByName(PrefixedBoolName)))
					{
						OutHandle.TargetComp = Comp;
						OutHandle.Prop = PrefixedBP;
						OutHandle.bIsBool = true;
						OutHandle.SavedValue = PrefixedBP->GetPropertyValue_InContainer(Comp) ? 1.0 : 0.0;
						OutHandle.bValid = true;
						return true;
					}
				}
			}
			return false;
		}

		static void PopulateProtrusionJson(FDressedProtrusionPreservationReport& Report)
		{
			TSharedRef<FJsonObject> Root = MakeShared<FJsonObject>();
			Root->SetBoolField(TEXT("passed"), Report.bPassed);
			Root->SetBoolField(TEXT("used_hardware_rhi"), Report.bUsedHardwareRhi);
			Root->SetBoolField(TEXT("toggled_via_morph"), Report.bToggledStateViaMorph);
			Root->SetBoolField(TEXT("toggled_via_component_reflection"), Report.bToggledStateViaComponentReflection);
			Root->SetStringField(TEXT("body_target"), Report.BodyTargetName);
			Root->SetStringField(TEXT("garment_target"), Report.GarmentTargetName);
			Root->SetStringField(TEXT("state_b_control"), Report.StateBControlName);
			Root->SetStringField(TEXT("failure_code"), Report.FailureCode);
			TArray<TSharedPtr<FJsonValue>> CodesArr;
			for (const FString& C : Report.FailureCodes) CodesArr.Add(MakeShared<FJsonValueString>(C));
			Root->SetArrayField(TEXT("failure_codes"), CodesArr);
			Root->SetNumberField(TEXT("body_state_b_apex_relief_gain_mm"), Report.BodyStateBApexReliefGainMm);
			Root->SetNumberField(TEXT("body_static_apex_prominence_mm"), Report.BodyStaticApexProminenceMm);
			Root->SetNumberField(TEXT("garment_state_b_printing_gain_mm"), Report.GarmentStateBPrintingGainMm);
			Root->SetNumberField(TEXT("garment_state_b_normal_tilt_gain_deg"), Report.GarmentStateBNormalTiltGainDeg);
			Root->SetNumberField(TEXT("expected_min_garment_printing_mm"), Report.ExpectedMinGarmentPrintingMm);
			Root->SetNumberField(TEXT("state_b_min_clearance_mm"), Report.StateBMinClearanceMm);
			Root->SetNumberField(TEXT("state_b_apex_poke_vertex_count"), Report.StateBApexPokeVertexCount);
			TArray<TSharedPtr<FJsonValue>> OffArr;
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
				OffArr.Add(MakeShared<FJsonValueObject>(JO));
			}
			Root->SetArrayField(TEXT("top_offenders"), OffArr);
			Root->SetStringField(TEXT("diagnostic_strip_png_path"), Report.DiagnosticStripPngPath);
			TSharedRef<TJsonWriter<>> Writer = TJsonWriterFactory<>::Create(&Report.SummaryJson);
			FJsonSerializer::Serialize(Root, Writer);
		}
	}

	FDressedProtrusionPreservationReport AuditDressedProtrusionAndAnatomyPreservation(
		UObject* BodyMeshOrComponent,
		UObject* GarmentMeshOrComponent,
		const FDressedProtrusionPreservationConfig& Config)
	{
		FDressedProtrusionPreservationReport Report;
		auto FailWith = [&](const TCHAR* Code, const FString& Msg) -> FDressedProtrusionPreservationReport
		{
			Report.bPassed = false;
			Report.FailureCode = Code;
			Report.FailureCodes.AddUnique(Code);
			Report.SummaryLog = FString::Printf(TEXT("[AgentDataOptics — DressedProtrusion] FAIL (%s): %s"), Code, *Msg);
			DressedProtrusionInternal::PopulateProtrusionJson(Report);
			return Report;
		};

		UPrimitiveComponent* BodyPrim = Cast<UPrimitiveComponent>(BodyMeshOrComponent);
		UPrimitiveComponent* GarmentPrim = Cast<UPrimitiveComponent>(GarmentMeshOrComponent);
		if (!IsValid(BodyPrim) || !IsValid(GarmentPrim) || BodyPrim == GarmentPrim ||
			BodyPrim->IsTemplate() || GarmentPrim->IsTemplate() || !BodyPrim->IsRegistered() || !GarmentPrim->IsRegistered())
		{
			return FailWith(TEXT("PROTRUSION_INVALID_INPUT"), TEXT("Body and Garment must be distinct live registered UPrimitiveComponents."));
		}
		UWorld* LiveWorld = GarmentPrim->GetWorld() ? GarmentPrim->GetWorld() : BodyPrim->GetWorld();
		if (!IsValid(LiveWorld))
		{
			return FailWith(TEXT("PROTRUSION_INVALID_INPUT"), TEXT("Components are not attached to a valid UWorld."));
		}

		Report.BodyTargetName = BodyPrim->GetName();
		Report.GarmentTargetName = GarmentPrim->GetName();
		Report.StateBControlName = Config.StateBControlName.IsNone() ? TEXT("LiveState") : Config.StateBControlName.ToString();

		USkeletalMeshComponent* BodySkel = Cast<USkeletalMeshComponent>(BodyPrim);
		USkinnedMeshComponent* BodySkinned = Cast<USkinnedMeshComponent>(BodyPrim);
		USkeletalMeshComponent* GarmentSkel = Cast<USkeletalMeshComponent>(GarmentPrim);
		USkinnedMeshComponent* GarmentSkinned = Cast<USkinnedMeshComponent>(GarmentPrim);
		USkinnedMeshComponent* FaceSkinned = BodySkinned ? FindCompanionFaceSkinnedComponent(BodySkinned) : nullptr;

		const bool bHardwareRhi = (!GUsingNullRHI && GDynamicRHI != nullptr && FApp::CanEverRender());
		Report.bUsedHardwareRhi = bHardwareRhi;
		FCaptureSession Session(LiveWorld, FMath::Clamp(Config.Resolution, 192, 768), /*bInEnableHardwareRhi=*/bHardwareRhi);

		// Determine how StateBControlName drives State A <-> State B (MorphTarget OR reflected ActorComponent control!)
		bool bUseBodyMorph = false;
		bool bUseGarmentMorph = false;
		TMap<FName, float> SavedBodyCurves, SavedGarmentCurves;
		if (!Config.StateBControlName.IsNone())
		{
			if (BodySkel && BodySkel->GetSkeletalMeshAsset() &&
				BodyGloveOpticsInternal::FindMorphTargetSafe(BodySkel->GetSkeletalMeshAsset(), Config.StateBControlName) != nullptr)
			{
				bUseBodyMorph = true;
				SavedBodyCurves = BodySkel->GetMorphTargetCurves();
			}
			if (GarmentSkel && GarmentSkel->GetSkeletalMeshAsset() &&
				BodyGloveOpticsInternal::FindMorphTargetSafe(GarmentSkel->GetSkeletalMeshAsset(), Config.StateBControlName) != nullptr)
			{
				bUseGarmentMorph = true;
				SavedGarmentCurves = GarmentSkel->GetMorphTargetCurves();
			}
		}
		DressedProtrusionInternal::FReflectedControlHandle ReflectedCtrl;
		if (!Config.StateBControlName.IsNone() && !bUseBodyMorph && !bUseGarmentMorph)
		{
			if (DressedProtrusionInternal::FindReflectedActorControl(BodyPrim->GetOwner(), Config.StateBControlName, ReflectedCtrl))
			{
				Report.bToggledStateViaComponentReflection = true;
			}
		}
		Report.bToggledStateViaMorph = (bUseBodyMorph || bUseGarmentMorph);
		if (!Config.StateBControlName.IsNone() && !Report.bToggledStateViaMorph && !Report.bToggledStateViaComponentReflection)
		{
			return FailWith(TEXT("PROTRUSION_INVALID_INPUT"),
				FString::Printf(TEXT("StateBControlName '%s' was not found as a MorphTarget on Body/Garment or as a reflected scalar/bool property or Set%s() function on Body's actor components."),
					*Config.StateBControlName.ToString(), *Config.StateBControlName.ToString()));
		}

		// Guard Body & Garment skeletal/cloth editor stepping and suppress notifies cleanly via RAII
		FSkeletalAuditGuardOptions BodyGuardOpts;
		BodyGuardOpts.bEnableEditorAnimation = true;
		BodyGuardOpts.bSuppressNotifies = true;
		FScopedSkeletalAuditGuard BodyAuditGuard;
		if (IsValid(BodySkel)) BodyAuditGuard.Attach(BodySkel, BodyGuardOpts);

		FSkeletalAuditGuardOptions GarmGuardOpts;
		GarmGuardOpts.bEnableEditorAnimation = true;
		GarmGuardOpts.bEnableEditorCloth = true;
		GarmGuardOpts.bSuppressNotifies = true;
		GarmGuardOpts.bCreateTempClothActorsIfNeeded = true;
		GarmGuardOpts.bRecreateClothOnRestore = true;
		FScopedSkeletalAuditGuard GarmentAuditGuard;
		if (IsValid(GarmentSkel) && GarmentSkel != BodySkel) GarmentAuditGuard.Attach(GarmentSkel, GarmGuardOpts);

		TWeakObjectPtr<UPrimitiveComponent> WeakBodyPrim(BodyPrim);
		TWeakObjectPtr<UPrimitiveComponent> WeakGarmentPrim(GarmentPrim);
		TWeakObjectPtr<USkeletalMeshComponent> WeakBodySkel(BodySkel);
		TWeakObjectPtr<USkeletalMeshComponent> WeakGarmentSkel(GarmentSkel);
		TWeakObjectPtr<USkinnedMeshComponent> WeakGarmentSkinned(GarmentSkinned);
		TWeakObjectPtr<USkinnedMeshComponent> WeakFace(FaceSkinned);
		TWeakObjectPtr<UWorld> WeakWorld(LiveWorld);

		ON_SCOPE_EXIT
		{
			if (bUseBodyMorph)
			{
				if (USkeletalMeshComponent* B = WeakBodySkel.Get(); IsValid(B))
				{
					B->ClearMorphTargets();
					for (const TPair<FName, float>& KVP : SavedBodyCurves) B->SetMorphTarget(KVP.Key, KVP.Value, false);
					RefreshComponentMorphCurvesWithoutAnimEval(B, /*bAlsoRefreshLeaderFollowers=*/true, /*bFlushEndOfFrame=*/true);
				}
			}
			if (bUseGarmentMorph)
			{
				if (USkeletalMeshComponent* G = WeakGarmentSkel.Get(); IsValid(G))
				{
					G->ClearMorphTargets();
					for (const TPair<FName, float>& KVP : SavedGarmentCurves) G->SetMorphTarget(KVP.Key, KVP.Value, false);
					RefreshComponentMorphCurvesWithoutAnimEval(G, /*bAlsoRefreshLeaderFollowers=*/false, /*bFlushEndOfFrame=*/true);
				}
			}
			if (ReflectedCtrl.bValid)
			{
				ReflectedCtrl.ApplyValue(static_cast<float>(ReflectedCtrl.SavedValue));
				if (USkeletalMeshComponent* B = WeakBodySkel.Get(); IsValid(B))
				{
					TickActorNonSkeletalHelperComponents(B->GetOwner(), 1.0f / 60.0f);
					if (USkeletalMeshComponent* B2 = WeakBodySkel.Get(); IsValid(B2))
					{
						B2->TickAnimation(0.0f, false);
						if (USkeletalMeshComponent* B3 = WeakBodySkel.Get(); IsValid(B3))
						{
							B3->RefreshBoneTransforms(nullptr);
							FinalizeBoneTransformsAndRefreshFollowers(B3, /*bMarkRenderDirty=*/true);
						}
					}
				}
			}
			if (USkinnedMeshComponent* GReset = WeakGarmentSkinned.Get(); IsValid(GReset))
			{
				ResetClothSimulationAfterPoseRestore(GReset);
			}
			if (UWorld* W = WeakWorld.Get(); IsValid(W))
			{
				W->SendAllEndOfFrameUpdates();
			}
		};

		auto ApplyControlStateAndSettle = [&](float TargetVal)
		{
			if (bUseBodyMorph && WeakBodySkel.IsValid())
			{
				BodyGloveOpticsInternal::ApplyMorphWeightAndFlush(WeakBodySkel.Get(), SavedBodyCurves, Config.StateBControlName, TargetVal, Session);
			}
			if (bUseGarmentMorph && WeakGarmentSkel.IsValid())
			{
				BodyGloveOpticsInternal::ApplyMorphWeightAndFlush(WeakGarmentSkel.Get(), SavedGarmentCurves, Config.StateBControlName, TargetVal, Session);
			}
			if (ReflectedCtrl.bValid)
			{
				ReflectedCtrl.ApplyValue(TargetVal);
			}
			const int32 Substeps = FMath::Clamp(Config.SettleSubsteps, 1, 60);
			const float SubDt = 1.0f / 120.0f;
			for (int32 s = 0; s < Substeps; ++s)
			{
				if (UPrimitiveComponent* BP = WeakBodyPrim.Get(); IsValid(BP))
				{
					TickActorNonSkeletalHelperComponents(BP->GetOwner(), SubDt);
				}
				if (USkeletalMeshComponent* B = WeakBodySkel.Get(); IsValid(B) && B->IsRegistered())
				{
					if (B->GetPostProcessInstance() != nullptr || B->GetAnimInstance() != nullptr)
					{
						// Evaluate AnimBP/PostProcess at dt=0.0f so the base animation playhead stays frozen between State A and State B!
						B->TickAnimation(0.0f, false);
						if (USkeletalMeshComponent* B2 = WeakBodySkel.Get(); IsValid(B2))
						{
							B2->RefreshBoneTransforms(nullptr);
							if (bUseBodyMorph)
							{
								RefreshComponentMorphCurvesWithoutAnimEval(B2, /*bAlsoRefreshLeaderFollowers=*/true, /*bFlushEndOfFrame=*/false);
							}
							else
							{
								FinalizeBoneTransformsAndRefreshFollowers(B2, /*bMarkRenderDirty=*/true);
							}
						}
					}
				}
				if (bUseGarmentMorph)
				{
					if (USkeletalMeshComponent* G = WeakGarmentSkel.Get(); IsValid(G) && G->IsRegistered())
					{
						RefreshComponentMorphCurvesWithoutAnimEval(G, /*bAlsoRefreshLeaderFollowers=*/false, /*bFlushEndOfFrame=*/false);
					}
				}
				if (USkeletalMeshComponent* G = WeakGarmentSkel.Get(); IsValid(G) && G->IsRegistered() &&
					!G->bDisableClothSimulation && G->GetClothingSimulationInteractor() != nullptr)
				{
					StepSkeletalClothSimulationSync(G, 1, SubDt);
				}
				else if (USkinnedMeshComponent* GChaos = WeakGarmentSkinned.Get(); IsValid(GChaos) && GChaos->IsRegistered() && IsChaosClothComponent(GChaos))
				{
					StepChaosClothComponentSync(GChaos, SubDt);
				}
			}
			if (WeakBodyPrim.IsValid()) Session.InvalidateComponentCache(WeakBodyPrim.Get());
			if (WeakGarmentPrim.IsValid()) Session.InvalidateComponentCache(WeakGarmentPrim.Get());
			if (WeakFace.IsValid()) Session.InvalidateComponentCache(WeakFace.Get());
			if (UWorld* W = WeakWorld.Get(); IsValid(W)) W->SendAllEndOfFrameUpdates();
		};

		auto CapturePair = [&](FActualGpuMeshReadbackData& OutBody, FActualGpuMeshReadbackData& OutGarment, FActualGpuMeshReadbackData* OutOptionalFace) -> bool
		{
			if (!WeakBodyPrim.IsValid() || !WeakGarmentPrim.IsValid()) return false;
			const FActualGpuMeshReadbackData* BPtr = nullptr;
			const FActualGpuMeshReadbackData* GPtr = nullptr;
			const FActualGpuMeshReadbackData* FPtr = nullptr;
			if (!DispatchAndReadBodyBeforeGarmentGpuGeometry(Session, WeakBodyPrim.Get(), WeakGarmentPrim.Get(), WeakFace.Get(), BPtr, GPtr, &FPtr, /*bPrepareSession=*/true) ||
				!BPtr || !GPtr || BPtr->WorldPositions.Num() == 0 || GPtr->WorldPositions.Num() == 0)
			{
				return false;
			}
			OutBody = *BPtr;
			OutGarment = *GPtr;
			if (OutOptionalFace && FPtr) *OutOptionalFace = *FPtr;
			return true;
		};

		FActualGpuMeshReadbackData BodyA, GarmentA, BodyB, GarmentB, FaceGeom;
		const bool bHasDualState = (Report.bToggledStateViaMorph || Report.bToggledStateViaComponentReflection);
		if (bHasDualState)
		{
			ApplyControlStateAndSettle(Config.StateAValue);
			if (!CapturePair(BodyA, GarmentA, &FaceGeom))
			{
				return FailWith(TEXT("PROTRUSION_UNREADABLE_GEOMETRY"), TEXT("Unable to read State-A Body/Garment geometry."));
			}
			ApplyControlStateAndSettle(Config.StateBValue);
			if (!CapturePair(BodyB, GarmentB, nullptr))
			{
				return FailWith(TEXT("PROTRUSION_UNREADABLE_GEOMETRY"), TEXT("Unable to read State-B Body/Garment geometry."));
			}
		}
		else
		{
			if (!CapturePair(BodyB, GarmentB, &FaceGeom))
			{
				return FailWith(TEXT("PROTRUSION_UNREADABLE_GEOMETRY"), TEXT("Unable to read live Body/Garment geometry."));
			}
			BodyA = BodyB;
			GarmentA = GarmentB;
		}

		// Locate anatomical apex center & outward normal (prefer OptionalFocusBoneName -> FocusCenterWorld ->
		// skeleton-landmark bilateral breast apex via ResolveAnatomicalBustRegion -> peak State A->B displacement!)
		const FIntrinsicCharacterFrame CharFrame = DeriveIntrinsicCharacterFrame(BodySkinned, true);
		FAnatomicalBustRegion BustRegion;
		ResolveAnatomicalBustRegion(BodySkinned, BodyB, FaceGeom.WorldPositions.Num() > 0 ? &FaceGeom : nullptr, CharFrame, BustRegion);

		FVector ApexCenter = FVector::ZeroVector;
		FVector ApexNormal = CharFrame.FwdAxis;
		bool bFoundApex = false;
		bool bApexCameFromBone = false;
		if (!Config.OptionalFocusBoneName.IsNone() && IsValid(BodySkinned))
		{
			FVector BoneLoc = FVector::ZeroVector;
			if (TryGetValidBoneWorldLocation(BodySkinned, Config.OptionalFocusBoneName, BoneLoc, true))
			{
				ApexCenter = BoneLoc + Config.FocusCenterWorld;
				bFoundApex = true;
				bApexCameFromBone = true;
			}
		}
		if (!bFoundApex && !Config.FocusCenterWorld.IsNearlyZero())
		{
			ApexCenter = Config.FocusCenterWorld;
			bFoundApex = true;
		}
		if (!bFoundApex && bHasDualState && BodyA.WorldPositions.Num() == BodyB.WorldPositions.Num())
		{
			double BestDisp2 = 0.04 * 0.04; // >= 0.4 mm
			int32 BestIdx = INDEX_NONE;
			for (int32 v = 0; v < BodyB.WorldPositions.Num(); ++v)
			{
				if (BodyB.ValidSectionVertexMask.IsValidIndex(v) && !BodyB.ValidSectionVertexMask[v]) continue;
				const double D2 = FVector::DistSquared(BodyA.WorldPositions[v], BodyB.WorldPositions[v]);
				if (D2 > BestDisp2)
				{
					BestDisp2 = D2;
					BestIdx = v;
				}
			}
			if (BestIdx != INDEX_NONE)
			{
				ApexCenter = BodyB.WorldPositions[BestIdx];
				if (BodyB.WorldNormals.IsValidIndex(BestIdx) && !BodyB.WorldNormals[BestIdx].IsNearlyZero())
				{
					ApexNormal = BodyB.WorldNormals[BestIdx].GetSafeNormal();
				}
				bFoundApex = true;
			}
		}
		if (!bFoundApex && BustRegion.bValid)
		{
			// Pick left breast apex (or whichever bilateral apex is more forward); fall back cleanly to BustApexUp/SternumFwd if non-bilateral!
			const bool bUseLeft = (!BustRegion.bHasBilateralApex || BustRegion.LeftApexFwd >= BustRegion.RightApexFwd);
			const double AUp = BustRegion.bHasBilateralApex
				? (bUseLeft ? BustRegion.LeftApexUp : BustRegion.RightApexUp)
				: BustRegion.BustApexUp;
			const double ALat = BustRegion.bHasBilateralApex
				? (bUseLeft ? BustRegion.LeftApexLat : BustRegion.RightApexLat)
				: 0.0;
			const double AFwd = BustRegion.bHasBilateralApex
				? (bUseLeft ? BustRegion.LeftApexFwd : BustRegion.RightApexFwd)
				: BustRegion.BodySternumFwd;
			ApexCenter = CharFrame.Origin + CharFrame.UpAxis * AUp + CharFrame.LeftAxis * ALat + CharFrame.FwdAxis * AFwd;
			bFoundApex = true;
		}
		if (!bFoundApex)
		{
			FBox BBox(ForceInit);
			for (const FVector& P : BodyB.WorldPositions) if (!P.ContainsNaN()) BBox += P;
			ApexCenter = BBox.IsValid ? BBox.GetCenter() : FVector::ZeroVector;
		}

		const double RoiRadCm = FMath::Clamp(static_cast<double>(Config.FocusRadiusCm), 2.5, 16.0);

		// When anchored to an interior skeleton bone (e.g. spine_02 or pp_LeftBreast whose pivot sits inside the torso),
		// project ApexCenter forward along ApexNormal onto the frontmost anterior BodyB skin surface vertex so the 3D
		// ROI sphere & Sheer X-Ray camera sit on the real exterior chest surface rather than deep inside the spine!
		if (bApexCameFromBone)
		{
			FVector ProjU = FVector::CrossProduct(CharFrame.UpAxis, ApexNormal).GetSafeNormal();
			if (ProjU.IsNearlyZero()) ProjU = FVector::CrossProduct(FVector::RightVector, ApexNormal).GetSafeNormal();
			const FVector ProjV = FVector::CrossProduct(ApexNormal, ProjU).GetSafeNormal();
			const double ProjCylRad = FMath::Max(RoiRadCm * 0.55, 2.5);
			double BestH = -DBL_MAX;
			int32 BestSurfIdx = INDEX_NONE;
			for (int32 v = 0; v < BodyB.WorldPositions.Num(); ++v)
			{
				if (BodyB.ValidSectionVertexMask.IsValidIndex(v) && !BodyB.ValidSectionVertexMask[v]) continue;
				const FVector& BP = BodyB.WorldPositions[v];
				if (BP.ContainsNaN()) continue;
				if (BodyB.WorldNormals.IsValidIndex(v) && FVector::DotProduct(BodyB.WorldNormals[v], ApexNormal) < 0.20) continue;
				const FVector Rel = BP - ApexCenter;
				const double R = FVector2D(FVector::DotProduct(Rel, ProjU), FVector::DotProduct(Rel, ProjV)).Size();
				if (R > ProjCylRad) continue;
				const double H = FVector::DotProduct(Rel, ApexNormal);
				if (H >= -RoiRadCm * 0.5 && H <= 30.0 && H > BestH)
				{
					BestH = H;
					BestSurfIdx = v;
				}
			}
			if (BestSurfIdx != INDEX_NONE)
			{
				ApexCenter = BodyB.WorldPositions[BestSurfIdx];
			}
		}
		Report.EvaluatedApexWorld = ApexCenter;

		// Refine ApexNormal from nearby anterior BodyB vertex normals
		{
			FVector NormSum = FVector::ZeroVector;
			const double CoreRadSq = FMath::Square(FMath::Min(RoiRadCm * 0.45, 2.5));
			for (int32 v = 0; v < BodyB.WorldPositions.Num(); ++v)
			{
				if (BodyB.ValidSectionVertexMask.IsValidIndex(v) && !BodyB.ValidSectionVertexMask[v]) continue;
				if (FVector::DistSquared(BodyB.WorldPositions[v], ApexCenter) <= CoreRadSq &&
					BodyB.WorldNormals.IsValidIndex(v) &&
					FVector::DotProduct(BodyB.WorldNormals[v], ApexNormal) >= 0.0)
				{
					NormSum += BodyB.WorldNormals[v];
				}
			}
			if (!NormSum.IsNearlyZero())
			{
				ApexNormal = NormSum.GetSafeNormal();
			}
		}
		FVector TangentU = FVector::CrossProduct(CharFrame.UpAxis, ApexNormal).GetSafeNormal();
		if (TangentU.IsNearlyZero()) TangentU = FVector::CrossProduct(FVector::RightVector, ApexNormal).GetSafeNormal();
		const FVector TangentV = FVector::CrossProduct(ApexNormal, TangentU).GetSafeNormal();

		// 1. Measure bare Body State-A -> State-B apex relief gain & static State-B apex prominence underneath garment!
		// Enforce 3D depth gate (|H| <= RoiRadCm * 1.5) & front-hemisphere normal gate so back-of-body vertices never contaminate!
		const bool bMatchedBodyTop = (BodyA.WorldPositions.Num() == BodyB.WorldPositions.Num());
		const double MaxRoiDepthCm = RoiRadCm * 1.5;
		double PeakBodyDispMm = 0.0;
		double MaxBodyApexH = -1.0e9;
		TArray<double> BodyPerimHs;
		for (int32 v = 0; v < BodyB.WorldPositions.Num(); ++v)
		{
			if (BodyB.ValidSectionVertexMask.IsValidIndex(v) && !BodyB.ValidSectionVertexMask[v]) continue;
			if (BodyB.WorldNormals.IsValidIndex(v) && FVector::DotProduct(BodyB.WorldNormals[v], ApexNormal) < 0.0) continue;
			const FVector Rel = BodyB.WorldPositions[v] - ApexCenter;
			const double H = FVector::DotProduct(Rel, ApexNormal);
			if (FMath::Abs(H) > MaxRoiDepthCm) continue;
			const double R = FVector2D(FVector::DotProduct(Rel, TangentU), FVector::DotProduct(Rel, TangentV)).Size();
			if (R > RoiRadCm) continue;
			if (R <= RoiRadCm * 0.35)
			{
				MaxBodyApexH = FMath::Max(MaxBodyApexH, H);
			}
			else if (R >= RoiRadCm * 0.55 && R <= RoiRadCm * 0.95)
			{
				BodyPerimHs.Add(H);
			}
			if (bHasDualState && bMatchedBodyTop && R <= RoiRadCm * 0.60)
			{
				const double OutDispMm = FVector::DotProduct(BodyB.WorldPositions[v] - BodyA.WorldPositions[v], ApexNormal) * 10.0;
				PeakBodyDispMm = FMath::Max(PeakBodyDispMm, OutDispMm);
			}
		}
		Report.BodyStateBApexReliefGainMm = static_cast<float>(PeakBodyDispMm);
		if (MaxBodyApexH > -1.0e8 && BodyPerimHs.Num() >= 4)
		{
			BodyPerimHs.Sort();
			const double MedPerimH = BodyPerimHs[BodyPerimHs.Num() / 2];
			Report.BodyStaticApexProminenceMm = static_cast<float>(FMath::Max(0.0, (MaxBodyApexH - MedPerimH) * 10.0));
		}

		// 2. Measure Garment State-A -> State-B local printing relief gain, normal tilt gain, and State-B signed clearance / poke!
		TArray<BodyGloveOpticsInternal::FRoiTri> BodyBTris, GarmentBTris;
		BodyGloveOpticsInternal::GatherRoiTriangles(BodyB, ApexCenter, RoiRadCm, ApexNormal, BodyBTris);
		BodyGloveOpticsInternal::GatherRoiTriangles(GarmentB, ApexCenter, RoiRadCm, ApexNormal, GarmentBTris);

		const bool bMatchedGarmTop = (GarmentA.WorldPositions.Num() == GarmentB.WorldPositions.Num());
		double PeakGarmDispMm = 0.0;
		float PeakGarmNormTiltDeg = 0.0f;
		double MinSignedClearanceMm = DBL_MAX;
		int32 ApexPokeVerts = 0;

		for (int32 gv = 0; gv < GarmentB.WorldPositions.Num(); ++gv)
		{
			if (GarmentB.ValidSectionVertexMask.IsValidIndex(gv) && !GarmentB.ValidSectionVertexMask[gv]) continue;
			const FVector& GP = GarmentB.WorldPositions[gv];
			const FVector Rel = GP - ApexCenter;
			const double H = FVector::DotProduct(Rel, ApexNormal);
			if (FMath::Abs(H) > MaxRoiDepthCm) continue;
			const double R = FVector2D(FVector::DotProduct(Rel, TangentU), FVector::DotProduct(Rel, TangentV)).Size();
			if (R > RoiRadCm) continue;
			if (GarmentB.WorldNormals.IsValidIndex(gv) && FVector::DotProduct(GarmentB.WorldNormals[gv], ApexNormal) < 0.0) continue;

			if (bHasDualState && bMatchedGarmTop && R <= RoiRadCm * 0.65)
			{
				const double OutDispMm = FVector::DotProduct(GP - GarmentA.WorldPositions[gv], ApexNormal) * 10.0;
				PeakGarmDispMm = FMath::Max(PeakGarmDispMm, OutDispMm);
				if (GarmentA.WorldNormals.IsValidIndex(gv) && GarmentB.WorldNormals.IsValidIndex(gv))
				{
					PeakGarmNormTiltDeg = FMath::Max(PeakGarmNormTiltDeg,
						BodyGloveOpticsInternal::AngleBetweenDeg(GarmentA.WorldNormals[gv], GarmentB.WorldNormals[gv]));
				}
			}

			// Exact signed 3D clearance to State-B body triangles inside ROI
			if (BodyBTris.Num() >= 1 && R <= RoiRadCm * 0.75)
			{
				double BestD2 = DBL_MAX;
				FVector BestCP = GP;
				FVector BestN = ApexNormal;
				for (const BodyGloveOpticsInternal::FRoiTri& BT : BodyBTris)
				{
					const FVector CP = ClosestPointOnTriangle3D(GP, BodyB.WorldPositions[BT.I0], BodyB.WorldPositions[BT.I1], BodyB.WorldPositions[BT.I2]);
					const double D2 = FVector::DistSquared(GP, CP);
					if (D2 < BestD2)
					{
						BestD2 = D2;
						BestCP = CP;
						BestN = BT.FaceNormal;
					}
				}
				const double Sign = (FVector::DotProduct(GP - BestCP, BestN) >= 0.0) ? 1.0 : -1.0;
				const double ClrMm = Sign * FMath::Sqrt(BestD2) * 10.0;
				MinSignedClearanceMm = FMath::Min(MinSignedClearanceMm, ClrMm);
				if (ClrMm < -0.50)
				{
					++ApexPokeVerts;
					FOpticsVertexOffender Off;
					Off.VertexIndex = gv;
					Off.IssueType = TEXT("PROTRUSION_POKE");
					Off.RegionName = TEXT("ApexROI");
					Off.LocationCm = GP;
					Off.SeverityMm = static_cast<float>(-ClrMm);
					Off.SecondaryMetricMm = static_cast<float>(ClrMm);
					Off.Detail = FString::Printf(TEXT("GarmentV=%d Clear=%.2fmm at StateB apex World=(%.1f,%.1f,%.1f)"), gv, ClrMm, GP.X, GP.Y, GP.Z);
					PushBoundedOpticsOffender(Report.TopOffenders, MoveTemp(Off), 32);
				}
			}
		}

		// 2b. Symmetric reverse BodyB apex vertex -> GarmentBTris query!
		// Catches narrow erect nipple tips piercing straight through the interior of coarse garment triangles
		// where no garment vertex itself lies inside the nipple volume (previously missed by one-sided query).
		// Uses exact Moller-Trumbore ray intersection along +/-ApexNormal so bare skin outside open necklines
		// never false-positives, while any covered body vertex protruding > 0.50 mm past a garment triangle fails!
		if (GarmentBTris.Num() >= 1)
		{
			auto RayHitsTriSignedT = [](
				const FVector& RayOrig,
				const FVector& RayDir,
				const FVector& V0,
				const FVector& V1,
				const FVector& V2,
				double& OutT) -> bool
			{
				const FVector E1 = V1 - V0;
				const FVector E2 = V2 - V0;
				const FVector H = FVector::CrossProduct(RayDir, E2);
				const double Det = FVector::DotProduct(E1, H);
				if (FMath::Abs(Det) < 1.0e-8) return false;
				const double InvDet = 1.0 / Det;
				const FVector S = RayOrig - V0;
				const double U = InvDet * FVector::DotProduct(S, H);
				if (U < -1.0e-4 || U > 1.0 + 1.0e-4) return false;
				const FVector Q = FVector::CrossProduct(S, E1);
				const double V = InvDet * FVector::DotProduct(RayDir, Q);
				if (V < -1.0e-4 || U + V > 1.0 + 1.0e-4) return false;
				OutT = InvDet * FVector::DotProduct(E2, Q);
				return FMath::IsFinite(OutT);
			};

			for (int32 bv = 0; bv < BodyB.WorldPositions.Num(); ++bv)
			{
				if (BodyB.ValidSectionVertexMask.IsValidIndex(bv) && !BodyB.ValidSectionVertexMask[bv]) continue;
				if (BodyB.WorldNormals.IsValidIndex(bv) && FVector::DotProduct(BodyB.WorldNormals[bv], ApexNormal) < 0.0) continue;
				const FVector& BP = BodyB.WorldPositions[bv];
				const FVector Rel = BP - ApexCenter;
				const double H = FVector::DotProduct(Rel, ApexNormal);
				if (FMath::Abs(H) > MaxRoiDepthCm) continue;
				const double R = FVector2D(FVector::DotProduct(Rel, TangentU), FVector::DotProduct(Rel, TangentV)).Size();
				if (R > RoiRadCm * 0.65) continue;

				// Find the outermost (largest t) front-hemisphere garment triangle covering BP along +/-ApexNormal.
				// Any front-hemisphere triangle (Dot > 0.0) with HitT >= -0.05 cm cleanly shields BP (including steep
				// ptotic slopes with Dot in (0, 0.25]), while only clearly outward-facing triangles (Dot > 0.25) can
				// trigger a negative-HitT pierce so oblique/grazing linings beside open necklines never false-fire!
				bool bShieldedByFrontCover = false;
				double OutermostCoverT = -DBL_MAX;
				bool bHitPierceCandidate = false;
				double OutermostPierceT = -DBL_MAX;
				int32 OutermostPierceTriIdx = INDEX_NONE;
				for (int32 gi = 0; gi < GarmentBTris.Num(); ++gi)
				{
					const BodyGloveOpticsInternal::FRoiTri& GT = GarmentBTris[gi];
					const double NormCos = FVector::DotProduct(GT.FaceNormal, ApexNormal);
					if (NormCos <= 0.0) continue;
					double HitT = 0.0;
					if (RayHitsTriSignedT(BP, ApexNormal, GarmentB.WorldPositions[GT.I0], GarmentB.WorldPositions[GT.I1], GarmentB.WorldPositions[GT.I2], HitT))
					{
						if (FMath::Abs(HitT) <= MaxRoiDepthCm)
						{
							if (HitT >= -0.05)
							{
								bShieldedByFrontCover = true;
								OutermostCoverT = FMath::Max(OutermostCoverT, HitT);
							}
							else if (NormCos > 0.25 && HitT > OutermostPierceT)
							{
								bHitPierceCandidate = true;
								OutermostPierceT = HitT;
								OutermostPierceTriIdx = gi;
							}
						}
					}
				}
				if (bShieldedByFrontCover)
				{
					// Covered cleanly — also update MinSignedClearanceMm with positive ray clearance if tighter
					MinSignedClearanceMm = FMath::Min(MinSignedClearanceMm, OutermostCoverT * 10.0);
					continue;
				}
				if (!bHitPierceCandidate || OutermostPierceTriIdx == INDEX_NONE) continue;

				const double MaxPokeDepthCm = FMath::Min(MaxRoiDepthCm, 3.5);
				if (OutermostPierceT < -0.05 && OutermostPierceT >= -MaxPokeDepthCm)
				{
					// Exact SIGNED 3D closest-point clearance to front-hemisphere GarmentBTris (Dot > 0.0 so steep
					// covering slopes can exonerate BP, and summed edge/vertex pseudonormals break shared-edge ties
					// deterministically on convex garment ridges!).
					double BestGarmD2 = DBL_MAX;
					FVector BestGarmCP = FVector::ZeroVector;
					FVector BestNormalSum = FVector::ZeroVector;
					for (int32 gi = 0; gi < GarmentBTris.Num(); ++gi)
					{
						const BodyGloveOpticsInternal::FRoiTri& GT = GarmentBTris[gi];
						if (FVector::DotProduct(GT.FaceNormal, ApexNormal) <= 0.0) continue;
						const FVector CP = ClosestPointOnTriangle3D(BP, GarmentB.WorldPositions[GT.I0], GarmentB.WorldPositions[GT.I1], GarmentB.WorldPositions[GT.I2]);
						const double D2 = FVector::DistSquared(BP, CP);
						if (D2 + 1.0e-8 < BestGarmD2)
						{
							BestGarmD2 = D2;
							BestGarmCP = CP;
							BestNormalSum = GT.FaceNormal;
						}
						else if (FMath::Abs(D2 - BestGarmD2) <= 1.0e-8)
						{
							BestNormalSum += GT.FaceNormal;
						}
					}
					if (BestGarmD2 >= DBL_MAX * 0.5 || BestNormalSum.IsNearlyZero()) continue;
					const double SignedBestSideCm = FVector::DotProduct(BP - BestGarmCP, BestNormalSum.GetSafeNormal());
					if (SignedBestSideCm <= 0.0) continue;

					const double HitNormalCos = FVector::DotProduct(ApexNormal, GarmentBTris[OutermostPierceTriIdx].FaceNormal);
					const double HitPlaneDistCm = (-OutermostPierceT) * FMath::Max(HitNormalCos, 0.25);
					const double PenDistCm = FMath::Min(FMath::Sqrt(BestGarmD2), HitPlaneDistCm);
					const double RevClrMm = -PenDistCm * 10.0;
					MinSignedClearanceMm = FMath::Min(MinSignedClearanceMm, RevClrMm);
					if (RevClrMm < -0.50)
					{
						++ApexPokeVerts;
						FOpticsVertexOffender Off;
						Off.VertexIndex = bv;
						Off.IssueType = TEXT("REVERSE_BODY_APEX_POKE");
						Off.RegionName = TEXT("ApexROI");
						Off.LocationCm = BP;
						Off.SeverityMm = static_cast<float>(-RevClrMm);
						Off.SecondaryMetricMm = static_cast<float>(RevClrMm);
						Off.Detail = FString::Printf(
							TEXT("BodyApexV=%d pierced garment triangle interior by %.2fmm (rayT=%.2fmm) World=(%.1f,%.1f,%.1f)"),
							bv, -RevClrMm, OutermostPierceT * 10.0, BP.X, BP.Y, BP.Z);
						PushBoundedOpticsOffender(Report.TopOffenders, MoveTemp(Off), 32);
					}
				}
			}
		}

		FinalizeTopOpticsOffenders(Report.TopOffenders, 16);

		Report.GarmentStateBPrintingGainMm = static_cast<float>(PeakGarmDispMm);
		Report.GarmentStateBNormalTiltGainDeg = PeakGarmNormTiltDeg;
		Report.StateBMinClearanceMm = (MinSignedClearanceMm < DBL_MAX * 0.5) ? static_cast<float>(MinSignedClearanceMm) : 0.0f;
		Report.StateBApexPokeVertexCount = ApexPokeVerts;

		// Continuous fabric-resistance-scaled expected soft printing floor (0 for rigid/molded shells >= 0.85,
		// smooth proportional ramp for sheer/thin/unlined fabrics — zero binary cliffs!)
		const float ClampedRes = FMath::Clamp(Config.ExpectedFabricProtrusionResistance, 0.0f, 1.0f);
		const float EffectiveBodyReliefMm = bHasDualState ? Report.BodyStateBApexReliefGainMm : Report.BodyStaticApexProminenceMm;
		if (Config.MinExpectedGarmentPrintingGainMm >= 0.0f)
		{
			Report.ExpectedMinGarmentPrintingMm = Config.MinExpectedGarmentPrintingGainMm;
		}
		else if (!Config.bExpectRigidShellSuppression && ClampedRes < 0.85f && EffectiveBodyReliefMm >= 1.5f)
		{
			const float SoftPrintAlpha = 1.0f - FMath::SmoothStep(0.15f, 0.85f, ClampedRes);
			Report.ExpectedMinGarmentPrintingMm = FMath::Max(0.25f * SoftPrintAlpha, EffectiveBodyReliefMm * 0.35f * SoftPrintAlpha);
		}

		// Evaluate failure gates
		if (Report.StateBApexPokeVertexCount > 0)
		{
			Report.FailureCodes.AddUnique(TEXT("GARMENT_PROTRUSION_POKE_THROUGH"));
		}
		if (!Config.bExpectRigidShellSuppression && ClampedRes < 0.85f && Config.MinExpectedBareBodyReliefGainMm > 0.0f)
		{
			const bool bBodySuppressed = bHasDualState
				? (Report.BodyStateBApexReliefGainMm < Config.MinExpectedBareBodyReliefGainMm)
				: (Report.BodyStaticApexProminenceMm < Config.MinExpectedBareBodyReliefGainMm);
			if (bBodySuppressed)
			{
				Report.FailureCodes.AddUnique(TEXT("GARMENT_ILLEGAL_BARE_BODY_ANATOMY_SUPPRESSION"));
				FOpticsVertexOffender Off;
				Off.IssueType = TEXT("BARE_BODY_ANATOMY_SUPPRESSED");
				Off.RegionName = TEXT("BodyApexUnderGarment");
				Off.LocationCm = ApexCenter;
				Off.SeverityMm = Config.MinExpectedBareBodyReliefGainMm - EffectiveBodyReliefMm;
				Off.SecondaryMetricMm = EffectiveBodyReliefMm;
				Off.Detail = FString::Printf(
					TEXT("Bare body apex relief %.2fmm < min %.2fmm underneath non-rigid garment (Res=%.2f)"),
					EffectiveBodyReliefMm, Config.MinExpectedBareBodyReliefGainMm, ClampedRes);
				Report.TopOffenders.Add(MoveTemp(Off));
			}
		}
		if (bHasDualState && !Config.bExpectRigidShellSuppression &&
			Report.ExpectedMinGarmentPrintingMm > 0.0f &&
			Report.BodyStateBApexReliefGainMm >= FMath::Max(1.0f, Config.MinExpectedBareBodyReliefGainMm) &&
			Report.GarmentStateBPrintingGainMm < Report.ExpectedMinGarmentPrintingMm &&
			Report.GarmentStateBNormalTiltGainDeg < 2.5f)
		{
			Report.FailureCodes.AddUnique(TEXT("GARMENT_NIPPLE_PRINTING_UNRESPONSIVE"));
		}

		Report.bPassed = (Report.FailureCodes.Num() == 0);
		Report.FailureCode = Report.bPassed ? TEXT("NONE") : Report.FailureCodes[0];

		// Optional 4-panel pure-C++ diagnostic strip PNG
		if (!Config.OptionalDiagnosticStripPngPath.IsEmpty())
		{
			const int32 Res = FMath::Clamp(Config.Resolution, 192, 512);
			const int32 HeaderH = 30, FooterH = 40;
			const int32 W = Res * 4, H = HeaderH + Res + FooterH;
			TArray<FColor> Canvas;
			Canvas.Init(FColor(18, 20, 26, 255), W * H);
			for (int32 y = 0; y < HeaderH; ++y)
				for (int32 x = 0; x < W; ++x)
					Canvas[y * W + x] = FColor(28, 32, 40, 255);

			const double HalfO = RoiRadCm;
			const FVector CamLoc = ApexCenter + ApexNormal * FMath::Max(RoiRadCm * 4.0, 24.0);
			const FRotator CamRot = FRotationMatrix::MakeFromXZ(-ApexNormal, TangentV).Rotator();
			const FRotationMatrix RMat(CamRot);
			const FVector CamFwd = RMat.GetScaledAxis(EAxis::X);
			const FVector CamRight = RMat.GetScaledAxis(EAxis::Y);
			const FVector CamUp = RMat.GetScaledAxis(EAxis::Z);

			TArray<BodyGloveOpticsInternal::FRoiTri> BodyATris, GarmentATris;
			BodyGloveOpticsInternal::GatherRoiTriangles(BodyA, ApexCenter, RoiRadCm, ApexNormal, BodyATris);
			BodyGloveOpticsInternal::GatherRoiTriangles(GarmentA, ApexCenter, RoiRadCm, ApexNormal, GarmentATris);

			BodyGloveOpticsInternal::FMacroRasterLayer LBodyA, LGarmA, LBodyB, LGarmB;
			BodyGloveOpticsInternal::RasterizeMacroLayer(BodyA, BodyATris, CamLoc, CamFwd, CamRight, CamUp, HalfO, ApexCenter, ApexNormal, Res, LBodyA);
			BodyGloveOpticsInternal::RasterizeMacroLayer(GarmentA, GarmentATris, CamLoc, CamFwd, CamRight, CamUp, HalfO, ApexCenter, ApexNormal, Res, LGarmA);
			BodyGloveOpticsInternal::RasterizeMacroLayer(BodyB, BodyBTris, CamLoc, CamFwd, CamRight, CamUp, HalfO, ApexCenter, ApexNormal, Res, LBodyB);
			BodyGloveOpticsInternal::RasterizeMacroLayer(GarmentB, GarmentBTris, CamLoc, CamFwd, CamRight, CamUp, HalfO, ApexCenter, ApexNormal, Res, LGarmB);

			const FVector KeyDir = (-CamFwd * 0.72 + CamRight * 0.35 + CamUp * 0.58).GetSafeNormal();
			auto RenderSheerXRayPanel = [&](int32 PanelIdx, const BodyGloveOpticsInternal::FMacroRasterLayer& LB, const BodyGloveOpticsInternal::FMacroRasterLayer& LG)
			{
				const int32 X0 = PanelIdx * Res;
				for (int32 y = 0; y < Res; ++y)
				{
					for (int32 x = 0; x < Res; ++x)
					{
						const int32 pi = y * Res + x;
						FVector Col(0.08, 0.09, 0.12);
						if (LB.Hit[pi])
						{
							const float NdL = FMath::Clamp(static_cast<float>(FVector::DotProduct(LB.Normal[pi], KeyDir)), 0.12f, 1.0f);
							Col = FVector(0.86f * NdL, 0.64f * NdL, 0.54f * NdL);
						}
						if (LG.Hit[pi])
						{
							const float NdL = FMath::Clamp(static_cast<float>(FVector::DotProduct(LG.Normal[pi], KeyDir)), 0.15f, 1.0f);
							const bool bPoke = (LB.Hit[pi] && LB.DepthCm[pi] + 0.05f < LG.DepthCm[pi]);
							const FVector GCol = bPoke ? FVector(1.0, 0.15, 0.15) : FVector(0.45 * NdL, 0.72 * NdL, 0.96 * NdL);
							Col = FMath::Lerp(Col, GCol, bPoke ? 0.85 : 0.48);
						}
						Canvas[(HeaderH + y) * W + (X0 + x)] = FColor(
							static_cast<uint8>(FMath::Clamp(Col.X * 255.0, 0.0, 255.0)),
							static_cast<uint8>(FMath::Clamp(Col.Y * 255.0, 0.0, 255.0)),
							static_cast<uint8>(FMath::Clamp(Col.Z * 255.0, 0.0, 255.0)), 255);
					}
				}
			};
			auto RenderDeltaHeatPanel = [&](int32 PanelIdx, const BodyGloveOpticsInternal::FMacroRasterLayer& LA, const BodyGloveOpticsInternal::FMacroRasterLayer& LB, float ScaleMm)
			{
				const int32 X0 = PanelIdx * Res;
				const float SafeS = FMath::Max(ScaleMm, 1.5f);
				for (int32 y = 0; y < Res; ++y)
				{
					for (int32 x = 0; x < Res; ++x)
					{
						const int32 pi = y * Res + x;
						if (!LB.Hit[pi]) continue;
						const float DMm = LA.Hit[pi] ? FMath::Max(0.0f, (LB.HeightCm[pi] - LA.HeightCm[pi]) * 10.0f) : 0.0f;
						const float T = FMath::Clamp(DMm / SafeS, 0.0f, 1.0f);
						const FColor Col(
							static_cast<uint8>(FMath::Lerp(28.0f, 255.0f, T)),
							static_cast<uint8>(FMath::Lerp(48.0f, (T < 0.5f ? 220.0f : 90.0f), T)),
							static_cast<uint8>(FMath::Lerp(92.0f, 40.0f, T)), 255);
						Canvas[(HeaderH + y) * W + (X0 + x)] = Col;
					}
				}
			};

			RenderSheerXRayPanel(0, LBodyA, LGarmA);
			RenderSheerXRayPanel(1, LBodyB, LGarmB);
			RenderDeltaHeatPanel(2, LBodyA, LBodyB, 5.0f);
			RenderDeltaHeatPanel(3, LGarmA, LGarmB, 3.0f);

			for (int32 p = 0; p < 4; ++p)
				DrawRectOutline(Canvas, W, H, p * Res, HeaderH, (p + 1) * Res - 1, HeaderH + Res - 1, FColor(58, 66, 82, 255), 1);
			DrawBitmapText(Canvas, W, H, TEXT("1: STATE-A SHEER XRAY"), 8, 8, FColor(235, 240, 248, 255), 1);
			DrawBitmapText(Canvas, W, H, TEXT("2: STATE-B SHEER XRAY"), Res + 8, 8, FColor(235, 240, 248, 255), 1);
			DrawBitmapText(Canvas, W, H, TEXT("3: BODY B-A RELIEF"), Res * 2 + 8, 8, FColor(255, 210, 120, 255), 1);
			DrawBitmapText(Canvas, W, H, TEXT("4: CLOTH B-A PRINT"), Res * 3 + 8, 8, FColor(120, 235, 255, 255), 1);
			const FString Footer = FString::Printf(
				TEXT("PROTRUSION %s (%s) | BODY_GAIN=%.2fMM(STAT=%.2fMM) | CLOTH_PRINT=%.2fMM(EXP>=%.2fMM,NTILT=%.1fDEG) | MIN_CLR=%.2fMM POKE=%d"),
				Report.bPassed ? TEXT("PASS") : TEXT("FAIL"),
				*Report.FailureCode,
				Report.BodyStateBApexReliefGainMm,
				Report.BodyStaticApexProminenceMm,
				Report.GarmentStateBPrintingGainMm,
				Report.ExpectedMinGarmentPrintingMm,
				Report.GarmentStateBNormalTiltGainDeg,
				Report.StateBMinClearanceMm,
				Report.StateBApexPokeVertexCount);
			DrawBitmapText(Canvas, W, H, Footer, 10, HeaderH + Res + 12, Report.bPassed ? FColor(84, 232, 136, 255) : FColor(255, 96, 96, 255), 1);
			const FString FullPath = FPaths::ConvertRelativePathToFull(Config.OptionalDiagnosticStripPngPath);
			IFileManager::Get().MakeDirectory(*FPaths::GetPath(FullPath), true);
			if (SaveColorBufferToPng(FullPath, W, H, Canvas))
			{
				Report.DiagnosticStripPngPath = FullPath;
			}
		}

		Report.SummaryLog = FString::Printf(
			TEXT("[AgentDataOptics — DressedProtrusion] %s (%s) Body=%s Garment=%s Ctrl=%s RHI=%s | BodyGain=%.2fmm(Static=%.2fmm) | ClothPrint=%.2fmm(Exp>=%.2fmm, NormTilt=%.1fdeg) | MinClr=%.2fmm PokeV=%d"),
			Report.bPassed ? TEXT("PASS") : TEXT("FAIL"),
			*Report.FailureCode,
			*Report.BodyTargetName,
			*Report.GarmentTargetName,
			*Report.StateBControlName,
			Report.bUsedHardwareRhi ? TEXT("GPU") : TEXT("CPU"),
			Report.BodyStateBApexReliefGainMm,
			Report.BodyStaticApexProminenceMm,
			Report.GarmentStateBPrintingGainMm,
			Report.ExpectedMinGarmentPrintingMm,
			Report.GarmentStateBNormalTiltGainDeg,
			Report.StateBMinClearanceMm,
			Report.StateBApexPokeVertexCount);
		DressedProtrusionInternal::PopulateProtrusionJson(Report);
		return Report;
	}
}

#endif // ADO_WITH_BODY_GLOVE_OPTICS
