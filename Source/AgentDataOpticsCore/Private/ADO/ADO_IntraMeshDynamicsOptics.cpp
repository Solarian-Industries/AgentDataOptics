// Copyright 2026 Solarian Industries LLC. All Rights Reserved.

#include "ADO/ADO_IntraMeshDynamicsOptics.h"

#if ADO_WITH_INTRAMESH_DYNAMICS_OPTICS

#include "ADO/ADO_OpticsShared.h"
#include "ADO/ADO_PngStrip.h"
#include "ADO/ADO_RhiGuards.h"

#include "Animation/AnimInstance.h"
#include "Animation/AnimSequenceBase.h"
#include "Animation/AnimSingleNodeInstance.h"
#include "Animation/MorphTarget.h"
#include "Animation/Skeleton.h"
#include "Components/PrimitiveComponent.h"
#include "Components/SkeletalMeshComponent.h"
#include "Components/SkinnedMeshComponent.h"
#include "Engine/SkeletalMesh.h"
#include "Engine/SkinnedAsset.h"
#include "Engine/Texture.h"
#include "Engine/World.h"
#include "EngineUtils.h"
#include "GameFramework/Actor.h"
#include "GameFramework/Controller.h"
#include "GameFramework/Pawn.h"
#include "GameFramework/PlayerController.h"
#include "HAL/FileManager.h"
#include "Materials/MaterialInterface.h"
#include "Misc/PackageName.h"
#include "Misc/Paths.h"
#include "Misc/ScopeExit.h"
#include "PhysicsEngine/PhysicsAsset.h"
#include "PreviewScene.h"
#include "ReferenceSkeleton.h"
#include "Rendering/SkeletalMeshLODRenderData.h"
#include "Rendering/SkeletalMeshRenderData.h"
#include "Rendering/SkinWeightVertexBuffer.h"
#include "UObject/Package.h"
#if WITH_EDITOR
#include "Editor.h"
#endif

namespace ADO_NS
{
	namespace IntraMeshDynamicsInternal
	{
		static bool IsExplicitAuxChainBoneToken(const FString& BoneName)
		{
			const FString Low = BoneName.ToLower();
			if (Low.StartsWith(TEXT("pp_"))) return false;
			return Low.Contains(TEXT("ribbon")) ||
				Low.Contains(TEXT("sash")) ||
				Low.Contains(TEXT("tassel")) ||
				Low.Contains(TEXT("skirt")) ||
				Low.Contains(TEXT("flap")) ||
				Low.Contains(TEXT("cape")) ||
				Low.Contains(TEXT("cloak")) ||
				Low.Contains(TEXT("scarf")) ||
				Low.Contains(TEXT("tail")) ||
				Low.Contains(TEXT("holster")) ||
				Low.Contains(TEXT("scabbard")) ||
				Low.Contains(TEXT("pouch")) ||
				Low.Contains(TEXT("dangle")) ||
				Low.Contains(TEXT("pendant")) ||
				Low.Contains(TEXT("ponytail")) ||
				Low.Contains(TEXT("braid")) ||
				Low.Contains(TEXT("loincloth")) ||
				Low.Contains(TEXT("coattail")) ||
				Low.Contains(TEXT("tabard")) ||
				Low.Contains(TEXT("sleeve_hang"));
		}

		static bool IsCoreHumanoidOrTissueBoneName(const FString& BoneName)
		{
			if (IsExplicitAuxChainBoneToken(BoneName))
			{
				return false;
			}
			const FString Low = BoneName.ToLower();
			if (Low.StartsWith(TEXT("pp_"))) return true;
			static const TCHAR* const CoreTokens[] = {
				TEXT("root"), TEXT("pelvis"), TEXT("hips"), TEXT("spine"), TEXT("chest"),
				TEXT("neck"), TEXT("head"), TEXT("jaw"), TEXT("eye"), TEXT("teeth"), TEXT("tongue"), TEXT("facial"),
				TEXT("clavicle"), TEXT("shoulder"), TEXT("upperarm"), TEXT("lowerarm"), TEXT("forearm"),
				TEXT("hand"), TEXT("thumb"), TEXT("index"), TEXT("middle"), TEXT("ring"), TEXT("pinky"), TEXT("wrist"),
				TEXT("thigh"), TEXT("upleg"), TEXT("calf"), TEXT("leg"), TEXT("shin"), TEXT("knee"),
				TEXT("foot"), TEXT("ankle"), TEXT("ball"), TEXT("toe"),
				TEXT("twist"), TEXT("pec"), TEXT("breast"), TEXT("boob"), TEXT("glute"), TEXT("butt"), TEXT("belly"),
				TEXT("latissimus"), TEXT("scapula"), TEXT("ik_"), TEXT("vb_")
			};
			for (const TCHAR* Tok : CoreTokens)
			{
				if (Low.Contains(Tok))
				{
					return true;
				}
			}
			return false;
		}

		static bool IsSoftTissueDynamicBoneName(const FString& BoneName)
		{
			const FString Low = BoneName.ToLower();
			return Low.StartsWith(TEXT("pp_")) ||
				Low.Contains(TEXT("breast")) ||
				Low.Contains(TEXT("pec_")) ||
				Low.Contains(TEXT("_pec")) ||
				Low.Contains(TEXT("glute")) ||
				Low.Contains(TEXT("butt")) ||
				Low.Contains(TEXT("jiggle")) ||
				Low.Contains(TEXT("sbp")) ||
				Low.Contains(TEXT("softbody"));
		}

		struct FCoreHullTri
		{
			int32 I0 = 0;
			int32 I1 = 0;
			int32 I2 = 0;
			FVector OutwardNormal = FVector::UpVector;
			FBox Bounds = FBox(ForceInit);
		};

		struct FCoreHullSpatialIndex
		{
			double CellSizeCm = 5.0;
			TArray<FCoreHullTri> Tris;
			TMap<FInt64Vector, TArray<int32>> Grid;

			FInt64Vector ToCell(const FVector& P) const
			{
				return FInt64Vector(
					FMath::FloorToInt64(P.X / CellSizeCm),
					FMath::FloorToInt64(P.Y / CellSizeCm),
					FMath::FloorToInt64(P.Z / CellSizeCm));
			}

			void Build(const TArray<FVector>& Positions, const TArray<FVector>& Normals, const TArray<uint32>& Indices, const TBitArray<>& IsCoreVert)
			{
				Tris.Reset();
				Grid.Reset();
				const int32 NumV = Positions.Num();
				const int32 NumT = Indices.Num() / 3;
				for (int32 t = 0; t < NumT; ++t)
				{
					const uint32 U0 = Indices[t * 3 + 0];
					const uint32 U1 = Indices[t * 3 + 1];
					const uint32 U2 = Indices[t * 3 + 2];
					if (U0 >= static_cast<uint32>(NumV) || U1 >= static_cast<uint32>(NumV) || U2 >= static_cast<uint32>(NumV)) continue;
					if (!IsCoreVert[U0] || !IsCoreVert[U1] || !IsCoreVert[U2]) continue;

					const FVector& P0 = Positions[U0];
					const FVector& P1 = Positions[U1];
					const FVector& P2 = Positions[U2];
					if (!FMath::IsFinite(P0.X) || !FMath::IsFinite(P0.Y) || !FMath::IsFinite(P0.Z) || P0.GetAbsMax() > 1.0e7 ||
						!FMath::IsFinite(P1.X) || !FMath::IsFinite(P1.Y) || !FMath::IsFinite(P1.Z) || P1.GetAbsMax() > 1.0e7 ||
						!FMath::IsFinite(P2.X) || !FMath::IsFinite(P2.Y) || !FMath::IsFinite(P2.Z) || P2.GetAbsMax() > 1.0e7)
					{
						continue;
					}
					FVector Cross = FVector::CrossProduct(P2 - P0, P1 - P0);
					const double Len = Cross.Size();
					if (Len <= 1.0e-7) continue;
					FVector FN = Cross / Len;
					if (Normals.Num() >= NumV)
					{
						const FVector AvgVN = Normals[U0] + Normals[U1] + Normals[U2];
						if (!AvgVN.IsNearlyZero() && FVector::DotProduct(FN, AvgVN) < 0.0)
						{
							FN = -FN;
						}
					}

					FCoreHullTri CT;
					CT.I0 = static_cast<int32>(U0);
					CT.I1 = static_cast<int32>(U1);
					CT.I2 = static_cast<int32>(U2);
					CT.OutwardNormal = FN;
					CT.Bounds += P0;
					CT.Bounds += P1;
					CT.Bounds += P2;

					const FInt64Vector CMin = ToCell(CT.Bounds.Min);
					const FInt64Vector CMax = ToCell(CT.Bounds.Max);
					// Guard against exploded skinning/cloth triangles spanning millions of spatial-hash cells
					if ((CMax.X - CMin.X) > 32 || (CMax.Y - CMin.Y) > 32 || (CMax.Z - CMin.Z) > 32)
					{
						continue;
					}
					const int32 TIdx = Tris.Add(CT);
					for (int64 cz = CMin.Z; cz <= CMax.Z; ++cz)
					{
						for (int64 cy = CMin.Y; cy <= CMax.Y; ++cy)
						{
							for (int64 cx = CMin.X; cx <= CMax.X; ++cx)
							{
								Grid.FindOrAdd(FInt64Vector(cx, cy, cz)).Add(TIdx);
							}
						}
					}
				}
			}

			// Returns positive inward penetration depth (mm) when QueryPt lies strictly inside the Core Body Hull, else 0.
			float QueryInwardPenetrationMm(const TArray<FVector>& Positions, const FVector& QueryPt, double MaxDepthCm = 9.0) const
			{
				if (Tris.Num() == 0 || !FMath::IsFinite(QueryPt.X) || !FMath::IsFinite(QueryPt.Y) || !FMath::IsFinite(QueryPt.Z) || QueryPt.GetAbsMax() > 1.0e7)
				{
					return 0.0f;
				}
				const FInt64Vector Base = ToCell(QueryPt);
				const int32 CellRad = FMath::Clamp(FMath::CeilToInt(MaxDepthCm / CellSizeCm), 1, 3);

				double BestD2 = MaxDepthCm * MaxDepthCm;
				FVector BestCP = FVector::ZeroVector;
				int32 BestTri = INDEX_NONE;
				TArray<int32, TInlineAllocator<32>> CandidateTris;

				for (int32 dz = -CellRad; dz <= CellRad; ++dz)
				{
					for (int32 dy = -CellRad; dy <= CellRad; ++dy)
					{
						for (int32 dx = -CellRad; dx <= CellRad; ++dx)
						{
							if (const TArray<int32>* Bucket = Grid.Find(FInt64Vector(Base.X + dx, Base.Y + dy, Base.Z + dz)))
							{
								for (int32 TIdx : *Bucket)
								{
									CandidateTris.AddUnique(TIdx);
								}
							}
						}
					}
				}

				for (int32 TIdx : CandidateTris)
				{
					const FCoreHullTri& T = Tris[TIdx];
					const FVector CP = ClosestPointOnTriangle3D(QueryPt, Positions[T.I0], Positions[T.I1], Positions[T.I2]);
					const double D2 = FVector::DistSquared(QueryPt, CP);
					if (D2 < BestD2)
					{
						BestD2 = D2;
						BestCP = CP;
						BestTri = TIdx;
					}
				}
				if (BestTri == INDEX_NONE || BestD2 <= 1.0e-10)
				{
					return 0.0f;
				}

				// Pseudo-normal consistency check across all core triangles sharing BestCP (within 0.20 cm)
				// so grazing outside a sharp convex edge/crest never false-registers as interior penetration!
				FVector AvgOutwardNormal = FVector::ZeroVector;
				for (int32 TIdx : CandidateTris)
				{
					const FCoreHullTri& T = Tris[TIdx];
					const FVector CP = ClosestPointOnTriangle3D(BestCP, Positions[T.I0], Positions[T.I1], Positions[T.I2]);
					if (FVector::DistSquared(CP, BestCP) <= 0.20 * 0.20)
					{
						AvgOutwardNormal += T.OutwardNormal;
					}
				}
				AvgOutwardNormal = AvgOutwardNormal.GetSafeNormal();
				if (AvgOutwardNormal.IsNearlyZero())
				{
					AvgOutwardNormal = Tris[BestTri].OutwardNormal;
				}

				const FVector InwardVec = BestCP - QueryPt;
				const FVector OutRayDir = InwardVec.GetSafeNormal();
				const double InwardCos = FVector::DotProduct(OutRayDir, AvgOutwardNormal);
				if (InwardCos <= 0.25)
				{
					return 0.0f;
				}

				// 1D signed solid-winding confirmation along QueryPt -> BestCP so vertices sitting outside
				// behind a thin opposing fold or inside a narrow cleavage/axilla crevice never false-flag!
				const bool bConfirmedInterior = ConfirmInteriorPointBySignedRayWinding(
					QueryPt,
					OutRayDir,
					MaxDepthCm + 1.0,
					CandidateTris,
					[this, &Positions](int32 TIdx, FVector& OutP0, FVector& OutP1, FVector& OutP2, FVector& OutN) -> bool
					{
						const FCoreHullTri& T = Tris[TIdx];
						OutP0 = Positions[T.I0];
						OutP1 = Positions[T.I1];
						OutP2 = Positions[T.I2];
						OutN = T.OutwardNormal;
						return !OutN.IsNearlyZero();
					});
				if (!bConfirmedInterior)
				{
					return 0.0f;
				}
				return static_cast<float>(FMath::Sqrt(BestD2) * 10.0);
			}
		};

		static bool ComposeIntraMeshDiagnosticStripPng(
			const FString& OutputPath,
			int32 PanelRes,
			const TArray<FVector>& RestOrLivePos,
			const TArray<uint32>& Indices,
			const TBitArray<>& IsCoreVert,
			const TBitArray<>& IsAuxVert,
			const TBitArray<>& IsClothVert,
			const TBitArray<>& IsPenetratingVert,
			const TArray<float>& ApexTrajectoryMm,
			const FVector& LeftAxis,
			const FVector& FwdAxis,
			const FVector& UpAxis,
			const FIntraMeshDynamicsReport& Report)
		{
			const int32 HeaderH = 34;
			const int32 FooterH = 38;
			const int32 CanvasW = PanelRes * 4;
			const int32 CanvasH = HeaderH + PanelRes + FooterH;
			TArray<FColor> Canvas;
			Canvas.Init(FColor(18, 20, 26, 255), CanvasW * CanvasH);

			for (int32 y = 0; y < HeaderH; ++y)
			{
				for (int32 x = 0; x < CanvasW; ++x)
				{
					Canvas[y * CanvasW + x] = FColor(28, 31, 38, 255);
				}
			}
			const int32 HdrScale = (PanelRes >= 350) ? 2 : 1;
			const int32 HdrY = (HdrScale == 2) ? 10 : 13;
			DrawBitmapText(Canvas, CanvasW, CanvasH, TEXT("1: FRONT PARTITION & STABS"), 10, HdrY, FColor(220, 228, 240, 255), HdrScale);
			DrawBitmapText(Canvas, CanvasW, CanvasH, TEXT("2: SIDE PARTITION & STABS"), PanelRes + 10, HdrY, FColor(220, 228, 240, 255), HdrScale);
			DrawBitmapText(Canvas, CanvasW, CanvasH, TEXT("3: 120HZ TISSUE WAVEFORM"), PanelRes * 2 + 10, HdrY, FColor(255, 215, 130, 255), HdrScale);
			DrawBitmapText(Canvas, CanvasW, CanvasH, TEXT("4: INTRAMESH & DYNAMICS LOG"), PanelRes * 3 + 10, HdrY, FColor(160, 235, 205, 255), HdrScale);

			// Panels 1 & 2: Orthographic Partition Wire/Point Projection (Slate=Core, Gold=AuxChain, Cyan=Cloth, Crimson=Penetrating!)
			if (RestOrLivePos.Num() >= 3)
			{
				double MinL = 1e18, MaxL = -1e18, MinF = 1e18, MaxF = -1e18, MinU = 1e18, MaxU = -1e18;
				int32 ValidPts = 0;
				for (const FVector& P : RestOrLivePos)
				{
					if (!FMath::IsFinite(P.X) || !FMath::IsFinite(P.Y) || !FMath::IsFinite(P.Z) || P.GetAbsMax() > 1.0e7) continue;
					const double L = FVector::DotProduct(P, LeftAxis);
					const double F = FVector::DotProduct(P, FwdAxis);
					const double U = FVector::DotProduct(P, UpAxis);
					MinL = FMath::Min(MinL, L); MaxL = FMath::Max(MaxL, L);
					MinF = FMath::Min(MinF, F); MaxF = FMath::Max(MaxF, F);
					MinU = FMath::Min(MinU, U); MaxU = FMath::Max(MaxU, U);
					++ValidPts;
				}
				const double MidL = (ValidPts > 0) ? 0.5 * (MinL + MaxL) : 0.0;
				const double MidF = (ValidPts > 0) ? 0.5 * (MinF + MaxF) : 0.0;
				const double MidU = (ValidPts > 0) ? 0.5 * (MinU + MaxU) : 0.0;
				const double Span = (ValidPts > 0) ? FMath::Max3(MaxL - MinL, MaxF - MinF, MaxU - MinU) * 1.12 : 100.0;
				const double SafeSpan = FMath::Max(Span, 20.0);

				auto RenderPartitionView = [&](int32 PanelOffsetX, int32 HorizAxisIdx)
				{
					auto MapPt = [&](const FVector& P) -> FIntPoint
					{
						const double H = ((HorizAxisIdx == 0)
							? (FVector::DotProduct(P, LeftAxis) - MidL)
							: (FVector::DotProduct(P, FwdAxis) - MidF)) / SafeSpan;
						const double V = (FVector::DotProduct(P, UpAxis) - MidU) / SafeSpan;
						const int32 PX = PanelOffsetX + FMath::Clamp(FMath::RoundToInt((0.5 + H) * PanelRes), 4, PanelRes - 5);
						const int32 PY = HeaderH + FMath::Clamp(FMath::RoundToInt((0.5 - V) * PanelRes), 4, PanelRes - 5);
						return FIntPoint(PX, PY);
					};

					const int32 NumT = Indices.Num() / 3;
					const int32 Step = FMath::Max(1, NumT / 4500);
					for (int32 t = 0; t < NumT; t += Step)
					{
						const uint32 U0 = Indices[t * 3 + 0];
						const uint32 U1 = Indices[t * 3 + 1];
						const uint32 U2 = Indices[t * 3 + 2];
						if (U0 >= static_cast<uint32>(RestOrLivePos.Num()) ||
							U1 >= static_cast<uint32>(RestOrLivePos.Num()) ||
							U2 >= static_cast<uint32>(RestOrLivePos.Num())) continue;

						FColor Col(64, 74, 92, 255);
						if (IsClothVert[U0] || IsClothVert[U1] || IsClothVert[U2]) Col = FColor(70, 195, 230, 255);
						else if (IsAuxVert[U0] || IsAuxVert[U1] || IsAuxVert[U2]) Col = FColor(235, 185, 70, 255);
						else if (!IsCoreVert[U0]) Col = FColor(115, 125, 145, 255);

						const FIntPoint A = MapPt(RestOrLivePos[U0]);
						const FIntPoint B = MapPt(RestOrLivePos[U1]);
						const FIntPoint C = MapPt(RestOrLivePos[U2]);
						DrawLineSegment(Canvas, CanvasW, CanvasH, A.X, A.Y, B.X, B.Y, Col, 1);
						DrawLineSegment(Canvas, CanvasW, CanvasH, B.X, B.Y, C.X, C.Y, Col, 1);
					}

					// Stamp bright crimson 3x3 markers on penetrating vertices on top
					for (int32 v = 0; v < RestOrLivePos.Num(); ++v)
					{
						if (!IsPenetratingVert.IsValidIndex(v) || !IsPenetratingVert[v]) continue;
						const FIntPoint Pt = MapPt(RestOrLivePos[v]);
						for (int32 dy = -2; dy <= 2; ++dy)
						{
							for (int32 dx = -2; dx <= 2; ++dx)
							{
								const int32 X = FMath::Clamp(Pt.X + dx, PanelOffsetX, PanelOffsetX + PanelRes - 1);
								const int32 Y = FMath::Clamp(Pt.Y + dy, HeaderH, HeaderH + PanelRes - 1);
								Canvas[Y * CanvasW + X] = FColor(255, 55, 70, 255);
							}
						}
					}
				};
				RenderPartitionView(0, 0);
				RenderPartitionView(PanelRes, 1);
			}

			// Panel 3: 120 Hz Soft-Tissue Oscillation Waveform
			const int32 P3X = PanelRes * 2;
			const int32 PlotLeft = P3X + 18;
			const int32 PlotRight = P3X + PanelRes - 16;
			const int32 PlotTop = HeaderH + 28;
			const int32 PlotBot = HeaderH + PanelRes - 24;
			DrawRectOutline(Canvas, CanvasW, CanvasH, PlotLeft, PlotTop, PlotRight, PlotBot, FColor(65, 74, 92, 255), 1);
			const int32 ZeroY = (PlotTop + PlotBot) / 2;
			DrawLineSegment(Canvas, CanvasW, CanvasH, PlotLeft, ZeroY, PlotRight, ZeroY, FColor(50, 58, 72, 255), 1);

			if (ApexTrajectoryMm.Num() >= 2)
			{
				float MaxAbs = 2.0f;
				for (float V : ApexTrajectoryMm) MaxAbs = FMath::Max(MaxAbs, FMath::Abs(V) * 1.15f);
				int32 PrevX = -1, PrevY = -1;
				for (int32 i = 0; i < ApexTrajectoryMm.Num(); ++i)
				{
					const float T = static_cast<float>(i) / static_cast<float>(ApexTrajectoryMm.Num() - 1);
					const int32 CurX = PlotLeft + FMath::RoundToInt(T * static_cast<float>(PlotRight - PlotLeft));
					const float NormY = FMath::Clamp(ApexTrajectoryMm[i] / MaxAbs, -1.0f, 1.0f);
					const int32 CurY = ZeroY - FMath::RoundToInt(NormY * static_cast<float>((PlotBot - PlotTop) / 2 - 4));
					if (PrevX >= 0)
					{
						DrawLineSegment(Canvas, CanvasW, CanvasH, PrevX, PrevY, CurX, CurY, FColor(255, 200, 95, 255), 2);
					}
					PrevX = CurX; PrevY = CurY;
				}
				DrawBitmapText(Canvas, CanvasW, CanvasH,
					FString::Printf(TEXT("PEAK=%.1fmm  CYCLES=%d  ZETA=%.2f"),
						Report.PeakParentLocalExcursionMm, Report.PostImpulseRingCycles, Report.EstimatedDampingRatioZeta),
					PlotLeft + 4, HeaderH + 10, FColor(225, 232, 245, 255), 1);
			}
			else
			{
				DrawBitmapText(Canvas, CanvasW, CanvasH, TEXT("(STATIC SNAPSHOT - NO 120HZ SWEEP)"), PlotLeft + 10, ZeroY - 6, FColor(150, 160, 180, 255), 1);
			}

			// Panel 4: Telemetry Summary
			const int32 P4X = PanelRes * 3 + 12;
			int32 Y4 = HeaderH + 14;
			DrawBitmapText(Canvas, CanvasW, CanvasH,
				FString::Printf(TEXT("STATUS: %s"), Report.bPassed ? TEXT("PASS") : *Report.FailureCode),
				P4X, Y4, Report.bPassed ? FColor(95, 235, 145, 255) : FColor(255, 95, 95, 255), 1);
			Y4 += 16;
			DrawBitmapText(Canvas, CanvasW, CanvasH,
				FString::Printf(TEXT("CORE VERTS: %d  AUX VERTS: %d"), Report.CoreBodyVertexCount, Report.AuxiliaryChainVertexCount),
				P4X, Y4, FColor(215, 225, 240, 255), 1);
			Y4 += 14;
			DrawBitmapText(Canvas, CanvasW, CanvasH,
				FString::Printf(TEXT("CLOTH SECS: %d  DBL-WALL PAIRS: %d"), Report.EmbeddedClothSectionCount, Report.PairedDoubleWallVertexCount),
				P4X, Y4, FColor(215, 225, 240, 255), 1);
			Y4 += 18;
			DrawBitmapText(Canvas, CanvasW, CanvasH,
				FString::Printf(TEXT("AUX STAB: %d verts / %.1f mm (%s)"),
					Report.AuxChainPenetratingVertexCount, Report.MaxAuxChainPenetrationMm,
					Report.WorstAuxChainBoneName.IsEmpty() ? TEXT("ok") : *Report.WorstAuxChainBoneName.Left(22)),
				P4X, Y4, (Report.AuxChainPenetratingVertexCount > 0) ? FColor(255, 110, 110, 255) : FColor(145, 230, 175, 255), 1);
			Y4 += 14;
			DrawBitmapText(Canvas, CanvasW, CanvasH,
				FString::Printf(TEXT("CLOTH STAB: %d verts / %.1f mm"),
					Report.EmbeddedClothPenetratingVertexCount, Report.MaxEmbeddedClothPenetrationMm),
				P4X, Y4, (Report.EmbeddedClothPenetratingVertexCount > 0) ? FColor(255, 110, 110, 255) : FColor(145, 230, 175, 255), 1);
			Y4 += 14;
			DrawBitmapText(Canvas, CanvasW, CanvasH,
				FString::Printf(TEXT("LINING BLEED: %d verts / %.1f mm"),
					Report.DoubleWallBleedVertexCount, Report.MaxDoubleWallBleedMm),
				P4X, Y4, (Report.DoubleWallBleedVertexCount > 0) ? FColor(255, 110, 110, 255) : FColor(145, 230, 175, 255), 1);
			Y4 += 18;
			DrawBitmapText(Canvas, CanvasW, CanvasH,
				FString::Printf(TEXT("EXCURSION/RELIEF: %.2f (%.1f / %.1f mm)"),
					Report.ExcursionToRestReliefRatio, Report.PeakParentLocalExcursionMm, Report.MeasuredAnatomicalRestReliefMm),
				P4X, Y4, FColor(220, 228, 240, 255), 1);
			Y4 += 14;
			DrawBitmapText(Canvas, CanvasW, CanvasH,
				FString::Printf(TEXT("BLISTER SHEAR: %.1f deg  COHESION: %.2f"),
					Report.MaxPeripheralBlisterShearDeg, Report.CoreToPeripheryCohesionRatio),
				P4X, Y4, FColor(255, 215, 130, 255), 1);
			Y4 += 14;
			DrawBitmapText(Canvas, CanvasW, CanvasH,
				FString::Printf(TEXT("FLUSH FLAP: %.1f mm  HEAVE: %.2fHz/%.1fmm"),
					Report.MaxFlushGarmentPanelFlapMm, Report.IdleRespiratoryFrequencyHz, Report.IdleHeaveAmplitudeMm),
				P4X, Y4, FColor(180, 220, 250, 255), 1);

			for (int32 p = 1; p < 4; ++p)
			{
				DrawLineSegment(Canvas, CanvasW, CanvasH, PanelRes * p, 0, PanelRes * p, HeaderH + PanelRes, FColor(55, 62, 75, 255), 2);
			}

			const FString Footer = FString::Printf(
				TEXT("ADO INTRAMESH & TISSUE | %s | AuxStab=%.1fmm ClothStab=%.1fmm Bleed=%.1fmm Excur/Rel=%.2f Zeta=%.2f Shear=%.1fdeg | %s"),
				*Report.TargetName,
				Report.MaxAuxChainPenetrationMm,
				Report.MaxEmbeddedClothPenetrationMm,
				Report.MaxDoubleWallBleedMm,
				Report.ExcursionToRestReliefRatio,
				Report.EstimatedDampingRatioZeta,
				Report.MaxPeripheralBlisterShearDeg,
				Report.bPassed ? TEXT("PASS") : *Report.FailureCode);
			const int32 FooterScale = (Footer.Len() * 12 + 28 <= CanvasW) ? 2 : 1;
			DrawBitmapText(Canvas, CanvasW, CanvasH, Footer, 12, HeaderH + PanelRes + 11,
				Report.bPassed ? FColor(135, 240, 170, 255) : FColor(255, 125, 125, 255), FooterScale);

			return SaveColorBufferToPng(OutputPath, CanvasW, CanvasH, Canvas);
		}
	}

	FIntraMeshDynamicsReport AuditIntraMeshCollisionAndTissueDynamicsOptics(
		UObject* TargetMeshOrComponent,
		UAnimSequenceBase* OptionalAnimationAsset,
		const FIntraMeshDynamicsConfig& Config)
	{
		using namespace IntraMeshDynamicsInternal;

		FIntraMeshDynamicsReport Report;
		if (!IsValid(TargetMeshOrComponent) ||
			TargetMeshOrComponent->HasAnyFlags(RF_ClassDefaultObject | RF_ArchetypeObject))
		{
			Report.FailureCode = TEXT("INTRAMESH_INVALID_TARGET");
			Report.FailureCodes.Add(Report.FailureCode);
			Report.SummaryLog = TEXT("[ADO IntraMeshDynamics] Invalid or null TargetMeshOrComponent.");
			return Report;
		}

		Report.TargetName = TargetMeshOrComponent->GetName();

		TUniquePtr<FPreviewScene> TempPreviewScene;
		USkinnedMeshComponent* SkinnedComp = nullptr;
		USkinnedAsset* SkelMesh = nullptr;

		if (AActor* Act = Cast<AActor>(TargetMeshOrComponent))
		{
			TArray<UPrimitiveComponent*> Prims;
			CollectActorHierarchyPrimitiveComponents(Act, Prims, true);
			int32 BestScore = INT_MIN;
			for (UPrimitiveComponent* P : Prims)
			{
				if (USkinnedMeshComponent* Sk = Cast<USkinnedMeshComponent>(P); IsValid(Sk))
				{
					if (USkinnedAsset* M = Sk->GetSkinnedAsset())
					{
						const FString Low = Sk->GetName().ToLower();
						const bool bIsHeadOrHair = Low.Contains(TEXT("face")) || Low.Contains(TEXT("head")) || Low.Contains(TEXT("hair")) || Low.Contains(TEXT("beard"));
						const int32 Score = (Sk->IsVisible() ? 10000 : 0) +
							(!bIsHeadOrHair ? 5000 : 0) +
							(!Sk->LeaderPoseComponent.IsValid() ? 2000 : 0) +
							(ClassifyComponentLayerRank(Sk) == 0 ? 1000 : 0) +
							FMath::Min(M->GetRefSkeleton().GetNum(), 900);
						if (Score > BestScore)
						{
							BestScore = Score;
							SkinnedComp = Sk;
							SkelMesh = M;
						}
					}
				}
			}
		}
		else if (USkinnedMeshComponent* Sk = Cast<USkinnedMeshComponent>(TargetMeshOrComponent))
		{
			SkinnedComp = Sk;
			SkelMesh = Sk->GetSkinnedAsset();
		}
		else if (USkeletalMesh* RawMesh = Cast<USkeletalMesh>(TargetMeshOrComponent))
		{
			SkelMesh = RawMesh;
			TempPreviewScene = MakeUnique<FPreviewScene>(FPreviewScene::ConstructionValues().SetCreateDefaultLighting(false));
			USkeletalMeshComponent* TempComp = NewObject<USkeletalMeshComponent>(GetTransientPackage(), NAME_None, RF_Transient);
			TempComp->SetSkeletalMesh(RawMesh);
			TempPreviewScene->AddComponent(TempComp, FTransform::Identity);
			TempComp->RefreshBoneTransforms(nullptr);
			SkinnedComp = TempComp;
		}
		else if (USkinnedAsset* RawSkinned = Cast<USkinnedAsset>(TargetMeshOrComponent))
		{
			TempPreviewScene = MakeUnique<FPreviewScene>(FPreviewScene::ConstructionValues().SetCreateDefaultLighting(false));
			if (USkinnedMeshComponent* TempDF = SpawnTransientChaosClothComponent(RawSkinned, *TempPreviewScene))
			{
				SkinnedComp = TempDF;
				SkelMesh = RawSkinned;
			}
		}

		if (!SkinnedComp || !SkelMesh)
		{
			Report.FailureCode = TEXT("INTRAMESH_INVALID_TARGET");
			Report.FailureCodes.Add(Report.FailureCode);
			Report.SummaryLog = FString::Printf(TEXT("[ADO IntraMeshDynamics] Could not resolve USkinnedMeshComponent/USkinnedAsset on '%s'."), *Report.TargetName);
			return Report;
		}

		const FSkeletalMeshRenderData* RD = SkelMesh->GetResourceForRendering();
		if (!RD || RD->LODRenderData.Num() == 0)
		{
			Report.FailureCode = TEXT("INTRAMESH_UNREADABLE_MESH");
			Report.FailureCodes.Add(Report.FailureCode);
			Report.SummaryLog = TEXT("[ADO IntraMeshDynamics] SkeletalMesh has no LODRenderData.");
			return Report;
		}

		const int32 EvalLod = FMath::Clamp(Config.ActiveLOD, 0, RD->LODRenderData.Num() - 1);
		Report.EvaluatedLod = EvalLod;
		const FSkeletalMeshLODRenderData& LODRD = RD->LODRenderData[EvalLod];
		const int32 NumRenderVerts = static_cast<int32>(LODRD.StaticVertexBuffers.PositionVertexBuffer.GetNumVertices());
		if (NumRenderVerts < 4 || !IsMultiSizeIndexContainerCPUAccessible(LODRD.MultiSizeIndexContainer))
		{
			Report.FailureCode = TEXT("INTRAMESH_UNREADABLE_MESH");
			Report.FailureCodes.Add(Report.FailureCode);
			Report.SummaryLog = TEXT("[ADO IntraMeshDynamics] LOD vertex/index buffers are empty or not CPU-accessible.");
			return Report;
		}

		const int32 PrevForcedLod = SkinnedComp->GetForcedLOD();
		const bool bIsOwnedTemp = TempPreviewScene.IsValid();
		if (SkinnedComp->GetForcedLOD() != EvalLod + 1)
		{
			SkinnedComp->SetForcedLOD(EvalLod + 1);
		}
		TWeakObjectPtr<USkinnedMeshComponent> WeakSkinned(SkinnedComp);
		ON_SCOPE_EXIT
		{
			if (!bIsOwnedTemp)
			{
				if (USkinnedMeshComponent* Sk = WeakSkinned.Get(); IsValid(Sk) && Sk->GetForcedLOD() != PrevForcedLod)
				{
					Sk->SetForcedLOD(PrevForcedLod);
				}
			}
		};

		// 1. Classify Skeleton Bones: Core Body vs Auxiliary Dangling Chains vs Soft-Tissue Dynamic Bones
		const FReferenceSkeleton& RefSkel = SkelMesh->GetRefSkeleton();
		const int32 NumBones = RefSkel.GetNum();
		TBitArray<> IsAuxBone(false, NumBones);
		TBitArray<> IsSoftTissueBone(false, NumBones);
		TArray<int32> SoftTissueParentBone;
		SoftTissueParentBone.Init(INDEX_NONE, NumBones);

		for (int32 b = 0; b < NumBones; ++b)
		{
			const FString BName = RefSkel.GetBoneName(b).ToString();
			if (IsSoftTissueDynamicBoneName(BName))
			{
				IsSoftTissueBone[b] = true;
				int32 P = RefSkel.GetParentIndex(b);
				int32 Hop = 0;
				while (P >= 0 && P < NumBones && Hop++ < NumBones && IsSoftTissueDynamicBoneName(RefSkel.GetBoneName(P).ToString()))
				{
					P = RefSkel.GetParentIndex(P);
				}
				SoftTissueParentBone[b] = (P >= 0 && P < NumBones) ? P : 0;
			}
		}

		// Identify non-core auxiliary dangling bone chains (either explicit accessory tokens or >=2-bone non-core chains branching off core)
		for (int32 b = 1; b < NumBones; ++b)
		{
			const FString BName = RefSkel.GetBoneName(b).ToString();
			const int32 PIdx = RefSkel.GetParentIndex(b);
			if (PIdx >= 0 && PIdx < NumBones && IsAuxBone[PIdx])
			{
				IsAuxBone[b] = true;
				continue;
			}
			if (IsExplicitAuxChainBoneToken(BName))
			{
				IsAuxBone[b] = true;
				Report.DetectedAuxiliaryRootBones.AddUnique(BName);
				continue;
			}
			if (!IsCoreHumanoidOrTissueBoneName(BName))
			{
				// Check if this non-core bone has at least one non-core child (forming an articulated dangling chain >= 2 bones)
				bool bHasNonCoreChild = false;
				for (int32 c = b + 1; c < NumBones; ++c)
				{
					if (RefSkel.GetParentIndex(c) == b && !IsCoreHumanoidOrTissueBoneName(RefSkel.GetBoneName(c).ToString()))
					{
						bHasNonCoreChild = true;
						break;
					}
				}
				if (bHasNonCoreChild)
				{
					IsAuxBone[b] = true;
					Report.DetectedAuxiliaryRootBones.AddUnique(BName);
				}
			}
		}
		for (int32 b = 0; b < NumBones; ++b)
		{
			if (IsAuxBone[b]) Report.AuxiliaryChainBoneCount++;
		}

		// 2. Partition Render Vertices into CoreBody, AuxiliaryChain, EmbeddedCloth, and SoftTissue
		TBitArray<> IsClothVert(false, NumRenderVerts);
		TBitArray<> IsAuxVert(false, NumRenderVerts);
		TBitArray<> IsCoreVert(false, NumRenderVerts);
		TArray<int32> DominantAuxBone;
		DominantAuxBone.Init(INDEX_NONE, NumRenderVerts);

		struct FSoftTissueVertInfo
		{
			int32 VertIdx = 0;
			int32 ParentBoneIdx = 0;
			float TissueWeight = 0.0f;
		};
		TArray<FSoftTissueVertInfo> TissueVerts;

		struct FVertTopBoneInfluences
		{
			int32 BoneIdx[4] = { INDEX_NONE, INDEX_NONE, INDEX_NONE, INDEX_NONE };
			float Weight[4] = { 0.0f, 0.0f, 0.0f, 0.0f };
		};
		TArray<FVertTopBoneInfluences> VertTopBones;
		VertTopBones.SetNum(NumRenderVerts);

		TBitArray<> ValidSectionVert(false, NumRenderVerts);
		const FSkinWeightVertexBuffer* SWBuf = LODRD.GetSkinWeightVertexBuffer();
		const bool bHasSkinWeights = IsSkinWeightsCPUAccessible(SWBuf, static_cast<uint32>(NumRenderVerts));

		for (const FSkelMeshRenderSection& Sec : LODRD.RenderSections)
		{
			if (Sec.bDisabled) continue;
			const bool bSecCloth = Sec.HasClothingData();
			if (bSecCloth)
			{
				Report.EmbeddedClothSectionCount++;
			}
			const int32 VStart = static_cast<int32>(Sec.BaseVertexIndex);
			const int32 VEnd = FMath::Min(NumRenderVerts, VStart + Sec.GetNumVertices());

			for (int32 v = VStart; v < VEnd; ++v)
			{
				ValidSectionVert[v] = true;
				if (bHasSkinWeights)
				{
					const uint32 MaxInfTop = SWBuf->GetMaxBoneInfluences();
					for (uint32 inf = 0; inf < MaxInfTop; ++inf)
					{
						const uint16 RawW = SWBuf->GetBoneWeight(v, inf);
						if (RawW == 0) continue;
						const uint16 SecBoneIdx = SWBuf->GetBoneIndex(v, inf);
						if (!Sec.BoneMap.IsValidIndex(SecBoneIdx)) continue;
						const int32 MeshBoneIdx = Sec.BoneMap[SecBoneIdx];
						if (MeshBoneIdx < 0 || MeshBoneIdx >= NumBones) continue;
						const float W = static_cast<float>(RawW) / 65535.0f;
						int32 MinSlot = 0;
						for (int32 s = 1; s < 4; ++s)
						{
							if (VertTopBones[v].Weight[s] < VertTopBones[v].Weight[MinSlot]) MinSlot = s;
						}
						if (W > VertTopBones[v].Weight[MinSlot])
						{
							VertTopBones[v].BoneIdx[MinSlot] = MeshBoneIdx;
							VertTopBones[v].Weight[MinSlot] = W;
						}
					}
				}

				if (bSecCloth)
				{
					IsClothVert[v] = true;
					continue;
				}
				if (!bHasSkinWeights)
				{
					IsCoreVert[v] = true;
					continue;
				}

				float AuxW = 0.0f;
				float CoreW = 0.0f;
				float BestSingleAuxW = 0.0f;
				int32 BestAuxB = INDEX_NONE;
				float TissueW = 0.0f;
				int32 BestTissueParentB = 0;
				float BestSingleTissueW = 0.0f;

				const uint32 MaxInf = SWBuf->GetMaxBoneInfluences();
				for (uint32 inf = 0; inf < MaxInf; ++inf)
				{
					const uint16 RawW = SWBuf->GetBoneWeight(v, inf);
					if (RawW == 0) continue;
					const float W = static_cast<float>(RawW) / 65535.0f;
					const uint16 SecBoneIdx = SWBuf->GetBoneIndex(v, inf);
					if (!Sec.BoneMap.IsValidIndex(SecBoneIdx)) continue;
					const int32 MeshBoneIdx = Sec.BoneMap[SecBoneIdx];
					if (MeshBoneIdx < 0 || MeshBoneIdx >= NumBones) continue;

					if (IsAuxBone[MeshBoneIdx])
					{
						AuxW += W;
						if (W > BestSingleAuxW)
						{
							BestSingleAuxW = W;
							BestAuxB = MeshBoneIdx;
						}
					}
					else
					{
						CoreW += W;
					}

					if (IsSoftTissueBone[MeshBoneIdx])
					{
						TissueW += W;
						if (W > BestSingleTissueW)
						{
							BestSingleTissueW = W;
							BestTissueParentB = SoftTissueParentBone[MeshBoneIdx];
						}
					}
				}

				if (AuxW >= 0.55f)
				{
					IsAuxVert[v] = true;
					DominantAuxBone[v] = BestAuxB;
				}
				else if (CoreW >= 0.45f)
				{
					IsCoreVert[v] = true;
				}

				if (TissueW >= 0.18f && BestTissueParentB != INDEX_NONE)
				{
					TissueVerts.Add({ v, BestTissueParentB, TissueW });
				}
			}
		}

		for (int32 v = 0; v < NumRenderVerts; ++v)
		{
			if (IsCoreVert[v]) Report.CoreBodyVertexCount++;
			if (IsAuxVert[v]) Report.AuxiliaryChainVertexCount++;
		}

		// Extract bind/rest-pose positions & normals from LODRD to build seam-attachment exclusions, double-wall pairs, and tissue rest relief
		TArray<FVector> RestPos;
		TArray<FVector> RestNorm;
		RestPos.SetNum(NumRenderVerts);
		RestNorm.SetNum(NumRenderVerts);
		const bool bHasTangents = IsStaticMeshTangentsCPUAccessible(LODRD.StaticVertexBuffers.StaticMeshVertexBuffer, static_cast<uint32>(NumRenderVerts));
		for (int32 v = 0; v < NumRenderVerts; ++v)
		{
			RestPos[v] = FVector(LODRD.StaticVertexBuffers.PositionVertexBuffer.VertexPosition(v));
			RestNorm[v] = bHasTangents
				? FVector(LODRD.StaticVertexBuffers.StaticMeshVertexBuffer.VertexTangentZ(v)).GetSafeNormal()
				: FVector::UpVector;
		}
		TArray<uint32> RawIndices;
		LODRD.MultiSizeIndexContainer.GetIndexBuffer(RawIndices);
		TArray<uint32> RestIndices;
		RestIndices.Reserve(RawIndices.Num());
		for (const FSkelMeshRenderSection& Sec : LODRD.RenderSections)
		{
			if (Sec.bDisabled) continue;
			const int32 IdxStart = static_cast<int32>(Sec.BaseIndex);
			const int32 IdxEnd = FMath::Min<int32>(RawIndices.Num(), IdxStart + static_cast<int32>(Sec.NumTriangles) * 3);
			for (int32 idx = IdxStart; idx + 2 < IdxEnd; idx += 3)
			{
				RestIndices.Add(RawIndices[idx + 0]);
				RestIndices.Add(RawIndices[idx + 1]);
				RestIndices.Add(RawIndices[idx + 2]);
			}
		}

		// Exclude 2-hop attachment border around CoreBody <-> Aux/Cloth seams so stitched waistbands don't false-fire penetration
		TBitArray<> NearAttachmentSeam(false, NumRenderVerts);
		const int32 NumRestTris = RestIndices.Num() / 3;
		for (int32 hop = 0; hop < 2; ++hop)
		{
			TBitArray<> NextMask = NearAttachmentSeam;
			for (int32 t = 0; t < NumRestTris; ++t)
			{
				const uint32 U0 = RestIndices[t * 3 + 0];
				const uint32 U1 = RestIndices[t * 3 + 1];
				const uint32 U2 = RestIndices[t * 3 + 2];
				if (U0 >= static_cast<uint32>(NumRenderVerts) ||
					U1 >= static_cast<uint32>(NumRenderVerts) ||
					U2 >= static_cast<uint32>(NumRenderVerts)) continue;
				const bool bAnyCoreOrMarked = (hop == 0)
					? (IsCoreVert[U0] || IsCoreVert[U1] || IsCoreVert[U2])
					: (NearAttachmentSeam[U0] || NearAttachmentSeam[U1] || NearAttachmentSeam[U2]);
				const bool bAnyNonCore = (!IsCoreVert[U0] || !IsCoreVert[U1] || !IsCoreVert[U2]);
				if (bAnyCoreOrMarked && bAnyNonCore)
				{
					NextMask[U0] = true;
					NextMask[U1] = true;
					NextMask[U2] = true;
				}
			}
			NearAttachmentSeam = MoveTemp(NextMask);
		}

		// Build Paired Double-Wall Shell correspondences in RestPose (inner lining vertex paired against outer shell triangle)
		struct FDoubleWallPair
		{
			int32 InnerVert = 0;
			int32 OuterI0 = 0;
			int32 OuterI1 = 0;
			int32 OuterI2 = 0;
			float RestWallThicknessCm = 0.0f;
		};
		TArray<FDoubleWallPair> DoubleWallPairs;
		{
			// Build 27-neighbor distance-verified welded topological islands (0.05 cm tolerance) so disconnected
			// rigid armor/ball-joint sub-meshes are distinguished from fold-rim-connected double-wall garment shells.
			TArray<int32> WeldedParent;
			WeldedParent.SetNum(NumRenderVerts);
			for (int32 i = 0; i < NumRenderVerts; ++i) WeldedParent[i] = i;
			auto FindIsland = [&](int32 X) -> int32
			{
				int32 Root = X;
				while (WeldedParent[Root] != Root) Root = WeldedParent[Root];
				while (WeldedParent[X] != Root)
				{
					const int32 Next = WeldedParent[X];
					WeldedParent[X] = Root;
					X = Next;
				}
				return Root;
			};
			auto UnionIsland = [&](int32 A, int32 B)
			{
				const int32 RA = FindIsland(A);
				const int32 RB = FindIsland(B);
				if (RA != RB) WeldedParent[RB] = RA;
			};
			TArray<int32> CanonVert;
			CanonVert.SetNum(NumRenderVerts);
			{
				constexpr double WeldTolCm = 0.05;
				constexpr double WeldTolSq = WeldTolCm * WeldTolCm;
				constexpr double WeldCellCm = 0.20;
				TMap<FInt64Vector, TArray<int32>> WeldGrid;
				for (int32 v = 0; v < NumRenderVerts; ++v)
				{
					CanonVert[v] = v;
					const FInt64Vector Cell(
						FMath::FloorToInt64(RestPos[v].X / WeldCellCm),
						FMath::FloorToInt64(RestPos[v].Y / WeldCellCm),
						FMath::FloorToInt64(RestPos[v].Z / WeldCellCm));
					bool bMatched = false;
					for (int32 dz = -1; dz <= 1 && !bMatched; ++dz)
					{
						for (int32 dy = -1; dy <= 1 && !bMatched; ++dy)
						{
							for (int32 dx = -1; dx <= 1 && !bMatched; ++dx)
							{
								if (const TArray<int32>* B = WeldGrid.Find(FInt64Vector(Cell.X + dx, Cell.Y + dy, Cell.Z + dz)))
								{
									for (int32 Canon : *B)
									{
										if (FVector::DistSquared(RestPos[v], RestPos[Canon]) <= WeldTolSq)
										{
											CanonVert[v] = Canon;
											UnionIsland(v, Canon);
											bMatched = true;
											break;
										}
									}
								}
							}
						}
					}
					if (!bMatched)
					{
						WeldGrid.FindOrAdd(Cell).Add(v);
					}
				}
				for (int32 t = 0; t < NumRestTris; ++t)
				{
					const uint32 U0 = RestIndices[t * 3 + 0];
					const uint32 U1 = RestIndices[t * 3 + 1];
					const uint32 U2 = RestIndices[t * 3 + 2];
					if (U0 < static_cast<uint32>(NumRenderVerts) &&
						U1 < static_cast<uint32>(NumRenderVerts) &&
						U2 < static_cast<uint32>(NumRenderVerts))
					{
						UnionIsland(static_cast<int32>(U0), static_cast<int32>(U1));
						UnionIsland(static_cast<int32>(U1), static_cast<int32>(U2));
					}
				}
			}

			// Classify each welded island's 2-manifold sheet topology: open boundaries, >=143-deg fold-rim hems, and total vertex count.
			// Closed smooth 2-manifold body volumes (0 open edges, 0 fold rims, <25% thin twin-wall coverage) have no garment lining!
			TMap<int32, int32> IslandVertCount;
			TMap<int32, int32> IslandOpenEdgeCount;
			TMap<int32, int32> IslandFoldRimEdgeCount;
			{
				for (int32 v = 0; v < NumRenderVerts; ++v)
				{
					IslandVertCount.FindOrAdd(FindIsland(v))++;
				}
				struct FWeldedEdgeRec
				{
					int32 IslandRoot = 0;
					TArray<FVector, TInlineAllocator<2>> FaceNormals;
				};
				TMap<uint64, FWeldedEdgeRec> EdgeMap;
				auto AddWeldedEdge = [&](int32 CA, int32 CB, int32 Root, const FVector& FN)
				{
					if (CA == CB) return;
					const uint32 Lo = static_cast<uint32>(FMath::Min(CA, CB));
					const uint32 Hi = static_cast<uint32>(FMath::Max(CA, CB));
					FWeldedEdgeRec& Rec = EdgeMap.FindOrAdd((static_cast<uint64>(Lo) << 32) | static_cast<uint64>(Hi));
					Rec.IslandRoot = Root;
					if (Rec.FaceNormals.Num() < 3) Rec.FaceNormals.Add(FN);
				};
				for (int32 t = 0; t < NumRestTris; ++t)
				{
					const uint32 U0 = RestIndices[t * 3 + 0];
					const uint32 U1 = RestIndices[t * 3 + 1];
					const uint32 U2 = RestIndices[t * 3 + 2];
					if (U0 >= static_cast<uint32>(NumRenderVerts) ||
						U1 >= static_cast<uint32>(NumRenderVerts) ||
						U2 >= static_cast<uint32>(NumRenderVerts)) continue;
					FVector FN = FVector::CrossProduct(RestPos[U2] - RestPos[U0], RestPos[U1] - RestPos[U0]).GetSafeNormal();
					if (FN.IsNearlyZero()) continue;
					if (FVector::DotProduct(FN, RestNorm[U0] + RestNorm[U1] + RestNorm[U2]) < 0.0) FN = -FN;
					const int32 Root = FindIsland(static_cast<int32>(U0));
					AddWeldedEdge(CanonVert[U0], CanonVert[U1], Root, FN);
					AddWeldedEdge(CanonVert[U1], CanonVert[U2], Root, FN);
					AddWeldedEdge(CanonVert[U2], CanonVert[U0], Root, FN);
				}
				for (const TPair<uint64, FWeldedEdgeRec>& KV : EdgeMap)
				{
					const FWeldedEdgeRec& Rec = KV.Value;
					if (Rec.FaceNormals.Num() == 1)
					{
						IslandOpenEdgeCount.FindOrAdd(Rec.IslandRoot)++;
					}
					else if (Rec.FaceNormals.Num() == 2 && FVector::DotProduct(Rec.FaceNormals[0], Rec.FaceNormals[1]) <= -0.80)
					{
						IslandFoldRimEdgeCount.FindOrAdd(Rec.IslandRoot)++;
					}
				}
			}

			constexpr double CellCm = 2.0;
			TMap<FInt64Vector, TArray<int32>> RestTriGrid;
			auto ToC = [](const FVector& P) -> FInt64Vector
			{
				return FInt64Vector(FMath::FloorToInt64(P.X / CellCm), FMath::FloorToInt64(P.Y / CellCm), FMath::FloorToInt64(P.Z / CellCm));
			};
			for (int32 t = 0; t < NumRestTris; ++t)
			{
				const uint32 U0 = RestIndices[t * 3 + 0];
				const uint32 U1 = RestIndices[t * 3 + 1];
				const uint32 U2 = RestIndices[t * 3 + 2];
				if (U0 >= static_cast<uint32>(NumRenderVerts) ||
					U1 >= static_cast<uint32>(NumRenderVerts) ||
					U2 >= static_cast<uint32>(NumRenderVerts)) continue;
				const FVector Cent = (RestPos[U0] + RestPos[U1] + RestPos[U2]) / 3.0;
				RestTriGrid.FindOrAdd(ToC(Cent)).Add(t);
			}

			auto ComputeSkinWeightOverlap = [&](int32 Va, int32 Vb) -> float
			{
				if (!bHasSkinWeights) return 1.0f;
				float SharedW = 0.0f;
				for (int32 sa = 0; sa < 4; ++sa)
				{
					const int32 Ba = VertTopBones[Va].BoneIdx[sa];
					if (Ba == INDEX_NONE || VertTopBones[Va].Weight[sa] <= 0.0f) continue;
					for (int32 sb = 0; sb < 4; ++sb)
					{
						if (VertTopBones[Vb].BoneIdx[sb] == Ba)
						{
							SharedW += FMath::Min(VertTopBones[Va].Weight[sa], VertTopBones[Vb].Weight[sb]);
						}
					}
				}
				return SharedW;
			};

			for (int32 v = 0; v < NumRenderVerts; ++v)
			{
				if (!ValidSectionVert[v]) continue;
				const FVector& PV = RestPos[v];
				const FVector& NV = RestNorm[v];
				if (NV.IsNearlyZero()) continue;
				const FInt64Vector Base = ToC(PV);

				double BestD2 = 0.85 * 0.85; // Max 8.5 mm true double-wall garment shell thickness
				int32 BestOuterTri = INDEX_NONE;
				for (int32 dz = -1; dz <= 1; ++dz)
				{
					for (int32 dy = -1; dy <= 1; ++dy)
					{
						for (int32 dx = -1; dx <= 1; ++dx)
						{
							const TArray<int32>* Bucket = RestTriGrid.Find(FInt64Vector(Base.X + dx, Base.Y + dy, Base.Z + dz));
							if (!Bucket) continue;
							for (int32 t : *Bucket)
							{
								const int32 I0 = static_cast<int32>(RestIndices[t * 3 + 0]);
								const int32 I1 = static_cast<int32>(RestIndices[t * 3 + 1]);
								const int32 I2 = static_cast<int32>(RestIndices[t * 3 + 2]);
								if (I0 == v || I1 == v || I2 == v) continue;

								// Reject articulated rigid ball-and-socket joints across disjoint parent/child bones
								// (e.g. robotic knee sphere on calf_l inside thigh_l cuff, or pelvis waist ball inside spine_01 armor).
								// True double-walled garment linings either sit in a cloth section or co-move on shared host bone weights.
								const bool bAnyCloth = IsClothVert[v] || IsClothVert[I0] || IsClothVert[I1] || IsClothVert[I2];
								const bool bSameWeldedIsland = (FindIsland(v) == FindIsland(I0));
								if (!bAnyCloth && bHasSkinWeights)
								{
									const float MaxOverlap = FMath::Max3(
										ComputeSkinWeightOverlap(v, I0),
										ComputeSkinWeightOverlap(v, I1),
										ComputeSkinWeightOverlap(v, I2));
									const float MinRequiredOverlap = bSameWeldedIsland ? 0.45f : 0.78f;
									if (MaxOverlap < MinRequiredOverlap) continue;
								}

								FVector OutN = FVector::CrossProduct(RestPos[I2] - RestPos[I0], RestPos[I1] - RestPos[I0]).GetSafeNormal();
								if (OutN.IsNearlyZero()) continue;
								if (FVector::DotProduct(OutN, RestNorm[I0] + RestNorm[I1] + RestNorm[I2]) < 0.0) OutN = -OutN;

								// Inner lining normal opposes outer shell normal
								if (FVector::DotProduct(NV, OutN) > -0.68) continue;

								const FVector CP = ClosestPointOnTriangle3D(PV, RestPos[I0], RestPos[I1], RestPos[I2]);
								const double D2 = FVector::DistSquared(PV, CP);
								if (D2 < 0.04 * 0.04 || D2 >= BestD2) continue;

								// Candidate v must sit behind outer shell in rest pose (Dot(PV - CP, OutN) < -0.04 cm)
								const double SignedRest = FVector::DotProduct(PV - CP, OutN);
								if (SignedRest > -0.04) continue;
								// And vector (CP - PV) must align closely with OutN (true opposing wall, not side edge)
								if (FVector::DotProduct((CP - PV).GetSafeNormal(), OutN) < 0.80) continue;

								BestD2 = D2;
								BestOuterTri = t;
							}
						}
					}
				}

				if (BestOuterTri != INDEX_NONE)
				{
					FDoubleWallPair Pair;
					Pair.InnerVert = v;
					Pair.OuterI0 = static_cast<int32>(RestIndices[BestOuterTri * 3 + 0]);
					Pair.OuterI1 = static_cast<int32>(RestIndices[BestOuterTri * 3 + 1]);
					Pair.OuterI2 = static_cast<int32>(RestIndices[BestOuterTri * 3 + 2]);
					Pair.RestWallThicknessCm = static_cast<float>(FMath::Sqrt(BestD2));
					DoubleWallPairs.Add(Pair);
				}
			}

			// Filter out candidate pairs on closed single-walled solid body volumes (0 open borders, <4 fold-rim edges, <25% twin-wall coverage)
			if (DoubleWallPairs.Num() > 0)
			{
				TMap<int32, int32> IslandPairedCounts;
				for (const FDoubleWallPair& Pair : DoubleWallPairs)
				{
					IslandPairedCounts.FindOrAdd(FindIsland(Pair.InnerVert))++;
				}
				TArray<FDoubleWallPair> FilteredPairs;
				FilteredPairs.Reserve(DoubleWallPairs.Num());
				for (const FDoubleWallPair& Pair : DoubleWallPairs)
				{
					const bool bAnyCloth = IsClothVert[Pair.InnerVert] ||
						IsClothVert[Pair.OuterI0] || IsClothVert[Pair.OuterI1] || IsClothVert[Pair.OuterI2];
					const int32 Root = FindIsland(Pair.InnerVert);
					const int32 TotalV = IslandVertCount.FindRef(Root);
					const int32 PairedV = IslandPairedCounts.FindRef(Root);
					const bool bIsDoubleWallSheetIsland =
						bAnyCloth ||
						IslandOpenEdgeCount.FindRef(Root) > 0 ||
						IslandFoldRimEdgeCount.FindRef(Root) >= 4 ||
						(TotalV > 0 && PairedV >= FMath::Max(8, FMath::RoundToInt(0.25f * static_cast<float>(TotalV))));
					if (bIsDoubleWallSheetIsland)
					{
						FilteredPairs.Add(Pair);
					}
				}
				DoubleWallPairs = MoveTemp(FilteredPairs);
			}
		}
		Report.PairedDoubleWallVertexCount = DoubleWallPairs.Num();

		// Build Flush Single-Mesh Panel correspondences (non-core vertices resting <= 6 mm outside CoreBody in rest pose)
		struct FFlushPanelSample
		{
			int32 PanelVert = 0;
			int32 NearestCoreVert = 0;
			float RestGapCm = 0.0f;
		};
		TArray<FFlushPanelSample> FlushPanelSamples;
		{
			FCoreHullSpatialIndex RestCoreHull;
			RestCoreHull.Build(RestPos, RestNorm, RestIndices, IsCoreVert);
			if (RestCoreHull.Tris.Num() > 0)
			{
				for (int32 v = 0; v < NumRenderVerts; ++v)
				{
					if (!ValidSectionVert[v] || IsCoreVert[v] || NearAttachmentSeam[v]) continue;
					const FInt64Vector Base = RestCoreHull.ToCell(RestPos[v]);
					double BestD2 = 0.65 * 0.65; // <= 6.5 mm flush resting gap
					int32 BestCoreV = INDEX_NONE;
					for (int32 dz = -1; dz <= 1; ++dz)
					{
						for (int32 dy = -1; dy <= 1; ++dy)
						{
							for (int32 dx = -1; dx <= 1; ++dx)
							{
								if (const TArray<int32>* B = RestCoreHull.Grid.Find(FInt64Vector(Base.X + dx, Base.Y + dy, Base.Z + dz)))
								{
									for (int32 TIdx : *B)
									{
										const FCoreHullTri& T = RestCoreHull.Tris[TIdx];
										const FVector CP = ClosestPointOnTriangle3D(RestPos[v], RestPos[T.I0], RestPos[T.I1], RestPos[T.I2]);
										const double D2 = FVector::DistSquared(RestPos[v], CP);
										if (D2 < BestD2 && FVector::DotProduct(RestPos[v] - CP, T.OutwardNormal) >= -0.05)
										{
											BestD2 = D2;
											BestCoreV = T.I0;
										}
									}
								}
							}
						}
					}
					if (BestCoreV != INDEX_NONE)
					{
						FlushPanelSamples.Add({ v, BestCoreV, static_cast<float>(FMath::Sqrt(BestD2)) });
					}
				}
			}
		}

		// Compute RestPose ComponentSpace bone transforms & Soft-Tissue Rest Relief / Core-vs-Periphery Partition
		TArray<FTransform> BindCS;
		BindCS.SetNum(NumBones);
		for (int32 b = 0; b < NumBones; ++b)
		{
			const FTransform Local = RefSkel.GetRefBonePose().IsValidIndex(b) ? RefSkel.GetRefBonePose()[b] : FTransform::Identity;
			const int32 P = RefSkel.GetParentIndex(b);
			BindCS[b] = (P != INDEX_NONE && P < b) ? (Local * BindCS[P]) : Local;
		}

		int32 PrimaryTissueParentBone = INDEX_NONE;
		FVector RestApexParentLocal = FVector::ZeroVector;
		FVector RestOutwardParentLocal = FVector(0, 1, 0);
		double TissueFeatureRadCm = 5.0;
		TArray<int32> TissueCoreVertIndices;
		TArray<int32> TissuePeriphVertIndices;
		TArray<FVector> TissueCoreRestLocal;
		TArray<FVector> TissuePeriphRestLocal;

		if (TissueVerts.Num() >= 4)
		{
			// Group by primary parent structural bone with highest weighted vertex count
			TMap<int32, int32> ParentCounts;
			for (const FSoftTissueVertInfo& TV : TissueVerts)
			{
				ParentCounts.FindOrAdd(TV.ParentBoneIdx)++;
			}
			int32 BestCnt = 0;
			for (const TPair<int32, int32>& KV : ParentCounts)
			{
				if (KV.Value > BestCnt)
				{
					BestCnt = KV.Value;
					PrimaryTissueParentBone = KV.Key;
				}
			}

			if (PrimaryTissueParentBone != INDEX_NONE && BindCS.IsValidIndex(PrimaryTissueParentBone))
			{
				const FTransform& InvParentBind = BindCS[PrimaryTissueParentBone];
				FVector WeightedNormalSum = FVector::ZeroVector;
				FVector CentroidLocal = FVector::ZeroVector;
				TArray<int32> ClusterVerts;
				for (const FSoftTissueVertInfo& TV : TissueVerts)
				{
					if (TV.ParentBoneIdx != PrimaryTissueParentBone) continue;
					ClusterVerts.Add(TV.VertIdx);
					CentroidLocal += InvParentBind.InverseTransformPosition(RestPos[TV.VertIdx]);
					WeightedNormalSum += InvParentBind.InverseTransformVectorNoScale(RestNorm[TV.VertIdx]) * TV.TissueWeight;
				}
				if (ClusterVerts.Num() >= 4)
				{
					CentroidLocal /= static_cast<double>(ClusterVerts.Num());
					if (!WeightedNormalSum.IsNearlyZero())
					{
						RestOutwardParentLocal = WeightedNormalSum.GetSafeNormal();
					}

					double MaxH = -1.0e18, MinH = 1.0e18;
					double MaxR = 1.0;
					for (int32 VIdx : ClusterVerts)
					{
						const FVector LP = InvParentBind.InverseTransformPosition(RestPos[VIdx]);
						const double H = FVector::DotProduct(LP - CentroidLocal, RestOutwardParentLocal);
						const FVector InPlane = (LP - CentroidLocal) - RestOutwardParentLocal * H;
						const double R = InPlane.Size();
						if (H > MaxH)
						{
							MaxH = H;
							RestApexParentLocal = LP;
						}
						MinH = FMath::Min(MinH, H);
						MaxR = FMath::Max(MaxR, R);
					}
					TissueFeatureRadCm = FMath::Max(1.5, MaxR);
					Report.MeasuredAnatomicalRestReliefMm = static_cast<float>(FMath::Max(0.0, MaxH - MinH) * 10.0);

					for (int32 VIdx : ClusterVerts)
					{
						const FVector LP = InvParentBind.InverseTransformPosition(RestPos[VIdx]);
						const FVector Rel = LP - RestApexParentLocal;
						const FVector InPlane = Rel - RestOutwardParentLocal * FVector::DotProduct(Rel, RestOutwardParentLocal);
						const double R = InPlane.Size();
						if (R <= TissueFeatureRadCm * 0.35)
						{
							TissueCoreVertIndices.Add(VIdx);
							TissueCoreRestLocal.Add(LP);
						}
						else if (R >= TissueFeatureRadCm * 0.52 && R <= TissueFeatureRadCm * 0.95)
						{
							TissuePeriphVertIndices.Add(VIdx);
							TissuePeriphRestLocal.Add(LP);
						}
					}
				}
			}
		}

		// Helper evaluating intra-mesh collisions on a single deformed geometry snapshot
		FCaptureSession Session(SkinnedComp->GetWorld(), FMath::Clamp(Config.StripResolution, 192, 1024), /*bInEnableHardwareRhi=*/true);
		Report.bUsedHardwareRhi = Session.HasHardwareRhi();

		TBitArray<> WorstFramePenetratingMask(false, NumRenderVerts);
		TArray<FVector> SnapshotPositionsForPng = RestPos;

		auto EvaluateSingleFrameIntraMesh = [&](const FActualGpuMeshReadbackData& Geom)
		{
			if (Geom.WorldPositions.Num() != NumRenderVerts) return;
			SnapshotPositionsForPng = Geom.WorldPositions;

			FCoreHullSpatialIndex CoreHull;
			CoreHull.Build(Geom.WorldPositions, Geom.WorldNormals, Geom.Indices, IsCoreVert);

			int32 FrameAuxPenCount = 0;
			int32 FrameClothPenCount = 0;
			for (int32 v = 0; v < NumRenderVerts; ++v)
			{
				if (!ValidSectionVert[v] || NearAttachmentSeam[v]) continue;
				if (!IsAuxVert[v] && !IsClothVert[v]) continue;
				const float PenMm = CoreHull.QueryInwardPenetrationMm(Geom.WorldPositions, Geom.WorldPositions[v]);
				if (PenMm >= Config.MinPenetrationAlertMm)
				{
					WorstFramePenetratingMask[v] = true;
					if (IsAuxVert[v])
					{
						++FrameAuxPenCount;
						const int32 BIdx = DominantAuxBone[v];
						const FString BoneStr = (BIdx >= 0 && BIdx < RefSkel.GetNum()) ? RefSkel.GetBoneName(BIdx).ToString() : FString();
						if (PenMm > Report.MaxAuxChainPenetrationMm)
						{
							Report.MaxAuxChainPenetrationMm = PenMm;
							if (!BoneStr.IsEmpty())
							{
								Report.WorstAuxChainBoneName = BoneStr;
							}
						}
						{
							FOpticsVertexOffender Off;
							Off.VertexIndex = v;
							Off.FrameIndex = Report.EvaluatedTemporalFrames;
							Off.IssueType = TEXT("INTRAMESH_AUX_CHAIN_BODY_PENETRATION");
							Off.RegionName = TEXT("AuxiliaryChain");
							Off.BoneName = BoneStr;
							Off.LocationCm = Geom.WorldPositions[v];
							Off.SeverityMm = PenMm;
							Off.Detail = FString::Printf(TEXT("Aux-chain vertex %d (bone=%s) penetrates core hull by %.2f mm."), v, *BoneStr, PenMm);
							PushBoundedOpticsOffender(Report.TopOffenders, MoveTemp(Off), 64);
						}
					}
					else if (IsClothVert[v])
					{
						++FrameClothPenCount;
						Report.MaxEmbeddedClothPenetrationMm = FMath::Max(Report.MaxEmbeddedClothPenetrationMm, PenMm);
						{
							FOpticsVertexOffender Off;
							Off.VertexIndex = v;
							Off.FrameIndex = Report.EvaluatedTemporalFrames;
							Off.IssueType = TEXT("INTRAMESH_EMBEDDED_CLOTH_BODY_PENETRATION");
							Off.RegionName = TEXT("EmbeddedCloth");
							Off.LocationCm = Geom.WorldPositions[v];
							Off.SeverityMm = PenMm;
							Off.Detail = FString::Printf(TEXT("Embedded cloth vertex %d penetrates core hull by %.2f mm."), v, PenMm);
							PushBoundedOpticsOffender(Report.TopOffenders, MoveTemp(Off), 64);
						}
					}
				}
			}
			Report.AuxChainPenetratingVertexCount = FMath::Max(Report.AuxChainPenetratingVertexCount, FrameAuxPenCount);
			Report.EmbeddedClothPenetratingVertexCount = FMath::Max(Report.EmbeddedClothPenetratingVertexCount, FrameClothPenCount);

			// Live Double-Wall Inner-Lining Bleed Check
			int32 FrameBleedCount = 0;
			for (const FDoubleWallPair& Pair : DoubleWallPairs)
			{
				const FVector& PInner = Geom.WorldPositions[Pair.InnerVert];
				const FVector& A = Geom.WorldPositions[Pair.OuterI0];
				const FVector& B = Geom.WorldPositions[Pair.OuterI1];
				const FVector& C = Geom.WorldPositions[Pair.OuterI2];
				FVector OutN = FVector::CrossProduct(C - A, B - A).GetSafeNormal();
				if (OutN.IsNearlyZero()) continue;
				if (Geom.WorldNormals.Num() >= NumRenderVerts)
				{
					const FVector AvgVN = Geom.WorldNormals[Pair.OuterI0] + Geom.WorldNormals[Pair.OuterI1] + Geom.WorldNormals[Pair.OuterI2];
					if (!AvgVN.IsNearlyZero() && FVector::DotProduct(OutN, AvgVN) < 0.0) OutN = -OutN;
				}
				const FVector CP = ClosestPointOnTriangle3D(PInner, A, B, C);
				const FVector Delta = PInner - CP;
				const double DistSq = Delta.SizeSquared();
				if (DistSq > 1.8 * 1.8) continue;
				const double NormalProjCm = FVector::DotProduct(Delta, OutN);
				if (NormalProjCm < 0.035) continue;
				// Reject sideways clamping off the boundary of a curved outer triangle: PInner must project onto (or within 2 mm of) the outer triangle face.
				const double TangentialDistSq = FMath::Max(0.0, DistSq - NormalProjCm * NormalProjCm);
				if (TangentialDistSq > 0.20 * 0.20) continue;
				const float OutwardBleedMm = static_cast<float>(NormalProjCm * 10.0);
				if (OutwardBleedMm >= 0.35f)
				{
					++FrameBleedCount;
					WorstFramePenetratingMask[Pair.InnerVert] = true;
					Report.MaxDoubleWallBleedMm = FMath::Max(Report.MaxDoubleWallBleedMm, OutwardBleedMm);
					{
						FOpticsVertexOffender Off;
						Off.VertexIndex = Pair.InnerVert;
						Off.FrameIndex = Report.EvaluatedTemporalFrames;
						Off.IssueType = TEXT("INTRAMESH_DOUBLE_WALL_INNER_LINING_BLEED");
						Off.RegionName = TEXT("DoubleWall");
						Off.LocationCm = PInner;
						Off.SeverityMm = OutwardBleedMm;
						Off.Detail = FString::Printf(TEXT("Inner-lining vertex %d bleeds %.2f mm outside outer shell."), Pair.InnerVert, OutwardBleedMm);
						PushBoundedOpticsOffender(Report.TopOffenders, MoveTemp(Off), 64);
					}
				}
			}
			Report.DoubleWallBleedVertexCount = FMath::Max(Report.DoubleWallBleedVertexCount, FrameBleedCount);

			// Flush Single-Mesh Garment Panel Flapping Separation
			for (const FFlushPanelSample& FP : FlushPanelSamples)
			{
				const float LiveDistCm = static_cast<float>(FVector::Dist(Geom.WorldPositions[FP.PanelVert], Geom.WorldPositions[FP.NearestCoreVert]));
				const float FlapMm = FMath::Max(0.0f, (LiveDistCm - FP.RestGapCm) * 10.0f);
				Report.MaxFlushGarmentPanelFlapMm = FMath::Max(Report.MaxFlushGarmentPanelFlapMm, FlapMm);
			}
		};

		// Evaluate initial live/rest frame
		TArray<UPrimitiveComponent*> PrepList = { SkinnedComp };
		Session.PrepareFrameForComponents(PrepList);
		if (const FActualGpuMeshReadbackData* InitialGeom = Session.GetOrReadGeometry(SkinnedComp))
		{
			EvaluateSingleFrameIntraMesh(*InitialGeom);
		}
		Report.EvaluatedTemporalFrames = 1;

		// 3. Optional 120 Hz Soft-Tissue & Intra-Mesh Temporal Sweep
		TArray<float> ApexTrajectory1DMm;
		USkeletalMeshComponent* SkelComp = Cast<USkeletalMeshComponent>(SkinnedComp);
		const bool bTargetIsChaosCloth = (SkinnedComp != nullptr && SkelComp == nullptr && IsChaosClothComponent(SkinnedComp));
		USkeletalMeshComponent* MotionSkelComp = SkelComp;
		if (!MotionSkelComp && bTargetIsChaosCloth)
		{
			MotionSkelComp = Cast<USkeletalMeshComponent>(SkinnedComp->LeaderPoseComponent.Get());
			if (!MotionSkelComp)
			{
				MotionSkelComp = Cast<USkeletalMeshComponent>(FindCompanionBodySkinnedComponent(SkinnedComp));
			}
		}
		TArray<USkeletalMeshComponent*> IntermediateAnimComps;
		USkeletalMeshComponent* AnimDriver = MotionSkelComp
			? ResolveExternalAnimationDriverComponent(MotionSkelComp, nullptr, &IntermediateAnimComps)
			: nullptr;
		if (!AnimDriver) AnimDriver = MotionSkelComp;
		const bool bHasExternalDriver = (MotionSkelComp != nullptr && AnimDriver != nullptr && AnimDriver != MotionSkelComp);
		const bool bCanStepTemporal = (Config.TemporalSubsteps > 1 && MotionSkelComp != nullptr &&
			(OptionalAnimationAsset != nullptr || MotionSkelComp->GetAnimInstance() != nullptr || MotionSkelComp->PostProcessAnimInstance != nullptr));

		if (bCanStepTemporal)
		{
			const EAnimationMode::Type SavedAnimMode = AnimDriver->GetAnimationMode();
			const FSingleAnimationPlayData SavedAnimData = AnimDriver->AnimationData;
			const TArray<FTransform> SavedCS = MotionSkelComp->GetComponentSpaceTransforms();
			const TArray<FTransform> SavedDriverCS = bHasExternalDriver ? AnimDriver->GetComponentSpaceTransforms() : TArray<FTransform>();
			UAnimSingleNodeInstance* PrevSNI = (SavedAnimMode == EAnimationMode::AnimationSingleNode) ? AnimDriver->GetSingleNodeInstance() : nullptr;
			const bool bHadPrevSNI = (PrevSNI != nullptr);
			const float SavedPos = PrevSNI ? PrevSNI->GetCurrentTime() : 0.0f;
			const float SavedPlayRate = PrevSNI ? PrevSNI->GetPlayRate() : SavedAnimData.SavedPlayRate;
			const bool bSavedPlaying = PrevSNI ? PrevSNI->IsPlaying() : SavedAnimData.bSavedPlaying;
			const bool bSavedLooping = PrevSNI ? PrevSNI->IsLooping() : SavedAnimData.bSavedLooping;
			TWeakObjectPtr<UAnimationAsset> SavedSingleAsset = PrevSNI ? PrevSNI->GetCurrentAsset() : SavedAnimData.AnimToPlay.Get();

			// Declared BEFORE the inner pose-restore ON_SCOPE_EXIT so C++ LIFO restores animation state & CS pose
			// while bUpdateAnimationInEditor/bSuppressNotifyEventDispatch remain active, then AuditGuard restores all flags.
			FSkeletalAuditGuardOptions TemporalGuardOpts;
			TemporalGuardOpts.bEnableEditorAnimation = true;
			TemporalGuardOpts.bEnableEditorCloth = true;
			TemporalGuardOpts.bSuppressNotifies = true;
			TemporalGuardOpts.bDisableURO = true;
			TemporalGuardOpts.bUnpauseAnims = true;
			TemporalGuardOpts.bForceAlwaysTickPose = true;
			TemporalGuardOpts.bForceEnableAnimation = true;
			FScopedSkeletalAuditGuard TemporalDriverGuard((!bIsOwnedTemp && bHasExternalDriver) ? AnimDriver : nullptr, TemporalGuardOpts);
			TArray<TWeakObjectPtr<USkeletalMeshComponent>> WeakInterms;
			TArray<FScopedSkeletalAuditGuard> TemporalIntermGuards;
			if (!bIsOwnedTemp && bHasExternalDriver)
			{
				for (USkeletalMeshComponent* IC : IntermediateAnimComps)
				{
					if (IsValid(IC) && IC != AnimDriver && IC != MotionSkelComp)
					{
						WeakInterms.Add(IC);
						TemporalIntermGuards.Emplace(IC, TemporalGuardOpts);
					}
				}
			}
			FScopedSkeletalAuditGuard TemporalAuditGuard(bIsOwnedTemp ? nullptr : MotionSkelComp, TemporalGuardOpts);
			FScopedChaosClothSimInEditorGuard TemporalChaosClothGuard((!bIsOwnedTemp && bTargetIsChaosCloth) ? SkinnedComp : nullptr);
			if (bIsOwnedTemp)
			{
				SetSkelUpdateAnimationInEditor(MotionSkelComp, true);
				SetSkelUpdateClothInEditor(MotionSkelComp, true);
				MotionSkelComp->bSuppressNotifyEventDispatch = true;
				MotionSkelComp->bEnableUpdateRateOptimizations = false;
				MotionSkelComp->bPauseAnims = false;
				MotionSkelComp->VisibilityBasedAnimTickOption = EVisibilityBasedAnimTickOption::AlwaysTickPoseAndRefreshBones;
				MotionSkelComp->bEnableAnimation = true;
			}

			TWeakObjectPtr<USkeletalMeshComponent> WeakDriver(AnimDriver);
			TWeakObjectPtr<USkeletalMeshComponent> WeakSkel(MotionSkelComp);
			TWeakObjectPtr<USkinnedMeshComponent> WeakTargetSkinned(SkinnedComp);
			if (MotionSkelComp != SkinnedComp)
			{
				PrepList.AddUnique(MotionSkelComp);
				SortComponentsBodyFaceFirst(PrepList);
			}
			ON_SCOPE_EXIT
			{
				if (bIsOwnedTemp) return;
				if (USkeletalMeshComponent* D = WeakDriver.Get(); IsValid(D))
				{
					if (OptionalAnimationAsset != nullptr)
					{
						if (SavedAnimMode == EAnimationMode::AnimationSingleNode)
						{
							if (D->GetAnimationMode() != EAnimationMode::AnimationSingleNode)
							{
								D->SetAnimationMode(EAnimationMode::AnimationSingleNode);
							}
							if (USkeletalMeshComponent* D2 = WeakDriver.Get(); IsValid(D2))
							{
								D2->AnimationData = SavedAnimData;
								D2->SetAnimation(bHadPrevSNI ? SavedSingleAsset.Get() : SavedAnimData.AnimToPlay.Get());
								D2->SetPlayRate(SavedPlayRate);
								D2->SetPosition(SavedPos, false);
								if (bSavedPlaying)
								{
									D2->Play(bSavedLooping);
								}
								else
								{
									D2->Stop();
									if (UAnimSingleNodeInstance* RestSNI = D2->GetSingleNodeInstance())
									{
										RestSNI->SetLooping(bSavedLooping);
									}
								}
							}
						}
						else
						{
							D->AnimationData = SavedAnimData;
							D->SetAnimationMode(SavedAnimMode);
						}
					}
					if (bHasExternalDriver)
					{
						if (USkeletalMeshComponent* D3 = WeakDriver.Get(); IsValid(D3))
						{
							if (!WriteComponentSpaceTransformsAndRefreshFollowers(D3, SavedDriverCS))
							{
								FinalizeBoneTransformsAndRefreshFollowers(D3, /*bMarkRenderDirty=*/true);
							}
						}
					}
				}
				if (bHasExternalDriver)
				{
					for (const TWeakObjectPtr<USkeletalMeshComponent>& WeakIC : WeakInterms)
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
				}
				if (USkeletalMeshComponent* C = WeakSkel.Get(); IsValid(C))
				{
					if (!WriteComponentSpaceTransformsAndRefreshFollowers(C, SavedCS))
					{
						FinalizeBoneTransformsAndRefreshFollowers(C, /*bMarkRenderDirty=*/true);
					}
					if (USkeletalMeshComponent* C2 = WeakSkel.Get(); IsValid(C2))
					{
						ResetActorClothSimulationsAfterPoseRestore(C2->GetOwner(), C2);
					}
				}
				if (bTargetIsChaosCloth)
				{
					if (USkinnedMeshComponent* TSk = WeakTargetSkinned.Get(); IsValid(TSk))
					{
						ResetClothSimulationAfterPoseRestore(TSk);
					}
				}
			};

			const float Dt = 1.0f / 120.0f;
			float AnimPlayLen = 0.0f;
			float EffectiveRate = 1.0f;
			if (OptionalAnimationAsset != nullptr && IsValid(AnimDriver))
			{
				AnimDriver->SetAnimationMode(EAnimationMode::AnimationSingleNode);
				if (AnimDriver->GetSingleNodeInstance() == nullptr && AnimDriver->GetSkeletalMeshAsset() != nullptr)
				{
					AnimDriver->InitAnim(/*bForceReinit=*/true);
				}
				AnimDriver->SetAnimation(OptionalAnimationAsset);
				AnimDriver->Stop();
				AnimPlayLen = OptionalAnimationAsset->GetPlayLength();
				// Safe zero RateScale fallback (never clamp RateScale==0 to 1e-3!)
				EffectiveRate = (FMath::Abs(OptionalAnimationAsset->RateScale) > 1.0e-4f)
					? FMath::Abs(OptionalAnimationAsset->RateScale)
					: 1.0f;
			}

			TArray<FVector> CoreDispSamplesMm;
			TArray<double> ParentSpeedSamplesCmPerSec;
			FVector PrevParentWorldLoc = FVector::ZeroVector;
			bool bHasPrevParentLoc = false;

			const int32 TotalSteps = FMath::Clamp(Config.TemporalSubsteps, 2, 360);
			CoreDispSamplesMm.Reserve(TotalSteps);
			Report.EvaluatedTemporalFrames = 0;

			for (int32 StepIdx = 0; StepIdx < TotalSteps; ++StepIdx)
			{
				if (!WeakSkel.IsValid() || !WeakDriver.IsValid() || !WeakTargetSkinned.IsValid()) break;
				MotionSkelComp = WeakSkel.Get();
				AnimDriver = WeakDriver.Get();
				const float ScrubTime = (OptionalAnimationAsset != nullptr && AnimPlayLen > 1.0e-4f)
					? FMath::Fmod(static_cast<float>(StepIdx) * Dt * EffectiveRate, AnimPlayLen)
					: 0.0f;

				if (bHasExternalDriver)
				{
					if (OptionalAnimationAsset != nullptr)
					{
						AnimDriver->SetPosition(ScrubTime, false);
					}
					AnimDriver->TickAnimation(Dt, false);
					if (!WeakDriver.IsValid() || !WeakSkel.IsValid()) break;
					AnimDriver->RefreshBoneTransforms(nullptr);
					if (!WeakDriver.IsValid() || !WeakSkel.IsValid()) break;
					AnimDriver->UpdateComponentToWorld();
					FinalizeBoneTransformsAndRefreshFollowers(AnimDriver, /*bMarkRenderDirty=*/true);
					for (const TWeakObjectPtr<USkeletalMeshComponent>& WeakIC : WeakInterms)
					{
						if (USkeletalMeshComponent* IC = WeakIC.Get(); IsValid(IC) && IC->IsRegistered())
						{
							IC->TickAnimation(Dt, false);
							if (!WeakIC.IsValid()) break;
							IC->RefreshBoneTransforms(nullptr);
							if (!WeakIC.IsValid()) break;
							IC->UpdateComponentToWorld();
							FinalizeBoneTransformsAndRefreshFollowers(IC, /*bMarkRenderDirty=*/true);
						}
					}
					if (!WeakSkel.IsValid()) break;
					MotionSkelComp = WeakSkel.Get();
					MotionSkelComp->TickAnimation(Dt, false);
				}
				else if (OptionalAnimationAsset != nullptr)
				{
					MotionSkelComp->SetPosition(ScrubTime, false);
					// Note: UE 5.9 USkeletalMeshComponent::TickAnimation already ticks PostProcessAnimInstance via TickAnimInstances;
					// do NOT call PostProcessAnimInstance->UpdateAnimation(Dt) a second time or soft-tissue solvers advance by 2*Dt!
					MotionSkelComp->TickAnimation(Dt, false);
				}
				else
				{
					MotionSkelComp->TickAnimation(Dt, false);
				}
				if (!WeakSkel.IsValid()) break;
				MotionSkelComp->RefreshBoneTransforms(nullptr);
				if (!WeakSkel.IsValid()) break;
				MotionSkelComp->UpdateComponentToWorld();
				FinalizeBoneTransformsAndRefreshFollowers(MotionSkelComp, /*bMarkRenderDirty=*/true);
				if (!WeakSkel.IsValid()) break;
				MotionSkelComp = WeakSkel.Get();
				TickActorNonSkeletalHelperComponents(MotionSkelComp->GetOwner(), Dt);
				if (!WeakSkel.IsValid() || !WeakTargetSkinned.IsValid()) break;
				MotionSkelComp = WeakSkel.Get();
				if (!MotionSkelComp->bDisableClothSimulation && MotionSkelComp->GetClothingSimulationInteractor() != nullptr)
				{
					StepSkeletalClothSimulationSync(MotionSkelComp, 1, Dt);
					if (!WeakSkel.IsValid() || !WeakTargetSkinned.IsValid()) break;
					MotionSkelComp = WeakSkel.Get();
				}
				if (bTargetIsChaosCloth)
				{
					if (USkinnedMeshComponent* LiveChaos = WeakTargetSkinned.Get(); IsValid(LiveChaos))
					{
						StepChaosClothComponentSync(LiveChaos, Dt);
					}
					if (!WeakTargetSkinned.IsValid()) break;
				}
				++Report.EvaluatedTemporalFrames;

				USkinnedMeshComponent* LiveEvalComp = WeakTargetSkinned.Get();
				if (!IsValid(LiveEvalComp)) break;
				if (WeakSkel.IsValid() && WeakSkel.Get() != LiveEvalComp)
				{
					Session.InvalidateComponentCache(WeakSkel.Get());
				}
				Session.InvalidateComponentCache(LiveEvalComp);
				Session.PrepareFrameForComponents(PrepList);
				if (WeakSkel.IsValid() && WeakSkel.Get() != LiveEvalComp)
				{
					(void)Session.GetOrReadGeometry(WeakSkel.Get());
				}
				const FActualGpuMeshReadbackData* StepGeom = Session.GetOrReadGeometry(LiveEvalComp);
				if (!StepGeom || StepGeom->WorldPositions.Num() != NumRenderVerts) continue;

				if (StepIdx % 4 == 0 || StepIdx == TotalSteps - 1)
				{
					EvaluateSingleFrameIntraMesh(*StepGeom);
				}

				if (PrimaryTissueParentBone != INDEX_NONE && TissueCoreVertIndices.Num() > 0)
				{
					FTransform ParentWorldXf = LiveEvalComp->GetComponentTransform();
					// Skip non-LeaderPose UChaosClothComponent's RefPose-only transforms and require live pose
					// (bAllowRefPoseFallback=false) before falling back to WeakSkel by bone name, then RefPose last!
					bool bGotLiveParentXf = false;
					if (!bTargetIsChaosCloth || LiveEvalComp->LeaderPoseComponent.IsValid())
					{
						bGotLiveParentXf = TryGetValidBoneWorldTransform(LiveEvalComp, PrimaryTissueParentBone, ParentWorldXf, /*bAllowRefPoseFallback=*/false);
					}
					if (!bGotLiveParentXf && WeakSkel.IsValid())
					{
						const int32 MotionParentBone = (PrimaryTissueParentBone >= 0 && PrimaryTissueParentBone < RefSkel.GetNum())
							? WeakSkel->GetBoneIndex(RefSkel.GetBoneName(PrimaryTissueParentBone))
							: INDEX_NONE;
						if (MotionParentBone != INDEX_NONE)
						{
							bGotLiveParentXf = TryGetValidBoneWorldTransform(WeakSkel.Get(), MotionParentBone, ParentWorldXf, /*bAllowRefPoseFallback=*/false);
						}
					}
					if (!bGotLiveParentXf)
					{
						TryGetValidBoneWorldTransform(LiveEvalComp, PrimaryTissueParentBone, ParentWorldXf, /*bAllowRefPoseFallback=*/true);
					}

					if (bHasPrevParentLoc)
					{
						ParentSpeedSamplesCmPerSec.Add(FVector::Dist(ParentWorldXf.GetLocation(), PrevParentWorldLoc) / Dt);
					}
					PrevParentWorldLoc = ParentWorldXf.GetLocation();
					bHasPrevParentLoc = true;

					FVector CoreDeltaSumCm = FVector::ZeroVector;
					for (int32 i = 0; i < TissueCoreVertIndices.Num(); ++i)
					{
						const FVector LiveLocal = ParentWorldXf.InverseTransformPosition(StepGeom->WorldPositions[TissueCoreVertIndices[i]]);
						CoreDeltaSumCm += (LiveLocal - TissueCoreRestLocal[i]);
					}
					const FVector MeanCoreDeltaMm = (CoreDeltaSumCm / static_cast<double>(TissueCoreVertIndices.Num())) * 10.0;
					CoreDispSamplesMm.Add(MeanCoreDeltaMm);
					Report.PeakParentLocalExcursionMm = FMath::Max(Report.PeakParentLocalExcursionMm, static_cast<float>(MeanCoreDeltaMm.Size()));

					if (TissuePeriphVertIndices.Num() > 0)
					{
						FVector PeriphDeltaSumCm = FVector::ZeroVector;
						for (int32 i = 0; i < TissuePeriphVertIndices.Num(); ++i)
						{
							const FVector LiveLocal = ParentWorldXf.InverseTransformPosition(StepGeom->WorldPositions[TissuePeriphVertIndices[i]]);
							PeriphDeltaSumCm += (LiveLocal - TissuePeriphRestLocal[i]);
						}
						const FVector MeanPeriphDeltaMm = (PeriphDeltaSumCm / static_cast<double>(TissuePeriphVertIndices.Num())) * 10.0;
						const double CoreMagMm = MeanCoreDeltaMm.Size();
						const double PeriphMagMm = MeanPeriphDeltaMm.Size();
						if (CoreMagMm >= 2.5 || PeriphMagMm >= 2.5)
						{
							const double RadialSpanMm = FMath::Max(8.0, TissueFeatureRadCm * 0.45 * 10.0);
							const double DiffMm = (MeanCoreDeltaMm - MeanPeriphDeltaMm).Size();
							const float SlopeShearDeg = static_cast<float>(FMath::RadiansToDegrees(FMath::Atan2(DiffMm, RadialSpanMm)));
							float DirShearDeg = 0.0f;
							if (CoreMagMm >= 1.5 && PeriphMagMm >= 1.5)
							{
								const double Dot = FMath::Clamp(FVector::DotProduct(MeanCoreDeltaMm / CoreMagMm, MeanPeriphDeltaMm / PeriphMagMm), -1.0, 1.0);
								DirShearDeg = static_cast<float>(FMath::RadiansToDegrees(FMath::Acos(Dot)));
							}
							Report.MaxPeripheralBlisterShearDeg = FMath::Max3(Report.MaxPeripheralBlisterShearDeg, SlopeShearDeg, DirShearDeg * 0.5f);
							if (CoreMagMm >= 2.5)
							{
								Report.CoreToPeripheryCohesionRatio = FMath::Min(
									Report.CoreToPeripheryCohesionRatio,
									static_cast<float>(FMath::Clamp(PeriphMagMm / CoreMagMm, 0.0, 2.0)));
							}
						}
					}
				}
			}

			// Analyze 120 Hz tissue trajectory: Excursion/Relief, Damping Ratio Zeta, and Idle Respiratory Heave
			if (Report.MeasuredAnatomicalRestReliefMm >= 4.0f)
			{
				Report.ExcursionToRestReliefRatio = Report.PeakParentLocalExcursionMm / Report.MeasuredAnatomicalRestReliefMm;
			}

			if (CoreDispSamplesMm.Num() >= 8)
			{
				FVector MeanVec = FVector::ZeroVector;
				for (const FVector& V : CoreDispSamplesMm) MeanVec += V;
				MeanVec /= static_cast<double>(CoreDispSamplesMm.Num());

				// Principal oscillation direction from peak deviation
				FVector PrincipalAxis = RestOutwardParentLocal;
				double BestDevSq = 0.0;
				for (const FVector& V : CoreDispSamplesMm)
				{
					const FVector Dev = V - MeanVec;
					if (Dev.SizeSquared() > BestDevSq)
					{
						BestDevSq = Dev.SizeSquared();
						PrincipalAxis = Dev.GetSafeNormal();
					}
				}
				if (PrincipalAxis.IsNearlyZero()) PrincipalAxis = FVector(0, 1, 0);

				ApexTrajectory1DMm.Reserve(CoreDispSamplesMm.Num());
				int32 PeakIdx = 0;
				float PeakAbs = 0.0f;
				for (int32 i = 0; i < CoreDispSamplesMm.Num(); ++i)
				{
					const float S = static_cast<float>(FVector::DotProduct(CoreDispSamplesMm[i] - MeanVec, PrincipalAxis));
					ApexTrajectory1DMm.Add(S);
					if (FMath::Abs(S) > PeakAbs)
					{
						PeakAbs = FMath::Abs(S);
						PeakIdx = i;
					}
				}

				// Extract alternating extrema after peak impulse (requiring >= 0.5 mm prominence)
				TArray<float> PostPeakExtrema;
				PostPeakExtrema.Add(ApexTrajectory1DMm[PeakIdx]);
				int32 LastSign = (ApexTrajectory1DMm[PeakIdx] >= 0.0f) ? 1 : -1;
				for (int32 i = PeakIdx + 1; i < ApexTrajectory1DMm.Num() - 1; ++i)
				{
					const float Prev = ApexTrajectory1DMm[i - 1];
					const float Cur = ApexTrajectory1DMm[i];
					const float Next = ApexTrajectory1DMm[i + 1];
					const bool bLocalMax = (Cur >= Prev && Cur > Next && Cur > 0.5f);
					const bool bLocalMin = (Cur <= Prev && Cur < Next && Cur < -0.5f);
					if (bLocalMax && LastSign < 0)
					{
						PostPeakExtrema.Add(Cur);
						LastSign = 1;
					}
					else if (bLocalMin && LastSign > 0)
					{
						PostPeakExtrema.Add(Cur);
						LastSign = -1;
					}
					else if ((bLocalMax && LastSign > 0 && Cur > PostPeakExtrema.Last()) ||
							 (bLocalMin && LastSign < 0 && Cur < PostPeakExtrema.Last()))
					{
						PostPeakExtrema.Last() = Cur;
					}
				}

				Report.PostImpulseRingCycles = FMath::Max(0, (PostPeakExtrema.Num() - 1) / 2);
				if (PostPeakExtrema.Num() >= 3)
				{
					const double A0 = FMath::Abs(static_cast<double>(PostPeakExtrema[0]));
					const double AN = FMath::Abs(static_cast<double>(PostPeakExtrema.Last()));
					const double HalfCycles = static_cast<double>(PostPeakExtrema.Num() - 1);
					if (AN >= A0 || AN <= 1.0e-5)
					{
						Report.EstimatedDampingRatioZeta = (AN >= A0) ? 0.0f : 1.0f;
					}
					else
					{
						// Log decrement per full cycle: delta = (2 / HalfCycles) * ln(A0 / AN)
						const double LogDec = (2.0 / HalfCycles) * FMath::Loge(A0 / AN);
						Report.EstimatedDampingRatioZeta = static_cast<float>(
							FMath::Clamp(LogDec / FMath::Sqrt(4.0 * PI * PI + LogDec * LogDec), 0.0, 1.0));
					}
				}

				// Idle respiratory heave check when average parent bone speed is low (< 5 cm/s)
				double AvgParentSpeed = 0.0;
				for (double Spd : ParentSpeedSamplesCmPerSec) AvgParentSpeed += Spd;
				if (ParentSpeedSamplesCmPerSec.Num() > 0) AvgParentSpeed /= ParentSpeedSamplesCmPerSec.Num();
				if (AvgParentSpeed < 5.0 && PeakAbs >= 0.15f)
				{
					Report.IdleHeaveAmplitudeMm = PeakAbs;
					int32 ZeroCrossings = 0;
					for (int32 i = 1; i < ApexTrajectory1DMm.Num(); ++i)
					{
						if ((ApexTrajectory1DMm[i - 1] <= 0.0f && ApexTrajectory1DMm[i] > 0.0f) ||
							(ApexTrajectory1DMm[i - 1] >= 0.0f && ApexTrajectory1DMm[i] < 0.0f))
						{
							++ZeroCrossings;
						}
					}
					const float TotalDurSec = static_cast<float>(CoreDispSamplesMm.Num() - 1) * Dt;
					if (TotalDurSec > 0.05f && ZeroCrossings > 0)
					{
						Report.IdleRespiratoryFrequencyHz = (0.5f * static_cast<float>(ZeroCrossings)) / TotalDurSec;
					}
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

		if (Report.AuxChainPenetratingVertexCount > 0 && Report.MaxAuxChainPenetrationMm >= Config.MinPenetrationAlertMm)
		{
			AddFailure(TEXT("INTRAMESH_AUX_CHAIN_BODY_PENETRATION"));
		}
		if (Report.EmbeddedClothPenetratingVertexCount > 0 && Report.MaxEmbeddedClothPenetrationMm >= Config.MinPenetrationAlertMm)
		{
			AddFailure(TEXT("INTRAMESH_EMBEDDED_CLOTH_BODY_PENETRATION"));
		}
		if (Report.DoubleWallBleedVertexCount > 0 && Report.MaxDoubleWallBleedMm >= 0.50f)
		{
			AddFailure(TEXT("INTRAMESH_DOUBLE_WALL_INNER_LINING_BLEED"));
		}
		if (Report.PeakParentLocalExcursionMm > 6.0f &&
			Report.MeasuredAnatomicalRestReliefMm >= 4.0f &&
			Report.ExcursionToRestReliefRatio > Config.MaxAllowedExcursionToReliefRatio)
		{
			AddFailure(TEXT("TISSUE_EXCURSION_EXCEEDS_ANATOMICAL_RELIEF"));
		}
		if (Report.PostImpulseRingCycles >= 3 &&
			Report.EstimatedDampingRatioZeta < Config.MinAllowedDampingRatioZeta)
		{
			AddFailure(TEXT("TISSUE_UNDERDAMPED_OSCILLATION_JIGGLE"));
		}
		if (Report.MaxPeripheralBlisterShearDeg > Config.MaxAllowedPeripheralBlisterShearDeg)
		{
			AddFailure(TEXT("TISSUE_BLISTER_SHEAR_CORE_DECOHESION"));
		}
		if (Report.MaxFlushGarmentPanelFlapMm > Config.MaxAllowedFlushPanelFlapMm)
		{
			AddFailure(TEXT("TISSUE_FLUSH_PANEL_FLAPPING"));
		}

		Report.bPassed = (Report.FailureCodes.Num() == 0);

		{
			if (Report.FailureCodes.Contains(TEXT("TISSUE_EXCURSION_EXCEEDS_ANATOMICAL_RELIEF")))
			{
				FOpticsVertexOffender Off;
				Off.IssueType = TEXT("TISSUE_EXCURSION_EXCEEDS_ANATOMICAL_RELIEF");
				Off.RegionName = TEXT("SoftTissue");
				Off.SeverityMm = Report.PeakParentLocalExcursionMm;
				Off.SecondaryMetricMm = Report.MeasuredAnatomicalRestReliefMm;
				Off.Detail = FString::Printf(TEXT("Peak parent-local excursion=%.1f mm vs rest relief=%.1f mm (ratio=%.2f)."),
					Report.PeakParentLocalExcursionMm, Report.MeasuredAnatomicalRestReliefMm, Report.ExcursionToRestReliefRatio);
				Report.TopOffenders.Add(MoveTemp(Off));
			}
			if (Report.FailureCodes.Contains(TEXT("TISSUE_UNDERDAMPED_OSCILLATION_JIGGLE")))
			{
				FOpticsVertexOffender Off;
				Off.IssueType = TEXT("TISSUE_UNDERDAMPED_OSCILLATION_JIGGLE");
				Off.RegionName = TEXT("SoftTissue");
				Off.SeverityMm = static_cast<float>(Report.PostImpulseRingCycles) * 10.0f;
				Off.SecondaryMetricMm = Report.EstimatedDampingRatioZeta;
				Off.Detail = FString::Printf(TEXT("Underdamped jiggle: %d ring cycles, zeta=%.2f."),
					Report.PostImpulseRingCycles, Report.EstimatedDampingRatioZeta);
				Report.TopOffenders.Add(MoveTemp(Off));
			}
			if (Report.FailureCodes.Contains(TEXT("TISSUE_BLISTER_SHEAR_CORE_DECOHESION")))
			{
				FOpticsVertexOffender Off;
				Off.IssueType = TEXT("TISSUE_BLISTER_SHEAR_CORE_DECOHESION");
				Off.RegionName = TEXT("SoftTissue");
				Off.SeverityMm = Report.MaxPeripheralBlisterShearDeg;
				Off.Detail = FString::Printf(TEXT("Peripheral blister shear=%.1f deg."), Report.MaxPeripheralBlisterShearDeg);
				Report.TopOffenders.Add(MoveTemp(Off));
			}
			if (Report.FailureCodes.Contains(TEXT("TISSUE_FLUSH_PANEL_FLAPPING")))
			{
				FOpticsVertexOffender Off;
				Off.IssueType = TEXT("TISSUE_FLUSH_PANEL_FLAPPING");
				Off.RegionName = TEXT("FlushPanel");
				Off.SeverityMm = Report.MaxFlushGarmentPanelFlapMm;
				Off.Detail = FString::Printf(TEXT("Flush panel flap separation=%.1f mm."), Report.MaxFlushGarmentPanelFlapMm);
				Report.TopOffenders.Add(MoveTemp(Off));
			}
			FinalizeTopOpticsOffenders(Report.TopOffenders, 16);
			const FOpticsJsonMetric Metrics[] = {
				FOpticsJsonMetric::Str(TEXT("targetName"), Report.TargetName),
				FOpticsJsonMetric::Bool(TEXT("usedHardwareRhi"), Report.bUsedHardwareRhi),
				FOpticsJsonMetric::Number(TEXT("evaluatedLod"), Report.EvaluatedLod),
				FOpticsJsonMetric::Number(TEXT("evaluatedTemporalFrames"), Report.EvaluatedTemporalFrames),
				FOpticsJsonMetric::Number(TEXT("auxChainPenetratingVertexCount"), Report.AuxChainPenetratingVertexCount),
				FOpticsJsonMetric::Number(TEXT("maxAuxChainPenetrationMm"), Report.MaxAuxChainPenetrationMm),
				FOpticsJsonMetric::Number(TEXT("embeddedClothPenetratingVertexCount"), Report.EmbeddedClothPenetratingVertexCount),
				FOpticsJsonMetric::Number(TEXT("maxEmbeddedClothPenetrationMm"), Report.MaxEmbeddedClothPenetrationMm),
				FOpticsJsonMetric::Number(TEXT("doubleWallBleedVertexCount"), Report.DoubleWallBleedVertexCount),
				FOpticsJsonMetric::Number(TEXT("maxDoubleWallBleedMm"), Report.MaxDoubleWallBleedMm),
				FOpticsJsonMetric::Number(TEXT("peakParentLocalExcursionMm"), Report.PeakParentLocalExcursionMm),
				FOpticsJsonMetric::Number(TEXT("estimatedDampingRatioZeta"), Report.EstimatedDampingRatioZeta),
				FOpticsJsonMetric::Number(TEXT("maxPeripheralBlisterShearDeg"), Report.MaxPeripheralBlisterShearDeg),
				FOpticsJsonMetric::Number(TEXT("maxFlushGarmentPanelFlapMm"), Report.MaxFlushGarmentPanelFlapMm)
			};
			Report.SummaryJson = BuildOpticsSummaryJson(
				TEXT("AuditIntraMeshCollisionAndTissueDynamicsOptics"),
				Report.bPassed,
				Report.FailureCode,
				Report.FailureCodes,
				Metrics,
				Report.TopOffenders,
				16);
		}

		if (!Config.OptionalDiagnosticStripPngPath.IsEmpty())
		{
			const FIntrinsicCharacterFrame StripFrame = IsValid(WeakSkinned.Get())
				? DeriveIntrinsicCharacterFrame(WeakSkinned.Get(), /*bAllowRefPoseFallback=*/true)
				: FIntrinsicCharacterFrame();
			const FVector StripUp = StripFrame.UpAxis;
			const FVector StripLeft = StripFrame.LeftAxis;
			const FVector StripFwd = StripFrame.FwdAxis;

			const int32 SafeRes = FMath::Clamp(Config.StripResolution, 192, 1024);
			if (ComposeIntraMeshDiagnosticStripPng(
				Config.OptionalDiagnosticStripPngPath,
				SafeRes,
				SnapshotPositionsForPng,
				RestIndices,
				IsCoreVert,
				IsAuxVert,
				IsClothVert,
				WorstFramePenetratingMask,
				ApexTrajectory1DMm,
				StripLeft,
				StripFwd,
				StripUp,
				Report))
			{
				Report.DiagnosticStripPngPath = Config.OptionalDiagnosticStripPngPath;
			}
		}

		Report.SummaryLog = FString::Printf(
			TEXT("[ADO IntraMeshDynamics] %s (LOD%d, Core=%d Aux=%d ClothSecs=%d DblWall=%d Frames=%d): %s | AuxStab=%d(%.1f mm, %s) ClothStab=%d(%.1f mm) Bleed=%d(%.1f mm) | Excur=%.1f mm Relief=%.1f mm (Ratio=%.2f) Rings=%d Zeta=%.2f Shear=%.1f deg Flap=%.1f mm"),
			*Report.TargetName,
			Report.EvaluatedLod,
			Report.CoreBodyVertexCount,
			Report.AuxiliaryChainVertexCount,
			Report.EmbeddedClothSectionCount,
			Report.PairedDoubleWallVertexCount,
			Report.EvaluatedTemporalFrames,
			Report.bPassed ? TEXT("PASS") : *FString::Join(Report.FailureCodes, TEXT("+")),
			Report.AuxChainPenetratingVertexCount,
			Report.MaxAuxChainPenetrationMm,
			Report.WorstAuxChainBoneName.IsEmpty() ? TEXT("none") : *Report.WorstAuxChainBoneName,
			Report.EmbeddedClothPenetratingVertexCount,
			Report.MaxEmbeddedClothPenetrationMm,
			Report.DoubleWallBleedVertexCount,
			Report.MaxDoubleWallBleedMm,
			Report.PeakParentLocalExcursionMm,
			Report.MeasuredAnatomicalRestReliefMm,
			Report.ExcursionToRestReliefRatio,
			Report.PostImpulseRingCycles,
			Report.EstimatedDampingRatioZeta,
			Report.MaxPeripheralBlisterShearDeg,
			Report.MaxFlushGarmentPanelFlapMm);

		return Report;
	}

	namespace PieLifecycleInternal
	{
		static FString StripTrailingNumericSuffix(const FString& InName, bool& bOutHadSuffix)
		{
			bOutHadSuffix = false;
			int32 End = InName.Len();
			while (End > 1 && FChar::IsDigit(InName[End - 1]))
			{
				--End;
				bOutHadSuffix = true;
			}
			if (bOutHadSuffix && End > 1 && InName[End - 1] == TEXT('_'))
			{
				--End;
			}
			return InName.Left(End);
		}

		static void RegisterGamePackageIfValid(
			const UObject* AssetObj,
			TSet<UPackage*>& InOutPackages,
			FDateTime& InOutNewestDiskAssetUtc)
		{
			if (!IsValid(AssetObj)) return;
			UPackage* Pkg = AssetObj->GetOutermost();
			if (!Pkg || Pkg == GetTransientPackage()) return;
			const FString PkgName = Pkg->GetName();
			if (!PkgName.StartsWith(TEXT("/Game/"))) return;

			if (!InOutPackages.Contains(Pkg))
			{
				InOutPackages.Add(Pkg);
				const FString Ext = Pkg->ContainsMap() ? FPackageName::GetMapPackageExtension() : FPackageName::GetAssetPackageExtension();
				FString Filename;
				if (FPackageName::TryConvertLongPackageNameToFilename(PkgName, Filename, Ext))
				{
					const FDateTime DiskTime = IFileManager::Get().GetTimeStamp(*Filename);
					if (DiskTime > InOutNewestDiskAssetUtc)
					{
						InOutNewestDiskAssetUtc = DiskTime;
					}
				}
			}
		}
	}

	FPieLifecycleReadinessReport AuditPieLifecycleAndPackageSyncOptics(
		AActor* OptionalTargetActor,
		const FString& OptionalVerificationArtifactDir,
		bool bFailOnDirtyReferencedPackages,
		UObject* OptionalWorldContext)
	{
		using namespace PieLifecycleInternal;

		FPieLifecycleReadinessReport Report;
		UWorld* World = nullptr;
		if (IsValid(OptionalTargetActor) && !OptionalTargetActor->HasAnyFlags(RF_ClassDefaultObject | RF_ArchetypeObject))
		{
			World = OptionalTargetActor->GetWorld();
		}
		if (!World && IsValid(OptionalWorldContext))
		{
			World = Cast<UWorld>(OptionalWorldContext);
			if (!World) World = OptionalWorldContext->GetWorld();
		}
#if WITH_EDITOR
		if (!World && GEditor)
		{
			for (const FWorldContext& Ctx : GEditor->GetWorldContexts())
			{
				if (Ctx.WorldType == EWorldType::PIE && Ctx.World())
				{
					World = Ctx.World();
					break;
				}
			}
			if (!World)
			{
				World = GEditor->GetEditorWorldContext().World();
			}
		}
#endif

		if (!World && !IsValid(OptionalTargetActor))
		{
			Report.FailureCode = TEXT("PIE_SYNC_INVALID_WORLD_OR_TARGET");
			Report.FailureCodes.Add(Report.FailureCode);
			Report.SummaryLog = TEXT("[ADO PieLifecycleSync] Could not resolve a valid UWorld or TargetActor.");
			return Report;
		}

		Report.TargetScopeName = IsValid(OptionalTargetActor)
			? OptionalTargetActor->GetName()
			: (World ? World->GetName() : TEXT("None"));

		TArray<AActor*> AuditedActors;
		if (IsValid(OptionalTargetActor))
		{
			AuditedActors.Add(OptionalTargetActor);
			TArray<AActor*> Attached;
			OptionalTargetActor->GetAttachedActors(Attached, false, true);
			for (AActor* Child : Attached)
			{
				if (IsValid(Child)) AuditedActors.AddUnique(Child);
			}
		}
		else if (World)
		{
			for (TActorIterator<AActor> It(World); It; ++It)
			{
				if (IsValid(*It) && !It->HasAnyFlags(RF_ClassDefaultObject | RF_ArchetypeObject))
				{
					AuditedActors.Add(*It);
				}
			}
		}
		Report.InspectedActorCount = AuditedActors.Num();

		TSet<UPackage*> ReferencedGamePackages;
		FDateTime NewestDiskAssetUtc = FDateTime::MinValue();
		if (World && !IsValid(OptionalTargetActor))
		{
			RegisterGamePackageIfValid(World, ReferencedGamePackages, NewestDiskAssetUtc);
		}

		for (AActor* Act : AuditedActors)
		{
			if (!IsValid(Act)) continue;
			RegisterGamePackageIfValid(Act->GetClass(), ReferencedGamePackages, NewestDiskAssetUtc);

			TInlineComponentArray<USkinnedMeshComponent*> SkinnedComps(Act);
			USkinnedMeshComponent* PrimaryBodyLeader = nullptr;

			// Track duplicate visible component assets stacked at the same attachment/location on the same actor
			struct FSeenCompPlacement
			{
				FString CompName;
				const USceneComponent* AttachParent = nullptr;
				FName AttachSocket = NAME_None;
				FVector BoundsOrigin = FVector::ZeroVector;
			};
			TMap<const USkinnedAsset*, TArray<FSeenCompPlacement>> SeenVisibleAssetComp;

			for (USkinnedMeshComponent* Sk : SkinnedComps)
			{
				if (!IsValid(Sk)) continue;
				USkinnedAsset* Asset = Sk->GetSkinnedAsset();
				RegisterGamePackageIfValid(Asset, ReferencedGamePackages, NewestDiskAssetUtc);

				for (int32 m = 0; m < Sk->GetNumMaterials(); ++m)
				{
					if (UMaterialInterface* Mat = Sk->GetMaterial(m))
					{
						RegisterGamePackageIfValid(Mat, ReferencedGamePackages, NewestDiskAssetUtc);
						TArray<UTexture*> UsedTex;
						Mat->GetUsedTextures(UsedTex);
						for (UTexture* T : UsedTex)
						{
							RegisterGamePackageIfValid(T, ReferencedGamePackages, NewestDiskAssetUtc);
						}
					}
				}

				if (USkeletalMesh* SkMesh = Cast<USkeletalMesh>(Asset))
				{
					RegisterGamePackageIfValid(SkMesh->GetSkeleton(), ReferencedGamePackages, NewestDiskAssetUtc);
					RegisterGamePackageIfValid(SkMesh->GetPhysicsAsset(), ReferencedGamePackages, NewestDiskAssetUtc);
					if (*SkMesh->GetPostProcessAnimBlueprint() != nullptr)
					{
						RegisterGamePackageIfValid(*SkMesh->GetPostProcessAnimBlueprint(), ReferencedGamePackages, NewestDiskAssetUtc);
					}

					// Check duplicate procedural pp_* bones on FReferenceSkeleton
					const FReferenceSkeleton& Ref = SkMesh->GetRefSkeleton();
					TMap<FString, FString> ProceduralBoneStems;
					struct FProcBoneLocEntry
					{
						FString Name;
						int32 ParentIdx = INDEX_NONE;
						FVector BindLoc = FVector::ZeroVector;
					};
					TArray<FProcBoneLocEntry> ProceduralBoneBindLocs;

					TArray<FTransform> BindCS;
					BindCS.SetNum(Ref.GetNum());
					for (int32 b = 0; b < Ref.GetNum(); ++b)
					{
						const FTransform L = Ref.GetRefBonePose().IsValidIndex(b) ? Ref.GetRefBonePose()[b] : FTransform::Identity;
						const int32 P = Ref.GetParentIndex(b);
						BindCS[b] = (P >= 0 && P < b) ? (L * BindCS[P]) : L;

						const FString BStr = Ref.GetBoneName(b).ToString();
						if (!BStr.StartsWith(TEXT("pp_"), ESearchCase::IgnoreCase)) continue;

						bool bHadNum = false;
						const FString Stem = StripTrailingNumericSuffix(BStr, bHadNum).ToLower();
						if (const FString* PrevBone = ProceduralBoneStems.Find(Stem))
						{
							if (bHadNum || PrevBone->Equals(BStr, ESearchCase::IgnoreCase))
							{
								Report.DuplicateRigArtifacts.AddUnique(
									FString::Printf(TEXT("%s: duplicate procedural bone '%s' vs '%s'"), *SkMesh->GetName(), **PrevBone, *BStr));
							}
						}
						else
						{
							ProceduralBoneStems.Add(Stem, BStr);
						}

						// Also detect two distinct pp_* sibling bones (same ParentIdx!) injected at the exact same 3D bind pivot (< 0.5 mm)
						// without false-flagging zero-offset parent->child procedural helper hierarchies.
						const FVector BindLoc = BindCS[b].GetLocation();
						for (const FProcBoneLocEntry& Existing : ProceduralBoneBindLocs)
						{
							if (Existing.ParentIdx == P && FVector::DistSquared(BindLoc, Existing.BindLoc) < 0.05 * 0.05)
							{
								Report.DuplicateRigArtifacts.AddUnique(
									FString::Printf(TEXT("%s: co-located duplicate procedural bones '%s' & '%s'"), *SkMesh->GetName(), *Existing.Name, *BStr));
							}
						}
						ProceduralBoneBindLocs.Add({ BStr, P, BindLoc });
					}

					// Check duplicate procedural morph targets
					TMap<FString, FString> ProceduralMorphStems;
					for (UMorphTarget* MT : SkMesh->GetMorphTargets())
					{
						if (!IsValid(MT)) continue;
						const FString MName = MT->GetName();
						bool bHadNum = false;
						const FString Stem = StripTrailingNumericSuffix(MName, bHadNum).ToLower();
						if (const FString* PrevM = ProceduralMorphStems.Find(Stem))
						{
							if (PrevM->Equals(MName, ESearchCase::IgnoreCase) || (bHadNum && MName.StartsWith(TEXT("pp_"), ESearchCase::IgnoreCase)))
							{
								Report.DuplicateRigArtifacts.AddUnique(
									FString::Printf(TEXT("%s: duplicate morph target '%s' vs '%s'"), *SkMesh->GetName(), **PrevM, *MName));
							}
						}
						else
						{
							ProceduralMorphStems.Add(Stem, MName);
						}
					}
				}

				if (Sk->IsVisible() && Asset != nullptr)
				{
					TArray<FSeenCompPlacement>& Placements = SeenVisibleAssetComp.FindOrAdd(Asset);
					const FVector CurOrigin = Sk->Bounds.Origin;
					for (const FSeenCompPlacement& Prev : Placements)
					{
						if (Prev.AttachParent == Sk->GetAttachParent() &&
							Prev.AttachSocket == Sk->GetAttachSocketName() &&
							FVector::DistSquared(CurOrigin, Prev.BoundsOrigin) <= 1.0 * 1.0)
						{
							Report.DuplicateRigArtifacts.AddUnique(
								FString::Printf(TEXT("%s: duplicate visible components '%s' & '%s' rendering same asset '%s'"),
									*Act->GetName(), *Prev.CompName, *Sk->GetName(), *Asset->GetName()));
							break;
						}
					}
					Placements.Add({ Sk->GetName(), Sk->GetAttachParent(), Sk->GetAttachSocketName(), CurOrigin });

					if (!Sk->LeaderPoseComponent.IsValid() && ClassifyComponentLayerRank(Sk) == 0 && !PrimaryBodyLeader)
					{
						const FString LowName = Sk->GetName().ToLower();
						if (!LowName.Contains(TEXT("face")) && !LowName.Contains(TEXT("head")))
						{
							PrimaryBodyLeader = Sk;
						}
					}
				}
			}

			// Check modular follower LeaderPoseComponent & tick prerequisite ordering on multi-component characters
			if (PrimaryBodyLeader && SkinnedComps.Num() >= 2)
			{
				const FReferenceSkeleton& BodyRef = PrimaryBodyLeader->GetSkinnedAsset()->GetRefSkeleton();
				for (USkinnedMeshComponent* Sk : SkinnedComps)
				{
					if (!IsValid(Sk) || Sk == PrimaryBodyLeader || !Sk->IsVisible() || !Sk->GetSkinnedAsset()) continue;
					const FString LowComp = Sk->GetName().ToLower();
					// MetaHuman Face/Head intentionally runs its own RigLogic / CopyPoseFromMesh AnimBlueprint rather than LeaderPoseComponent
					if (LowComp.Contains(TEXT("face")) || LowComp.Contains(TEXT("head")) || LowComp.Contains(TEXT("hair")) || LowComp.Contains(TEXT("beard")))
					{
						continue;
					}

					const FReferenceSkeleton& FolRef = Sk->GetSkinnedAsset()->GetRefSkeleton();
					int32 SharedBones = 0;
					for (int32 b = 0; b < FolRef.GetNum(); ++b)
					{
						if (BodyRef.FindBoneIndex(FolRef.GetBoneName(b)) != INDEX_NONE)
						{
							++SharedBones;
						}
					}
					const bool bSharesBodyRig = (FolRef.GetNum() >= 4 && SharedBones * 2 >= FolRef.GetNum());
					if (!bSharesBodyRig) continue;

					if (Sk->LeaderPoseComponent.IsValid())
					{
						USkinnedMeshComponent* Leader = Sk->LeaderPoseComponent.Get();
						// Verify Leader doesn't depend on Follower tick (inverted tick order causes 1-frame pose lag!)
						for (const FTickPrerequisite& Prereq : Leader->PrimaryComponentTick.GetPrerequisites())
						{
							if (Prereq.PrerequisiteObject == Sk)
							{
								Report.UnsyncedFollowerComponents.AddUnique(
									FString::Printf(TEXT("%s.%s (inverted tick prerequisite: leader ticks after follower)"), *Act->GetName(), *Sk->GetName()));
							}
						}
					}
					else
					{
						const USkeletalMeshComponent* FolSkel = Cast<USkeletalMeshComponent>(Sk);
						const bool bHasOwnActiveAnim = FolSkel != nullptr &&
							(FolSkel->GetAnimInstance() != nullptr ||
							 (FolSkel->PostProcessAnimInstance != nullptr && !FolSkel->GetDisablePostProcessBlueprint()));
						if (!bHasOwnActiveAnim)
						{
							Report.UnsyncedFollowerComponents.AddUnique(
								FString::Printf(TEXT("%s.%s (missing LeaderPoseComponent -> '%s')"),
									*Act->GetName(), *Sk->GetName(), *PrimaryBodyLeader->GetName()));
						}
					}
				}
			}
		}

		// Check dirty /Game/ packages
		Report.InspectedGamePackageCount = ReferencedGamePackages.Num();
		for (UPackage* Pkg : ReferencedGamePackages)
		{
			if (Pkg && Pkg->IsDirty())
			{
				Report.DirtyUnsavedPackageNames.AddUnique(Pkg->GetName());
			}
		}
		Report.DirtyUnsavedPackageCount = Report.DirtyUnsavedPackageNames.Num();

		// Check stale cached verification PNG/JSON artifacts against newest on-disk .uasset write timestamp
		if (!OptionalVerificationArtifactDir.IsEmpty() && IFileManager::Get().DirectoryExists(*OptionalVerificationArtifactDir))
		{
			// If no /Game/ packages were on disk yet, also scan project Content/*.uasset timestamps as baseline if available
			if (NewestDiskAssetUtc == FDateTime::MinValue())
			{
				TArray<FString> ContentAssets;
				IFileManager::Get().FindFilesRecursive(ContentAssets, *FPaths::ProjectContentDir(), TEXT("*.uasset"), true, false, false);
				for (const FString& AssetFile : ContentAssets)
				{
					const FDateTime T = IFileManager::Get().GetTimeStamp(*AssetFile);
					if (T > NewestDiskAssetUtc) NewestDiskAssetUtc = T;
				}
			}

			if (NewestDiskAssetUtc > FDateTime::MinValue())
			{
				TArray<FString> ArtifactFiles;
				IFileManager::Get().FindFiles(ArtifactFiles, *(OptionalVerificationArtifactDir / TEXT("*.png")), true, false);
				TArray<FString> JsonFiles;
				IFileManager::Get().FindFiles(JsonFiles, *(OptionalVerificationArtifactDir / TEXT("*.json")), true, false);
				ArtifactFiles.Append(JsonFiles);

				for (const FString& RelName : ArtifactFiles)
				{
					const FString FullPath = OptionalVerificationArtifactDir / RelName;
					const FDateTime ArtTime = IFileManager::Get().GetTimeStamp(*FullPath);
					if (ArtTime > FDateTime::MinValue() && (ArtTime + FTimespan::FromSeconds(1.0)) < NewestDiskAssetUtc)
					{
						Report.StaleVerificationFiles.Add(RelName);
					}
				}
			}
		}
		Report.StaleVerificationFileCount = Report.StaleVerificationFiles.Num();

		// Check AController IgnoreLookInput / IgnoreMoveInput counter leaks
		TSet<const AController*> CheckedControllers;
		auto CheckController = [&](const AController* Ctrl)
		{
			if (!IsValid(Ctrl) || CheckedControllers.Contains(Ctrl)) return;
			CheckedControllers.Add(Ctrl);
			const bool bLookLocked = Ctrl->IsLookInputIgnored();
			const bool bMoveLocked = Ctrl->IsMoveInputIgnored();
			if (bLookLocked || bMoveLocked)
			{
				Report.LockedInputControllerCount++;
				Report.ControllerInputWarnings.Add(
					FString::Printf(TEXT("%s (LookIgnored=%s, MoveIgnored=%s)"),
						*Ctrl->GetName(),
						bLookLocked ? TEXT("true") : TEXT("false"),
						bMoveLocked ? TEXT("true") : TEXT("false")));
			}
		};

		if (const APawn* TargetPawn = Cast<APawn>(OptionalTargetActor))
		{
			CheckController(TargetPawn->GetController());
		}
		if (World)
		{
			for (FConstControllerIterator It = World->GetControllerIterator(); It; ++It)
			{
				CheckController(It->Get());
			}
		}

		Report.DuplicateRigArtifactCount = Report.DuplicateRigArtifacts.Num();
		Report.UnsyncedFollowerComponentCount = Report.UnsyncedFollowerComponents.Num();

		// Evaluate failure gates
		auto AddFailure = [&](const TCHAR* Code)
		{
			Report.FailureCodes.AddUnique(Code);
			if (Report.FailureCode == TEXT("NONE"))
			{
				Report.FailureCode = Code;
			}
		};

		if (bFailOnDirtyReferencedPackages && Report.DirtyUnsavedPackageCount > 0)
		{
			AddFailure(TEXT("PIE_DIRTY_UNSAVED_GAME_PACKAGES"));
		}
		if (Report.StaleVerificationFileCount > 0)
		{
			AddFailure(TEXT("PIE_STALE_VERIFICATION_ARTIFACTS"));
		}
		if (Report.DuplicateRigArtifactCount > 0)
		{
			AddFailure(TEXT("PIE_NON_IDEMPOTENT_DUPLICATE_RIG_ARTIFACTS"));
		}
		if (Report.UnsyncedFollowerComponentCount > 0)
		{
			AddFailure(TEXT("PIE_FOLLOWER_MISSING_LEADER_POSE_SYNC"));
		}
		if (Report.LockedInputControllerCount > 0)
		{
			AddFailure(TEXT("PIE_CONTROLLER_INPUT_LOCK_LEAK"));
		}

		Report.bPassed = (Report.FailureCodes.Num() == 0);
		{
			const FOpticsJsonMetric Metrics[] = {
				FOpticsJsonMetric::Str(TEXT("targetScopeName"), Report.TargetScopeName),
				FOpticsJsonMetric::Number(TEXT("inspectedActorCount"), Report.InspectedActorCount),
				FOpticsJsonMetric::Number(TEXT("inspectedGamePackageCount"), Report.InspectedGamePackageCount),
				FOpticsJsonMetric::Number(TEXT("dirtyUnsavedPackageCount"), Report.DirtyUnsavedPackageCount),
				FOpticsJsonMetric::Number(TEXT("staleVerificationFileCount"), Report.StaleVerificationFileCount),
				FOpticsJsonMetric::Number(TEXT("duplicateRigArtifactCount"), Report.DuplicateRigArtifactCount),
				FOpticsJsonMetric::Number(TEXT("unsyncedFollowerComponentCount"), Report.UnsyncedFollowerComponentCount),
				FOpticsJsonMetric::Number(TEXT("lockedInputControllerCount"), Report.LockedInputControllerCount)
			};
			Report.SummaryJson = BuildOpticsSummaryJson(
				TEXT("AuditPieLifecycleAndPackageSyncOptics"),
				Report.bPassed,
				Report.FailureCode,
				Report.FailureCodes,
				Metrics,
				TArrayView<const FOpticsVertexOffender>(),
				0);
		}
		Report.SummaryLog = FString::Printf(
			TEXT("[ADO PieLifecycleSync] Scope=%s (%d actors, %d /Game/ pkgs): %s | DirtyPkgs=%d StaleFiles=%d DupRig=%d UnsyncedFollowers=%d LockedControllers=%d"),
			*Report.TargetScopeName,
			Report.InspectedActorCount,
			Report.InspectedGamePackageCount,
			Report.bPassed ? TEXT("PASS") : *FString::Join(Report.FailureCodes, TEXT("+")),
			Report.DirtyUnsavedPackageCount,
			Report.StaleVerificationFileCount,
			Report.DuplicateRigArtifactCount,
			Report.UnsyncedFollowerComponentCount,
			Report.LockedInputControllerCount);

		return Report;
	}
}

#endif // ADO_WITH_INTRAMESH_DYNAMICS_OPTICS
