// Copyright 2026 Solarian Industries LLC. All Rights Reserved.

#include "ADO/ADO_MorphologyOptics.h"

#if ADO_WITH_MORPHOLOGY_OPTICS

#include "ADO/ADO_OpticsShared.h"
#include "ADO/ADO_PngStrip.h"
#include "ADO/ADO_RhiGuards.h"
#include "ADO/ADO_Types.h"

#include "Animation/AnimSequenceBase.h"
#include "Animation/AnimSingleNodeInstance.h"
#include "Animation/MorphTarget.h"
#include "AnimationRuntime.h"
#include "Components/PrimitiveComponent.h"
#include "Components/SkeletalMeshComponent.h"
#include "Components/SkinnedMeshComponent.h"
#include "Components/StaticMeshComponent.h"
#include "Engine/SkeletalMesh.h"
#include "Engine/SkinnedAsset.h"
#include "Engine/StaticMesh.h"
#include "Engine/World.h"
#include "GameFramework/Actor.h"
#include "HAL/FileManager.h"
#include "Misc/Paths.h"
#include "Misc/ScopeExit.h"
#include "PreviewScene.h"
#include "Rendering/SkeletalMeshLODRenderData.h"
#include "Rendering/SkeletalMeshRenderData.h"
#include "Rendering/SkinWeightVertexBuffer.h"

namespace ADO_NS
{
	namespace MorphologyOpticsInternal
	{
		struct FSeg2D
		{
			FVector2D A = FVector2D::ZeroVector;
			FVector2D B = FVector2D::ZeroVector;
		};

		static bool IsArmChainBoneName(const FString& InName)
		{
			const FString Low = InName.ToLower();
			if (Low.Contains(TEXT("clavicle")) || Low.Contains(TEXT("pec")) || Low.Contains(TEXT("breast")) || Low.Contains(TEXT("scapula")))
			{
				return false;
			}
			return Low.Contains(TEXT("upperarm")) ||
				Low.Contains(TEXT("lowerarm")) ||
				Low.Contains(TEXT("forearm")) ||
				Low.Contains(TEXT("hand")) ||
				Low.Contains(TEXT("wrist")) ||
				Low.Contains(TEXT("elbow")) ||
				Low.Contains(TEXT("thumb")) ||
				Low.Contains(TEXT("index")) ||
				Low.Contains(TEXT("middle")) ||
				Low.Contains(TEXT("ring")) ||
				Low.Contains(TEXT("pinky")) ||
				Low.Contains(TEXT("finger"));
		}

		static void BuildArmVertexMask(
			const USkinnedMeshComponent* SkinnedComp,
			int32 LodIdx,
			int32 NumVerts,
			TBitArray<>& OutIsArmVert)
		{
			OutIsArmVert.Init(false, FMath::Max(NumVerts, 0));
			if (!SkinnedComp || NumVerts <= 0) return;
			const USkinnedAsset* SkAsset = SkinnedComp->GetSkinnedAsset();
			const FSkeletalMeshRenderData* RD = SkinnedComp->GetSkeletalMeshRenderData();
			if (!SkAsset || !RD || !RD->LODRenderData.IsValidIndex(LodIdx)) return;

			const FReferenceSkeleton& RefSkel = SkAsset->GetRefSkeleton();
			const int32 NumBones = RefSkel.GetNum();
			TBitArray<> BoneIsArm(false, NumBones);
			for (int32 b = 0; b < NumBones; ++b)
			{
				int32 Cur = b;
				int32 Hop = 0;
				while (Cur >= 0 && Cur < NumBones && Hop++ < NumBones)
				{
					if (IsArmChainBoneName(RefSkel.GetBoneName(Cur).ToString()))
					{
						BoneIsArm[b] = true;
						break;
					}
					Cur = RefSkel.GetParentIndex(Cur);
				}
			}

			const FSkeletalMeshLODRenderData& LodRD = RD->LODRenderData[LodIdx];
			const FSkinWeightVertexBuffer* SW = SkinnedComp->GetSkinWeightBuffer(LodIdx);
			if (!SW || !IsSkinWeightsCPUAccessible(SW, static_cast<uint32>(NumVerts))) return;
			const int32 MaxInf = static_cast<int32>(SW->GetMaxBoneInfluences());

			for (const FSkelMeshRenderSection& Sec : LodRD.RenderSections)
			{
				if (Sec.bDisabled) continue;
				const uint32 EndV = FMath::Min<uint32>(Sec.BaseVertexIndex + Sec.NumVertices, static_cast<uint32>(NumVerts));
				for (uint32 v = Sec.BaseVertexIndex; v < EndV; ++v)
				{
					float ArmW = 0.0f;
					for (int32 inf = 0; inf < MaxInf; ++inf)
					{
						const uint16 RawW = SW->GetBoneWeight(v, inf);
						if (RawW == 0) continue;
						const uint32 LocBone = SW->GetBoneIndex(v, inf);
						if (Sec.BoneMap.IsValidIndex(static_cast<int32>(LocBone)))
						{
							const int32 RefBone = static_cast<int32>(Sec.BoneMap[LocBone]);
							if (RefBone >= 0 && RefBone < NumBones && BoneIsArm[RefBone])
							{
								ArmW += static_cast<float>(RawW) / 65535.0f;
							}
						}
					}
					if (ArmW >= 0.45f)
					{
						OutIsArmVert[static_cast<int32>(v)] = true;
					}
				}
			}
		}

		// Intersects triangle (P0, P1, P2) in local (Lat, Fwd, Elev) coordinates against coordinate plane Coord[Axis] == PlaneVal
		// and outputs segment in the remaining 2D plane:
		//   Axis == 2 (Horizontal Elev == PlaneVal) -> 2D (X = Lat, Y = Fwd)
		//   Axis == 0 (Sagittal   Lat  == PlaneVal) -> 2D (X = Fwd, Y = Elev)
		static bool SliceTriangleWithAxisPlane(
			const FVector& P0,
			const FVector& P1,
			const FVector& P2,
			int32 Axis,
			double PlaneVal,
			FSeg2D& OutSeg)
		{
			const FVector Pts[3] = { P0, P1, P2 };
			const double D[3] = {
				Pts[0][Axis] - PlaneVal,
				Pts[1][Axis] - PlaneVal,
				Pts[2][Axis] - PlaneVal
			};
			FVector2D Hits[3];
			int32 NumHits = 0;
			auto Project2D = [Axis](const FVector& V) -> FVector2D
			{
				return (Axis == 2) ? FVector2D(V.X, V.Y) : FVector2D(V.Y, V.Z);
			};

			for (int32 e = 0; e < 3; ++e)
			{
				const int32 n = (e + 1) % 3;
				const double De = D[e];
				const double Dn = D[n];
				if (FMath::Abs(De) <= 1.0e-7 && FMath::Abs(Dn) <= 1.0e-7)
				{
					continue;
				}
				if ((De <= 0.0 && Dn >= 0.0) || (De >= 0.0 && Dn <= 0.0))
				{
					const double Denom = De - Dn;
					const double T = (FMath::Abs(Denom) > 1.0e-9) ? FMath::Clamp(De / Denom, 0.0, 1.0) : 0.0;
					const FVector2D Cand = Project2D(FMath::Lerp(Pts[e], Pts[n], T));
					bool bDup = false;
					for (int32 h = 0; h < NumHits; ++h)
					{
						if (FVector2D::DistSquared(Cand, Hits[h]) <= 1.0e-8)
						{
							bDup = true;
							break;
						}
					}
					if (!bDup && NumHits < 3)
					{
						Hits[NumHits++] = Cand;
					}
				}
			}
			if (NumHits >= 2 && FVector2D::DistSquared(Hits[0], Hits[1]) > 1.0e-7)
			{
				OutSeg.A = Hits[0];
				OutSeg.B = Hits[1];
				return true;
			}
			return false;
		}

		// Welds 2D segment endpoints within WeldTolCm using a 9-neighbor 2D spatial grid and extracts connected polyline chains.
		static void ChainSegments2D(
			const TArray<FSeg2D>& Segments,
			double WeldTolCm,
			TArray<TArray<FVector2D>>& OutChains)
		{
			OutChains.Reset();
			if (Segments.IsEmpty()) return;

			const double CellCm = FMath::Max(WeldTolCm * 2.0, 0.05);
			const double TolSq = WeldTolCm * WeldTolCm;
			TMap<FIntPoint, TArray<int32, TInlineAllocator<4>>> Grid;
			TArray<FVector2D> Nodes;

			auto FindOrAddNode = [&](const FVector2D& Pt) -> int32
			{
				const FIntPoint Base(FMath::FloorToInt(Pt.X / CellCm), FMath::FloorToInt(Pt.Y / CellCm));
				int32 BestIdx = INDEX_NONE;
				double BestD2 = TolSq;
				for (int32 dy = -1; dy <= 1; ++dy)
				{
					for (int32 dx = -1; dx <= 1; ++dx)
					{
						if (const auto* Bucket = Grid.Find(Base + FIntPoint(dx, dy)))
						{
							for (int32 Cand : *Bucket)
							{
								const double D2 = FVector2D::DistSquared(Pt, Nodes[Cand]);
								if (D2 <= BestD2)
								{
									BestD2 = D2;
									BestIdx = Cand;
								}
							}
						}
					}
				}
				if (BestIdx == INDEX_NONE)
				{
					BestIdx = Nodes.Add(Pt);
					Grid.FindOrAdd(Base).Add(BestIdx);
				}
				return BestIdx;
			};

			struct FGraphEdge { int32 U = 0; int32 V = 0; bool bUsed = false; };
			TArray<FGraphEdge> Edges;
			TArray<TArray<int32, TInlineAllocator<4>>> Adj;
			for (const FSeg2D& Seg : Segments)
			{
				if (!FMath::IsFinite(Seg.A.X) || !FMath::IsFinite(Seg.A.Y) ||
					!FMath::IsFinite(Seg.B.X) || !FMath::IsFinite(Seg.B.Y))
				{
					continue;
				}
				const int32 U = FindOrAddNode(Seg.A);
				const int32 V = FindOrAddNode(Seg.B);
				if (U == V) continue;
				if (Adj.Num() < Nodes.Num()) Adj.SetNum(Nodes.Num());
				bool bDupEdge = false;
				for (int32 EI : Adj[U])
				{
					if ((Edges[EI].U == U && Edges[EI].V == V) || (Edges[EI].U == V && Edges[EI].V == U))
					{
						bDupEdge = true;
						break;
					}
				}
				if (bDupEdge) continue;
				const int32 EIdx = Edges.Add({ U, V, false });
				Adj[U].Add(EIdx);
				Adj[V].Add(EIdx);
			}
			if (Edges.IsEmpty()) return;

			auto WalkFrom = [&](int32 StartNode, int32 FirstEdgeIdx, TArray<int32>& OutNodeChain)
			{
				OutNodeChain.Reset();
				OutNodeChain.Add(StartNode);
				int32 Cur = StartNode;
				int32 NextEdge = FirstEdgeIdx;
				while (NextEdge != INDEX_NONE)
				{
					Edges[NextEdge].bUsed = true;
					const int32 Next = (Edges[NextEdge].U == Cur) ? Edges[NextEdge].V : Edges[NextEdge].U;
					OutNodeChain.Add(Next);
					const FVector2D InDir = (Nodes[Next] - Nodes[Cur]).GetSafeNormal();
					Cur = Next;
					NextEdge = INDEX_NONE;
					double BestDot = -2.0;
					if (Adj.IsValidIndex(Cur))
					{
						for (int32 CandE : Adj[Cur])
						{
							if (Edges[CandE].bUsed) continue;
							const int32 Other = (Edges[CandE].U == Cur) ? Edges[CandE].V : Edges[CandE].U;
							const FVector2D OutDir = (Nodes[Other] - Nodes[Cur]).GetSafeNormal();
							const double Dot = FVector2D::DotProduct(InDir, OutDir);
							if (Dot > BestDot)
							{
								BestDot = Dot;
								NextEdge = CandE;
							}
						}
					}
				}
			};

			// Walk degree-1 open endpoints first, then closed loops
			for (int32 Pass = 0; Pass < 2; ++Pass)
			{
				for (int32 n = 0; n < Adj.Num(); ++n)
				{
					int32 UnusedDeg = 0;
					int32 FirstUnusedE = INDEX_NONE;
					for (int32 EI : Adj[n])
					{
						if (!Edges[EI].bUsed)
						{
							++UnusedDeg;
							if (FirstUnusedE == INDEX_NONE) FirstUnusedE = EI;
						}
					}
					if (FirstUnusedE == INDEX_NONE) continue;
					if (Pass == 0 && UnusedDeg != 1) continue;

					TArray<int32> NodeIds;
					WalkFrom(n, FirstUnusedE, NodeIds);
					if (NodeIds.Num() >= 3)
					{
						TArray<FVector2D>& Poly = OutChains.AddDefaulted_GetRef();
						Poly.Reserve(NodeIds.Num());
						for (int32 Id : NodeIds) Poly.Add(Nodes[Id]);
					}
				}
			}
		}

		// Upper convex hull of points sorted by X (Monotone Chain) returning max Y_hull(X_i) - Y_i deficit (cm)
		static double ComputeMaxConcaveDeficitBelowUpperHullCm(const TArray<FVector2D>& SortedByX)
		{
			if (SortedByX.Num() < 4) return 0.0;
			TArray<FVector2D> Upper;
			Upper.Reserve(SortedByX.Num());
			// Cross((B - A), (C - A)) >= 0 means left/upward turn -> pop so Upper stays concave-down (upper envelope)
			for (const FVector2D& P : SortedByX)
			{
				while (Upper.Num() >= 2)
				{
					const FVector2D& A = Upper[Upper.Num() - 2];
					const FVector2D& B = Upper[Upper.Num() - 1];
					const double Cross = (B.X - A.X) * (P.Y - A.Y) - (B.Y - A.Y) * (P.X - A.X);
					if (Cross >= -1.0e-7)
					{
						Upper.Pop(EAllowShrinking::No);
					}
					else
					{
						break;
					}
				}
				Upper.Add(P);
			}
			if (Upper.Num() < 2) return 0.0;

			double MaxDeficit = 0.0;
			int32 SegIdx = 0;
			for (const FVector2D& P : SortedByX)
			{
				while (SegIdx + 1 < Upper.Num() - 1 && Upper[SegIdx + 1].X < P.X)
				{
					++SegIdx;
				}
				const FVector2D& H0 = Upper[SegIdx];
				const FVector2D& H1 = Upper[FMath::Min(SegIdx + 1, Upper.Num() - 1)];
				const double DX = H1.X - H0.X;
				const double T = (FMath::Abs(DX) > 1.0e-6) ? FMath::Clamp((P.X - H0.X) / DX, 0.0, 1.0) : 0.0;
				const double HullY = FMath::Lerp(H0.Y, H1.Y, T);
				// Perpendicular distance to upper hull chord (handles sloped lateral walls without vertical exaggeration!)
				const FVector2D ChordDir = (H1 - H0).GetSafeNormal();
				const FVector2D OutNormal(-ChordDir.Y, ChordDir.X); // Points toward +Y when H1.X > H0.X
				MaxDeficit = FMath::Max(MaxDeficit, (ChordDir.IsNearlyZero()) ? (HullY - P.Y) : FVector2D::DotProduct(H0 - P, OutNormal));
			}
			return FMath::Max(0.0, MaxDeficit);
		}

		struct FSingleStateSliceViz
		{
			TArray<FVector2D> HorizTorsoLoop;   // (Lat, Fwd)
			TArray<FVector2D> LeftSagChain;     // (Fwd, Elev)
			TArray<FVector2D> RightSagChain;    // (Fwd, Elev)
			FVector2D LeftBaseMid = FVector2D::ZeroVector;
			FVector2D LeftApexTip = FVector2D::ZeroVector;
			FVector2D RightBaseMid = FVector2D::ZeroVector;
			FVector2D RightApexTip = FVector2D::ZeroVector;
			double ApexElev = 0.0;
		};

		static bool ComposeMorphologyStripPng(
			const FString& OutputPngPath,
			int32 PanelResIn,
			const TArray<FSingleStateSliceViz>& TierVizList,
			const FMorphologyOpticsReport& Report)
		{
			const int32 PanelRes = FMath::Clamp(PanelResIn, 192, 1024);
			const int32 FooterH = 68;
			const int32 CanvasW = PanelRes * 4;
			const int32 CanvasH = PanelRes + FooterH;
			TArray<FColor> Canvas;
			Canvas.Init(FColor(18, 21, 26, 255), CanvasW * CanvasH);

			static const FColor TierPalette[6] = {
				FColor(120, 176, 255, 255),
				FColor(72, 228, 240, 255),
				FColor(96, 238, 152, 255),
				FColor(255, 214, 92, 255),
				FColor(255, 142, 76, 255),
				FColor(248, 92, 164, 255)
			};

			// Compute unified bounds across all tiers for 1:1 overlay comparison
			FBox2D HorizBox(ForceInit);
			FBox2D SagBox(ForceInit);
			for (const FSingleStateSliceViz& V : TierVizList)
			{
				for (const FVector2D& P : V.HorizTorsoLoop) HorizBox += P;
				for (const FVector2D& P : V.LeftSagChain) SagBox += P;
				for (const FVector2D& P : V.RightSagChain) SagBox += P;
			}
			if (!HorizBox.bIsValid) HorizBox = FBox2D(FVector2D(-18.0, -14.0), FVector2D(18.0, 18.0));
			if (!SagBox.bIsValid) SagBox = FBox2D(FVector2D(-14.0, -20.0), FVector2D(18.0, 25.0));

			auto PlotPolylinePanel = [&](int32 PanelIdx, const FBox2D& DataBox, bool bFlipYDown, auto GetChainFn, bool bDrawSplayVectors)
			{
				const int32 X0 = PanelIdx * PanelRes;
				const FVector2D Center = DataBox.GetCenter();
				const FVector2D Size = DataBox.GetSize();
				const double Span = FMath::Max3(Size.X, Size.Y, 12.0) * 1.18;
				const double Scale = static_cast<double>(PanelRes - 36) / Span;
				const int32 CX = X0 + PanelRes / 2;
				const int32 CY = PanelRes / 2 + 8;

				DrawLineSegment(Canvas, CanvasW, CanvasH, X0 + 12, CY, X0 + PanelRes - 12, CY, FColor(34, 40, 50, 255), 1);
				DrawLineSegment(Canvas, CanvasW, CanvasH, CX, 26, CX, PanelRes - 10, FColor(34, 40, 50, 255), 1);

				auto MapPt = [&](const FVector2D& P, int32& OutX, int32& OutY)
				{
					OutX = FMath::Clamp(CX + FMath::RoundToInt((P.X - Center.X) * Scale), X0 + 6, X0 + PanelRes - 7);
					const double DY = (P.Y - Center.Y) * Scale;
					OutY = FMath::Clamp(CY + FMath::RoundToInt(bFlipYDown ? DY : -DY), 24, PanelRes - 7);
				};

				for (int32 ti = 0; ti < TierVizList.Num(); ++ti)
				{
					const FColor Col = TierPalette[ti % 6];
					const TArray<FVector2D>& Poly = GetChainFn(TierVizList[ti]);
					for (int32 k = 0; k + 1 < Poly.Num(); ++k)
					{
						if (FVector2D::DistSquared(Poly[k], Poly[k + 1]) > 36.0) continue;
						int32 AX = 0, AY = 0, BX = 0, BY = 0;
						MapPt(Poly[k], AX, AY);
						MapPt(Poly[k + 1], BX, BY);
						DrawLineSegment(Canvas, CanvasW, CanvasH, AX, AY, BX, BY, Col, (ti == TierVizList.Num() - 1) ? 2 : 1);
					}
					if (bDrawSplayVectors && ti == TierVizList.Num() - 1)
					{
						const FSingleStateSliceViz& LV = TierVizList[ti];
						if (!LV.LeftApexTip.IsNearlyZero())
						{
							int32 BX = 0, BY = 0, TX = 0, TY = 0;
							MapPt(LV.LeftBaseMid, BX, BY);
							MapPt(LV.LeftApexTip, TX, TY);
							DrawLineSegment(Canvas, CanvasW, CanvasH, BX, BY, TX, TY, FColor(255, 215, 84, 255), 2);
						}
						if (!LV.RightApexTip.IsNearlyZero())
						{
							int32 BX = 0, BY = 0, TX = 0, TY = 0;
							MapPt(LV.RightBaseMid, BX, BY);
							MapPt(LV.RightApexTip, TX, TY);
							DrawLineSegment(Canvas, CanvasW, CanvasH, BX, BY, TX, TY, FColor(255, 215, 84, 255), 2);
						}
					}
				}
			};

			// Panel 1: Arm-free horizontal torso loop (+Y = +Fwd downward toward viewer)
			PlotPolylinePanel(0, HorizBox, /*bFlipYDown=*/true,
				[](const FSingleStateSliceViz& V) -> const TArray<FVector2D>& { return V.HorizTorsoLoop; }, true);
			// Panel 2: Left sagittal double-valued overhang chain (+X = +Fwd, +Y = +Elev upward)
			PlotPolylinePanel(1, SagBox, /*bFlipYDown=*/false,
				[](const FSingleStateSliceViz& V) -> const TArray<FVector2D>& { return V.LeftSagChain; }, false);
			// Panel 3: Right sagittal double-valued overhang chain
			PlotPolylinePanel(2, SagBox, /*bFlipYDown=*/false,
				[](const FSingleStateSliceViz& V) -> const TArray<FVector2D>& { return V.RightSagChain; }, false);

			// Panel 4: Continuum volume bars & metric readout
			const int32 P4X0 = PanelRes * 3;
			float MaxVolMl = FMath::Max(Report.TotalMoundVolumeMl, 10.0f);
			for (const FMorphContinuumTierSample& TS : Report.ContinuumTiers)
			{
				MaxVolMl = FMath::Max(MaxVolMl, TS.TotalMoundVolumeMl);
			}
			const int32 NumBars = FMath::Max(Report.ContinuumTiers.Num(), 1);
			const int32 BarAreaTop = 40;
			const int32 BarAreaBottom = PanelRes / 2 + 24;
			const int32 AvailBarW = PanelRes - 36;
			const int32 StepW = FMath::Max(AvailBarW / NumBars, 4);
			for (int32 bi = 0; bi < Report.ContinuumTiers.Num(); ++bi)
			{
				const FMorphContinuumTierSample& TS = Report.ContinuumTiers[bi];
				const float Frac = FMath::Clamp(TS.TotalMoundVolumeMl / FMath::Max(MaxVolMl * 1.12f, 1.0f), 0.03f, 1.0f);
				const int32 BX0 = P4X0 + 18 + bi * StepW + 1;
				const int32 BX1 = FMath::Min(BX0 + FMath::Max(StepW - 3, 2), P4X0 + PanelRes - 12);
				if (BX0 > BX1) continue;
				const int32 BY0 = BarAreaBottom - FMath::RoundToInt(Frac * static_cast<float>(BarAreaBottom - BarAreaTop));
				const FColor BCol = TierPalette[bi % 6];
				for (int32 yy = BY0; yy <= BarAreaBottom; ++yy)
				{
					for (int32 xx = BX0; xx <= BX1; ++xx)
					{
						Canvas[yy * CanvasW + xx] = BCol;
					}
				}
				DrawBitmapText(Canvas, CanvasW, CanvasH,
					FString::Printf(TEXT("%.0f"), TS.TotalMoundVolumeMl),
					BX0, FMath::Max(26, BY0 - 10), FColor(232, 238, 246, 255), 1);
			}

			int32 InfoY = BarAreaBottom + 16;
			auto DrawMetricRow = [&](const FString& Txt, bool bBad)
			{
				if (InfoY + 12 >= PanelRes - 4) return;
				DrawBitmapText(Canvas, CanvasW, CanvasH, Txt, P4X0 + 12, InfoY,
					bBad ? FColor(255, 108, 108, 255) : FColor(210, 222, 236, 255), 1);
				InfoY += 15;
			};
			DrawMetricRow(FString::Printf(TEXT("SPLAY: %.1f DEG"), Report.BilateralApexSplayAngleDeg),
				Report.FailureCodes.Contains(TEXT("MORPH_EXCESSIVE_LATERAL_APEX_SPLAY")));
			DrawMetricRow(FString::Printf(TEXT("BOTTOM PLANK: %.1f MM"), Report.BottomFlatPlankSpanMm),
				Report.FailureCodes.Contains(TEXT("MORPH_FLAT_HORIZONTAL_UNDERSIDE_PLANK")));
			DrawMetricRow(FString::Printf(TEXT("UPPER KINK: %.1f DEG"), Report.UpperBoundaryC1KinkDeg),
				Report.FailureCodes.Contains(TEXT("MORPH_UPPER_PECTORAL_C1_SLOPE_KINK")));
			DrawMetricRow(FString::Printf(TEXT("BEAK ANGLE: %.1f DEG"), Report.ApexSagittalBeakAngleDeg),
				Report.FailureCodes.Contains(TEXT("MORPH_SAGITTAL_SKI_RAMP_BEAK")));
			DrawMetricRow(FString::Printf(TEXT("DENT: %.2f MM  HALO: %d"), Report.IntraMoundConcaveDentMm, Report.PeripheralGhostHaloInflectionCount),
				Report.FailureCodes.Contains(TEXT("MORPH_INTRA_MOUND_CONCAVE_SADDLE_DENT")) ||
				Report.FailureCodes.Contains(TEXT("MORPH_PERIPHERAL_SIDE_CURVE_DEFLATION")));
			DrawMetricRow(FString::Printf(TEXT("UP:LP %.2f BULGE %.1fMM BW %.1fCM"), Report.UpperPoleFraction, Report.UpperPoleShelfBulgeMm, Report.BaseFootprintWidthCm),
				Report.FailureCodes.Contains(TEXT("MORPH_UPPER_POLE_IMPLANT_SHELF_RATIO")));
			DrawMetricRow(FString::Printf(TEXT("IMF DROP: %.2f CM  VOL: %.0f ML"), Report.ImfOverhangDropCm, Report.MeanSingleMoundVolumeMl),
				!Report.bContinuumMonotonic);

			const int32 HdrScale = (PanelRes >= 280) ? 2 : 1;
			for (int32 p = 0; p < 4; ++p)
			{
				DrawRectOutline(Canvas, CanvasW, CanvasH, p * PanelRes, 0, (p + 1) * PanelRes - 1, PanelRes - 1, FColor(58, 66, 82, 255), 2);
			}
			DrawBitmapText(Canvas, CanvasW, CanvasH, TEXT("1 HORIZ LOOP"), 10, 10, FColor(240, 244, 250, 255), HdrScale);
			DrawBitmapText(Canvas, CanvasW, CanvasH, TEXT("2 LEFT SAGITTAL"), PanelRes + 10, 10, FColor(240, 244, 250, 255), HdrScale);
			DrawBitmapText(Canvas, CanvasW, CanvasH, TEXT("3 RIGHT SAGITTAL"), PanelRes * 2 + 10, 10, FColor(240, 244, 250, 255), HdrScale);
			DrawBitmapText(Canvas, CanvasW, CanvasH, TEXT("4 CONTINUUM ML"), PanelRes * 3 + 10, 10, FColor(240, 244, 250, 255), HdrScale);

			const FColor StatusCol = Report.bPassed ? FColor(84, 232, 136, 255) : FColor(255, 96, 96, 255);
			const FString Line1 = FString::Printf(
				TEXT("MORPH OPTICS %s (%s) SPLAY=%.1fDEG PLANK=%.1fMM KINK=%.1fDEG BEAK=%.1fDEG"),
				Report.bPassed ? TEXT("PASS") : TEXT("FAIL"),
				*Report.FailureCode,
				Report.BilateralApexSplayAngleDeg,
				Report.BottomFlatPlankSpanMm,
				Report.UpperBoundaryC1KinkDeg,
				Report.ApexSagittalBeakAngleDeg);
			const FString Line2 = FString::Printf(
				TEXT("DENT=%.2fMM UPLP=%.2f BULGE=%.1fMM BW=%.1fCM VOL=%.0fML(1x=%.0f) TIERS=%d"),
				Report.IntraMoundConcaveDentMm,
				Report.UpperPoleFraction,
				Report.UpperPoleShelfBulgeMm,
				Report.BaseFootprintWidthCm,
				Report.TotalMoundVolumeMl,
				Report.MeanSingleMoundVolumeMl,
				Report.ContinuumTiers.Num());
			const int32 Scale1 = (Line1.Len() * 12 + 28 <= CanvasW) ? 2 : 1;
			const int32 Scale2 = (Line2.Len() * 12 + 28 <= CanvasW) ? 2 : 1;
			DrawBitmapText(Canvas, CanvasW, CanvasH, Line1, 14, PanelRes + 12, StatusCol, Scale1);
			DrawBitmapText(Canvas, CanvasW, CanvasH, Line2, 14, PanelRes + 38, FColor(210, 218, 230, 255), Scale2);

			return SaveColorBufferToPng(OutputPngPath, CanvasW, CanvasH, Canvas);
		}
	}

	FMorphologyOpticsReport AuditAnatomicalCrossSectionsAndContinuumOptics(
		UObject* TargetMeshOrComponent,
		const FMorphologyOpticsConfig& Config)
	{
		FMorphologyOpticsReport Report;
		if (!IsValid(TargetMeshOrComponent))
		{
			Report.FailureCode = TEXT("MORPH_OPTICS_INVALID_TARGET");
			Report.FailureCodes.Add(TEXT("MORPH_OPTICS_INVALID_TARGET"));
			Report.SummaryLog = TEXT("[AgentDataOptics — MorphologyOptics] Failed: TargetMeshOrComponent is null or invalid.");
			return Report;
		}
		if ((TargetMeshOrComponent->IsA<AActor>() || TargetMeshOrComponent->IsA<UActorComponent>()) && TargetMeshOrComponent->IsTemplate())
		{
			Report.FailureCode = TEXT("MORPH_OPTICS_INVALID_TARGET");
			Report.FailureCodes.Add(TEXT("MORPH_OPTICS_INVALID_TARGET"));
			Report.SummaryLog = TEXT("[AgentDataOptics — MorphologyOptics] Failed: rejected CDO/template component or actor.");
			return Report;
		}

		Report.TargetName = TargetMeshOrComponent->GetName();

		TUniquePtr<FPreviewScene> OwnedPreviewScene;
		UPrimitiveComponent* EvalPrim = Cast<UPrimitiveComponent>(TargetMeshOrComponent);
		if (!EvalPrim)
		{
			if (AActor* Act = Cast<AActor>(TargetMeshOrComponent))
			{
				TArray<UPrimitiveComponent*> Prims;
				CollectActorHierarchyPrimitiveComponents(Act, Prims, true);
				int32 BestScore = INT_MIN;
				for (UPrimitiveComponent* P : Prims)
				{
					if (!IsValid(P)) continue;
					if (USkeletalMeshComponent* SkC = Cast<USkeletalMeshComponent>(P); SkC && SkC->GetSkeletalMeshAsset())
					{
						const FString Low = SkC->GetName().ToLower();
						const bool bIsHeadOrHair = Low.Contains(TEXT("face")) || Low.Contains(TEXT("head")) || Low.Contains(TEXT("hair")) || Low.Contains(TEXT("beard"));
						int32 Score = (SkC->IsVisible() ? 10000 : 0) +
							(!bIsHeadOrHair ? 5000 : 0) +
							(!SkC->LeaderPoseComponent.IsValid() ? 2000 : 0) +
							(ClassifyComponentLayerRank(SkC) == 0 ? 1000 : 0) +
							FMath::Min(SkC->GetSkeletalMeshAsset()->GetRefSkeleton().GetNum(), 900);
						if (Score > BestScore)
						{
							BestScore = Score;
							EvalPrim = SkC;
						}
					}
				}
				if (!EvalPrim && Prims.Num() > 0)
				{
					for (UPrimitiveComponent* P : Prims)
					{
						if (IsValid(P) && P->IsVisible()) { EvalPrim = P; break; }
					}
					if (!EvalPrim) EvalPrim = Prims[0];
				}
			}
			else if (USkeletalMesh* RawSkelMesh = Cast<USkeletalMesh>(TargetMeshOrComponent))
			{
				FPreviewScene::ConstructionValues CV;
				CV.SetTransactional(false);
				CV.SetCreatePhysicsScene(false);
				OwnedPreviewScene = MakeUnique<FPreviewScene>(CV);
				AActor* Host = OwnedPreviewScene->GetWorld()->SpawnActor<AActor>();
				USkeletalMeshComponent* SkC = NewObject<USkeletalMeshComponent>(Host, TEXT("MorphAuditTempSkelComp"));
				SkC->SetSkeletalMesh(RawSkelMesh);
				if (Config.ActiveLOD > 0) SkC->SetForcedLOD(Config.ActiveLOD + 1);
				Host->SetRootComponent(SkC);
				SkC->RegisterComponent();
				EvalPrim = SkC;
			}
			else if (UStaticMesh* RawStaticMesh = Cast<UStaticMesh>(TargetMeshOrComponent))
			{
				FPreviewScene::ConstructionValues CV;
				CV.SetTransactional(false);
				CV.SetCreatePhysicsScene(false);
				OwnedPreviewScene = MakeUnique<FPreviewScene>(CV);
				AActor* Host = OwnedPreviewScene->GetWorld()->SpawnActor<AActor>();
				UStaticMeshComponent* SMC = NewObject<UStaticMeshComponent>(Host, TEXT("MorphAuditTempStaticComp"));
				SMC->SetStaticMesh(RawStaticMesh);
				if (Config.ActiveLOD > 0) SMC->ForcedLodModel = Config.ActiveLOD + 1;
				Host->SetRootComponent(SMC);
				SMC->RegisterComponent();
				EvalPrim = SMC;
			}
		}

		if (!IsValid(EvalPrim) || !IsValid(EvalPrim->GetWorld()))
		{
			Report.FailureCode = TEXT("MORPH_OPTICS_INVALID_TARGET");
			Report.FailureCodes.Add(TEXT("MORPH_OPTICS_INVALID_TARGET"));
			Report.SummaryLog = TEXT("[AgentDataOptics — MorphologyOptics] Failed: could not resolve a valid registered mesh component.");
			return Report;
		}

		USkinnedMeshComponent* EvalSkinned = Cast<USkinnedMeshComponent>(EvalPrim);
		USkeletalMeshComponent* EvalSkel = Cast<USkeletalMeshComponent>(EvalPrim);
		const int32 PrevForcedLod = EvalSkinned ? EvalSkinned->GetForcedLOD() : 0;
		TMap<FName, float> SavedMorphCurves;
		if (EvalSkel)
		{
			SavedMorphCurves = EvalSkel->GetMorphTargetCurves();
		}
		if (EvalSkinned && Config.ActiveLOD > 0)
		{
			EvalSkinned->SetForcedLOD(Config.ActiveLOD + 1);
		}

		TWeakObjectPtr<UPrimitiveComponent> WeakPrim(EvalPrim);
		TWeakObjectPtr<USkinnedMeshComponent> WeakSkinned(EvalSkinned);
		TWeakObjectPtr<USkeletalMeshComponent> WeakSkel(EvalSkel);
		const bool bIsOwnedTemp = OwnedPreviewScene.IsValid();

		FSkeletalAuditGuardOptions MorphGuardOpts;
		MorphGuardOpts.bEnableEditorAnimation = true;
		MorphGuardOpts.bSuppressNotifies = true;
		MorphGuardOpts.bDisableURO = false;
		MorphGuardOpts.bUnpauseAnims = false;
		MorphGuardOpts.bForceAlwaysTickPose = false;
		FScopedSkeletalAuditGuard MorphAuditGuard((!bIsOwnedTemp) ? EvalSkel : nullptr, MorphGuardOpts);
		if (bIsOwnedTemp && EvalSkel)
		{
			EvalSkel->bSuppressNotifyEventDispatch = true;
		}

		ON_SCOPE_EXIT
		{
			if (!bIsOwnedTemp)
			{
				if (USkinnedMeshComponent* Sk = WeakSkinned.Get(); IsValid(Sk) && Sk->GetForcedLOD() != PrevForcedLod)
				{
					Sk->SetForcedLOD(PrevForcedLod);
					Sk->UpdateLODStatus();
				}
				if (USkeletalMeshComponent* SkC = WeakSkel.Get(); IsValid(SkC))
				{
					SkC->ClearMorphTargets();
					for (const TPair<FName, float>& KV : SavedMorphCurves)
					{
						SkC->SetMorphTarget(KV.Key, KV.Value, false);
					}
					RefreshComponentMorphCurvesWithoutAnimEval(SkC, /*bAlsoRefreshLeaderFollowers=*/true, /*bFlushEndOfFrame=*/true);
					if (!Config.OptionalOrderedMorphTiersCsv.IsEmpty())
					{
						if (USkeletalMeshComponent* SkC2 = WeakSkel.Get(); IsValid(SkC2))
						{
							if (AActor* OwnerAct = SkC2->GetOwner(); IsValid(OwnerAct))
							{
								TickActorNonSkeletalHelperComponents(OwnerAct, 1.0f / 60.0f);
							}
							if (USkeletalMeshComponent* SkC3 = WeakSkel.Get(); IsValid(SkC3))
							{
								ResetActorClothSimulationsAfterPoseRestore(SkC3->GetOwner(), SkC3);
							}
						}
					}
				}
			}
		};

		// Parse optional MorphTarget continuum tier specification
		struct FTierSpec
		{
			FString Label;
			FName MorphName = NAME_None;
			float Weight = 1.0f;
			bool bKeepCurrentState = false;
		};
		TArray<FTierSpec> TierSpecs;
		if (!Config.OptionalOrderedMorphTiersCsv.IsEmpty() && EvalSkel != nullptr)
		{
			TArray<FString> Tokens;
			Config.OptionalOrderedMorphTiersCsv.ParseIntoArray(Tokens, TEXT(","), true);
			for (FString Tok : Tokens)
			{
				Tok.TrimStartAndEndInline();
				if (Tok.IsEmpty()) continue;
				FString NamePart, WeightPart;
				if (Tok.Split(TEXT(":"), &NamePart, &WeightPart))
				{
					NamePart.TrimStartAndEndInline();
					WeightPart.TrimStartAndEndInline();
					const float W = FCString::Atof(*WeightPart);
					const bool bIsZeroBase = NamePart.Equals(TEXT("Base"), ESearchCase::IgnoreCase) ||
						NamePart.Equals(TEXT("None"), ESearchCase::IgnoreCase);
					TierSpecs.Add({ Tok, bIsZeroBase ? NAME_None : FName(*NamePart), W, false });
				}
				else
				{
					const bool bIsZeroBase = Tok.Equals(TEXT("Base"), ESearchCase::IgnoreCase) ||
						Tok.Equals(TEXT("None"), ESearchCase::IgnoreCase);
					TierSpecs.Add({ Tok, bIsZeroBase ? NAME_None : FName(*Tok), bIsZeroBase ? 0.0f : 1.0f, false });
				}
			}
		}
		if (TierSpecs.IsEmpty())
		{
			TierSpecs.Add({ TEXT("Current"), NAME_None, 1.0f, true });
		}

		// Derive intrinsic character frame (WorldOrigin, LeftAxis, FwdAxis, UpAxis) with anatomical polarity check
		FIntrinsicCharacterFrame CharFrame;
		CharFrame.Origin = EvalPrim->GetComponentLocation();
		CharFrame.UpAxis = EvalPrim->GetComponentTransform().GetUnitAxis(EAxis::Z).GetSafeNormal();
		CharFrame.LeftAxis = EvalPrim->GetComponentTransform().GetUnitAxis(EAxis::X).GetSafeNormal();
		CharFrame.FwdAxis = EvalPrim->GetComponentTransform().GetUnitAxis(EAxis::Y).GetSafeNormal();
		if (CharFrame.UpAxis.IsNearlyZero()) CharFrame.UpAxis = FVector::UpVector;
		if (CharFrame.LeftAxis.IsNearlyZero()) CharFrame.LeftAxis = FVector::ForwardVector;
		if (CharFrame.FwdAxis.IsNearlyZero()) CharFrame.FwdAxis = FVector::RightVector;

		if (EvalSkinned)
		{
			CharFrame = DeriveIntrinsicCharacterFrame(EvalSkinned, /*bAllowRefPoseFallback=*/true);
		}
		const FVector WorldOrigin = CharFrame.Origin;
		const FVector UpAxis = CharFrame.UpAxis;
		const FVector LeftAxis = CharFrame.LeftAxis;
		const FVector FwdAxis = CharFrame.FwdAxis;

		const int32 SafeRes = FMath::Clamp(Config.StripResolution, 192, 1024);
		FCaptureSession Session(EvalPrim->GetWorld(), SafeRes);
		TArray<MorphologyOpticsInternal::FSingleStateSliceViz> AllTierViz;
		AllTierViz.Reserve(TierSpecs.Num());

		struct FSingleTierEvalResult
		{
			bool bValidContour = false;
			int32 ArmExcludedTris = 0;
			int32 HorizSegs = 0;
			int32 LeftSagSegs = 0;
			int32 RightSagSegs = 0;
			float ApexElevCm = 0.0f;
			float SplayDeg = 0.0f;
			float IntraDentMm = 0.0f;
			int32 GhostHaloInflections = 0;
			float LateralWallFlatness = 0.0f;
			float BottomPlankMm = 0.0f;
			float UpperKinkDeg = 0.0f;
			float ApexBeakDeg = 180.0f;
			float ImfOverhangCm = 0.0f;
			float ImfCornerSharpnessDeg = 0.0f;
			float LeftVolMl = 0.0f;
			float RightVolMl = 0.0f;
			float TotalVolMl = 0.0f;
			float AnteriorProjCm = 0.0f;
			float UpperPoleFraction = 0.0f;
			float UpperPoleShelfBulgeMm = 0.0f;
			float BaseFootprintWidthCm = 0.0f;
			float LateralSidewinderReachRatio = 0.0f;
		};

		FSingleTierEvalResult WorstOrFinalEval;
		bool bHasAnyValidEval = false;

		TSet<FName> SweptMorphNames;
		for (const FTierSpec& TS : TierSpecs)
		{
			if (!TS.MorphName.IsNone()) SweptMorphNames.Add(TS.MorphName);
		}

		for (int32 TierIdx = 0; TierIdx < TierSpecs.Num(); ++TierIdx)
		{
			if (!WeakPrim.IsValid()) break;
			EvalPrim = WeakPrim.Get();
			EvalSkinned = WeakSkinned.Get();
			EvalSkel = WeakSkel.Get();

			const FTierSpec& Spec = TierSpecs[TierIdx];
			if (!Spec.bKeepCurrentState && IsValid(EvalSkel))
			{
				EvalSkel->ClearMorphTargets();
				// Preserve unrelated caller morph curves (e.g. body proportion/posture) while sweeping the requested continuum tiers
				for (const TPair<FName, float>& KV : SavedMorphCurves)
				{
					if (!SweptMorphNames.Contains(KV.Key))
					{
						EvalSkel->SetMorphTarget(KV.Key, KV.Value, false);
					}
				}
				if (!Spec.MorphName.IsNone())
				{
					EvalSkel->SetMorphTarget(Spec.MorphName, Spec.Weight, false);
				}
				RefreshComponentMorphCurvesWithoutAnimEval(EvalSkel, /*bAlsoRefreshLeaderFollowers=*/true, /*bFlushEndOfFrame=*/true);
				if (USkeletalMeshComponent* LiveEvalSkel = WeakSkel.Get(); IsValid(LiveEvalSkel))
				{
					TickActorNonSkeletalHelperComponents(LiveEvalSkel->GetOwner(), 1.0f / 60.0f);
				}
				if (!WeakSkel.IsValid() || !WeakPrim.IsValid()) break;
				EvalPrim = WeakPrim.Get();
				EvalSkinned = WeakSkinned.Get();
				EvalSkel = WeakSkel.Get();
				Session.InvalidateComponentCache(EvalPrim);
			}

			USkinnedMeshComponent* PreBody = FindCompanionBodySkinnedComponent(EvalPrim);
			USkinnedMeshComponent* PreFace = PreBody ? FindCompanionFaceSkinnedComponent(PreBody) : FindCompanionFaceSkinnedComponent(EvalPrim);
			TArray<UPrimitiveComponent*> PrepList;
			if (IsValid(PreBody) && PreBody != EvalPrim) PrepList.AddUnique(PreBody);
			if (IsValid(PreFace) && PreFace != EvalPrim) PrepList.AddUnique(PreFace);
			PrepList.AddUnique(EvalPrim);
			SortComponentsBodyFaceFirst(PrepList);
			Session.PrepareFrameForComponents(PrepList);
			const FActualGpuMeshReadbackData* PreFaceGeom = nullptr;
			for (UPrimitiveComponent* P : PrepList)
			{
				if (IsValid(P) && P != EvalPrim)
				{
					const FActualGpuMeshReadbackData* PreG = Session.GetOrReadGeometry(P);
					if (P == PreFace)
					{
						PreFaceGeom = PreG;
					}
				}
			}
			const FActualGpuMeshReadbackData* Geom = Session.GetOrReadGeometry(EvalPrim);
			if (!Geom || Geom->WorldPositions.Num() < 8 || Geom->Indices.Num() < 12)
			{
				continue;
			}

			Report.bUsedHardwareRhi = Report.bUsedHardwareRhi || (Session.HasHardwareRhi() && Geom->bReadFromGpuVram);
			Report.EvaluatedLod = Geom->ActiveLOD;

			TBitArray<> IsArmVert;
			MorphologyOpticsInternal::BuildArmVertexMask(EvalSkinned, Geom->ActiveLOD, Geom->WorldPositions.Num(), IsArmVert);

			const int32 NumV = Geom->WorldPositions.Num();
			TArray<FVector> LocalPos; // (Lat, Fwd, Elev)
			LocalPos.Init(FVector::ZeroVector, NumV);
			TBitArray<> ValidTorsoV(false, NumV);
			double MinElev = 1.0e18, MaxElev = -1.0e18;
			double MaxAbsLat = 4.0;
			for (int32 v = 0; v < NumV; ++v)
			{
				if (Geom->ValidSectionVertexMask.IsValidIndex(v) && !Geom->ValidSectionVertexMask[v]) continue;
				if (IsArmVert.IsValidIndex(v) && IsArmVert[v]) continue;
				const FVector& WP = Geom->WorldPositions[v];
				if (!FMath::IsFinite(WP.X) || !FMath::IsFinite(WP.Y) || !FMath::IsFinite(WP.Z) || WP.GetAbsMax() > 1.0e7) continue;
				const FVector Rel = WP - WorldOrigin;
				const FVector LP(
					FVector::DotProduct(Rel, LeftAxis),
					FVector::DotProduct(Rel, FwdAxis),
					FVector::DotProduct(Rel, UpAxis));
				LocalPos[v] = LP;
				ValidTorsoV[v] = true;
				MinElev = FMath::Min(MinElev, LP.Z);
				MaxElev = FMath::Max(MaxElev, LP.Z);
				MaxAbsLat = FMath::Max(MaxAbsLat, FMath::Abs(LP.X));
			}
			if (MinElev > MaxElev) continue;
			const double SpanElev = FMath::Max(MaxElev - MinElev, 10.0);

			struct FTorsoTri { int32 I0, I1, I2; };
			TArray<FTorsoTri> TorsoTris;
			TorsoTris.Reserve(Geom->Indices.Num() / 3);
			int32 ExcludedArmTris = 0;
			for (int32 t = 0; t + 2 < Geom->Indices.Num(); t += 3)
			{
				const int32 I0 = static_cast<int32>(Geom->Indices[t]);
				const int32 I1 = static_cast<int32>(Geom->Indices[t + 1]);
				const int32 I2 = static_cast<int32>(Geom->Indices[t + 2]);
				if (!LocalPos.IsValidIndex(I0) || !LocalPos.IsValidIndex(I1) || !LocalPos.IsValidIndex(I2)) continue;
				if ((IsArmVert.IsValidIndex(I0) && IsArmVert[I0]) ||
					(IsArmVert.IsValidIndex(I1) && IsArmVert[I1]) ||
					(IsArmVert.IsValidIndex(I2) && IsArmVert[I2]))
				{
					++ExcludedArmTris;
					continue;
				}
				if (!ValidTorsoV[I0] || !ValidTorsoV[I1] || !ValidTorsoV[I2]) continue;
				TorsoTris.Add({ I0, I1, I2 });
			}
			if (TorsoTris.Num() < 8) continue;

			// Locate chest/mound apex elevation (either explicit override or peak anterior torso projection)
			double ApexElev = MinElev + 0.70 * SpanElev;
			if (Config.OptionalApexElevationCm > -900.0f)
			{
				const double RawOptElev = static_cast<double>(Config.OptionalApexElevationCm);
				const double OriginWorldUp = FVector::DotProduct(WorldOrigin, UpAxis);
				const double WorldRelOptElev = RawOptElev - OriginWorldUp;
				if ((RawOptElev < MinElev || RawOptElev > MaxElev) &&
					WorldRelOptElev >= MinElev && WorldRelOptElev <= MaxElev)
				{
					ApexElev = WorldRelOptElev;
				}
				else
				{
					ApexElev = RawOptElev;
				}
			}
			else
			{
				// Prefer skeleton-landmark-anchored anatomical bust band (immune to headless modular MetaHuman truncation!);
				// fall back to a smooth height-span blend with zero binary threshold cliff for cropped static mannequins.
				FAnatomicalBustRegion BustRegion;
				ResolveAnatomicalBustRegion(EvalSkinned, *Geom, PreFaceGeom, CharFrame, BustRegion);
				double BandLo = 0.0;
				double BandHi = 0.0;
				double LatScanLimit = MaxAbsLat * 0.72;
				if (BustRegion.bValid && BustRegion.bDerivedFromSkeleton)
				{
					BandLo = BustRegion.BustBandMinUp;
					BandHi = BustRegion.BustBandMaxUp;
					ApexElev = BustRegion.BustApexUp;
					LatScanLimit = FMath::Min(LatScanLimit, BustRegion.TorsoHalfWidthCm * 0.85);
				}
				else
				{
					const double FullBodyAlpha = FMath::SmoothStep(60.0, 120.0, SpanElev);
					const double BandLoFrac = FMath::Lerp(0.22, 0.55, FullBodyAlpha);
					BandLo = MinElev + BandLoFrac * SpanElev;
					BandHi = MinElev + 0.86 * SpanElev;
				}
				double BestFwd = -1.0e18;
				for (int32 v = 0; v < NumV; ++v)
				{
					if (!ValidTorsoV[v]) continue;
					const FVector& LP = LocalPos[v];
					if (LP.Z < BandLo || LP.Z > BandHi) continue;
					if (FMath::Abs(LP.X) <= LatScanLimit && LP.Y > BestFwd)
					{
						BestFwd = LP.Y;
						ApexElev = LP.Z;
					}
				}
			}

			// Slice horizontal torso plane Elev == ApexElev
			TArray<MorphologyOpticsInternal::FSeg2D> HorizSegs;
			for (const FTorsoTri& T : TorsoTris)
			{
				MorphologyOpticsInternal::FSeg2D Seg;
				if (MorphologyOpticsInternal::SliceTriangleWithAxisPlane(LocalPos[T.I0], LocalPos[T.I1], LocalPos[T.I2], 2, ApexElev, Seg))
				{
					HorizSegs.Add(Seg);
				}
			}
			TArray<TArray<FVector2D>> HorizChains;
			MorphologyOpticsInternal::ChainSegments2D(HorizSegs, 0.08, HorizChains);

			// Select the primary central torso contour chain spanning closest to Lat == 0 (rejecting any disconnected lateral arm islands on static meshes!)
			int32 BestHorizChainIdx = INDEX_NONE;
			double BestTorsoScore = -1.0e18;
			for (int32 ci = 0; ci < HorizChains.Num(); ++ci)
			{
				const TArray<FVector2D>& Ch = HorizChains[ci];
				if (Ch.Num() < 6) continue;
				double MinL = 1.0e18, MaxL = -1.0e18, MaxF = -1.0e18;
				for (const FVector2D& P : Ch)
				{
					MinL = FMath::Min(MinL, P.X);
					MaxL = FMath::Max(MaxL, P.X);
					MaxF = FMath::Max(MaxF, P.Y);
				}
				const bool bSpansMidline = (MinL <= 1.5 && MaxL >= -1.5);
				const double Score = (bSpansMidline ? 10000.0 : -5000.0) + static_cast<double>(Ch.Num()) + (MaxL - MinL) * 10.0;
				if (Score > BestTorsoScore)
				{
					BestTorsoScore = Score;
					BestHorizChainIdx = ci;
				}
			}
			if (BestHorizChainIdx == INDEX_NONE) continue;

			const TArray<FVector2D>& TorsoLoop = HorizChains[BestHorizChainIdx];
			FSingleTierEvalResult Eval;
			Eval.bValidContour = true;
			Eval.ArmExcludedTris = ExcludedArmTris;
			Eval.HorizSegs = HorizSegs.Num();
			Eval.ApexElevCm = static_cast<float>(ApexElev);

			MorphologyOpticsInternal::FSingleStateSliceViz& Viz = AllTierViz.AddDefaulted_GetRef();
			Viz.HorizTorsoLoop = TorsoLoop;
			Viz.ApexElev = ApexElev;

			// Analyze anterior half of TorsoLoop (Y = Fwd > MidTorsoFwd)
			double MinLoopFwd = 1.0e18, MaxLoopFwd = -1.0e18;
			double MinLoopLat = 1.0e18, MaxLoopLat = -1.0e18;
			for (const FVector2D& P : TorsoLoop)
			{
				MinLoopFwd = FMath::Min(MinLoopFwd, P.Y);
				MaxLoopFwd = FMath::Max(MaxLoopFwd, P.Y);
				MinLoopLat = FMath::Min(MinLoopLat, P.X);
				MaxLoopLat = FMath::Max(MaxLoopLat, P.X);
			}
			const double MidTorsoFwd = 0.5 * (MinLoopFwd + MaxLoopFwd);
			const double TorsoHalfLat = FMath::Max(0.5 * (MaxLoopLat - MinLoopLat), 6.0);
			Eval.AnteriorProjCm = static_cast<float>(MaxLoopFwd - MidTorsoFwd);

			// Orient TorsoLoop in continuous perimeter order (Right posterior/flank -> Sternum -> Left flank/posterior)
			// so laterally-splayed mounds that bulge wider than the ribcage flank (Tip.X > LatRoot.X) preserve their true
			// double-valued 2D curve topology instead of collapsing LatRoot onto the splayed breast tip!
			TArray<FVector2D> OrderedPerim;
			{
				const bool bClosedLoop = (TorsoLoop.Num() > 4 && FVector2D::DistSquared(TorsoLoop[0], TorsoLoop.Last()) <= 0.15 * 0.15);
				const int32 RingN = bClosedLoop ? (TorsoLoop.Num() - 1) : TorsoLoop.Num();
				OrderedPerim.Reserve(RingN);
				if (bClosedLoop && RingN >= 4)
				{
					int32 BackSpineIdx = 0;
					double BestMinY = TorsoLoop[0].Y;
					for (int32 i = 1; i < RingN; ++i)
					{
						if (TorsoLoop[i].Y < BestMinY)
						{
							BestMinY = TorsoLoop[i].Y;
							BackSpineIdx = i;
						}
					}
					for (int32 k = 0; k < RingN; ++k)
					{
						OrderedPerim.Add(TorsoLoop[(BackSpineIdx + k) % RingN]);
					}
					// Ensure sweep goes Right (-X) -> Anterior Sternum -> Left (+X)
					double EarlyXSum = 0.0, LateXSum = 0.0;
					for (int32 k = 1; k <= RingN / 3; ++k)
					{
						EarlyXSum += OrderedPerim[k].X;
						LateXSum += OrderedPerim[RingN - k].X;
					}
					if (EarlyXSum > LateXSum)
					{
						Algo::Reverse(OrderedPerim);
					}
				}
				else
				{
					OrderedPerim = TorsoLoop;
					if (OrderedPerim.Num() >= 2 && OrderedPerim[0].X > OrderedPerim.Last().X)
					{
						Algo::Reverse(OrderedPerim);
					}
				}
			}

			TArray<FVector2D> LeftAntPts, RightAntPts;
			double SternumMinAntFwd = MaxLoopFwd;
			TArray<double> FlankAbsLats;
			const double FlankHalfWindowY = FMath::Max(3.2, 0.22 * (MaxLoopFwd - MinLoopFwd));
			for (const FVector2D& P : OrderedPerim)
			{
				if (FMath::Abs(P.Y - MidTorsoFwd) <= FlankHalfWindowY && FMath::Abs(P.X) >= 4.0)
				{
					FlankAbsLats.Add(FMath::Abs(P.X));
				}
				if (P.Y < MidTorsoFwd - 1.5) continue;
				if (FMath::Abs(P.X) <= TorsoHalfLat * 0.14)
				{
					SternumMinAntFwd = FMath::Min(SternumMinAntFwd, P.Y);
				}
				if (P.X >= TorsoHalfLat * 0.06) LeftAntPts.Add(P);
				else if (P.X <= -TorsoHalfLat * 0.06) RightAntPts.Add(P);
			}
			FlankAbsLats.Sort();
			const double RibHalfLat = (FlankAbsLats.Num() >= 2)
				? FMath::Max(FlankAbsLats[FlankAbsLats.Num() / 2], 5.0)
				: TorsoHalfLat;
			const double RibAntDepth = FMath::Max(SternumMinAntFwd - MidTorsoFwd, 2.5);
			// Reverse RightAntPts (which ran Right LatRoot -> Right MedRoot) so BOTH arcs run MedRoot (index 0) -> Mound Apex -> LatRoot (Last)!
			Algo::Reverse(RightAntPts);

			auto AnalyzeMoundHorizHalf = [&](
				const TArray<FVector2D>& PerimPtsMedToLat,
				bool bIsLeft,
				double& OutApexLat,
				FVector2D& OutBaseMid,
				FVector2D& OutApexTip,
				FVector2D& OutMeridianDir2D,
				double& OutBaseWidthCm,
				double& OutSidewinderRatio) -> double
			{
				const double SignX = bIsLeft ? 1.0 : -1.0;
				OutApexLat = SignX * (RibHalfLat * 0.45);
				OutBaseMid = FVector2D(OutApexLat, MidTorsoFwd + RibAntDepth * 0.85);
				OutApexTip = OutBaseMid;
				OutMeridianDir2D = FVector2D(0.0, 1.0);
				OutBaseWidthCm = 0.0;
				OutSidewinderRatio = 0.0;
				if (PerimPtsMedToLat.Num() < 4) return 0.0;

				// Deduplicate only consecutive near-coincident perimeter vertices so double-valued lateral overhangs remain intact!
				TArray<FVector2D> Env;
				Env.Reserve(PerimPtsMedToLat.Num());
				for (const FVector2D& P : PerimPtsMedToLat)
				{
					if (Env.IsEmpty() || FVector2D::Distance(P, Env.Last()) >= 0.12)
					{
						Env.Add(P);
					}
				}
				if (Env.Num() < 4) return 0.0;

				// Sample smooth quarter-ellipse ribcage reference contour E(t) = (SignX * RibHalfLat * cos t, MidTorsoFwd + RibAntDepth * sin t)
				// so bare elliptical torsos of any aspect ratio score 0.0 cm prominence & 0.0 deg splay!
				constexpr int32 NumRibSamples = 33;
				FVector2D RibPts[NumRibSamples];
				FVector2D RibNorms[NumRibSamples];
				for (int32 k = 0; k < NumRibSamples; ++k)
				{
					const double T = (0.5 * PI * static_cast<double>(k)) / static_cast<double>(NumRibSamples - 1);
					const double CosT = FMath::Cos(T);
					const double SinT = FMath::Sin(T);
					RibPts[k] = FVector2D(SignX * RibHalfLat * CosT, MidTorsoFwd + RibAntDepth * SinT);
					RibNorms[k] = FVector2D(SignX * RibAntDepth * CosT, RibHalfLat * SinT).GetSafeNormal();
				}

				double BestProm = -1.0e18;
				FVector2D BestTip = Env[Env.Num() / 2];
				FVector2D BestRibBase = OutBaseMid;
				int32 BestIdx = Env.Num() / 2;
				TArray<double> EnvProms;
				EnvProms.SetNumZeroed(Env.Num());
				for (int32 i = 0; i < Env.Num(); ++i)
				{
					double ClosestD2 = 1.0e18;
					int32 ClosestK = 0;
					for (int32 k = 0; k < NumRibSamples; ++k)
					{
						const double D2 = FVector2D::DistSquared(Env[i], RibPts[k]);
						if (D2 < ClosestD2)
						{
							ClosestD2 = D2;
							ClosestK = k;
						}
					}
					const double Prom = FVector2D::DotProduct(Env[i] - RibPts[ClosestK], RibNorms[ClosestK]);
					EnvProms[i] = Prom;
					if (Prom > BestProm)
					{
						BestProm = Prom;
						BestTip = Env[i];
						BestRibBase = RibPts[ClosestK];
						BestIdx = i;
					}
				}
				OutBaseMid = BestRibBase;
				OutApexTip = BestTip;
				OutApexLat = BestTip.X;

				// Splay angle: angle of true mound protrusion vector (OutApexTip - BestRibBase) from +Fwd (+Y), gated on meaningful mound relief (>= 1.2 cm)
				double SplayDeg = 0.0;
				const FVector2D PromVec = OutApexTip - BestRibBase;
				if (BestProm >= 1.2 && PromVec.SizeSquared() > 0.25)
				{
					const double OutwardLat = bIsLeft ? PromVec.X : (-PromVec.X);
					SplayDeg = (PromVec.Y > 0.15)
						? FMath::Max(0.0, FMath::RadiansToDegrees(FMath::Atan2(OutwardLat, PromVec.Y)))
						: ((OutwardLat > 0.5) ? 85.0 : 0.0);
					FVector2D MDir = PromVec.GetSafeNormal();
					if (MDir.Y < 0.25)
					{
						MDir = FVector2D(MDir.X >= 0.0 ? 0.96 : -0.96, 0.28).GetSafeNormal();
					}
					OutMeridianDir2D = MDir;
				}

				// Intra-mound concave dent (mm) inside the active convex crown dome (Gaussian inflection exp(-0.5) = 0.6065 separates
				// the convex cup dome from smooth medial-cleavage and lateral-axillary flare; sort ascending by X for Monotone Chain).
				if (BestProm >= 1.2)
				{
					constexpr double GaussianConvexDomeRatio = 0.61; // exp(-0.5) ~= 0.6065
					const double DomePromFloor = BestProm * GaussianConvexDomeRatio;
					int32 LoDome = BestIdx;
					while (LoDome > 0 && EnvProms[LoDome - 1] >= DomePromFloor) --LoDome;
					int32 HiDome = BestIdx;
					while (HiDome + 1 < Env.Num() && EnvProms[HiDome + 1] >= DomePromFloor) ++HiDome;
					TArray<FVector2D> MoundOnly;
					for (int32 i = LoDome; i <= HiDome; ++i)
					{
						MoundOnly.Add(Env[i]);
					}
					MoundOnly.Sort([](const FVector2D& A, const FVector2D& B) { return A.X < B.X; });
					const double DentMm = MorphologyOpticsInternal::ComputeMaxConcaveDeficitBelowUpperHullCm(MoundOnly) * 10.0;
					Eval.IntraDentMm = FMath::Max(Eval.IntraDentMm, static_cast<float>(DentMm));

					// Horizontal caliper base footprint width (cm) & lateral "sidewinder" ribcage wrap ratio
					const double BasePromFloor = FMath::Max(BestProm * 0.15, 0.15);
					int32 LoBase = BestIdx;
					while (LoBase > 0 && EnvProms[LoBase - 1] >= BasePromFloor) --LoBase;
					int32 HiBase = BestIdx;
					while (HiBase + 1 < Env.Num() && EnvProms[HiBase + 1] >= BasePromFloor) ++HiBase;
					if (HiBase > LoBase)
					{
						OutBaseWidthCm = FVector2D::Distance(Env[LoBase], Env[HiBase]);
						OutSidewinderRatio = (RibHalfLat > 1.0) ? (FMath::Abs(Env[HiBase].X) / RibHalfLat) : 0.0;
					}
				}

				// Peripheral ghost-halo inflection reversals & lateral-wall flatness along the outer lateral wall (BestIdx -> LatRoot)
				double FlatLen = 0.0, TotalLatWallLen = 0.0;
				int32 PrevTurnSign = 0;
				int32 Inflections = 0;
				const int32 StartLat = BestIdx;
				const int32 EndLat = Env.Num() - 1;
				for (int32 i = StartLat; i + 1 <= EndLat; ++i)
				{
					const double SegLen = FVector2D::Distance(Env[i], Env[i + 1]);
					TotalLatWallLen += SegLen;
					if (i > StartLat)
					{
						const FVector2D D0 = (Env[i] - Env[i - 1]).GetSafeNormal();
						const FVector2D D1 = (Env[i + 1] - Env[i]).GetSafeNormal();
						const double Cross = D0.X * D1.Y - D0.Y * D1.X;
						const double TurnDeg = FMath::RadiansToDegrees(FMath::Acos(FMath::Clamp(FVector2D::DotProduct(D0, D1), -1.0, 1.0)));
						const double AvgLen = FMath::Max(0.5 * (FVector2D::Distance(Env[i - 1], Env[i]) + SegLen), 0.15);
						if ((TurnDeg / AvgLen) < 1.35)
						{
							FlatLen += SegLen;
						}
						if (TurnDeg >= 5.0)
						{
							const int32 Sign = (Cross >= 0.0) ? 1 : -1;
							if (PrevTurnSign != 0 && Sign != PrevTurnSign)
							{
								++Inflections;
							}
							PrevTurnSign = Sign;
						}
					}
				}
				if (BestProm >= 1.8 && TotalLatWallLen >= 2.5)
				{
					Eval.LateralWallFlatness = FMath::Max(Eval.LateralWallFlatness, static_cast<float>(FlatLen / TotalLatWallLen));
					Eval.GhostHaloInflections = FMath::Max(Eval.GhostHaloInflections, Inflections);
				}
				return SplayDeg;
			};

			double ApexLatL = RibHalfLat * 0.42;
			double ApexLatR = -RibHalfLat * 0.42;
			FVector2D MeridianDirL(0.0, 1.0), MeridianDirR(0.0, 1.0);
			double BaseWidthL = 0.0, BaseWidthR = 0.0;
			double SidewinderL = 0.0, SidewinderR = 0.0;
			const double SplayL = AnalyzeMoundHorizHalf(LeftAntPts, true, ApexLatL, Viz.LeftBaseMid, Viz.LeftApexTip, MeridianDirL, BaseWidthL, SidewinderL);
			const double SplayR = AnalyzeMoundHorizHalf(RightAntPts, false, ApexLatR, Viz.RightBaseMid, Viz.RightApexTip, MeridianDirR, BaseWidthR, SidewinderR);
			Eval.SplayDeg = static_cast<float>((SplayL > 0.0 && SplayR > 0.0) ? (0.5 * (SplayL + SplayR)) : FMath::Max(SplayL, SplayR));
			Eval.BaseFootprintWidthCm = static_cast<float>((BaseWidthL > 0.0 && BaseWidthR > 0.0) ? (0.5 * (BaseWidthL + BaseWidthR)) : FMath::Max(BaseWidthL, BaseWidthR));
			Eval.LateralSidewinderReachRatio = static_cast<float>((SidewinderL > 0.0 && SidewinderR > 0.0) ? (0.5 * (SidewinderL + SidewinderR)) : FMath::Max(SidewinderL, SidewinderR));

			// Slice Left & Right Mound Meridian Planes (reduces to sagittal Lat == ApexLat when MeridianDir == (0, 1),
			// and rotates cleanly with splayed mounds so flat underside planks & IMF overhangs are never grazed sideways!)
			double SumUpFrac = 0.0;
			int32 ValidUpFracCnt = 0;
			auto AnalyzeSagittalMeridian = [&](
				const FVector2D& PlaneAnchor2D,
				const FVector2D& BaseRib2D,
				const FVector2D& MeridianDir2D,
				TArray<FVector2D>& OutVizChain,
				int32& OutSegCount)
			{
				TArray<MorphologyOpticsInternal::FSeg2D> SagSegs;
				const FVector2D MeridianOrtho2D(-MeridianDir2D.Y, MeridianDir2D.X);
				const double SagWinLo = ApexElev - FMath::Max(TorsoHalfLat * 1.15, 14.0);
				const double SagWinHi = ApexElev + FMath::Max(TorsoHalfLat * 1.15, 14.0);
				auto ProjectToMeridianSpace = [&](const FVector& V) -> FVector
				{
					const double OrthoDist = (V.X - PlaneAnchor2D.X) * MeridianOrtho2D.X + (V.Y - PlaneAnchor2D.Y) * MeridianOrtho2D.Y;
					const double RadialProj = V.X * MeridianDir2D.X + V.Y * MeridianDir2D.Y;
					return FVector(OrthoDist, RadialProj, V.Z);
				};
				for (const FTorsoTri& T : TorsoTris)
				{
					const FVector& A = LocalPos[T.I0];
					const FVector& B = LocalPos[T.I1];
					const FVector& C = LocalPos[T.I2];
					if (FMath::Max3(A.Z, B.Z, C.Z) < SagWinLo || FMath::Min3(A.Z, B.Z, C.Z) > SagWinHi) continue;
					if (FMath::Max3(A.Y, B.Y, C.Y) < MidTorsoFwd - 2.0) continue; // Anterior torso wall only
					MorphologyOpticsInternal::FSeg2D Seg;
					if (MorphologyOpticsInternal::SliceTriangleWithAxisPlane(
						ProjectToMeridianSpace(A), ProjectToMeridianSpace(B), ProjectToMeridianSpace(C), 0, 0.0, Seg))
					{
						SagSegs.Add(Seg);
					}
				}
				OutSegCount = SagSegs.Num();
				TArray<TArray<FVector2D>> Chains;
				MorphologyOpticsInternal::ChainSegments2D(SagSegs, 0.08, Chains);
				int32 BestC = INDEX_NONE;
				double BestMaxFwd = -1.0e18;
				for (int32 ci = 0; ci < Chains.Num(); ++ci)
				{
					if (Chains[ci].Num() < 5) continue;
					for (const FVector2D& P : Chains[ci])
					{
						if (P.X > BestMaxFwd)
						{
							BestMaxFwd = P.X;
							BestC = ci;
						}
					}
				}
				if (BestC == INDEX_NONE) return;

				TArray<FVector2D> Chain = Chains[BestC];
				// Orient chain from TOP (higher Elev) -> APEX -> UNDERSIDE / IMF -> BOTTOM (lower Elev)
				if (Chain.Last().Y > Chain[0].Y)
				{
					Algo::Reverse(Chain);
				}
				OutVizChain = Chain;

				int32 ApexIdx = 0;
				double PeakFwd = -1.0e18;
				for (int32 i = 0; i < Chain.Num(); ++i)
				{
					if (Chain[i].X > PeakFwd)
					{
						PeakFwd = Chain[i].X;
						ApexIdx = i;
					}
				}
				const FVector2D ApexPt = Chain[ApexIdx];
				const double BaseRibProj = BaseRib2D.X * MeridianDir2D.X + BaseRib2D.Y * MeridianDir2D.Y;
				const double MoundReliefEst = FMath::Max(PeakFwd - FMath::Min(BaseRibProj, SternumMinAntFwd), 0.0);
				if (MoundReliefEst < 1.0) return;

				// 1. Apex sagittal beak angle (interior included angle between upper-approach chord and lower-departure chord ~1.4 cm from apex)
				{
					int32 UpAnchor = ApexIdx;
					double AccUp = 0.0;
					while (UpAnchor > 0 && AccUp < 1.4)
					{
						AccUp += FVector2D::Distance(Chain[UpAnchor], Chain[UpAnchor - 1]);
						--UpAnchor;
					}
					int32 LoAnchor = ApexIdx;
					double AccLo = 0.0;
					while (LoAnchor + 1 < Chain.Num() && AccLo < 1.4)
					{
						AccLo += FVector2D::Distance(Chain[LoAnchor], Chain[LoAnchor + 1]);
						++LoAnchor;
					}
					if (AccUp >= 0.7 && AccLo >= 0.7)
					{
						const FVector2D VUp = (Chain[UpAnchor] - ApexPt).GetSafeNormal();
						const FVector2D VLo = (Chain[LoAnchor] - ApexPt).GetSafeNormal();
						const double IncludedDeg = FMath::RadiansToDegrees(FMath::Acos(FMath::Clamp(FVector2D::DotProduct(VUp, VLo), -1.0, 1.0)));
						Eval.ApexBeakDeg = FMath::Min(Eval.ApexBeakDeg, static_cast<float>(IncludedDeg));
					}
				}

				// 2. Upper pectoral C1 slope kink (downsample to >= 0.45 cm arc chords above ApexPt + 1.0 cm)
				{
					TArray<FVector2D> UpperSub;
					for (int32 i = 0; i <= ApexIdx; ++i)
					{
						if (Chain[i].Y < ApexPt.Y + 0.8) break;
						if (UpperSub.IsEmpty() || FVector2D::Distance(UpperSub.Last(), Chain[i]) >= 0.45)
						{
							UpperSub.Add(Chain[i]);
						}
					}
					for (int32 i = 1; i + 1 < UpperSub.Num(); ++i)
					{
						const FVector2D D0 = (UpperSub[i] - UpperSub[i - 1]).GetSafeNormal();
						const FVector2D D1 = (UpperSub[i + 1] - UpperSub[i]).GetSafeNormal();
						const double KinkDeg = FMath::RadiansToDegrees(FMath::Acos(FMath::Clamp(FVector2D::DotProduct(D0, D1), -1.0, 1.0)));
						Eval.UpperKinkDeg = FMath::Max(Eval.UpperKinkDeg, static_cast<float>(KinkDeg));
					}
				}

				// 3. Underside flat horizontal plank span (|slope from horizontal Fwd| <= 5.5 deg) & double-valued IMF overhang drop
				{
					double CurHorizRunMm = 0.0;
					double BestHorizRunMm = 0.0;
					double MinUndersideElev = ApexPt.Y;
					double MaxPostLowImfElev = -1.0e18;
					bool bPassedLowestPole = false;
					for (int32 i = ApexIdx; i + 1 < Chain.Num(); ++i)
					{
						const FVector2D& A = Chain[i];
						const FVector2D& B = Chain[i + 1];
						const FVector2D Delta = B - A;
						const double SegCm = Delta.Size();
						if (SegCm <= 1.0e-5) continue;

						// Stop once we have returned to the posterior ribcage wall and started descending vertically below IMF
						if (i > ApexIdx + 2 && Delta.Y < -0.15 && FMath::Abs(Delta.X) < 0.20 * FMath::Abs(Delta.Y) &&
							(PeakFwd - B.X) >= MoundReliefEst * 0.65)
						{
							// Check IMF sulcus turn angle at node i
							if (i >= 1)
							{
								const FVector2D InD = (Chain[i] - Chain[i - 1]).GetSafeNormal();
								const FVector2D OutD = Delta / SegCm;
								const double TurnDeg = FMath::RadiansToDegrees(FMath::Acos(FMath::Clamp(FVector2D::DotProduct(InD, OutD), -1.0, 1.0)));
								Eval.ImfCornerSharpnessDeg = FMath::Max(Eval.ImfCornerSharpnessDeg, static_cast<float>(TurnDeg));
							}
							break;
						}

						if (B.Y < MinUndersideElev)
						{
							MinUndersideElev = B.Y;
						}
						else if (B.Y > MinUndersideElev + 0.05 && B.X < ApexPt.X - 0.3)
						{
							bPassedLowestPole = true;
							MaxPostLowImfElev = FMath::Max(MaxPostLowImfElev, B.Y);
						}

						const double SlopeFromHorizDeg = FMath::RadiansToDegrees(FMath::Asin(FMath::Clamp(FMath::Abs(Delta.Y) / SegCm, 0.0, 1.0)));
						if (SlopeFromHorizDeg <= 5.5 && Delta.X < 0.0)
						{
							CurHorizRunMm += SegCm * 10.0;
							BestHorizRunMm = FMath::Max(BestHorizRunMm, CurHorizRunMm);
						}
						else
						{
							CurHorizRunMm = 0.0;
						}
					}
					Eval.BottomPlankMm = FMath::Max(Eval.BottomPlankMm, static_cast<float>(BestHorizRunMm));
					if (bPassedLowestPole && MaxPostLowImfElev > MinUndersideElev)
					{
						Eval.ImfOverhangCm = FMath::Max(Eval.ImfOverhangCm, static_cast<float>(MaxPostLowImfElev - MinUndersideElev));
					}

					// 3b. Clinical Upper-Pole : Lower-Pole sagittal anterior area fraction UP/(UP+LP) & upper-pole shelf bulge (mm)
					// Walk upward from ApexIdx to the upper pectoral mound entry root and downward to the lower IMF root using
					// the same local ribcage chest-wall baseline (<= 15% relief), integrating signed Green's theorem anterior area
					// above vs below the horizontal apex meridian (so double-valued tucked IMF overhang air pockets subtract cleanly
					// instead of double-counting; Mallucci & Branford 2012 clinical definition: natural ~0.42..0.52, shelf > 0.56).
					const double SternumAlongMeridian = SternumMinAntFwd * MeridianDir2D.Y;
					const double BaseRefFwd = FMath::Min(BaseRibProj, SternumAlongMeridian);
					const double MaxUpSearchCm = FMath::Clamp(TorsoHalfLat * 0.90, 7.0, 18.0);
					int32 UpperEntryIdx = ApexIdx;
					for (int32 i = ApexIdx - 1; i >= 0; --i)
					{
						if (Chain[i].Y - ApexPt.Y > MaxUpSearchCm) break;
						UpperEntryIdx = i;
						if ((Chain[i].X - BaseRefFwd) <= MoundReliefEst * 0.15)
						{
							break;
						}
					}
					int32 LowerRootIdx = ApexIdx;
					const double MaxLoSearchCm = FMath::Clamp(TorsoHalfLat * 1.05, 8.0, 22.0);
					for (int32 i = ApexIdx + 1; i < Chain.Num(); ++i)
					{
						if (ApexPt.Y - Chain[i].Y > MaxLoSearchCm) break;
						LowerRootIdx = i;
						if ((Chain[i].X - BaseRefFwd) <= MoundReliefEst * 0.15)
						{
							break;
						}
						if (i > ApexIdx + 2 && Chain[i].Y > MinUndersideElev + 0.05 && Chain[i].X < ApexPt.X - 0.3 &&
							(PeakFwd - Chain[i].X) >= MoundReliefEst * 0.65)
						{
							break;
						}
					}
					double UpperAreaCm2 = 0.0;
					for (int32 i = UpperEntryIdx; i < ApexIdx; ++i)
					{
						// Signed dZ (descending from UpperEntry -> Apex -> positive)
						const double DZ = Chain[i].Y - Chain[i + 1].Y;
						const double MeanProj = 0.5 * (FMath::Max(Chain[i].X - BaseRefFwd, 0.0) + FMath::Max(Chain[i + 1].X - BaseRefFwd, 0.0));
						UpperAreaCm2 += DZ * MeanProj;
					}
					double LowerAreaCm2 = 0.0;
					for (int32 i = ApexIdx; i < LowerRootIdx; ++i)
					{
						// Signed dZ (descending down lower pole -> positive; ascending back into tucked IMF overhang -> negative air subtraction!)
						const double DZ = Chain[i].Y - Chain[i + 1].Y;
						const double MeanProj = 0.5 * (FMath::Max(Chain[i].X - BaseRefFwd, 0.0) + FMath::Max(Chain[i + 1].X - BaseRefFwd, 0.0));
						LowerAreaCm2 += DZ * MeanProj;
					}
					UpperAreaCm2 = FMath::Max(UpperAreaCm2, 0.0);
					LowerAreaCm2 = FMath::Max(LowerAreaCm2, 0.0);
					if (UpperAreaCm2 + LowerAreaCm2 >= 1.5)
					{
						SumUpFrac += UpperAreaCm2 / (UpperAreaCm2 + LowerAreaCm2);
						++ValidUpFracCnt;
					}
					const FVector2D UpChord = ApexPt - Chain[UpperEntryIdx];
					if (UpperEntryIdx < ApexIdx - 1 && UpChord.SizeSquared() >= 1.5 * 1.5)
					{
						FVector2D OutN(-UpChord.Y, UpChord.X);
						OutN.Normalize();
						if (OutN.X < 0.0) OutN = -OutN; // Ensure +Fwd (anterior outward) normal
						double MaxBulgeCm = 0.0;
						for (int32 i = UpperEntryIdx + 1; i < ApexIdx; ++i)
						{
							const double BulgeCm = FVector2D::DotProduct(Chain[i] - Chain[UpperEntryIdx], OutN);
							if (BulgeCm > MaxBulgeCm) MaxBulgeCm = BulgeCm;
						}
						Eval.UpperPoleShelfBulgeMm = FMath::Max(Eval.UpperPoleShelfBulgeMm, static_cast<float>(MaxBulgeCm * 10.0));
					}
				}
			};

			AnalyzeSagittalMeridian(Viz.LeftApexTip, Viz.LeftBaseMid, MeridianDirL, Viz.LeftSagChain, Eval.LeftSagSegs);
			AnalyzeSagittalMeridian(Viz.RightApexTip, Viz.RightBaseMid, MeridianDirR, Viz.RightSagChain, Eval.RightSagSegs);
			if (ValidUpFracCnt > 0)
			{
				Eval.UpperPoleFraction = static_cast<float>(SumUpFrac / static_cast<double>(ValidUpFracCnt));
			}

			// 4. Enclosed 3D anterior mound prism volume above ribcage chest-wall baseline (mL == cm^3)
			{
				const double MoundHalfH = FMath::Clamp(TorsoHalfLat * 0.62, 6.5, 14.5);
				const double VolElevLo = ApexElev - MoundHalfH;
				const double VolElevHi = ApexElev + MoundHalfH;
				// Estimate planar ribcage chest-wall Fwd(Elev) from medial sternum + peripheral ribcage margin vertices
				double SumZ = 0.0, SumF = 0.0, SumZZ = 0.0, SumZF = 0.0;
				int32 WallCnt = 0;
				for (int32 v = 0; v < NumV; ++v)
				{
					if (!ValidTorsoV[v]) continue;
					const FVector& LP = LocalPos[v];
					if (LP.Z < VolElevLo - 2.0 || LP.Z > VolElevHi + 2.0 || LP.Y < MidTorsoFwd) continue;
					const bool bSternumOrMargin = (FMath::Abs(LP.X) <= TorsoHalfLat * 0.12) ||
						(FMath::Abs(LP.X) >= TorsoHalfLat * 0.80 && FMath::Abs(LP.X) <= TorsoHalfLat * 0.98) ||
						(FMath::Abs(LP.Z - VolElevLo) <= 1.8) ||
						(FMath::Abs(LP.Z - VolElevHi) <= 1.8);
					if (bSternumOrMargin)
					{
						SumZ += LP.Z;
						SumF += LP.Y;
						SumZZ += LP.Z * LP.Z;
						SumZF += LP.Z * LP.Y;
						++WallCnt;
					}
				}
				double WallSlope = 0.0;
				double WallIntercept = SternumMinAntFwd;
				if (WallCnt >= 6)
				{
					const double MeanZ = SumZ / WallCnt;
					const double MeanF = SumF / WallCnt;
					const double VarZ = SumZZ - WallCnt * MeanZ * MeanZ;
					WallSlope = (FMath::Abs(VarZ) > 1.0e-4) ? FMath::Clamp((SumZF - WallCnt * MeanZ * MeanF) / VarZ, -0.5, 0.5) : 0.0;
					WallIntercept = MeanF - WallSlope * MeanZ;
				}

				double VolL = 0.0, VolR = 0.0;
				for (const FTorsoTri& T : TorsoTris)
				{
					const FVector& A = LocalPos[T.I0];
					const FVector& B = LocalPos[T.I1];
					const FVector& C = LocalPos[T.I2];
					const FVector Cent = (A + B + C) / 3.0;
					if (Cent.Z < VolElevLo || Cent.Z > VolElevHi) continue;
					if (FMath::Abs(Cent.X) < TorsoHalfLat * 0.08 || FMath::Abs(Cent.X) > TorsoHalfLat * 0.86) continue;
					// Signed coronal projected area in (Lat = X, Elev = Z) for anterior-facing (+Y) triangles
					if (Geom->WorldNormals.IsValidIndex(T.I0) && Geom->WorldNormals.IsValidIndex(T.I1) && Geom->WorldNormals.IsValidIndex(T.I2))
					{
						const double AvgFwdN = FVector::DotProduct(
							Geom->WorldNormals[T.I0] + Geom->WorldNormals[T.I1] + Geom->WorldNormals[T.I2], FwdAxis);
						if (AvgFwdN < 0.05) continue;
					}
					const double ProjAreaCm2 = 0.5 * FMath::Abs((B.X - A.X) * (C.Z - A.Z) - (C.X - A.X) * (B.Z - A.Z));
					const double WallFwd = WallIntercept + WallSlope * Cent.Z;
					const double HeightAboveWall = Cent.Y - WallFwd;
					if (HeightAboveWall > 0.0 && ProjAreaCm2 > 1.0e-7)
					{
						if (Cent.X >= 0.0) VolL += ProjAreaCm2 * HeightAboveWall;
						else VolR += ProjAreaCm2 * HeightAboveWall;
					}
				}
				Eval.LeftVolMl = static_cast<float>(VolL);
				Eval.RightVolMl = static_cast<float>(VolR);
				Eval.TotalVolMl = static_cast<float>(VolL + VolR);
			}

			FMorphContinuumTierSample TierSample;
			TierSample.TierLabel = Spec.Label;
			TierSample.AppliedWeight = Spec.Weight;
			TierSample.LeftMoundVolumeMl = Eval.LeftVolMl;
			TierSample.RightMoundVolumeMl = Eval.RightVolMl;
			TierSample.TotalMoundVolumeMl = Eval.TotalVolMl;
			TierSample.BilateralApexSplayAngleDeg = Eval.SplayDeg;
			TierSample.BottomFlatPlankSpanMm = Eval.BottomPlankMm;
			TierSample.ImfOverhangDropCm = Eval.ImfOverhangCm;
			TierSample.AnteriorProjectionCm = Eval.AnteriorProjCm;
			TierSample.UpperPoleFraction = Eval.UpperPoleFraction;
			TierSample.UpperPoleShelfBulgeMm = Eval.UpperPoleShelfBulgeMm;
			TierSample.BaseFootprintWidthCm = Eval.BaseFootprintWidthCm;
			TierSample.LateralSidewinderReachRatio = Eval.LateralSidewinderReachRatio;
			Report.ContinuumTiers.Add(TierSample);

			if (!bHasAnyValidEval)
			{
				WorstOrFinalEval = Eval;
				bHasAnyValidEval = true;
			}
			else
			{
				WorstOrFinalEval.ArmExcludedTris = FMath::Max(WorstOrFinalEval.ArmExcludedTris, Eval.ArmExcludedTris);
				WorstOrFinalEval.HorizSegs = Eval.HorizSegs;
				WorstOrFinalEval.LeftSagSegs = Eval.LeftSagSegs;
				WorstOrFinalEval.RightSagSegs = Eval.RightSagSegs;
				WorstOrFinalEval.ApexElevCm = Eval.ApexElevCm;
				WorstOrFinalEval.SplayDeg = FMath::Max(WorstOrFinalEval.SplayDeg, Eval.SplayDeg);
				WorstOrFinalEval.IntraDentMm = FMath::Max(WorstOrFinalEval.IntraDentMm, Eval.IntraDentMm);
				WorstOrFinalEval.GhostHaloInflections = FMath::Max(WorstOrFinalEval.GhostHaloInflections, Eval.GhostHaloInflections);
				WorstOrFinalEval.LateralWallFlatness = FMath::Max(WorstOrFinalEval.LateralWallFlatness, Eval.LateralWallFlatness);
				WorstOrFinalEval.BottomPlankMm = FMath::Max(WorstOrFinalEval.BottomPlankMm, Eval.BottomPlankMm);
				WorstOrFinalEval.UpperKinkDeg = FMath::Max(WorstOrFinalEval.UpperKinkDeg, Eval.UpperKinkDeg);
				WorstOrFinalEval.ApexBeakDeg = FMath::Min(WorstOrFinalEval.ApexBeakDeg, Eval.ApexBeakDeg);
				WorstOrFinalEval.ImfOverhangCm = FMath::Max(WorstOrFinalEval.ImfOverhangCm, Eval.ImfOverhangCm);
				WorstOrFinalEval.ImfCornerSharpnessDeg = FMath::Max(WorstOrFinalEval.ImfCornerSharpnessDeg, Eval.ImfCornerSharpnessDeg);
				WorstOrFinalEval.LeftVolMl = Eval.LeftVolMl;
				WorstOrFinalEval.RightVolMl = Eval.RightVolMl;
				WorstOrFinalEval.TotalVolMl = Eval.TotalVolMl;
				WorstOrFinalEval.UpperPoleFraction = FMath::Max(WorstOrFinalEval.UpperPoleFraction, Eval.UpperPoleFraction);
				WorstOrFinalEval.UpperPoleShelfBulgeMm = FMath::Max(WorstOrFinalEval.UpperPoleShelfBulgeMm, Eval.UpperPoleShelfBulgeMm);
				WorstOrFinalEval.BaseFootprintWidthCm = Eval.BaseFootprintWidthCm;
				WorstOrFinalEval.LateralSidewinderReachRatio = Eval.LateralSidewinderReachRatio;
			}
		}

		if (!bHasAnyValidEval)
		{
			Report.FailureCode = TEXT("MORPH_OPTICS_NO_TORSO_CONTOUR");
			Report.FailureCodes.Add(TEXT("MORPH_OPTICS_NO_TORSO_CONTOUR"));
			Report.SummaryLog = TEXT("[AgentDataOptics — MorphologyOptics] Failed: no valid torso cross-section contour intersected slice plane.");
			return Report;
		}

		Report.ArmExcludedTriangleCount = WorstOrFinalEval.ArmExcludedTris;
		Report.HorizontalLoopSegmentCount = WorstOrFinalEval.HorizSegs;
		Report.LeftSagittalSegmentCount = WorstOrFinalEval.LeftSagSegs;
		Report.RightSagittalSegmentCount = WorstOrFinalEval.RightSagSegs;
		Report.SliceApexElevationCm = WorstOrFinalEval.ApexElevCm;
		Report.BilateralApexSplayAngleDeg = WorstOrFinalEval.SplayDeg;
		Report.IntraMoundConcaveDentMm = WorstOrFinalEval.IntraDentMm;
		Report.PeripheralGhostHaloInflectionCount = WorstOrFinalEval.GhostHaloInflections;
		Report.LateralWallFlatnessRatio = WorstOrFinalEval.LateralWallFlatness;
		Report.BottomFlatPlankSpanMm = WorstOrFinalEval.BottomPlankMm;
		Report.UpperBoundaryC1KinkDeg = WorstOrFinalEval.UpperKinkDeg;
		Report.ApexSagittalBeakAngleDeg = WorstOrFinalEval.ApexBeakDeg;
		Report.ImfOverhangDropCm = WorstOrFinalEval.ImfOverhangCm;
		Report.InferolateralImfCornerSharpnessDeg = WorstOrFinalEval.ImfCornerSharpnessDeg;
		Report.LeftMoundVolumeMl = WorstOrFinalEval.LeftVolMl;
		Report.RightMoundVolumeMl = WorstOrFinalEval.RightVolMl;
		Report.TotalMoundVolumeMl = WorstOrFinalEval.TotalVolMl;
		Report.MeanSingleMoundVolumeMl = 0.5f * (WorstOrFinalEval.LeftVolMl + WorstOrFinalEval.RightVolMl);
		Report.UpperPoleFraction = WorstOrFinalEval.UpperPoleFraction;
		Report.UpperPoleShelfBulgeMm = WorstOrFinalEval.UpperPoleShelfBulgeMm;
		Report.BaseFootprintWidthCm = WorstOrFinalEval.BaseFootprintWidthCm;
		Report.LateralSidewinderReachRatio = WorstOrFinalEval.LateralSidewinderReachRatio;

		Report.bContinuumMonotonic = true;
		for (int32 i = 1; i < Report.ContinuumTiers.Num(); ++i)
		{
			if (Report.ContinuumTiers[i].TotalMoundVolumeMl + 3.0f < Report.ContinuumTiers[i - 1].TotalMoundVolumeMl)
			{
				Report.bContinuumMonotonic = false;
				break;
			}
		}

		if (Config.MaxAllowedApexSplayDeg > 0.0f && Report.BilateralApexSplayAngleDeg > Config.MaxAllowedApexSplayDeg)
		{
			Report.FailureCodes.Add(TEXT("MORPH_EXCESSIVE_LATERAL_APEX_SPLAY"));
		}
		if (Config.MaxAllowedBottomFlatPlankMm > 0.0f && Report.BottomFlatPlankSpanMm > Config.MaxAllowedBottomFlatPlankMm)
		{
			Report.FailureCodes.Add(TEXT("MORPH_FLAT_HORIZONTAL_UNDERSIDE_PLANK"));
		}
		if (Config.MaxAllowedUpperPecKinkDeg > 0.0f && Report.UpperBoundaryC1KinkDeg > Config.MaxAllowedUpperPecKinkDeg)
		{
			Report.FailureCodes.Add(TEXT("MORPH_UPPER_PECTORAL_C1_SLOPE_KINK"));
		}
		if ((Config.MaxAllowedUpperPoleFraction > 0.0f && Report.UpperPoleFraction > Config.MaxAllowedUpperPoleFraction) ||
			(Config.MaxAllowedUpperPoleShelfBulgeMm > 0.0f && Report.UpperPoleShelfBulgeMm > Config.MaxAllowedUpperPoleShelfBulgeMm))
		{
			Report.FailureCodes.Add(TEXT("MORPH_UPPER_POLE_IMPLANT_SHELF_RATIO"));
		}
		if (Config.MinAllowedApexIncludedAngleDeg > 0.0f && Report.ApexSagittalBeakAngleDeg < Config.MinAllowedApexIncludedAngleDeg)
		{
			Report.FailureCodes.Add(TEXT("MORPH_SAGITTAL_SKI_RAMP_BEAK"));
		}
		if (Config.MaxAllowedIntraMoundDentMm > 0.0f && Report.IntraMoundConcaveDentMm > Config.MaxAllowedIntraMoundDentMm)
		{
			Report.FailureCodes.Add(TEXT("MORPH_INTRA_MOUND_CONCAVE_SADDLE_DENT"));
		}
		if (Report.PeripheralGhostHaloInflectionCount >= 2)
		{
			Report.FailureCodes.Add(TEXT("MORPH_PERIPHERAL_SIDE_CURVE_DEFLATION"));
		}
		if (Report.LateralWallFlatnessRatio > 0.72f)
		{
			Report.FailureCodes.Add(TEXT("MORPH_TORPEDO_FLAT_SIDE_WALLS"));
		}
		if (!Report.bContinuumMonotonic)
		{
			Report.FailureCodes.Add(TEXT("MORPH_CONTINUUM_VOLUME_NON_MONOTONIC"));
		}

		Report.FailureCode = (Report.FailureCodes.Num() > 0) ? Report.FailureCodes[0] : TEXT("NONE");
		Report.bPassed = (Report.FailureCodes.Num() == 0);

		{
			const FVector SliceLoc = WorldOrigin + UpAxis * static_cast<double>(Report.SliceApexElevationCm);
			auto PushMorphOffender = [&](const TCHAR* Issue, const TCHAR* Region, float Sev, float Sec, const FString& Detail)
			{
				FOpticsVertexOffender Off;
				Off.IssueType = Issue;
				Off.RegionName = Region;
				Off.LocationCm = SliceLoc;
				Off.SeverityMm = Sev;
				Off.SecondaryMetricMm = Sec;
				Off.Detail = Detail;
				Report.TopOffenders.Add(MoveTemp(Off));
			};
			if (Report.FailureCodes.Contains(TEXT("MORPH_FLAT_HORIZONTAL_UNDERSIDE_PLANK")))
			{
				PushMorphOffender(TEXT("MORPH_FLAT_HORIZONTAL_UNDERSIDE_PLANK"), TEXT("SagittalUnderside"), Report.BottomFlatPlankSpanMm, Config.MaxAllowedBottomFlatPlankMm,
					FString::Printf(TEXT("Flat horizontal underside plank span=%.1f mm (limit %.1f mm)."), Report.BottomFlatPlankSpanMm, Config.MaxAllowedBottomFlatPlankMm));
			}
			if (Report.FailureCodes.Contains(TEXT("MORPH_EXCESSIVE_LATERAL_APEX_SPLAY")))
			{
				PushMorphOffender(TEXT("MORPH_EXCESSIVE_LATERAL_APEX_SPLAY"), TEXT("HorizontalApex"), Report.BilateralApexSplayAngleDeg, Config.MaxAllowedApexSplayDeg,
					FString::Printf(TEXT("Bilateral apex splay=%.1f deg (limit %.1f deg)."), Report.BilateralApexSplayAngleDeg, Config.MaxAllowedApexSplayDeg));
			}
			if (Report.FailureCodes.Contains(TEXT("MORPH_UPPER_PECTORAL_C1_SLOPE_KINK")))
			{
				PushMorphOffender(TEXT("MORPH_UPPER_PECTORAL_C1_SLOPE_KINK"), TEXT("UpperPectoral"), Report.UpperBoundaryC1KinkDeg, Config.MaxAllowedUpperPecKinkDeg,
					FString::Printf(TEXT("Upper pectoral C1 slope kink=%.1f deg (limit %.1f deg)."), Report.UpperBoundaryC1KinkDeg, Config.MaxAllowedUpperPecKinkDeg));
			}
			if (Report.FailureCodes.Contains(TEXT("MORPH_UPPER_POLE_IMPLANT_SHELF_RATIO")))
			{
				PushMorphOffender(TEXT("MORPH_UPPER_POLE_IMPLANT_SHELF_RATIO"), TEXT("UpperPoleSagittal"),
					FMath::Max(Report.UpperPoleShelfBulgeMm, Report.UpperPoleFraction * 100.0f),
					Config.MaxAllowedUpperPoleShelfBulgeMm > 0.0f ? Config.MaxAllowedUpperPoleShelfBulgeMm : Config.MaxAllowedUpperPoleFraction * 100.0f,
					FString::Printf(TEXT("Upper-pole implant shelf ratio: UP:LP=%.3f (limit %.3f), ShelfBulge=%.1f mm (limit %.1f mm)."),
						Report.UpperPoleFraction, Config.MaxAllowedUpperPoleFraction, Report.UpperPoleShelfBulgeMm, Config.MaxAllowedUpperPoleShelfBulgeMm));
			}
			if (Report.FailureCodes.Contains(TEXT("MORPH_SAGITTAL_SKI_RAMP_BEAK")))
			{
				PushMorphOffender(TEXT("MORPH_SAGITTAL_SKI_RAMP_BEAK"), TEXT("SagittalApex"), FMath::Max(0.0f, Config.MinAllowedApexIncludedAngleDeg - Report.ApexSagittalBeakAngleDeg), Report.ApexSagittalBeakAngleDeg,
					FString::Printf(TEXT("Pointy sagittal apex included angle=%.1f deg (min %.1f deg)."), Report.ApexSagittalBeakAngleDeg, Config.MinAllowedApexIncludedAngleDeg));
			}
			if (Report.FailureCodes.Contains(TEXT("MORPH_INTRA_MOUND_CONCAVE_SADDLE_DENT")))
			{
				PushMorphOffender(TEXT("MORPH_INTRA_MOUND_CONCAVE_SADDLE_DENT"), TEXT("HorizontalMound"), Report.IntraMoundConcaveDentMm, Config.MaxAllowedIntraMoundDentMm,
					FString::Printf(TEXT("Intra-mound concave dent=%.2f mm (limit %.2f mm)."), Report.IntraMoundConcaveDentMm, Config.MaxAllowedIntraMoundDentMm));
			}
			if (Report.FailureCodes.Contains(TEXT("MORPH_PERIPHERAL_SIDE_CURVE_DEFLATION")))
			{
				PushMorphOffender(TEXT("MORPH_PERIPHERAL_SIDE_CURVE_DEFLATION"), TEXT("LateralTransition"), static_cast<float>(Report.PeripheralGhostHaloInflectionCount) * 10.0f, 0.0f,
					FString::Printf(TEXT("%d peripheral curvature-sign inflection reversals."), Report.PeripheralGhostHaloInflectionCount));
			}
			if (Report.FailureCodes.Contains(TEXT("MORPH_TORPEDO_FLAT_SIDE_WALLS")))
			{
				PushMorphOffender(TEXT("MORPH_TORPEDO_FLAT_SIDE_WALLS"), TEXT("LateralWall"), Report.LateralWallFlatnessRatio * 100.0f, 72.0f,
					FString::Printf(TEXT("Flat lateral wall ratio=%.2f (> 0.72)."), Report.LateralWallFlatnessRatio));
			}
			if (Report.FailureCodes.Contains(TEXT("MORPH_CONTINUUM_VOLUME_NON_MONOTONIC")))
			{
				PushMorphOffender(TEXT("MORPH_CONTINUUM_VOLUME_NON_MONOTONIC"), TEXT("MorphContinuum"), Report.TotalMoundVolumeMl, 0.0f,
					TEXT("Ordered MorphTarget continuum volume decreased across tiers."));
			}
			FinalizeTopOpticsOffenders(Report.TopOffenders, 16);
			const FOpticsJsonMetric Metrics[] = {
				FOpticsJsonMetric::Str(TEXT("targetName"), Report.TargetName),
				FOpticsJsonMetric::Bool(TEXT("usedHardwareRhi"), Report.bUsedHardwareRhi),
				FOpticsJsonMetric::Number(TEXT("evaluatedLod"), Report.EvaluatedLod),
				FOpticsJsonMetric::Number(TEXT("sliceApexElevationCm"), Report.SliceApexElevationCm),
				FOpticsJsonMetric::Number(TEXT("bilateralApexSplayAngleDeg"), Report.BilateralApexSplayAngleDeg),
				FOpticsJsonMetric::Number(TEXT("intraMoundConcaveDentMm"), Report.IntraMoundConcaveDentMm),
				FOpticsJsonMetric::Number(TEXT("bottomFlatPlankSpanMm"), Report.BottomFlatPlankSpanMm),
				FOpticsJsonMetric::Number(TEXT("upperBoundaryC1KinkDeg"), Report.UpperBoundaryC1KinkDeg),
				FOpticsJsonMetric::Number(TEXT("apexSagittalBeakAngleDeg"), Report.ApexSagittalBeakAngleDeg),
				FOpticsJsonMetric::Number(TEXT("imfOverhangDropCm"), Report.ImfOverhangDropCm),
				FOpticsJsonMetric::Number(TEXT("totalMoundVolumeMl"), Report.TotalMoundVolumeMl),
				FOpticsJsonMetric::Number(TEXT("leftMoundVolumeMl"), Report.LeftMoundVolumeMl),
				FOpticsJsonMetric::Number(TEXT("rightMoundVolumeMl"), Report.RightMoundVolumeMl),
				FOpticsJsonMetric::Number(TEXT("meanSingleMoundVolumeMl"), Report.MeanSingleMoundVolumeMl),
				FOpticsJsonMetric::Number(TEXT("upperPoleFraction"), Report.UpperPoleFraction),
				FOpticsJsonMetric::Number(TEXT("upperPoleShelfBulgeMm"), Report.UpperPoleShelfBulgeMm),
				FOpticsJsonMetric::Number(TEXT("baseFootprintWidthCm"), Report.BaseFootprintWidthCm),
				FOpticsJsonMetric::Number(TEXT("lateralSidewinderReachRatio"), Report.LateralSidewinderReachRatio),
				FOpticsJsonMetric::Bool(TEXT("continuumMonotonic"), Report.bContinuumMonotonic)
			};
			Report.SummaryJson = BuildOpticsSummaryJson(
				TEXT("AuditAnatomicalCrossSectionsAndContinuumOptics"),
				Report.bPassed,
				Report.FailureCode,
				Report.FailureCodes,
				Metrics,
				Report.TopOffenders,
				16);
		}

		if (!Config.OptionalDiagnosticStripPngPath.IsEmpty())
		{
			const FString FullPng = FPaths::ConvertRelativePathToFull(Config.OptionalDiagnosticStripPngPath);
			IFileManager::Get().MakeDirectory(*FPaths::GetPath(FullPng), true);
			if (MorphologyOpticsInternal::ComposeMorphologyStripPng(FullPng, SafeRes, AllTierViz, Report))
			{
				Report.DiagnosticStripPngPath = FullPng;
			}
		}

		Report.SummaryLog = FString::Printf(
			TEXT("[AgentDataOptics — MorphologyOptics] %s (%s) Target=%s LOD=%d | Splay=%.1f deg | BottomPlank=%.1f mm | UpperKink=%.1f deg | UP:LP=%.2f (Bulge=%.1f mm) | BW=%.1f cm (LatReach=%.2f) | Beak=%.1f deg | Dent=%.2f mm | Halo=%d | WallFlat=%.2f | ImfDrop=%.2f cm | Vol=%.1f mL (1x=%.1f mL, Tiers=%d, Monotonic=%s)"),
			Report.bPassed ? TEXT("PASS") : TEXT("FAIL"),
			*Report.FailureCode,
			*Report.TargetName,
			Report.EvaluatedLod,
			Report.BilateralApexSplayAngleDeg,
			Report.BottomFlatPlankSpanMm,
			Report.UpperBoundaryC1KinkDeg,
			Report.UpperPoleFraction,
			Report.UpperPoleShelfBulgeMm,
			Report.BaseFootprintWidthCm,
			Report.LateralSidewinderReachRatio,
			Report.ApexSagittalBeakAngleDeg,
			Report.IntraMoundConcaveDentMm,
			Report.PeripheralGhostHaloInflectionCount,
			Report.LateralWallFlatnessRatio,
			Report.ImfOverhangDropCm,
			Report.TotalMoundVolumeMl,
			Report.MeanSingleMoundVolumeMl,
			Report.ContinuumTiers.Num(),
			Report.bContinuumMonotonic ? TEXT("YES") : TEXT("NO"));
		return Report;
	}

	FAnatomicalPoseDeltaReport EvaluateAnatomicalPoseDeltaFromLandmarks(
		const FAnatomicalPoseStateLandmarks& Neutral,
		const FAnatomicalPoseStateLandmarks& Posed,
		const FAnatomicalPoseDeltaConfig& Config)
	{
		FAnatomicalPoseDeltaReport Report;
		if (!Neutral.bValid || !Posed.bValid ||
			Neutral.LeftApexLocalCm.ContainsNaN() || Neutral.RightApexLocalCm.ContainsNaN() ||
			Posed.LeftApexLocalCm.ContainsNaN() || Posed.RightApexLocalCm.ContainsNaN())
		{
			Report.bPassed = false;
			Report.FailureCode = TEXT("POSE_DELTA_UNREADABLE_GEOMETRY");
			Report.FailureCodes.Add(TEXT("POSE_DELTA_UNREADABLE_GEOMETRY"));
			Report.SummaryLog = TEXT("[AgentDataOptics — PoseDelta] FAIL (POSE_DELTA_UNREADABLE_GEOMETRY): Neutral or Posed landmarks invalid.");
			return Report;
		}

		Report.DetectedArmRaiseDeltaDeg = Posed.ArmElevationDeg - Neutral.ArmElevationDeg;
		Report.DetectedTorsoPitchDeltaDeg = Posed.TorsoPitchFromUpDeg - Neutral.TorsoPitchFromUpDeg;

		const FVector DeltaLCm = Posed.LeftApexLocalCm - Neutral.LeftApexLocalCm;
		const FVector DeltaRCm = Posed.RightApexLocalCm - Neutral.RightApexLocalCm;

		Report.LeftApexLiftMm = static_cast<float>(DeltaLCm.Z * 10.0);
		Report.RightApexLiftMm = static_cast<float>(DeltaRCm.Z * 10.0);
		Report.MeanApexLiftMm = 0.5f * (Report.LeftApexLiftMm + Report.RightApexLiftMm);

		Report.LeftApexAnteriorPendulationMm = static_cast<float>(DeltaLCm.Y * 10.0);
		Report.RightApexAnteriorPendulationMm = static_cast<float>(DeltaRCm.Y * 10.0);
		Report.MeanApexAnteriorPendulationMm = 0.5f * (Report.LeftApexAnteriorPendulationMm + Report.RightApexAnteriorPendulationMm);

		// +X = Left, -X = Right -> outward lateral shift is positive on both sides
		Report.LeftApexLateralShiftMm = static_cast<float>((FMath::Abs(Posed.LeftApexLocalCm.X) - FMath::Abs(Neutral.LeftApexLocalCm.X)) * 10.0);
		Report.RightApexLateralShiftMm = static_cast<float>((FMath::Abs(Posed.RightApexLocalCm.X) - FMath::Abs(Neutral.RightApexLocalCm.X)) * 10.0);
		Report.MeanApexLateralShiftMm = 0.5f * (Report.LeftApexLateralShiftMm + Report.RightApexLateralShiftMm);

		const float ShiftLMm = static_cast<float>(DeltaLCm.Size() * 10.0);
		const float ShiftRMm = static_cast<float>(DeltaRCm.Size() * 10.0);
		Report.MeanApexTotalShiftMm = 0.5f * (ShiftLMm + ShiftRMm);
		Report.BilateralApexShiftAsymmetryMm = FMath::Abs(ShiftLMm - ShiftRMm);

		const float ImfShiftL = (Posed.LeftImfElevCm - Neutral.LeftImfElevCm) * 10.0f;
		const float ImfShiftR = (Posed.RightImfElevCm - Neutral.RightImfElevCm) * 10.0f;
		Report.MeanImfVerticalShiftMm = 0.5f * (ImfShiftL + ImfShiftR);
		Report.UpperPoleStretchRatio = (Neutral.MeanUpperPoleArcCm > 0.5f && Posed.MeanUpperPoleArcCm > 0.5f)
			? (Posed.MeanUpperPoleArcCm / Neutral.MeanUpperPoleArcCm)
			: 1.0f;

		if (Config.MinExpectedApexShiftMm > 0.0f && Report.MeanApexTotalShiftMm < Config.MinExpectedApexShiftMm)
		{
			Report.FailureCodes.Add(TEXT("POSE_DELTA_FROZEN_RIGID_TISSUE"));
			FOpticsVertexOffender Off;
			Off.IssueType = TEXT("POSE_DELTA_FROZEN_RIGID_TISSUE");
			Off.RegionName = TEXT("BilateralApex");
			Off.LocationCm = Posed.LeftApexLocalCm;
			Off.SeverityMm = Config.MinExpectedApexShiftMm - Report.MeanApexTotalShiftMm;
			Off.SecondaryMetricMm = Report.MeanApexTotalShiftMm;
			Off.Detail = FString::Printf(TEXT("Mean 1G apex shift=%.1f mm < min expected %.1f mm (frozen rigid chest tissue)."),
				Report.MeanApexTotalShiftMm, Config.MinExpectedApexShiftMm);
			Report.TopOffenders.Add(MoveTemp(Off));
		}
		if (Config.MaxAllowedApexShiftMm > 0.0f && Report.MeanApexTotalShiftMm > Config.MaxAllowedApexShiftMm)
		{
			Report.FailureCodes.Add(TEXT("POSE_DELTA_EXCESSIVE_TISSUE_EXPLOSION"));
			FOpticsVertexOffender Off;
			Off.IssueType = TEXT("POSE_DELTA_EXCESSIVE_TISSUE_EXPLOSION");
			Off.RegionName = TEXT("BilateralApex");
			Off.LocationCm = Posed.LeftApexLocalCm;
			Off.SeverityMm = Report.MeanApexTotalShiftMm;
			Off.SecondaryMetricMm = Config.MaxAllowedApexShiftMm;
			Off.Detail = FString::Printf(TEXT("Mean 1G apex shift=%.1f mm > max allowed %.1f mm (tissue displacement explosion)."),
				Report.MeanApexTotalShiftMm, Config.MaxAllowedApexShiftMm);
			Report.TopOffenders.Add(MoveTemp(Off));
		}
		if (Config.MaxAllowedBilateralAsymmetryMm > 0.0f && Report.BilateralApexShiftAsymmetryMm > Config.MaxAllowedBilateralAsymmetryMm)
		{
			Report.FailureCodes.Add(TEXT("POSE_DELTA_BILATERAL_ASYMMETRY"));
			FOpticsVertexOffender Off;
			Off.IssueType = TEXT("POSE_DELTA_BILATERAL_ASYMMETRY");
			Off.RegionName = (ShiftLMm >= ShiftRMm) ? TEXT("LeftApex") : TEXT("RightApex");
			Off.LocationCm = (ShiftLMm >= ShiftRMm) ? Posed.LeftApexLocalCm : Posed.RightApexLocalCm;
			Off.SeverityMm = Report.BilateralApexShiftAsymmetryMm;
			Off.SecondaryMetricMm = Config.MaxAllowedBilateralAsymmetryMm;
			Off.Detail = FString::Printf(TEXT("Bilateral L=%.1fmm vs R=%.1fmm apex shift asymmetry=%.1fmm > %.1fmm."),
				ShiftLMm, ShiftRMm, Report.BilateralApexShiftAsymmetryMm, Config.MaxAllowedBilateralAsymmetryMm);
			Report.TopOffenders.Add(MoveTemp(Off));
		}

		Report.FailureCode = (Report.FailureCodes.Num() > 0) ? Report.FailureCodes[0] : TEXT("NONE");
		Report.bPassed = (Report.FailureCodes.Num() == 0);
		FinalizeTopOpticsOffenders(Report.TopOffenders, 16);

		const FOpticsJsonMetric Metrics[] = {
			FOpticsJsonMetric::Number(TEXT("detectedArmRaiseDeltaDeg"), Report.DetectedArmRaiseDeltaDeg),
			FOpticsJsonMetric::Number(TEXT("detectedTorsoPitchDeltaDeg"), Report.DetectedTorsoPitchDeltaDeg),
			FOpticsJsonMetric::Number(TEXT("meanApexLiftMm"), Report.MeanApexLiftMm),
			FOpticsJsonMetric::Number(TEXT("meanApexAnteriorPendulationMm"), Report.MeanApexAnteriorPendulationMm),
			FOpticsJsonMetric::Number(TEXT("meanApexLateralShiftMm"), Report.MeanApexLateralShiftMm),
			FOpticsJsonMetric::Number(TEXT("meanApexTotalShiftMm"), Report.MeanApexTotalShiftMm),
			FOpticsJsonMetric::Number(TEXT("meanImfVerticalShiftMm"), Report.MeanImfVerticalShiftMm),
			FOpticsJsonMetric::Number(TEXT("upperPoleStretchRatio"), Report.UpperPoleStretchRatio),
			FOpticsJsonMetric::Number(TEXT("bilateralApexShiftAsymmetryMm"), Report.BilateralApexShiftAsymmetryMm)
		};
		Report.SummaryJson = BuildOpticsSummaryJson(
			TEXT("AuditAnatomicalPoseDeltaOptics"),
			Report.bPassed,
			Report.FailureCode,
			Report.FailureCodes,
			Metrics,
			Report.TopOffenders,
			16);
		Report.SummaryLog = FString::Printf(
			TEXT("[AgentDataOptics — PoseDelta] %s (%s) | ArmDelta=%.1f deg PitchDelta=%.1f deg | Lift=%.1f mm (L=%.1f R=%.1f) | AntPend=%.1f mm | LatShift=%.1f mm | TotalShift=%.1f mm | ImfShift=%.1f mm | UpStretch=%.2fx | Asym=%.1f mm"),
			Report.bPassed ? TEXT("PASS") : TEXT("FAIL"),
			*Report.FailureCode,
			Report.DetectedArmRaiseDeltaDeg,
			Report.DetectedTorsoPitchDeltaDeg,
			Report.MeanApexLiftMm,
			Report.LeftApexLiftMm,
			Report.RightApexLiftMm,
			Report.MeanApexAnteriorPendulationMm,
			Report.MeanApexLateralShiftMm,
			Report.MeanApexTotalShiftMm,
			Report.MeanImfVerticalShiftMm,
			Report.UpperPoleStretchRatio,
			Report.BilateralApexShiftAsymmetryMm);
		return Report;
	}

	FAnatomicalPoseDeltaReport AuditAnatomicalPoseDeltaOptics(
		UObject* NeutralTargetMeshOrComponent,
		UObject* OptionalPosedTargetMeshOrComponent,
		UAnimSequenceBase* OptionalPoseAnimation,
		const FAnatomicalPoseDeltaConfig& Config)
	{
		FAnatomicalPoseDeltaReport Report;
		auto FailClosed = [&Report](const TCHAR* Code, const FString& Msg) -> FAnatomicalPoseDeltaReport
		{
			Report.bPassed = false;
			Report.FailureCode = Code;
			Report.FailureCodes.AddUnique(Code);
			Report.SummaryLog = FString::Printf(TEXT("[AgentDataOptics — PoseDelta] FAIL (%s): %s"), Code, *Msg);
			return Report;
		};

		if (!IsValid(NeutralTargetMeshOrComponent) ||
			((NeutralTargetMeshOrComponent->IsA<AActor>() || NeutralTargetMeshOrComponent->IsA<UActorComponent>()) && NeutralTargetMeshOrComponent->IsTemplate()))
		{
			return FailClosed(TEXT("POSE_DELTA_INVALID_INPUT"), TEXT("NeutralTargetMeshOrComponent is null or a CDO/template."));
		}
		if (OptionalPosedTargetMeshOrComponent != nullptr &&
			(!IsValid(OptionalPosedTargetMeshOrComponent) ||
				((OptionalPosedTargetMeshOrComponent->IsA<AActor>() || OptionalPosedTargetMeshOrComponent->IsA<UActorComponent>()) && OptionalPosedTargetMeshOrComponent->IsTemplate())))
		{
			return FailClosed(TEXT("POSE_DELTA_INVALID_INPUT"), TEXT("OptionalPosedTargetMeshOrComponent is pending kill or a CDO/template."));
		}
		if (OptionalPoseAnimation != nullptr && (!IsValid(OptionalPoseAnimation) || OptionalPoseAnimation->IsTemplate()))
		{
			return FailClosed(TEXT("POSE_DELTA_INVALID_INPUT"), TEXT("OptionalPoseAnimation is invalid or a template."));
		}

		Report.NeutralTargetName = NeutralTargetMeshOrComponent->GetName();
		Report.PosedTargetName = OptionalPosedTargetMeshOrComponent ? OptionalPosedTargetMeshOrComponent->GetName() : NeutralTargetMeshOrComponent->GetName();

		auto ResolveTargetComponent = [&](UObject* Target, TUniquePtr<FPreviewScene>& OutOwnedScene) -> UPrimitiveComponent*
		{
			if (!IsValid(Target)) return nullptr;
			if (UPrimitiveComponent* Prim = Cast<UPrimitiveComponent>(Target)) return Prim;
			if (AActor* Act = Cast<AActor>(Target))
			{
				TArray<UPrimitiveComponent*> Prims;
				CollectActorHierarchyPrimitiveComponents(Act, Prims, true);
				int32 BestScore = INT_MIN;
				UPrimitiveComponent* Best = nullptr;
				for (UPrimitiveComponent* P : Prims)
				{
					if (!IsValid(P)) continue;
					if (USkeletalMeshComponent* SkC = Cast<USkeletalMeshComponent>(P); SkC && SkC->GetSkeletalMeshAsset())
					{
						const FString Low = SkC->GetName().ToLower();
						const bool bIsHeadOrHair = Low.Contains(TEXT("face")) || Low.Contains(TEXT("head")) || Low.Contains(TEXT("hair")) || Low.Contains(TEXT("beard"));
						const int32 Score = (SkC->IsVisible() ? 10000 : 0) + (!bIsHeadOrHair ? 5000 : 0) +
							(!SkC->LeaderPoseComponent.IsValid() ? 2000 : 0) + (ClassifyComponentLayerRank(SkC) == 0 ? 1000 : 0);
						if (Score > BestScore) { BestScore = Score; Best = SkC; }
					}
					else if (!Best && P->IsVisible())
					{
						Best = P;
					}
				}
				return Best;
			}
			if (USkeletalMesh* SM = Cast<USkeletalMesh>(Target))
			{
				FPreviewScene::ConstructionValues CV;
				CV.SetTransactional(false);
				CV.SetCreatePhysicsScene(false);
				OutOwnedScene = MakeUnique<FPreviewScene>(CV);
				AActor* Host = OutOwnedScene->GetWorld()->SpawnActor<AActor>();
				USkeletalMeshComponent* SkC = NewObject<USkeletalMeshComponent>(Host, TEXT("PoseDeltaTempSkel"));
				SkC->SetSkeletalMesh(SM);
				if (Config.ActiveLOD > 0) SkC->SetForcedLOD(Config.ActiveLOD + 1);
				Host->SetRootComponent(SkC);
				SkC->RegisterComponent();
				return SkC;
			}
			if (UStaticMesh* StM = Cast<UStaticMesh>(Target))
			{
				FPreviewScene::ConstructionValues CV;
				CV.SetTransactional(false);
				CV.SetCreatePhysicsScene(false);
				OutOwnedScene = MakeUnique<FPreviewScene>(CV);
				AActor* Host = OutOwnedScene->GetWorld()->SpawnActor<AActor>();
				UStaticMeshComponent* SMC = NewObject<UStaticMeshComponent>(Host, TEXT("PoseDeltaTempStatic"));
				SMC->SetStaticMesh(StM);
				if (Config.ActiveLOD > 0) SMC->ForcedLodModel = Config.ActiveLOD + 1;
				Host->SetRootComponent(SMC);
				SMC->RegisterComponent();
				return SMC;
			}
			return nullptr;
		};

		auto ExtractPoseLandmarksFromGeom = [&](
			UPrimitiveComponent* Prim,
			const FActualGpuMeshReadbackData& Geom,
			FAnatomicalPoseStateLandmarks& OutLM,
			MorphologyOpticsInternal::FSingleStateSliceViz& OutViz,
			bool bForceStaticArmsInvariantZ) -> bool
		{
			OutLM = FAnatomicalPoseStateLandmarks();
			if (!IsValid(Prim) || Geom.WorldPositions.Num() < 8 || Geom.Indices.Num() < 12) return false;

			const USkinnedMeshComponent* Skinned = Cast<USkinnedMeshComponent>(Prim);
			FIntrinsicCharacterFrame Frame;
			if (Skinned)
			{
				Frame = DeriveIntrinsicCharacterFrame(Skinned, /*bAllowRefPoseFallback=*/true);
			}
			else
			{
				const FTransform Xf = Prim->GetComponentTransform();
				Frame.Origin = Xf.GetLocation();
				Frame.UpAxis = Xf.GetUnitAxis(EAxis::Z).GetSafeNormal();
				Frame.LeftAxis = Xf.GetUnitAxis(EAxis::X).GetSafeNormal();
				Frame.FwdAxis = Xf.GetUnitAxis(EAxis::Y).GetSafeNormal();
				if (Frame.UpAxis.IsNearlyZero()) Frame.UpAxis = FVector::UpVector;
				if (Frame.LeftAxis.IsNearlyZero()) Frame.LeftAxis = FVector::ForwardVector;
				if (Frame.FwdAxis.IsNearlyZero()) Frame.FwdAxis = FVector::RightVector;
			}

			// Measure torso pitch and upper-arm elevation from live bones when skeletal
			if (Skinned && Skinned->GetSkinnedAsset() && Skinned->GetNumComponentSpaceTransforms() > 0)
			{
				OutLM.TorsoPitchFromUpDeg = static_cast<float>(FMath::RadiansToDegrees(FMath::Acos(
					FMath::Clamp(FVector::DotProduct(Frame.UpAxis.GetSafeNormal(), FVector::UpVector), -1.0, 1.0))));
				const FReferenceSkeleton& RefSkel = Skinned->GetSkinnedAsset()->GetRefSkeleton();
				int32 UpperArmL = INDEX_NONE, LowerArmL = INDEX_NONE, UpperArmR = INDEX_NONE, LowerArmR = INDEX_NONE;
				for (int32 b = 0; b < RefSkel.GetNum(); ++b)
				{
					const FString Low = RefSkel.GetBoneName(b).ToString().ToLower();
					const bool bL = Low.EndsWith(TEXT("_l")) || Low.Contains(TEXT("left"));
					const bool bR = Low.EndsWith(TEXT("_r")) || Low.Contains(TEXT("right"));
					if (Low.Contains(TEXT("upperarm")))
					{
						if (bL && UpperArmL == INDEX_NONE) UpperArmL = b;
						else if (bR && UpperArmR == INDEX_NONE) UpperArmR = b;
					}
					else if (Low.Contains(TEXT("lowerarm")) || Low.Contains(TEXT("forearm")))
					{
						if (bL && LowerArmL == INDEX_NONE) LowerArmL = b;
						else if (bR && LowerArmR == INDEX_NONE) LowerArmR = b;
					}
				}
				auto ArmElev = [&](int32 UIdx, int32 LIdx) -> float
				{
					if (UIdx == INDEX_NONE || LIdx == INDEX_NONE ||
						UIdx >= Skinned->GetNumComponentSpaceTransforms() || LIdx >= Skinned->GetNumComponentSpaceTransforms())
					{
						return 0.0f;
					}
					const FVector PU = Skinned->GetBoneTransform(UIdx, Skinned->GetComponentTransform()).GetLocation();
					const FVector PL = Skinned->GetBoneTransform(LIdx, Skinned->GetComponentTransform()).GetLocation();
					const FVector Dir = (PL - PU).GetSafeNormal();
					if (Dir.IsNearlyZero()) return 0.0f;
					// 0 deg = arm hanging down (-UpAxis), 90 deg = horizontal T-pose, 180 deg = straight overhead (+UpAxis)
					return static_cast<float>(FMath::RadiansToDegrees(FMath::Acos(FMath::Clamp(FVector::DotProduct(Dir, -Frame.UpAxis), -1.0, 1.0))));
				};
				const float EL = ArmElev(UpperArmL, LowerArmL);
				const float ER = ArmElev(UpperArmR, LowerArmR);
				OutLM.ArmElevationDeg = (EL > 0.0f && ER > 0.0f) ? (0.5f * (EL + ER)) : FMath::Max(EL, ER);
			}

			TBitArray<> IsArmVert;
			MorphologyOpticsInternal::BuildArmVertexMask(Skinned, Geom.ActiveLOD, Geom.WorldPositions.Num(), IsArmVert);

			const int32 NumV = Geom.WorldPositions.Num();
			TArray<FVector> LocalPos;
			LocalPos.Init(FVector::ZeroVector, NumV);
			TBitArray<> ValidV(false, NumV);
			double MinElev = 1.0e18, MaxElev = -1.0e18, MaxAbsLat = 4.0;
			for (int32 v = 0; v < NumV; ++v)
			{
				if (Geom.ValidSectionVertexMask.IsValidIndex(v) && !Geom.ValidSectionVertexMask[v]) continue;
				if (IsArmVert.IsValidIndex(v) && IsArmVert[v]) continue;
				const FVector& WP = Geom.WorldPositions[v];
				if (!FMath::IsFinite(WP.X) || !FMath::IsFinite(WP.Y) || !FMath::IsFinite(WP.Z) || WP.GetAbsMax() > 1.0e7) continue;
				const FVector Rel = WP - Frame.Origin;
				const FVector LP(FVector::DotProduct(Rel, Frame.LeftAxis), FVector::DotProduct(Rel, Frame.FwdAxis), FVector::DotProduct(Rel, Frame.UpAxis));
				LocalPos[v] = LP;
				ValidV[v] = true;
				MinElev = FMath::Min(MinElev, LP.Z);
				MaxElev = FMath::Max(MaxElev, LP.Z);
				MaxAbsLat = FMath::Max(MaxAbsLat, FMath::Abs(LP.X));
			}
			if (MinElev > MaxElev) return false;

			struct FTri3 { int32 I0, I1, I2; };
			TArray<FTri3> Tris;
			Tris.Reserve(Geom.Indices.Num() / 3);
			for (int32 t = 0; t + 2 < Geom.Indices.Num(); t += 3)
			{
				const int32 I0 = static_cast<int32>(Geom.Indices[t]);
				const int32 I1 = static_cast<int32>(Geom.Indices[t + 1]);
				const int32 I2 = static_cast<int32>(Geom.Indices[t + 2]);
				if (!LocalPos.IsValidIndex(I0) || !LocalPos.IsValidIndex(I1) || !LocalPos.IsValidIndex(I2)) continue;
				if (!ValidV[I0] || !ValidV[I1] || !ValidV[I2]) continue;
				Tris.Add({ I0, I1, I2 });
			}
			if (Tris.Num() < 8) return false;

			// For static scans (no skeleton), find arms-invariant vertical chest band by detecting the midline torso
			// upper termination (neck constriction) so overhead raised arms cannot bias SpanElev!
			double BandLo = MinElev + 0.50 * FMath::Max(MaxElev - MinElev, 10.0);
			double BandHi = MinElev + 0.86 * FMath::Max(MaxElev - MinElev, 10.0);
			double RefElevOrigin = 0.0;
			double LatScanLimit = MaxAbsLat * 0.72;
			if (Skinned && Frame.bDerivedFromSkeleton)
			{
				FAnatomicalBustRegion BustRegion;
				ResolveAnatomicalBustRegion(Skinned, Geom, nullptr, Frame, BustRegion);
				if (BustRegion.bValid && BustRegion.bDerivedFromSkeleton)
				{
					BandLo = BustRegion.BustBandMinUp;
					BandHi = BustRegion.BustBandMaxUp;
					LatScanLimit = FMath::Min(LatScanLimit, BustRegion.TorsoHalfWidthCm * 0.85);
				}
			}
			else if (bForceStaticArmsInvariantZ)
			{
				// Measure midline central-core Z extent strictly within |Lat| <= 10 cm (immune to arms raised laterally/overhead)
				double CoreMaxZ = MinElev;
				for (int32 v = 0; v < NumV; ++v)
				{
					if (!ValidV[v]) continue;
					if (FMath::Abs(LocalPos[v].X) <= 10.0)
					{
						CoreMaxZ = FMath::Max(CoreMaxZ, LocalPos[v].Z);
					}
				}
				const double CoreSpan = FMath::Max(CoreMaxZ - MinElev, 10.0);
				const double FullBodyAlpha = FMath::SmoothStep(60.0, 120.0, CoreSpan);
				BandLo = MinElev + FMath::Lerp(0.22, 0.55, FullBodyAlpha) * CoreSpan;
				BandHi = MinElev + 0.86 * CoreSpan;
			}
			// Always anchor both targets to sole/base MinElev when comparing in static/mixed TwoMesh mode
			// so a skeletal mesh (pelvis-origin Z) paired against a static 3D scan (sole-origin Z) never incurs a ~950mm offset!
			if (bForceStaticArmsInvariantZ)
			{
				RefElevOrigin = MinElev;
			}

			double ApexElev = 0.5 * (BandLo + BandHi);
			double BestFwd = -1.0e18;
			for (int32 v = 0; v < NumV; ++v)
			{
				if (!ValidV[v]) continue;
				const FVector& LP = LocalPos[v];
				if (LP.Z < BandLo || LP.Z > BandHi || FMath::Abs(LP.X) > LatScanLimit) continue;
				if (LP.Y > BestFwd)
				{
					BestFwd = LP.Y;
					ApexElev = LP.Z;
				}
			}

			// Slice horizontal loop at ApexElev
			TArray<MorphologyOpticsInternal::FSeg2D> HSegs;
			for (const FTri3& T : Tris)
			{
				MorphologyOpticsInternal::FSeg2D S;
				if (MorphologyOpticsInternal::SliceTriangleWithAxisPlane(LocalPos[T.I0], LocalPos[T.I1], LocalPos[T.I2], 2, ApexElev, S))
				{
					HSegs.Add(S);
				}
			}
			TArray<TArray<FVector2D>> HChains;
			MorphologyOpticsInternal::ChainSegments2D(HSegs, 0.08, HChains);
			int32 BestH = INDEX_NONE;
			double BestHScore = -1.0e18;
			for (int32 ci = 0; ci < HChains.Num(); ++ci)
			{
				if (HChains[ci].Num() < 6) continue;
				double MinL = 1.0e18, MaxL = -1.0e18;
				for (const FVector2D& P : HChains[ci]) { MinL = FMath::Min(MinL, P.X); MaxL = FMath::Max(MaxL, P.X); }
				const bool bMid = (MinL <= 1.5 && MaxL >= -1.5);
				const double Sc = (bMid ? 10000.0 : -5000.0) + static_cast<double>(HChains[ci].Num()) + (MaxL - MinL) * 10.0;
				if (Sc > BestHScore) { BestHScore = Sc; BestH = ci; }
			}
			if (BestH == INDEX_NONE) return false;
			const TArray<FVector2D>& Loop = HChains[BestH];
			OutViz.HorizTorsoLoop = Loop;
			OutViz.ApexElev = ApexElev;

			double MinF = 1.0e18, MaxF = -1.0e18, MinL = 1.0e18, MaxL = -1.0e18;
			for (const FVector2D& P : Loop)
			{
				MinF = FMath::Min(MinF, P.Y); MaxF = FMath::Max(MaxF, P.Y);
				MinL = FMath::Min(MinL, P.X); MaxL = FMath::Max(MaxL, P.X);
			}
			const double MidF = 0.5 * (MinF + MaxF);
			const double HalfLat = FMath::Max(0.5 * (MaxL - MinL), 6.0);
			double SternumFwd = MaxF;
			FVector2D BestTipL(HalfLat * 0.42, MidF), BestTipR(-HalfLat * 0.42, MidF);
			bool bGotL = false, bGotR = false;
			for (const FVector2D& P : Loop)
			{
				if (P.Y < MidF) continue;
				if (FMath::Abs(P.X) <= HalfLat * 0.14) SternumFwd = FMath::Min(SternumFwd, P.Y);
				if (P.X >= HalfLat * 0.08 && P.X <= HalfLat * 0.88 && (!bGotL || P.Y > BestTipL.Y))
				{
					BestTipL = P; bGotL = true;
				}
				if (P.X <= -HalfLat * 0.08 && P.X >= -HalfLat * 0.88 && (!bGotR || P.Y > BestTipR.Y))
				{
					BestTipR = P; bGotR = true;
				}
			}
			if (!bGotL && !bGotR) return false;
			if (!bGotL) BestTipL = FVector2D(-BestTipR.X, BestTipR.Y);
			if (!bGotR) BestTipR = FVector2D(-BestTipL.X, BestTipL.Y);
			OutViz.LeftApexTip = BestTipL;
			OutViz.RightApexTip = BestTipR;
			OutViz.LeftBaseMid = FVector2D(BestTipL.X, SternumFwd);
			OutViz.RightBaseMid = FVector2D(BestTipR.X, SternumFwd);

			// Refine exact 3D Apex, IMF elevation, and upper-pole arc length from Left & Right sagittal meridian slices!
			// Anchor static-mesh anterior-posterior FwdOrigin strictly to the posterior spine back-wall (MinF)
			// rather than MidF = 0.5*(MinF+MaxF), because MidF drifts forward by 50% of any breast pendulation!
			const double BackSpineFwdOrigin = bForceStaticArmsInvariantZ ? MinF : 0.0;
			auto ExtractSideMeridian = [&](double SliceLat, FVector& OutApex3D, float& OutImfElev, float& OutUpperArc, TArray<FVector2D>& OutChain)
			{
				OutApex3D = FVector(SliceLat, (SliceLat >= 0.0 ? BestTipL.Y : BestTipR.Y) - BackSpineFwdOrigin, ApexElev - RefElevOrigin);
				OutImfElev = static_cast<float>(ApexElev - RefElevOrigin - 5.0);
				OutUpperArc = 0.0f;
				TArray<MorphologyOpticsInternal::FSeg2D> SSegs;
				const double WinLo = ApexElev - FMath::Max(HalfLat * 1.15, 14.0);
				const double WinHi = ApexElev + FMath::Max(HalfLat * 1.15, 14.0);
				for (const FTri3& T : Tris)
				{
					const FVector& A = LocalPos[T.I0];
					const FVector& B = LocalPos[T.I1];
					const FVector& C = LocalPos[T.I2];
					if (FMath::Max3(A.Z, B.Z, C.Z) < WinLo || FMath::Min3(A.Z, B.Z, C.Z) > WinHi) continue;
					if (FMath::Max3(A.Y, B.Y, C.Y) < MidF - 2.0) continue;
					MorphologyOpticsInternal::FSeg2D Seg;
					if (MorphologyOpticsInternal::SliceTriangleWithAxisPlane(A, B, C, 0, SliceLat, Seg)) SSegs.Add(Seg);
				}
				TArray<TArray<FVector2D>> SChains;
				MorphologyOpticsInternal::ChainSegments2D(SSegs, 0.08, SChains);
				int32 BestC = INDEX_NONE;
				double BestMaxF = -1.0e18;
				for (int32 ci = 0; ci < SChains.Num(); ++ci)
				{
					if (SChains[ci].Num() < 5) continue;
					for (const FVector2D& P : SChains[ci])
					{
						if (P.X > BestMaxF) { BestMaxF = P.X; BestC = ci; }
					}
				}
				if (BestC == INDEX_NONE) return;
				TArray<FVector2D> Ch = SChains[BestC];
				if (Ch.Last().Y > Ch[0].Y) Algo::Reverse(Ch);
				OutChain = Ch;
				int32 AIdx = 0;
				double PeakF = -1.0e18;
				for (int32 i = 0; i < Ch.Num(); ++i)
				{
					if (Ch[i].X > PeakF) { PeakF = Ch[i].X; AIdx = i; }
				}
				FVector2D APt = Ch[AIdx];
				// Sub-ring 3-point parabolic refinement of (Fwd, Elev) peak so coarse vertical ring spacing resolves mm-accurate lift!
				if (AIdx > 0 && AIdx + 1 < Ch.Num())
				{
					const double Z0 = Ch[AIdx - 1].Y, F0 = Ch[AIdx - 1].X;
					const double Z1 = Ch[AIdx].Y,     F1 = Ch[AIdx].X;
					const double Z2 = Ch[AIdx + 1].Y, F2 = Ch[AIdx + 1].X;
					const double D01 = Z0 - Z1;
					const double D12 = Z1 - Z2;
					const double D02 = Z0 - Z2;
					if (FMath::Abs(D01) > 1.0e-4 && FMath::Abs(D12) > 1.0e-4 && FMath::Abs(D02) > 1.0e-4)
					{
						const double AQuad = ((F0 - F1) / D01 - (F1 - F2) / D12) / D02;
						if (AQuad < -1.0e-5)
						{
							const double BQuad = (F0 - F1) / D01 - AQuad * (Z0 + Z1);
							const double ZPeak = -0.5 * BQuad / AQuad;
							const double ZMin = FMath::Min3(Z0, Z1, Z2);
							const double ZMax = FMath::Max3(Z0, Z1, Z2);
							if (ZPeak >= ZMin && ZPeak <= ZMax)
							{
								const double FPeak = F1 + (ZPeak - Z1) * (AQuad * (ZPeak + Z1) + BQuad);
								if (FPeak >= F1)
								{
									APt.X = FPeak;
									APt.Y = ZPeak;
								}
							}
						}
					}
				}
				OutApex3D = FVector(SliceLat, APt.X - BackSpineFwdOrigin, APt.Y - RefElevOrigin);

				const double Relief = FMath::Max(PeakF - SternumFwd, 0.5);
				// Upper-pole arc length from upper entry root to apex
				const double MaxUpCm = FMath::Clamp(HalfLat * 0.90, 7.0, 18.0);
				int32 UpIdx = AIdx;
				for (int32 i = AIdx - 1; i >= 0; --i)
				{
					if (Ch[i].Y - APt.Y > MaxUpCm) break;
					UpIdx = i;
					if ((Ch[i].X - SternumFwd) <= Relief * 0.15) break;
				}
				double Arc = 0.0;
				for (int32 i = UpIdx; i < AIdx; ++i) Arc += FVector2D::Distance(Ch[i], Ch[i + 1]);
				OutUpperArc = static_cast<float>(Arc);

				// IMF crease elevation: lowest point or tucked crease root below apex
				double MinLowElev = APt.Y;
				double ImfRootElev = APt.Y;
				bool bFoundImf = false;
				for (int32 i = AIdx; i + 1 < Ch.Num(); ++i)
				{
					const FVector2D& A = Ch[i];
					const FVector2D& B = Ch[i + 1];
					if (B.Y < MinLowElev) { MinLowElev = B.Y; ImfRootElev = B.Y; }
					else if (B.Y > MinLowElev + 0.05 && B.X < APt.X - 0.3) { ImfRootElev = FMath::Max(ImfRootElev, B.Y); bFoundImf = true; }
					const FVector2D D = B - A;
					if (i > AIdx + 2 && D.Y < -0.15 && FMath::Abs(D.X) < 0.20 * FMath::Abs(D.Y) && (PeakF - B.X) >= Relief * 0.65)
					{
						if (!bFoundImf) ImfRootElev = A.Y;
						break;
					}
				}
				OutImfElev = static_cast<float>(ImfRootElev - RefElevOrigin);
			};

			float ArcL = 0.0f, ArcR = 0.0f;
			ExtractSideMeridian(BestTipL.X, OutLM.LeftApexLocalCm, OutLM.LeftImfElevCm, ArcL, OutViz.LeftSagChain);
			ExtractSideMeridian(BestTipR.X, OutLM.RightApexLocalCm, OutLM.RightImfElevCm, ArcR, OutViz.RightSagChain);
			OutLM.MeanUpperPoleArcCm = (ArcL > 0.0f && ArcR > 0.0f) ? (0.5f * (ArcL + ArcR)) : FMath::Max(ArcL, ArcR);
			OutLM.bValid = true;
			return true;
		};

		TUniquePtr<FPreviewScene> OwnedNeutralScene, OwnedPosedScene;
		UPrimitiveComponent* NeutralPrim = ResolveTargetComponent(NeutralTargetMeshOrComponent, OwnedNeutralScene);
		if (!IsValid(NeutralPrim) || !IsValid(NeutralPrim->GetWorld()))
		{
			return FailClosed(TEXT("POSE_DELTA_INVALID_INPUT"), TEXT("Could not resolve a valid registered Neutral target component."));
		}

		const bool bTwoMeshMode = (OptionalPosedTargetMeshOrComponent != nullptr);
		const int32 SafeRes = FMath::Clamp(Config.StripResolution, 192, 1024);
		FAnatomicalPoseStateLandmarks NeutralLM, PosedLM;
		MorphologyOpticsInternal::FSingleStateSliceViz NeutralViz, PosedViz;
		bool bGotNeutral = false, bGotPosed = false;

		if (bTwoMeshMode)
		{
			Report.AppliedPoseDeltaMode = TEXT("TwoMeshComparison");
			UPrimitiveComponent* PosedPrim = ResolveTargetComponent(OptionalPosedTargetMeshOrComponent, OwnedPosedScene);
			if (!IsValid(PosedPrim) || !IsValid(PosedPrim->GetWorld()))
			{
				return FailClosed(TEXT("POSE_DELTA_INVALID_INPUT"), TEXT("Could not resolve a valid registered Posed target component."));
			}
			const bool bStaticAlign = (Cast<USkinnedMeshComponent>(NeutralPrim) == nullptr || Cast<USkinnedMeshComponent>(PosedPrim) == nullptr);
			TWeakObjectPtr<UPrimitiveComponent> WeakNeutralPrim(NeutralPrim);
			TWeakObjectPtr<UPrimitiveComponent> WeakPosedPrim(PosedPrim);
			{
				FCaptureSession SessN(NeutralPrim->GetWorld(), SafeRes);
				SessN.PrepareFrameForComponents({ NeutralPrim });
				if (UPrimitiveComponent* NP = WeakNeutralPrim.Get(); IsValid(NP))
				{
					if (const FActualGpuMeshReadbackData* GN = SessN.GetOrReadGeometry(NP); GN && WeakNeutralPrim.IsValid())
					{
						Report.bUsedHardwareRhi = Report.bUsedHardwareRhi || (SessN.HasHardwareRhi() && GN->bReadFromGpuVram);
						Report.EvaluatedLod = GN->ActiveLOD;
						bGotNeutral = ExtractPoseLandmarksFromGeom(WeakNeutralPrim.Get(), *GN, NeutralLM, NeutralViz, bStaticAlign);
					}
				}
			}
			if (UPrimitiveComponent* PP = WeakPosedPrim.Get(); IsValid(PP) && IsValid(PP->GetWorld()))
			{
				FCaptureSession SessP(PP->GetWorld(), SafeRes);
				SessP.PrepareFrameForComponents({ PP });
				if (UPrimitiveComponent* PP2 = WeakPosedPrim.Get(); IsValid(PP2))
				{
					if (const FActualGpuMeshReadbackData* GP = SessP.GetOrReadGeometry(PP2); GP && WeakPosedPrim.IsValid())
					{
						Report.bUsedHardwareRhi = Report.bUsedHardwareRhi || (SessP.HasHardwareRhi() && GP->bReadFromGpuVram);
						bGotPosed = ExtractPoseLandmarksFromGeom(WeakPosedPrim.Get(), *GP, PosedLM, PosedViz, bStaticAlign);
					}
				}
			}
		}
		else
		{
			USkeletalMeshComponent* SkelComp = Cast<USkeletalMeshComponent>(NeutralPrim);
			if (!IsValid(SkelComp) || !SkelComp->GetSkeletalMeshAsset())
			{
				return FailClosed(TEXT("POSE_DELTA_INVALID_INPUT"), TEXT("Single-target pose delta requires a USkeletalMesh/USkeletalMeshComponent (or pass OptionalPosedTargetMeshOrComponent for static mesh comparison)."));
			}
			const bool bIsOwnedTemp = OwnedNeutralScene.IsValid();
			struct FSkelBoneValidAccessor : public USkinnedMeshComponent
			{
				static bool IsValidLivePose(const USkinnedMeshComponent* Comp)
				{
					return Comp != nullptr && static_cast<const FSkelBoneValidAccessor*>(Comp)->AreBoneTransformsValid();
				}
			};
			// Snapshot live ComponentSpaceTransforms BEFORE SetForcedLOD so LOD-0 bones, manual poses, and
			// physics-blended poses are preserved cleanly across SyntheticArmsOverhead and ON_SCOPE_EXIT restore.
			TArray<FTransform> SavedLiveCS;
			bool bHadPreCallLiveCS = false;
			if (const USkeletalMesh* InitMesh = SkelComp->GetSkeletalMeshAsset();
				InitMesh &&
				FSkelBoneValidAccessor::IsValidLivePose(SkelComp) &&
				SkelComp->GetComponentSpaceTransforms().Num() == InitMesh->GetRefSkeleton().GetNum())
			{
				SavedLiveCS = SkelComp->GetComponentSpaceTransforms();
				bHadPreCallLiveCS = true;
			}
			const int32 PrevForcedLod = SkelComp->GetForcedLOD();
			if (Config.ActiveLOD > 0) SkelComp->SetForcedLOD(Config.ActiveLOD + 1);

			struct FAnimSnap
			{
				EAnimationMode::Type Mode = EAnimationMode::AnimationBlueprint;
				FSingleAnimationPlayData Data;
				TWeakObjectPtr<UAnimationAsset> Asset;
				float Time = 0.0f;
				float Rate = 1.0f;
				bool bPlay = false;
				bool bLoop = false;
				bool bHadSNI = false;
			} PrevSnap;
			PrevSnap.Mode = SkelComp->GetAnimationMode();
			PrevSnap.Data = SkelComp->AnimationData;
			if (UAnimSingleNodeInstance* SNI = SkelComp->GetSingleNodeInstance())
			{
				PrevSnap.bHadSNI = true;
				PrevSnap.Asset = SNI->GetCurrentAsset();
				PrevSnap.Time = SNI->GetCurrentTime();
				PrevSnap.Rate = SNI->GetPlayRate();
				PrevSnap.bPlay = SNI->IsPlaying();
				PrevSnap.bLoop = SNI->IsLooping();
			}
			TWeakObjectPtr<USkeletalMeshComponent> WeakSkel(SkelComp);
			FSkeletalAuditGuardOptions GuardOpts;
			GuardOpts.bEnableEditorAnimation = true;
			GuardOpts.bSuppressNotifies = true;
			FScopedSkeletalAuditGuard AuditGuard((!bIsOwnedTemp) ? SkelComp : nullptr, GuardOpts);
			bool bModifiedAnimMode = false;
			ON_SCOPE_EXIT
			{
				if (!bIsOwnedTemp)
				{
					if (USkeletalMeshComponent* S = WeakSkel.Get(); IsValid(S))
					{
						if (S->GetForcedLOD() != PrevForcedLod) { S->SetForcedLOD(PrevForcedLod); S->UpdateLODStatus(); }
						if (Config.bRestoreStateOnExit)
						{
							if (bModifiedAnimMode)
							{
								if (PrevSnap.Mode == EAnimationMode::AnimationSingleNode)
								{
									S->SetAnimationMode(EAnimationMode::AnimationSingleNode);
									S->AnimationData = PrevSnap.Data;
									S->SetAnimation(PrevSnap.bHadSNI ? PrevSnap.Asset.Get() : PrevSnap.Data.AnimToPlay.Get());
									S->SetPlayRate(PrevSnap.Rate);
									S->SetPosition(PrevSnap.Time, false);
									if (PrevSnap.bPlay) S->Play(PrevSnap.bLoop); else S->Stop();
								}
								else
								{
									S->AnimationData = PrevSnap.Data;
									S->SetAnimationMode(PrevSnap.Mode);
								}
								S->TickAnimation(0.0f, false);
								if (USkeletalMeshComponent* S2 = WeakSkel.Get(); IsValid(S2))
								{
									S2->RefreshBoneTransforms(nullptr);
									if (USkeletalMeshComponent* S3 = WeakSkel.Get(); IsValid(S3))
									{
										FinalizeBoneTransformsAndRefreshFollowers(S3, true);
										if (USkeletalMeshComponent* S4 = WeakSkel.Get(); IsValid(S4)) ResetClothSimulationAfterPoseRestore(S4);
									}
								}
							}
							else if (SavedLiveCS.Num() > 0 && S->GetSkeletalMeshAsset() && SavedLiveCS.Num() == S->GetSkeletalMeshAsset()->GetRefSkeleton().GetNum())
							{
								WriteComponentSpaceTransformsAndRefreshFollowers(S, SavedLiveCS);
								if (USkeletalMeshComponent* S4 = WeakSkel.Get(); IsValid(S4)) ResetClothSimulationAfterPoseRestore(S4);
							}
							else
							{
								if (S->GetAnimInstance() != nullptr) S->TickAnimation(0.0f, false);
								if (USkeletalMeshComponent* S2 = WeakSkel.Get(); IsValid(S2))
								{
									S2->RefreshBoneTransforms(nullptr);
									if (USkeletalMeshComponent* S3 = WeakSkel.Get(); IsValid(S3))
									{
										FinalizeBoneTransformsAndRefreshFollowers(S3, true);
										if (USkeletalMeshComponent* S4 = WeakSkel.Get(); IsValid(S4)) ResetClothSimulationAfterPoseRestore(S4);
									}
								}
							}
						}
					}
				}
			};

			FCaptureSession Sess(SkelComp->GetWorld(), SafeRes);
			if (OptionalPoseAnimation != nullptr)
			{
				bModifiedAnimMode = true;
				const float ClipLen = FMath::Max(OptionalPoseAnimation->GetPlayLength(), 0.05f);
				const float SafeNeutralT = FMath::Clamp(Config.NeutralTimeSec, 0.0f, ClipLen);
				SkelComp->SetAnimationMode(EAnimationMode::AnimationSingleNode);
				if (!SkelComp->GetSingleNodeInstance()) SkelComp->InitAnim(true);
				SkelComp->SetAnimation(OptionalPoseAnimation);
				SkelComp->Stop();

				auto EvalAtTime = [&](float T)
				{
					if (USkeletalMeshComponent* S = WeakSkel.Get(); IsValid(S))
					{
						S->SetPosition(T, false);
						S->TickAnimation(0.0f, false);
						if (!WeakSkel.IsValid()) return;
						S->RefreshBoneTransforms(nullptr);
						if (!WeakSkel.IsValid()) return;
						FinalizeBoneTransformsAndRefreshFollowers(S, true);
					}
				};
				EvalAtTime(SafeNeutralT);
				if (!WeakSkel.IsValid()) return FailClosed(TEXT("POSE_DELTA_UNREADABLE_GEOMETRY"), TEXT("Component became invalid during neutral evaluation."));
				Sess.InvalidateComponentCache(WeakSkel.Get());
				Sess.PrepareFrameForComponents({ WeakSkel.Get() });
				if (WeakSkel.IsValid())
				{
					if (const FActualGpuMeshReadbackData* GN = Sess.GetOrReadGeometry(WeakSkel.Get()); GN && WeakSkel.IsValid())
					{
						Report.bUsedHardwareRhi = Sess.HasHardwareRhi() && GN->bReadFromGpuVram;
						Report.EvaluatedLod = GN->ActiveLOD;
						bGotNeutral = ExtractPoseLandmarksFromGeom(WeakSkel.Get(), *GN, NeutralLM, NeutralViz, false);
					}
				}

				float TargetPosedT = Config.PosedTimeSec;
				const FString ModeLow = Config.PoseEvalMode.ToLower();
				if (TargetPosedT >= 0.0f)
				{
					TargetPosedT = FMath::Clamp(TargetPosedT, 0.0f, ClipLen);
					Report.AppliedPoseDeltaMode = TEXT("AnimationExplicitTime");
				}
				else
				{
					const bool bPreferLean = ModeLow.Contains(TEXT("lean")) || ModeLow.Contains(TEXT("pitch"));
					const bool bPreferArms = ModeLow.Contains(TEXT("arm")) || ModeLow.Contains(TEXT("overhead"));
					float BestArmScore = -1.0f, BestArmT = ClipLen * 0.5f;
					float BestPitchScore = -1.0f, BestPitchT = ClipLen * 0.5f;
					constexpr int32 ScanSamples = 12;
					for (int32 si = 1; si <= ScanSamples; ++si)
					{
						const float CandT = ClipLen * (static_cast<float>(si) / static_cast<float>(ScanSamples));
						EvalAtTime(CandT);
						if (!WeakSkel.IsValid()) break;
						const FIntrinsicCharacterFrame CF = DeriveIntrinsicCharacterFrame(WeakSkel.Get(), true);
						const float PitchDeg = static_cast<float>(FMath::RadiansToDegrees(FMath::Acos(
							FMath::Clamp(FVector::DotProduct(CF.UpAxis.GetSafeNormal(), FVector::UpVector), -1.0, 1.0))));
						// Lightweight bone-only scan for primary upperarm -> lowerarm elevation
						const FReferenceSkeleton& RefSkel = WeakSkel->GetSkeletalMeshAsset()->GetRefSkeleton();
						int32 UAL = INDEX_NONE, LAL = INDEX_NONE, UAR = INDEX_NONE, LAR = INDEX_NONE;
						for (int32 b = 0; b < RefSkel.GetNum(); ++b)
						{
							const FString Low = RefSkel.GetBoneName(b).ToString().ToLower();
							if (Low.Contains(TEXT("twist")) || Low.Contains(TEXT("corr")) || Low.Contains(TEXT("ik_")) || Low.Contains(TEXT("vb_"))) continue;
							const bool bL = Low.EndsWith(TEXT("_l")) || Low.Contains(TEXT("left"));
							const bool bR = Low.EndsWith(TEXT("_r")) || Low.Contains(TEXT("right"));
							if (Low.Contains(TEXT("upperarm"))) { if (bL && UAL == INDEX_NONE) UAL = b; else if (bR && UAR == INDEX_NONE) UAR = b; }
							else if (Low.Contains(TEXT("lowerarm")) || Low.Contains(TEXT("forearm"))) { if (bL && LAL == INDEX_NONE) LAL = b; else if (bR && LAR == INDEX_NONE) LAR = b; }
						}
						auto BoneArmEl = [&](int32 U, int32 L) -> float
						{
							if (U == INDEX_NONE || L == INDEX_NONE || U >= WeakSkel->GetNumComponentSpaceTransforms() || L >= WeakSkel->GetNumComponentSpaceTransforms()) return 0.0f;
							const FVector D = (WeakSkel->GetBoneTransform(L, WeakSkel->GetComponentTransform()).GetLocation() - WeakSkel->GetBoneTransform(U, WeakSkel->GetComponentTransform()).GetLocation()).GetSafeNormal();
							return D.IsNearlyZero() ? 0.0f : static_cast<float>(FMath::RadiansToDegrees(FMath::Acos(FMath::Clamp(FVector::DotProduct(D, -CF.UpAxis), -1.0, 1.0))));
						};
						const float ArmDeg = FMath::Max(BoneArmEl(UAL, LAL), BoneArmEl(UAR, LAR));
						if (ArmDeg > BestArmScore) { BestArmScore = ArmDeg; BestArmT = CandT; }
						if (PitchDeg > BestPitchScore) { BestPitchScore = PitchDeg; BestPitchT = CandT; }
					}
					if (bPreferLean || (!bPreferArms && BestPitchScore >= 25.0f && BestPitchScore * 1.5f >= BestArmScore))
					{
						TargetPosedT = BestPitchT;
						Report.AppliedPoseDeltaMode = TEXT("AnimationPeakForwardLean");
					}
					else
					{
						TargetPosedT = BestArmT;
						Report.AppliedPoseDeltaMode = TEXT("AnimationPeakArmRaise");
					}
				}
				Report.EvaluatedPosedTimeSec = TargetPosedT;
				EvalAtTime(TargetPosedT);
				if (!WeakSkel.IsValid()) return FailClosed(TEXT("POSE_DELTA_UNREADABLE_GEOMETRY"), TEXT("Component became invalid during posed evaluation."));
				if (UWorld* W = WeakSkel->GetWorld(); IsValid(W) && W->IsGameWorld() && !W->IsPaused())
				{
					++GFrameCounter;
					if (W->Scene) W->Scene->IncrementFrameNumber();
				}
				Sess.InvalidateComponentCache(WeakSkel.Get());
				Sess.PrepareFrameForComponents({ WeakSkel.Get() });
				if (WeakSkel.IsValid())
				{
					if (const FActualGpuMeshReadbackData* GP = Sess.GetOrReadGeometry(WeakSkel.Get()); GP && WeakSkel.IsValid())
					{
						Report.bUsedHardwareRhi = Report.bUsedHardwareRhi || (Sess.HasHardwareRhi() && GP->bReadFromGpuVram);
						bGotPosed = ExtractPoseLandmarksFromGeom(WeakSkel.Get(), *GP, PosedLM, PosedViz, false);
					}
				}
			}
			else
			{
				// Synthetic ArmsOverhead pose directly on the skeletal mesh's live component-space bone transforms
				// (preserving any non-bind live pose, manual pose, or physics-blended pose instead of snapping back to RefPose!)
				Report.AppliedPoseDeltaMode = TEXT("SyntheticArmsOverhead");
				if (!bHadPreCallLiveCS)
				{
					SkelComp->RefreshBoneTransforms(nullptr);
					if (!WeakSkel.IsValid()) return FailClosed(TEXT("POSE_DELTA_UNREADABLE_GEOMETRY"), TEXT("Component became invalid during neutral refresh."));
					FinalizeBoneTransformsAndRefreshFollowers(WeakSkel.Get(), true);
					if (!WeakSkel.IsValid()) return FailClosed(TEXT("POSE_DELTA_UNREADABLE_GEOMETRY"), TEXT("Component became invalid during neutral finalize."));
					if (const USkeletalMesh* RefreshedMesh = WeakSkel->GetSkeletalMeshAsset();
						RefreshedMesh &&
						FSkelBoneValidAccessor::IsValidLivePose(WeakSkel.Get()) &&
						WeakSkel->GetComponentSpaceTransforms().Num() == RefreshedMesh->GetRefSkeleton().GetNum())
					{
						SavedLiveCS = WeakSkel->GetComponentSpaceTransforms();
					}
				}
				Sess.PrepareFrameForComponents({ WeakSkel.Get() });
				if (!WeakSkel.IsValid()) return FailClosed(TEXT("POSE_DELTA_UNREADABLE_GEOMETRY"), TEXT("Component became invalid during neutral capture."));
				if (const FActualGpuMeshReadbackData* GN = Sess.GetOrReadGeometry(WeakSkel.Get()); GN && WeakSkel.IsValid())
				{
					Report.bUsedHardwareRhi = Sess.HasHardwareRhi() && GN->bReadFromGpuVram;
					Report.EvaluatedLod = GN->ActiveLOD;
					bGotNeutral = ExtractPoseLandmarksFromGeom(WeakSkel.Get(), *GN, NeutralLM, NeutralViz, false);
				}
				if (!WeakSkel.IsValid()) return FailClosed(TEXT("POSE_DELTA_UNREADABLE_GEOMETRY"), TEXT("Component became invalid before synthetic pose."));
				USkeletalMesh* LiveSkelAsset = WeakSkel->GetSkeletalMeshAsset();
				if (!IsValid(LiveSkelAsset))
				{
					return FailClosed(TEXT("POSE_DELTA_UNREADABLE_GEOMETRY"), TEXT("SkeletalMesh asset cleared during neutral capture."));
				}
				const FReferenceSkeleton& RefSkel = LiveSkelAsset->GetRefSkeleton();
				const TArray<FTransform>& BaseRefLocal = RefSkel.GetRefBonePose();
				const int32 NumB = BaseRefLocal.Num();

				// Resolve ONLY the single primary ClavicleL/R, UpperArmL/R, and LowerArmL/R bones — never touch
				// clavicle_pec_l/r (MetaHuman breast correctives!), clavicle_scap/out, or upperarm_twist/bicep/tricep/corrective!
				auto IsHelperOrCorrectiveBone = [](const FString& Low) -> bool
				{
					return Low.Contains(TEXT("twist")) || Low.Contains(TEXT("pec")) || Low.Contains(TEXT("scap")) ||
						Low.Contains(TEXT("corr")) || Low.Contains(TEXT("bicep")) || Low.Contains(TEXT("tricep")) ||
						Low.Contains(TEXT("_fwd")) || Low.Contains(TEXT("fwd_")) ||
						Low.Contains(TEXT("_bck")) || Low.Contains(TEXT("bck_")) ||
						Low.Contains(TEXT("_out")) || Low.Contains(TEXT("out_")) ||
						Low.Contains(TEXT("_in_")) || Low.EndsWith(TEXT("_in")) ||
						Low.Contains(TEXT("ik_")) || Low.Contains(TEXT("_ik")) ||
						Low.Contains(TEXT("vb_")) || Low.Contains(TEXT("helper")) ||
						Low.Contains(TEXT("drv")) || Low.Contains(TEXT("ctrl"));
				};
				int32 ClavL = INDEX_NONE, ClavR = INDEX_NONE;
				int32 UpperL = INDEX_NONE, UpperR = INDEX_NONE;
				int32 LowerL = INDEX_NONE, LowerR = INDEX_NONE;
				for (int32 b = 0; b < NumB; ++b)
				{
					const FString Low = RefSkel.GetBoneName(b).ToString().ToLower();
					if (IsHelperOrCorrectiveBone(Low)) continue;
					const bool bL = Low.EndsWith(TEXT("_l")) || Low.EndsWith(TEXT(".l")) || Low.Contains(TEXT("left"));
					const bool bR = Low.EndsWith(TEXT("_r")) || Low.EndsWith(TEXT(".r")) || Low.Contains(TEXT("right"));
					if (!bL && !bR) continue;
					if (Low.Contains(TEXT("clavicle")) || Low.Contains(TEXT("shoulder")))
					{
						if (bL && ClavL == INDEX_NONE) ClavL = b;
						else if (bR && ClavR == INDEX_NONE) ClavR = b;
					}
					else if (Low.Contains(TEXT("upperarm")))
					{
						if (bL && UpperL == INDEX_NONE) UpperL = b;
						else if (bR && UpperR == INDEX_NONE) UpperR = b;
					}
					else if (Low.Contains(TEXT("lowerarm")) || Low.Contains(TEXT("forearm")))
					{
						if (bL && LowerL == INDEX_NONE) LowerL = b;
						else if (bR && LowerR == INDEX_NONE) LowerR = b;
					}
				}

				// Build NeutralCS & bone-local BaseLocal from the live skeletal pose captured for NeutralLM
				// (falling back to RefPose only when live ComponentSpaceTransforms are absent/degenerate).
				TArray<FTransform> NeutralCS;
				TArray<FTransform> BaseLocal;
				NeutralCS.SetNum(NumB);
				BaseLocal.SetNum(NumB);
				const bool bHasLivePose = (SavedLiveCS.Num() == NumB);
				for (int32 b = 0; b < NumB; ++b)
				{
					const int32 P = RefSkel.GetParentIndex(b);
					if (bHasLivePose)
					{
						NeutralCS[b] = SavedLiveCS[b];
						if (P >= 0 && P < b && NeutralCS[P].GetScale3D().GetAbsMin() > 1.0e-5)
						{
							BaseLocal[b] = NeutralCS[b].GetRelativeTransform(NeutralCS[P]);
						}
						else
						{
							BaseLocal[b] = (P >= 0 && P < b) ? BaseRefLocal[b] : NeutralCS[b];
						}
					}
					else
					{
						BaseLocal[b] = BaseRefLocal[b];
						NeutralCS[b] = (P >= 0 && P < b) ? (BaseLocal[b] * NeutralCS[P]) : BaseLocal[b];
					}
				}

				const FIntrinsicCharacterFrame BaseFrame = DeriveIntrinsicCharacterFrame(WeakSkel.Get(), true);
				const FTransform CompXf = WeakSkel->GetComponentTransform();
				const FVector FwdLocal = CompXf.InverseTransformVectorNoScale(BaseFrame.FwdAxis).GetSafeNormal();
				const FVector UpLocal = CompXf.InverseTransformVectorNoScale(BaseFrame.UpAxis).GetSafeNormal();
				const FVector SafeFwdCS = FwdLocal.IsNearlyZero() ? FVector::RightVector : FwdLocal;
				const FVector SafeUpCS = UpLocal.IsNearlyZero() ? FVector::UpVector : UpLocal;

				// Derive exact rig-agnostic sign AND clamped abduction delta (<= 175 deg total elevation from -Up)
				// strictly in the coronal rotation plane (perpendicular to SafeFwdCS) from NeutralCS upperarm->lowerarm
				// so forward-pitched live poses, A-pose, and T-pose rigs never fold past 180 deg across the midline!
				const float RequestedDeg = FMath::Clamp(Config.SyntheticArmRaiseDeg, 20.0f, 175.0f);
				auto ComputeSideRaise = [&](int32 UIdx, int32 LIdx, float DefaultSign, float& OutSign, float& OutClampedDeg)
				{
					OutSign = DefaultSign;
					OutClampedDeg = RequestedDeg;
					if (UIdx != INDEX_NONE && LIdx != INDEX_NONE && UIdx < NumB && LIdx < NumB)
					{
						const FVector ArmDir = (NeutralCS[LIdx].GetLocation() - NeutralCS[UIdx].GetLocation()).GetSafeNormal();
						if (!ArmDir.IsNearlyZero())
						{
							const FVector ArmPerpRaw = ArmDir - SafeFwdCS * FVector::DotProduct(ArmDir, SafeFwdCS);
							if (ArmPerpRaw.SizeSquared() < 1.0e-4)
							{
								// Arm points almost straight along SafeFwdCS — rotating around SafeFwdCS would only roll axially
								OutClampedDeg = 0.0f;
								return;
							}
							const FVector ArmPerp = ArmPerpRaw.GetSafeNormal();
							const float NeutralElevDeg = static_cast<float>(FMath::RadiansToDegrees(
								FMath::Acos(FMath::Clamp(FVector::DotProduct(ArmPerp, -SafeUpCS), -1.0, 1.0))));
							OutClampedDeg = FMath::Clamp(FMath::Min(RequestedDeg, 175.0f - NeutralElevDeg), 0.0f, RequestedDeg);
							const FVector PlusDir = FQuat(SafeFwdCS, FMath::DegreesToRadians(OutClampedDeg * 0.5f)).RotateVector(ArmPerp);
							const FVector MinusDir = FQuat(SafeFwdCS, FMath::DegreesToRadians(-OutClampedDeg * 0.5f)).RotateVector(ArmPerp);
							OutSign = (FVector::DotProduct(PlusDir, SafeUpCS) >= FVector::DotProduct(MinusDir, SafeUpCS)) ? 1.0f : -1.0f;
						}
					}
				};
				float SignL = -1.0f, DegL = RequestedDeg;
				float SignR = 1.0f, DegR = RequestedDeg;
				ComputeSideRaise(UpperL, LowerL, -1.0f, SignL, DegL);
				ComputeSideRaise(UpperR, LowerR, 1.0f, SignR, DegR);

				TArray<FTransform> CompPose;
				CompPose.SetNum(NumB);
				for (int32 b = 0; b < NumB; ++b)
				{
					FTransform Loc = BaseLocal[b];
					const int32 P = RefSkel.GetParentIndex(b);
					float ApplyDeg = 0.0f;
					if (b == ClavL) ApplyDeg = SignL * (DegL * 0.18f);
					else if (b == ClavR) ApplyDeg = SignR * (DegR * 0.18f);
					else if (b == UpperL) ApplyDeg = SignL * (DegL * 0.82f);
					else if (b == UpperR) ApplyDeg = SignR * (DegR * 0.82f);

					if (FMath::Abs(ApplyDeg) > 0.01f)
					{
						const FVector FwdParent = (P >= 0 && P < b)
							? CompPose[P].InverseTransformVectorNoScale(SafeFwdCS).GetSafeNormal()
							: SafeFwdCS;
						const FQuat DeltaQ(FwdParent.IsNearlyZero() ? SafeFwdCS : FwdParent, FMath::DegreesToRadians(ApplyDeg));
						Loc.SetRotation((DeltaQ * Loc.GetRotation()).GetNormalized());
					}
					CompPose[b] = (P >= 0 && P < b) ? (Loc * CompPose[P]) : Loc;
				}
				if (WriteComponentSpaceTransformsAndRefreshFollowers(WeakSkel.Get(), CompPose))
				{
					if (UWorld* W = WeakSkel->GetWorld(); IsValid(W) && W->IsGameWorld() && !W->IsPaused())
					{
						++GFrameCounter;
						if (W->Scene) W->Scene->IncrementFrameNumber();
					}
					Sess.InvalidateComponentCache(WeakSkel.Get());
					Sess.PrepareFrameForComponents({ WeakSkel.Get() });
					if (WeakSkel.IsValid())
					{
						if (const FActualGpuMeshReadbackData* GP = Sess.GetOrReadGeometry(WeakSkel.Get()); GP && WeakSkel.IsValid())
						{
							bGotPosed = ExtractPoseLandmarksFromGeom(WeakSkel.Get(), *GP, PosedLM, PosedViz, false);
						}
					}
				}
			}
		}

		if (!bGotNeutral || !bGotPosed)
		{
			return FailClosed(TEXT("POSE_DELTA_UNREADABLE_GEOMETRY"), TEXT("Failed to extract arm-free torso contours from Neutral or Posed state."));
		}

		FAnatomicalPoseDeltaReport EvalRep = EvaluateAnatomicalPoseDeltaFromLandmarks(NeutralLM, PosedLM, Config);
		EvalRep.bUsedHardwareRhi = Report.bUsedHardwareRhi;
		EvalRep.NeutralTargetName = Report.NeutralTargetName;
		EvalRep.PosedTargetName = Report.PosedTargetName;
		EvalRep.AppliedPoseDeltaMode = Report.AppliedPoseDeltaMode;
		EvalRep.EvaluatedLod = Report.EvaluatedLod;
		EvalRep.EvaluatedPosedTimeSec = Report.EvaluatedPosedTimeSec;

		if (!Config.OptionalDiagnosticStripPngPath.IsEmpty())
		{
			const FString FullPng = FPaths::ConvertRelativePathToFull(Config.OptionalDiagnosticStripPngPath);
			IFileManager::Get().MakeDirectory(*FPaths::GetPath(FullPng), true);
			const int32 CanvasW = SafeRes * 4;
			const int32 FooterH = 72;
			const int32 CanvasH = SafeRes + FooterH;
			TArray<FColor> Canvas;
			Canvas.Init(FColor(14, 17, 23, 255), CanvasW * CanvasH);
			for (int32 y = SafeRes; y < CanvasH; ++y)
			{
				for (int32 x = 0; x < CanvasW; ++x) Canvas[y * CanvasW + x] = FColor(10, 12, 17, 255);
			}
			const MorphologyOpticsInternal::FSingleStateSliceViz PairViz[2] = { NeutralViz, PosedViz };
			const FColor PairCols[2] = { FColor(110, 195, 255, 255), FColor(255, 195, 78, 255) };
			auto PlotPair = [&](int32 PanelIdx, bool bFlipY, TFunctionRef<const TArray<FVector2D>&(const MorphologyOpticsInternal::FSingleStateSliceViz&)> GetPoly)
			{
				FBox2D Box(ForceInit);
				for (int32 k = 0; k < 2; ++k) for (const FVector2D& P : GetPoly(PairViz[k])) Box += P;
				if (!Box.bIsValid) return;
				const FVector2D Sz = Box.GetSize();
				const double Span = FMath::Max(FMath::Max(Sz.X, Sz.Y), 4.0) * 1.18;
				const FVector2D Ctr = Box.GetCenter();
				const int32 X0 = PanelIdx * SafeRes;
				auto MapPt = [&](const FVector2D& Pt, int32& OX, int32& OY)
				{
					const double NX = (Pt.X - Ctr.X) / Span + 0.5;
					const double NY = (Pt.Y - Ctr.Y) / Span + 0.5;
					OX = FMath::Clamp(X0 + 18 + FMath::RoundToInt(NX * (SafeRes - 36)), X0 + 2, X0 + SafeRes - 3);
					OY = FMath::Clamp(28 + FMath::RoundToInt((bFlipY ? NY : (1.0 - NY)) * (SafeRes - 42)), 26, SafeRes - 4);
				};
				for (int32 k = 0; k < 2; ++k)
				{
					const TArray<FVector2D>& Poly = GetPoly(PairViz[k]);
					for (int32 i = 0; i + 1 < Poly.Num(); ++i)
					{
						int32 AX = 0, AY = 0, BX = 0, BY = 0;
						MapPt(Poly[i], AX, AY);
						MapPt(Poly[i + 1], BX, BY);
						DrawLineSegment(Canvas, CanvasW, CanvasH, AX, AY, BX, BY, PairCols[k], k == 1 ? 2 : 1);
					}
				}
			};
			PlotPair(0, true, [](const auto& V) -> const TArray<FVector2D>& { return V.HorizTorsoLoop; });
			PlotPair(1, false, [](const auto& V) -> const TArray<FVector2D>& { return V.LeftSagChain; });
			PlotPair(2, false, [](const auto& V) -> const TArray<FVector2D>& { return V.RightSagChain; });
			const int32 P4X = SafeRes * 3 + 12;
			int32 RowY = 44;
			auto DrawRow = [&](const FString& Txt, FColor Col)
			{
				if (RowY + 14 < SafeRes) DrawBitmapText(Canvas, CanvasW, CanvasH, Txt, P4X, RowY, Col, 1);
				RowY += 18;
			};
			DrawRow(TEXT("BLUE=NEUTRAL  GOLD=POSED"), FColor(200, 215, 235, 255));
			DrawRow(FString::Printf(TEXT("ARM DELTA: %.1f DEG"), EvalRep.DetectedArmRaiseDeltaDeg), FColor(210, 224, 240, 255));
			DrawRow(FString::Printf(TEXT("PITCH DELTA: %.1f DEG"), EvalRep.DetectedTorsoPitchDeltaDeg), FColor(210, 224, 240, 255));
			DrawRow(FString::Printf(TEXT("APEX LIFT: %+.1f MM"), EvalRep.MeanApexLiftMm), FColor(120, 232, 165, 255));
			DrawRow(FString::Printf(TEXT("ANT PEND: %+.1f MM"), EvalRep.MeanApexAnteriorPendulationMm), FColor(255, 210, 110, 255));
			DrawRow(FString::Printf(TEXT("LAT SHIFT: %+.1f MM"), EvalRep.MeanApexLateralShiftMm), FColor(190, 215, 245, 255));
			DrawRow(FString::Printf(TEXT("TOTAL 3D: %.1f MM"), EvalRep.MeanApexTotalShiftMm),
				EvalRep.FailureCodes.Contains(TEXT("POSE_DELTA_FROZEN_RIGID_TISSUE")) || EvalRep.FailureCodes.Contains(TEXT("POSE_DELTA_EXCESSIVE_TISSUE_EXPLOSION"))
					? FColor(255, 100, 100, 255) : FColor(235, 242, 250, 255));
			DrawRow(FString::Printf(TEXT("IMF SHIFT: %+.1f MM"), EvalRep.MeanImfVerticalShiftMm), FColor(195, 215, 235, 255));
			DrawRow(FString::Printf(TEXT("UP STRETCH: %.2fX"), EvalRep.UpperPoleStretchRatio), FColor(195, 215, 235, 255));
			DrawRow(FString::Printf(TEXT("L/R ASYM: %.1f MM"), EvalRep.BilateralApexShiftAsymmetryMm),
				EvalRep.FailureCodes.Contains(TEXT("POSE_DELTA_BILATERAL_ASYMMETRY")) ? FColor(255, 100, 100, 255) : FColor(195, 215, 235, 255));
			const int32 HdrScale = (SafeRes >= 280) ? 2 : 1;
			for (int32 p = 0; p < 4; ++p)
			{
				DrawRectOutline(Canvas, CanvasW, CanvasH, p * SafeRes, 0, (p + 1) * SafeRes - 1, SafeRes - 1, FColor(58, 66, 82, 255), 2);
			}
			DrawBitmapText(Canvas, CanvasW, CanvasH, TEXT("1 HORIZ N vs P"), 10, 10, FColor(240, 244, 250, 255), HdrScale);
			DrawBitmapText(Canvas, CanvasW, CanvasH, TEXT("2 LEFT SAG N vs P"), SafeRes + 10, 10, FColor(240, 244, 250, 255), HdrScale);
			DrawBitmapText(Canvas, CanvasW, CanvasH, TEXT("3 RIGHT SAG N vs P"), SafeRes * 2 + 10, 10, FColor(240, 244, 250, 255), HdrScale);
			DrawBitmapText(Canvas, CanvasW, CanvasH, TEXT("4 1G POSE DELTA"), SafeRes * 3 + 10, 10, FColor(240, 244, 250, 255), HdrScale);
			const FColor StatusCol = EvalRep.bPassed ? FColor(84, 232, 136, 255) : FColor(255, 96, 96, 255);
			const FString L1 = FString::Printf(TEXT("1G POSE DELTA %s (%s) MODE=%s LIFT=%+.1fMM PEND=%+.1fMM TOTAL=%.1fMM"),
				EvalRep.bPassed ? TEXT("PASS") : TEXT("FAIL"), *EvalRep.FailureCode, *EvalRep.AppliedPoseDeltaMode,
				EvalRep.MeanApexLiftMm, EvalRep.MeanApexAnteriorPendulationMm, EvalRep.MeanApexTotalShiftMm);
			const FString L2 = FString::Printf(TEXT("ARM=%.1fDEG PITCH=%.1fDEG IMF=%+.1fMM STRETCH=%.2fX ASYM=%.1fMM"),
				EvalRep.DetectedArmRaiseDeltaDeg, EvalRep.DetectedTorsoPitchDeltaDeg,
				EvalRep.MeanImfVerticalShiftMm, EvalRep.UpperPoleStretchRatio, EvalRep.BilateralApexShiftAsymmetryMm);
			DrawBitmapText(Canvas, CanvasW, CanvasH, L1, 14, SafeRes + 12, StatusCol, (L1.Len() * 12 + 28 <= CanvasW) ? 2 : 1);
			DrawBitmapText(Canvas, CanvasW, CanvasH, L2, 14, SafeRes + 38, FColor(210, 218, 230, 255), (L2.Len() * 12 + 28 <= CanvasW) ? 2 : 1);
			if (SaveColorBufferToPng(FullPng, CanvasW, CanvasH, Canvas))
			{
				EvalRep.DiagnosticStripPngPath = FullPng;
			}
		}

		return EvalRep;
	}
}

#endif // ADO_WITH_MORPHOLOGY_OPTICS
