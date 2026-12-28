// Copyright 2026 Solarian Industries LLC. All Rights Reserved.

#include "ADO/ADO_MorphologyOptics.h"

#if ADO_WITH_MORPHOLOGY_OPTICS

#include "ADO/ADO_OpticsShared.h"
#include "ADO/ADO_PngStrip.h"
#include "ADO/ADO_RhiGuards.h"
#include "ADO/ADO_Types.h"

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
			DrawMetricRow(FString::Printf(TEXT("IMF DROP: %.2f CM  VOL: %.0f ML"), Report.ImfOverhangDropCm, Report.TotalMoundVolumeMl),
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
				TEXT("DENT=%.2fMM HALO=%d WALLFLAT=%.2f IMFDROP=%.2fCM VOL=%.1fML TIERS=%d"),
				Report.IntraMoundConcaveDentMm,
				Report.PeripheralGhostHaloInflectionCount,
				Report.LateralWallFlatnessRatio,
				Report.ImfOverhangDropCm,
				Report.TotalMoundVolumeMl,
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
				FVector2D& OutMeridianDir2D) -> double
			{
				const double SignX = bIsLeft ? 1.0 : -1.0;
				OutApexLat = SignX * (RibHalfLat * 0.45);
				OutBaseMid = FVector2D(OutApexLat, MidTorsoFwd + RibAntDepth * 0.85);
				OutApexTip = OutBaseMid;
				OutMeridianDir2D = FVector2D(0.0, 1.0);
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
			const double SplayL = AnalyzeMoundHorizHalf(LeftAntPts, true, ApexLatL, Viz.LeftBaseMid, Viz.LeftApexTip, MeridianDirL);
			const double SplayR = AnalyzeMoundHorizHalf(RightAntPts, false, ApexLatR, Viz.RightBaseMid, Viz.RightApexTip, MeridianDirR);
			Eval.SplayDeg = static_cast<float>((SplayL > 0.0 && SplayR > 0.0) ? (0.5 * (SplayL + SplayR)) : FMath::Max(SplayL, SplayR));

			// Slice Left & Right Mound Meridian Planes (reduces to sagittal Lat == ApexLat when MeridianDir == (0, 1),
			// and rotates cleanly with splayed mounds so flat underside planks & IMF overhangs are never grazed sideways!)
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
				}
			};

			AnalyzeSagittalMeridian(Viz.LeftApexTip, Viz.LeftBaseMid, MeridianDirL, Viz.LeftSagChain, Eval.LeftSagSegs);
			AnalyzeSagittalMeridian(Viz.RightApexTip, Viz.RightBaseMid, MeridianDirR, Viz.RightSagChain, Eval.RightSagSegs);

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
				WorstOrFinalEval.TotalVolMl = Eval.TotalVolMl;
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
		Report.TotalMoundVolumeMl = WorstOrFinalEval.TotalVolMl;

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
			TEXT("[AgentDataOptics — MorphologyOptics] %s (%s) Target=%s LOD=%d | Splay=%.1f deg | BottomPlank=%.1f mm | UpperKink=%.1f deg | Beak=%.1f deg | Dent=%.2f mm | Halo=%d | WallFlat=%.2f | ImfDrop=%.2f cm | Vol=%.1f mL (Tiers=%d, Monotonic=%s)"),
			Report.bPassed ? TEXT("PASS") : TEXT("FAIL"),
			*Report.FailureCode,
			*Report.TargetName,
			Report.EvaluatedLod,
			Report.BilateralApexSplayAngleDeg,
			Report.BottomFlatPlankSpanMm,
			Report.UpperBoundaryC1KinkDeg,
			Report.ApexSagittalBeakAngleDeg,
			Report.IntraMoundConcaveDentMm,
			Report.PeripheralGhostHaloInflectionCount,
			Report.LateralWallFlatnessRatio,
			Report.ImfOverhangDropCm,
			Report.TotalMoundVolumeMl,
			Report.ContinuumTiers.Num(),
			Report.bContinuumMonotonic ? TEXT("YES") : TEXT("NO"));
		return Report;
	}
}

#endif // ADO_WITH_MORPHOLOGY_OPTICS
