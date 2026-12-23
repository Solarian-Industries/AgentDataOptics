// Copyright 2026 Solarian Industries LLC. All Rights Reserved.

#include "ADO/ADO_GarmentFit.h"
#include "ADO/ADO_PngStrip.h"
#include "ADO/ADO_RhiGuards.h"

#include "Components/PrimitiveComponent.h"
#include "Components/SkeletalMeshComponent.h"
#include "Engine/World.h"
#include "Misc/Paths.h"
#include "Misc/ScopeExit.h"
#include "RenderingThread.h"
#include "UObject/GCObjectScopeGuard.h"

namespace ADO_NS
{
	namespace GarmentFitInternal
	{
		struct FBodyTri
		{
			FVector A, B, C;
			FVector FaceNormal;
			FBox Bounds;
		};

		FVector ClosestPointOnTriangle(const FVector& P, const FVector& A, const FVector& B, const FVector& C)
		{
			const FVector AB = B - A;
			const FVector AC = C - A;
			const FVector AP = P - A;
			const double d1 = FVector::DotProduct(AB, AP);
			const double d2 = FVector::DotProduct(AC, AP);
			if (d1 <= 0.0 && d2 <= 0.0) return A;

			const FVector BP = P - B;
			const double d3 = FVector::DotProduct(AB, BP);
			const double d4 = FVector::DotProduct(AC, BP);
			if (d3 >= 0.0 && d4 <= d3) return B;

			const double vc = d1 * d4 - d3 * d2;
			if (vc <= 0.0 && d1 >= 0.0 && d3 <= 0.0)
			{
				const double v = d1 / FMath::Max(d1 - d3, 1.0e-12);
				return A + AB * v;
			}

			const FVector CP = P - C;
			const double d5 = FVector::DotProduct(AB, CP);
			const double d6 = FVector::DotProduct(AC, CP);
			if (d6 >= 0.0 && d5 <= d6) return C;

			const double vb = d5 * d2 - d1 * d6;
			if (vb <= 0.0 && d2 >= 0.0 && d6 <= 0.0)
			{
				const double w = d2 / FMath::Max(d2 - d6, 1.0e-12);
				return A + AC * w;
			}

			const double va = d3 * d6 - d5 * d4;
			if (va <= 0.0 && (d4 - d3) >= 0.0 && (d5 - d6) >= 0.0)
			{
				const double w = (d4 - d3) / FMath::Max((d4 - d3) + (d5 - d6), 1.0e-12);
				return B + (C - B) * w;
			}

			const double denom = 1.0 / FMath::Max(va + vb + vc, 1.0e-12);
			const double v = vb * denom;
			const double w = vc * denom;
			return A + AB * v + AC * w;
		}

		struct FBodyTriGrid
		{
			TArray<FBodyTri> Tris;
			TMap<FInt64Vector, TArray<int32>> Cells;
			FVector Origin = FVector::ZeroVector;
			bool bHasOrigin = false;
			double CellSizeCm = 5.0;

			void Reset(double InCellSizeCm = 5.0)
			{
				CellSizeCm = FMath::Max(InCellSizeCm, 1.0);
				Tris.Reset();
				Cells.Reset();
				Origin = FVector::ZeroVector;
				bHasOrigin = false;
			}

			void AddMesh(const FActualGpuMeshReadbackData& BodyGeom)
			{
				Tris.Reserve(Tris.Num() + BodyGeom.Indices.Num() / 3);

				for (int32 t = 0; t + 2 < BodyGeom.Indices.Num(); t += 3)
				{
					const int32 I0 = static_cast<int32>(BodyGeom.Indices[t]);
					const int32 I1 = static_cast<int32>(BodyGeom.Indices[t + 1]);
					const int32 I2 = static_cast<int32>(BodyGeom.Indices[t + 2]);
					if (!BodyGeom.WorldPositions.IsValidIndex(I0) || !BodyGeom.WorldPositions.IsValidIndex(I1) || !BodyGeom.WorldPositions.IsValidIndex(I2)) continue;
					if (BodyGeom.ValidSectionVertexMask.IsValidIndex(I0) && !BodyGeom.ValidSectionVertexMask[I0]) continue;
					if (BodyGeom.ValidSectionVertexMask.IsValidIndex(I1) && !BodyGeom.ValidSectionVertexMask[I1]) continue;
					if (BodyGeom.ValidSectionVertexMask.IsValidIndex(I2) && !BodyGeom.ValidSectionVertexMask[I2]) continue;

					FBodyTri Tri;
					Tri.A = BodyGeom.WorldPositions[I0];
					Tri.B = BodyGeom.WorldPositions[I1];
					Tri.C = BodyGeom.WorldPositions[I2];
					if (Tri.A.ContainsNaN() || Tri.B.ContainsNaN() || Tri.C.ContainsNaN()) continue;
					const FVector Cross = FVector::CrossProduct(Tri.C - Tri.A, Tri.B - Tri.A);
					const double CrossSq = Cross.SizeSquared();
					if (!FMath::IsFinite(CrossSq) || CrossSq < 1.0e-10) continue;
					Tri.FaceNormal = Cross.GetSafeNormal();
					// Ensure normal aligns with smoothed vertex normals so signed distance is consistent
					if (BodyGeom.WorldNormals.IsValidIndex(I0) && BodyGeom.WorldNormals.IsValidIndex(I1) && BodyGeom.WorldNormals.IsValidIndex(I2))
					{
						const FVector AvgVN = (BodyGeom.WorldNormals[I0] + BodyGeom.WorldNormals[I1] + BodyGeom.WorldNormals[I2]).GetSafeNormal();
						if (!AvgVN.IsNearlyZero() && FVector::DotProduct(Tri.FaceNormal, AvgVN) < 0.0)
						{
							Tri.FaceNormal = -Tri.FaceNormal;
						}
					}

					Tri.Bounds = FBox(ForceInit);
					Tri.Bounds += Tri.A;
					Tri.Bounds += Tri.B;
					Tri.Bounds += Tri.C;
					// Guard against exploded/infinite vertices causing O((Span/Cell)^3) grid insertion hang/OOM
					const FVector TriSize = Tri.Bounds.GetSize();
					if (!FMath::IsFinite(TriSize.X) || !FMath::IsFinite(TriSize.Y) || !FMath::IsFinite(TriSize.Z) ||
						TriSize.GetMax() > 5000.0)
					{
						continue;
					}

					if (!bHasOrigin)
					{
						Origin = Tri.A;
						bHasOrigin = true;
					}
					const FInt64Vector MinC = ToCell(Tri.Bounds.Min);
					const FInt64Vector MaxC = ToCell(Tri.Bounds.Max);
					const int64 CellCountX = MaxC.X - MinC.X + 1;
					const int64 CellCountY = MaxC.Y - MinC.Y + 1;
					const int64 CellCountZ = MaxC.Z - MinC.Z + 1;
					if (CellCountX <= 0 || CellCountY <= 0 || CellCountZ <= 0 ||
						CellCountX > 4096 || CellCountY > 4096 || CellCountZ > 4096 ||
						(CellCountX * CellCountY) > 4096 || (CellCountX * CellCountY * CellCountZ) > 4096)
					{
						continue;
					}

					const int32 TriIdx = Tris.Add(Tri);
					for (int64 cz = MinC.Z; cz <= MaxC.Z; ++cz)
					{
						for (int64 cy = MinC.Y; cy <= MaxC.Y; ++cy)
						{
							for (int64 cx = MinC.X; cx <= MaxC.X; ++cx)
							{
								Cells.FindOrAdd(FInt64Vector(cx, cy, cz)).Add(TriIdx);
							}
						}
					}
				}
			}

			void Build(const FActualGpuMeshReadbackData& BodyGeom, double InCellSizeCm = 5.0)
			{
				Reset(InCellSizeCm);
				AddMesh(BodyGeom);
			}

			FInt64Vector ToCell(const FVector& P) const
			{
				return FInt64Vector(
					FMath::FloorToInt64((P.X - Origin.X) / CellSizeCm),
					FMath::FloorToInt64((P.Y - Origin.Y) / CellSizeCm),
					FMath::FloorToInt64((P.Z - Origin.Z) / CellSizeCm));
			}

			bool QuerySignedClearanceMm(const FVector& P, float& OutSignedClearanceMm, int32 MaxCellRadius = 4) const
			{
				if (Tris.Num() == 0 || P.ContainsNaN()) return false;

				constexpr double TieEpsSq = 1.0e-6;
				struct FTieCandidate
				{
					int32 TriIdx;
					double DistSq;
				};

				const FInt64Vector BaseC = ToCell(P);
				double BestDistSq = 1.0e18;
				int32 BestTriIdx = INDEX_NONE;
				FVector BestClosest = P;
				TArray<FTieCandidate, TInlineAllocator<8>> TiedCands;

				auto ConsiderTri = [&](int32 TIdx)
				{
					const FBodyTri& Tri = Tris[TIdx];
					// Fast AABB lower bound reject (preserving TieEpsSq slack for exact crease tie-breaking)
					const double BoxDistSq = Tri.Bounds.ComputeSquaredDistanceToPoint(P);
					if (BoxDistSq > BestDistSq + TieEpsSq) return;
					const FVector Cl = ClosestPointOnTriangle(P, Tri.A, Tri.B, Tri.C);
					const double D2 = FVector::DistSquared(P, Cl);
					if (D2 > BestDistSq + TieEpsSq) return;

					if (D2 < BestDistSq)
					{
						BestDistSq = D2;
						BestTriIdx = TIdx;
						BestClosest = Cl;
						for (int32 ci = TiedCands.Num() - 1; ci >= 0; --ci)
						{
							if (TiedCands[ci].DistSq > BestDistSq + TieEpsSq)
							{
								TiedCands.RemoveAtSwap(ci, EAllowShrinking::No);
							}
						}
					}
					for (FTieCandidate& Existing : TiedCands)
					{
						if (Existing.TriIdx == TIdx)
						{
							Existing.DistSq = FMath::Min(Existing.DistSq, D2);
							return;
						}
					}
					TiedCands.Add({ TIdx, D2 });
				};

				for (int32 Radius = 0; Radius <= MaxCellRadius; ++Radius)
				{
					for (int32 dz = -Radius; dz <= Radius; ++dz)
					{
						for (int32 dy = -Radius; dy <= Radius; ++dy)
						{
							for (int32 dx = -Radius; dx <= Radius; ++dx)
							{
								if (Radius > 0 && FMath::Abs(dx) != Radius && FMath::Abs(dy) != Radius && FMath::Abs(dz) != Radius)
								{
									continue;
								}
								const TArray<int32>* Bucket = Cells.Find(FInt64Vector(BaseC.X + dx, BaseC.Y + dy, BaseC.Z + dz));
								if (!Bucket) continue;
								for (int32 TIdx : *Bucket)
								{
									ConsiderTri(TIdx);
								}
							}
						}
					}
					// Safe early exit once search shell exceeds current best distance + tie slack
					const double ShellLowerBound = FMath::Max(0.0, static_cast<double>(Radius) * CellSizeCm);
					if (BestTriIdx != INDEX_NONE && (BestDistSq + TieEpsSq) <= ShellLowerBound * ShellLowerBound)
					{
						break;
					}
				}

				const double MaxBound = FMath::Max(0.0, static_cast<double>(MaxCellRadius) * CellSizeCm);
				if (BestTriIdx == INDEX_NONE || (BestDistSq + TieEpsSq) > MaxBound * MaxBound)
				{
					// Fallback brute-force whenever no hit or best hit exceeds exact search-shell sphere radius
					for (int32 t = 0; t < Tris.Num(); ++t)
					{
						ConsiderTri(t);
					}
				}

				if (BestTriIdx == INDEX_NONE) return false;
				// Accumulate averaged normal of all unique triangles tying within 1e-6 cm^2 of BestDistSq
				// for crease/edge-consistent pseudonormal sign determination
				FVector SignNormal = FVector::ZeroVector;
				for (const FTieCandidate& Cand : TiedCands)
				{
					if (Cand.DistSq <= BestDistSq + TieEpsSq)
					{
						SignNormal += Tris[Cand.TriIdx].FaceNormal;
					}
				}
				if (!SignNormal.Normalize())
				{
					SignNormal = Tris[BestTriIdx].FaceNormal;
				}
				const FVector Delta = P - BestClosest;
				const double UnsignedCm = FMath::Sqrt(BestDistSq);
				const double Sign = (FVector::DotProduct(Delta, SignNormal) >= 0.0) ? 1.0 : -1.0;
				OutSignedClearanceMm = static_cast<float>(Sign * UnsignedCm * 10.0);
				return true;
			}
		};

		float QuantileSorted(const TArray<float>& Sorted, float Q)
		{
			if (Sorted.Num() == 0) return 0.0f;
			const int32 Idx = FMath::Clamp(FMath::FloorToInt32(Q * static_cast<float>(Sorted.Num() - 1)), 0, Sorted.Num() - 1);
			return Sorted[Idx];
		}

		// Slice a triangle against an oriented plane dot(P - PlaneOrigin, PlaneNormal) == 0.
		// Returns true and outputs two 3D segment endpoints if the plane intersects the triangle.
		bool IntersectTriangleWithPlane(
			const FVector& P0, const FVector& P1, const FVector& P2,
			const FVector& PlaneOrigin, const FVector& PlaneNormal,
			FVector& OutA, FVector& OutB)
		{
			const double d0 = FVector::DotProduct(P0 - PlaneOrigin, PlaneNormal);
			const double d1 = FVector::DotProduct(P1 - PlaneOrigin, PlaneNormal);
			const double d2 = FVector::DotProduct(P2 - PlaneOrigin, PlaneNormal);

			const FVector Pts[3] = { P0, P1, P2 };
			const double Ds[3] = { d0, d1, d2 };
			FVector Hits[3];
			int32 HitCount = 0;

			auto AddUniqueHit = [&](const FVector& Cand)
			{
				for (int32 i = 0; i < HitCount; ++i)
				{
					if (FVector::DistSquared(Hits[i], Cand) <= 1.0e-8) return;
				}
				if (HitCount < 3) Hits[HitCount++] = Cand;
			};

			for (int32 e = 0; e < 3; ++e)
			{
				const int32 n = (e + 1) % 3;
				const double a = Ds[e];
				const double b = Ds[n];
				if ((a > 0.0 && b < 0.0) || (a < 0.0 && b > 0.0))
				{
					const double t = a / (a - b);
					AddUniqueHit(FMath::Lerp(Pts[e], Pts[n], t));
				}
				else if (FMath::Abs(a) < 1.0e-5)
				{
					AddUniqueHit(Pts[e]);
				}
			}

			if (HitCount < 2) return false;
			OutA = Hits[0];
			OutB = Hits[1];
			return FVector::DistSquared(OutA, OutB) > 1.0e-8;
		}

		bool RenderTailorCutawayPng(
			const FString& OutputPngPath,
			const FActualGpuMeshReadbackData& BodyGeom,
			const FActualGpuMeshReadbackData& GarmentGeom,
			const TArray<float>& GarmentClearanceMm,
			const TArray<bool>& GarmentIsSupport,
			const FBox& BodyBounds,
			const FVector& LateralAxis,
			const FVector& ForwardAxis,
			const FVector& UpAxis,
			const FString& FooterText)
		{
			const int32 PanelW = 360;
			const int32 PanelH = 420;
			const int32 HeaderH = 26;
			const int32 FooterH = 28;
			const int32 Pad = 6;
			const int32 TotalW = PanelW * 4 + Pad * 5;
			const int32 TotalH = HeaderH + PanelH + FooterH;

			TArray<FColor> Canvas;
			Canvas.Init(FColor(16, 18, 24, 255), TotalW * TotalH);

			const FVector BodyCenter = BodyBounds.GetCenter();
			const FVector BodySize = BodyBounds.GetSize();
			const double BodyHeight = FMath::Max(BodySize.Z, 40.0);
			const double BodyHalfWidth = FMath::Max(FMath::Max(BodySize.X, BodySize.Y) * 0.5, 15.0);
			double UnionHalfWidth = BodyHalfWidth;
			double UnionHeight = BodyHeight;
			for (int32 gv = 0; gv < GarmentGeom.WorldPositions.Num(); ++gv)
			{
				if (GarmentGeom.ValidSectionVertexMask.IsValidIndex(gv) && !GarmentGeom.ValidSectionVertexMask[gv]) continue;
				const FVector& GP = GarmentGeom.WorldPositions[gv];
				if (GP.ContainsNaN()) continue;
				const FVector Rel = GP - BodyCenter;
				UnionHalfWidth = FMath::Max(UnionHalfWidth, FMath::Max(FMath::Abs(Rel.X), FMath::Abs(Rel.Y)));
				UnionHeight = FMath::Max(UnionHeight, FMath::Abs(Rel.Z) * 2.0);
			}
			const double FitHalfWidth = FMath::Clamp(UnionHalfWidth, BodyHalfWidth, BodyHalfWidth * 3.5);
			const double FitHeight = FMath::Clamp(UnionHeight, BodyHeight, BodyHeight * 1.6);

			struct FSliceSpec
			{
				const TCHAR* Title;
				FVector PlaneOrigin;
				FVector PlaneNormal;
				FVector AxisU;
				FVector AxisV;
				double SpanU;
				double SpanV;
				FVector CenterOffset;
			};

			const double ShoulderOffsetLat = BodyHalfWidth * 0.42;
			const FVector UpperTorsoFocus = BodyCenter + UpAxis * (BodyHeight * 0.14);

			const FSliceSpec Slices[4] = {
				{
					TEXT("1: MID-SAGITTAL Y-Z (COLLAR/CHEST/BACK)"),
					BodyCenter,
					LateralAxis,
					ForwardAxis,
					UpAxis,
					FMath::Max(FitHeight * 0.65, FitHalfWidth * 2.3),
					FitHeight * 1.08,
					BodyCenter
				},
				{
					TEXT("2: LATERAL SHOULDER Y-Z (DRAPE/TENTING)"),
					BodyCenter + LateralAxis * ShoulderOffsetLat,
					LateralAxis,
					ForwardAxis,
					UpAxis,
					FMath::Max(FitHeight * 0.65, FitHalfWidth * 2.3),
					FitHeight * 1.08,
					BodyCenter + LateralAxis * ShoulderOffsetLat
				},
				{
					TEXT("3: CORONAL X-Z (SHOULDERS/WAIST/SKIRT)"),
					BodyCenter,
					ForwardAxis,
					LateralAxis,
					UpAxis,
					FMath::Max(FitHeight * 0.78, FitHalfWidth * 2.3),
					FitHeight * 1.08,
					BodyCenter
				},
				{
					TEXT("4: HORIZONTAL X-Y RINGS (COLLAR/BUST/WAIST)"),
					UpperTorsoFocus,
					UpAxis,
					LateralAxis,
					ForwardAxis,
					FitHalfWidth * 2.35,
					FitHalfWidth * 2.35,
					UpperTorsoFocus
				}
			};

			auto DrawClippedLineInPanel = [&](int32 PanelX0, int32 PanelY0, int32 PanelX1, int32 PanelY1, double x0, double y0, double x1, double y1, const FColor& Col, int32 Thickness)
			{
				if (!FMath::IsFinite(x0) || !FMath::IsFinite(y0) || !FMath::IsFinite(x1) || !FMath::IsFinite(y1))
				{
					return;
				}
				const int32 R = FMath::Max(0, Thickness / 2);
				const double ClipMinX = static_cast<double>(PanelX0 - R);
				const double ClipMaxX = static_cast<double>(PanelX1 + R);
				const double ClipMinY = static_cast<double>(PanelY0 - R);
				const double ClipMaxY = static_cast<double>(PanelY1 + R);

				// Liang-Barsky clip in double before integer conversion/stepping to prevent int32 overflow & step hangs
				const double dx = x1 - x0;
				const double dy = y1 - y0;
				double t0 = 0.0;
				double t1 = 1.0;
				auto ClipEdge = [&](double p, double q) -> bool
				{
					if (FMath::Abs(p) < 1.0e-12)
					{
						return q >= 0.0;
					}
					const double r = q / p;
					if (p < 0.0)
					{
						if (r > t1) return false;
						if (r > t0) t0 = r;
					}
					else
					{
						if (r < t0) return false;
						if (r < t1) t1 = r;
					}
					return true;
				};
				if (!ClipEdge(-dx, x0 - ClipMinX) ||
					!ClipEdge( dx, ClipMaxX - x0) ||
					!ClipEdge(-dy, y0 - ClipMinY) ||
					!ClipEdge( dy, ClipMaxY - y0))
				{
					return;
				}

				const double cx0 = x0 + t0 * dx;
				const double cy0 = y0 + t0 * dy;
				const double cx1 = x0 + t1 * dx;
				const double cy1 = y0 + t1 * dy;
				const int32 ix0 = FMath::RoundToInt32(cx0);
				const int32 iy0 = FMath::RoundToInt32(cy0);
				const int32 ix1 = FMath::RoundToInt32(cx1);
				const int32 iy1 = FMath::RoundToInt32(cy1);
				const int32 Steps = FMath::Max(FMath::Abs(ix1 - ix0), FMath::Abs(iy1 - iy0));
				for (int32 s = 0; s <= Steps; ++s)
				{
					const double t = (Steps > 0) ? (static_cast<double>(s) / static_cast<double>(Steps)) : 0.0;
					const int32 cx = FMath::RoundToInt32(FMath::Lerp(cx0, cx1, t));
					const int32 cy = FMath::RoundToInt32(FMath::Lerp(cy0, cy1, t));
					for (int32 dyPx = -R; dyPx <= R; ++dyPx)
					{
						const int32 py = cy + dyPx;
						if (py < PanelY0 || py > PanelY1) continue;
						for (int32 dxPx = -R; dxPx <= R; ++dxPx)
						{
							const int32 px = cx + dxPx;
							if (px >= PanelX0 && px <= PanelX1)
							{
								Canvas[py * TotalW + px] = Col;
							}
						}
					}
				}
			};

			auto DrawMeshSlice = [&](int32 PanelIdx, const FActualGpuMeshReadbackData& Mesh, const FSliceSpec& Spec, bool bIsGarment, const FVector& OverridePlaneOrigin, const FColor& FixedColor)
			{
				const int32 BaseX = Pad + PanelIdx * (PanelW + Pad);
				const int32 BaseY = HeaderH;
				const int32 ClipX0 = BaseX + 1;
				const int32 ClipY0 = BaseY + 1;
				const int32 ClipX1 = BaseX + PanelW - 2;
				const int32 ClipY1 = BaseY + PanelH - 2;

				auto ToPx = [&](const FVector& WPos, double& OutX, double& OutY)
				{
					const FVector Rel = WPos - Spec.CenterOffset;
					const double u = FVector::DotProduct(Rel, Spec.AxisU) / FMath::Max(Spec.SpanU, 1.0);
					const double v = FVector::DotProduct(Rel, Spec.AxisV) / FMath::Max(Spec.SpanV, 1.0);
					OutX = static_cast<double>(BaseX) + (u + 0.5) * static_cast<double>(PanelW - 12) + 6.0;
					OutY = static_cast<double>(BaseY) + (0.5 - v) * static_cast<double>(PanelH - 12) + 6.0;
				};

				for (int32 t = 0; t + 2 < Mesh.Indices.Num(); t += 3)
				{
					const int32 I0 = static_cast<int32>(Mesh.Indices[t]);
					const int32 I1 = static_cast<int32>(Mesh.Indices[t + 1]);
					const int32 I2 = static_cast<int32>(Mesh.Indices[t + 2]);
					if (!Mesh.WorldPositions.IsValidIndex(I0) || !Mesh.WorldPositions.IsValidIndex(I1) || !Mesh.WorldPositions.IsValidIndex(I2)) continue;
					if ((Mesh.ValidSectionVertexMask.IsValidIndex(I0) && !Mesh.ValidSectionVertexMask[I0]) ||
						(Mesh.ValidSectionVertexMask.IsValidIndex(I1) && !Mesh.ValidSectionVertexMask[I1]) ||
						(Mesh.ValidSectionVertexMask.IsValidIndex(I2) && !Mesh.ValidSectionVertexMask[I2]))
					{
						continue;
					}
					if (Mesh.WorldPositions[I0].ContainsNaN() || Mesh.WorldPositions[I1].ContainsNaN() || Mesh.WorldPositions[I2].ContainsNaN()) continue;
					FVector S0, S1;
					if (!IntersectTriangleWithPlane(Mesh.WorldPositions[I0], Mesh.WorldPositions[I1], Mesh.WorldPositions[I2], OverridePlaneOrigin, Spec.PlaneNormal, S0, S1))
					{
						continue;
					}
					double x0 = 0.0, y0 = 0.0, x1 = 0.0, y1 = 0.0;
					ToPx(S0, x0, y0);
					ToPx(S1, x1, y1);
					FColor Col = FixedColor;
					if (bIsGarment && GarmentClearanceMm.IsValidIndex(I0) && GarmentClearanceMm.IsValidIndex(I1) && GarmentClearanceMm.IsValidIndex(I2))
					{
						const float AvgClear = (GarmentClearanceMm[I0] + GarmentClearanceMm[I1] + GarmentClearanceMm[I2]) / 3.0f;
						const bool bSup = GarmentIsSupport.IsValidIndex(I0) && (GarmentIsSupport[I0] || GarmentIsSupport[I1] || GarmentIsSupport[I2]);
						Col = ColorFromSignedClearanceMm(AvgClear, bSup, 18.0f);
					}
					DrawClippedLineInPanel(ClipX0, ClipY0, ClipX1, ClipY1, x0, y0, x1, y1, Col, bIsGarment ? 3 : 2);
				}
			};

			// Actual un-clamped height span along UpAxis for Panel 4 ring elevations (clamping only scale denominators)
			double MinBodyUpProj = DBL_MAX, MaxBodyUpProj = -DBL_MAX;
			for (int32 bv = 0; bv < BodyGeom.WorldPositions.Num(); ++bv)
			{
				if (BodyGeom.ValidSectionVertexMask.IsValidIndex(bv) && !BodyGeom.ValidSectionVertexMask[bv]) continue;
				const FVector& BP = BodyGeom.WorldPositions[bv];
				if (BP.ContainsNaN()) continue;
				const double UpProj = FVector::DotProduct(BP - BodyCenter, UpAxis);
				MinBodyUpProj = FMath::Min(MinBodyUpProj, UpProj);
				MaxBodyUpProj = FMath::Max(MaxBodyUpProj, UpProj);
			}
			const bool bHasBodyUpSpan = (MaxBodyUpProj > MinBodyUpProj);

			for (int32 p = 0; p < 4; ++p)
			{
				const int32 BaseX = Pad + p * (PanelW + Pad);
				DrawRectOutline(Canvas, TotalW, TotalH, BaseX, HeaderH, BaseX + PanelW - 1, HeaderH + PanelH - 1, FColor(48, 56, 72, 255), 1);
				DrawBitmapText(Canvas, TotalW, TotalH, Slices[p].Title, BaseX + 6, 6, FColor(232, 238, 248, 255), 1);

				// Subtle grid crosshairs
				DrawLineSegment(Canvas, TotalW, TotalH, BaseX + PanelW / 2, HeaderH + 4, BaseX + PanelW / 2, HeaderH + PanelH - 5, FColor(32, 36, 46, 255), 1);
				DrawLineSegment(Canvas, TotalW, TotalH, BaseX + 4, HeaderH + PanelH / 2, BaseX + PanelW - 5, HeaderH + PanelH / 2, FColor(32, 36, 46, 255), 1);

				if (p < 3)
				{
					DrawMeshSlice(p, BodyGeom, Slices[p], false, Slices[p].PlaneOrigin, FColor(210, 198, 178, 255));
					DrawMeshSlice(p, GarmentGeom, Slices[p], true, Slices[p].PlaneOrigin, FColor(44, 196, 112, 255));
				}
				else
				{
					// Panel 4 draws 3 horizontal rings (Collar Z=0.81, Bust Z=0.72, Waist Z=0.58) using actual un-clamped body height
					const double RingFracs[3] = { 0.81, 0.72, 0.58 };
					const FColor BodyRingColors[3] = {
						FColor(235, 220, 195, 255),
						FColor(185, 175, 158, 255),
						FColor(135, 128, 116, 255)
					};
					for (int32 r = 0; r < 3; ++r)
					{
						const FVector RingOrigin = bHasBodyUpSpan
							? (BodyCenter + UpAxis * FMath::Lerp(MinBodyUpProj, MaxBodyUpProj, RingFracs[r]))
							: FVector(BodyCenter.X, BodyCenter.Y, BodyBounds.Min.Z + BodySize.Z * RingFracs[r]);
						DrawMeshSlice(p, BodyGeom, Slices[p], false, RingOrigin, BodyRingColors[r]);
						DrawMeshSlice(p, GarmentGeom, Slices[p], true, RingOrigin, FColor(44, 196, 112, 255));
					}
				}
			}

			DrawBitmapText(Canvas, TotalW, TotalH, TEXT("LEGEND: CREAM=BODY | RED=POKE<0 | GREEN=0..12MM | YELLOW=EASE | MAGENTA=HOVER FAIL"), Pad + 6, HeaderH + PanelH + 2, FColor(220, 226, 238, 255), 1);
			const int32 MaxFooterChars = FMath::Max(80, (TotalW - Pad * 2 - 12) / 6);
			DrawBitmapText(Canvas, TotalW, TotalH, FooterText.Left(MaxFooterChars), Pad + 6, HeaderH + PanelH + 14, FColor(175, 212, 245, 255), 1);
			return SaveColorBufferToPng(FPaths::ConvertRelativePathToFull(OutputPngPath), TotalW, TotalH, Canvas);
		}
	}

	FGarmentFitReport RunGarmentFitDataOptics(
		UPrimitiveComponent* BodyComponent,
		UPrimitiveComponent* GarmentComponent,
		const FString& OptionalCutawayStripPngPath,
		int32 Resolution,
		float CollarMaxP90Mm,
		float ShoulderMaxP90Mm,
		float UpperBackMaxP90Mm,
		float UpperChestMaxP90Mm,
		float PokeThroughFloorMm,
		const FString& GarmentStyle,
		const TArray<UPrimitiveComponent*>& OptionalAdditionalSupportComponents)
	{
		FGarmentFitReport Report;
		if (!BodyComponent || !GarmentComponent)
		{
			Report.FailureCode = TEXT("INVALID_INPUT");
			Report.SummaryLog = TEXT("[AgentDataOptics — GarmentFit] Failed: BodyComponent or GarmentComponent is null.");
			return Report;
		}

		// Apply calibrated Blender garment_fit_optics.py style presets when requested
		const FString StyleLower = GarmentStyle.IsEmpty() ? TEXT("custom") : GarmentStyle.ToLower();
		Report.AppliedGarmentStyle = StyleLower;
		float EffCollarMax = CollarMaxP90Mm;
		float EffShoulderMax = ShoulderMaxP90Mm;
		float EffUpperBackMax = UpperBackMaxP90Mm;
		float EffUpperChestMax = UpperChestMaxP90Mm;
		float EffSleevesMax = 55.0f;
		float EffWaistHipsMax = 70.0f;
		float EffSkirtLampshadeMax = 240.0f;
		float UnderbustMinDrapeP50Mm = -1.0f; // disabled unless tunic/robe
		bool bUpperChestIsSupport = true;

		if (StyleLower == TEXT("fitted"))
		{
			EffCollarMax = 12.0f; EffShoulderMax = 14.0f; EffUpperBackMax = 18.0f; EffUpperChestMax = 18.0f;
			EffSleevesMax = 25.0f; EffWaistHipsMax = 35.0f; EffSkirtLampshadeMax = 140.0f;
		}
		else if (StyleLower == TEXT("tunic"))
		{
			EffCollarMax = 12.0f; EffShoulderMax = 14.0f; EffUpperBackMax = 20.0f; EffUpperChestMax = 20.0f;
			EffSleevesMax = 45.0f; EffWaistHipsMax = 70.0f; EffSkirtLampshadeMax = 220.0f;
			UnderbustMinDrapeP50Mm = 12.0f;
		}
		else if (StyleLower == TEXT("robe"))
		{
			EffCollarMax = 15.0f; EffShoulderMax = 16.0f; EffUpperBackMax = 28.0f; EffUpperChestMax = 28.0f;
			EffSleevesMax = 80.0f; EffWaistHipsMax = 120.0f; EffSkirtLampshadeMax = 300.0f;
			UnderbustMinDrapeP50Mm = 15.0f;
		}
		else if (StyleLower == TEXT("cape"))
		{
			EffCollarMax = 15.0f; EffShoulderMax = 18.0f; EffUpperBackMax = 30.0f; EffUpperChestMax = 300.0f;
			bUpperChestIsSupport = false; EffSkirtLampshadeMax = 400.0f;
		}

		FGCObjectScopeGuard BodyGuard(BodyComponent);
		FGCObjectScopeGuard GarmentGuard(GarmentComponent);
		Report.BodyComponentName = BodyComponent->GetName();
		Report.GarmentComponentName = GarmentComponent->GetName();

		FCaptureSession Session(BodyComponent->GetWorld(), FMath::Clamp(Resolution, 128, 1024));
		Report.bUsedHardwareRhi = Session.HasHardwareRhi();
		TArray<UPrimitiveComponent*> Comps = { BodyComponent, GarmentComponent };
		TArray<UPrimitiveComponent*> ValidExtraSupports;
		for (UPrimitiveComponent* Extra : OptionalAdditionalSupportComponents)
		{
			if (Extra && Extra != BodyComponent && Extra != GarmentComponent)
			{
				Comps.AddUnique(Extra);
				ValidExtraSupports.AddUnique(Extra);
			}
		}
		Session.PrepareFrameForComponents(Comps);

		const FActualGpuMeshReadbackData* BodyGeom = Session.GetOrReadGeometry(BodyComponent);
		const FActualGpuMeshReadbackData* GarmentGeom = Session.GetOrReadGeometry(GarmentComponent);
		if (!BodyGeom || !GarmentGeom || BodyGeom->WorldPositions.Num() == 0 || GarmentGeom->WorldPositions.Num() == 0)
		{
			Report.FailureCode = TEXT("GARMENT_NO_EVALUATED_GEOMETRY");
			Report.SummaryLog = TEXT("[AgentDataOptics — GarmentFit] Failed: Unable to read body or garment geometry.");
			return Report;
		}

		FBox BodyBounds(ForceInit);
		for (int32 i = 0; i < BodyGeom->WorldPositions.Num(); ++i)
		{
			if (!BodyGeom->ValidSectionVertexMask.IsValidIndex(i) || BodyGeom->ValidSectionVertexMask[i])
			{
				const FVector& BP = BodyGeom->WorldPositions[i];
				if (!BP.ContainsNaN())
				{
					BodyBounds += BP;
				}
			}
		}
		if (!BodyBounds.IsValid)
		{
			Report.FailureCode = TEXT("GARMENT_NO_EVALUATED_GEOMETRY");
			Report.SummaryLog = TEXT("[AgentDataOptics — GarmentFit] Failed: Invalid body bounds.");
			return Report;
		}

		// Determine orthonormal anatomical basis {LateralAxis, ForwardAxis, UpAxis} from component/skeleton Up vector
		// (humanoid skeletal mesh faces +Y, Lateral = +X, Up = +Z). Use full ComponentTransform (with scale signs)
		// and transform determinant handedness so negatively-scaled/mirrored components never invert ForwardAxis 180 deg.
		const FTransform BodyXf = BodyComponent->GetComponentTransform();
		const double BodyHandedness = (BodyXf.GetDeterminant() < 0.0) ? -1.0 : 1.0;
		FVector UpAxis = BodyXf.TransformVector(FVector::UpVector).GetSafeNormal();
		if (UpAxis.IsNearlyZero()) UpAxis = FVector::UpVector;
		FVector LateralAxis = BodyXf.TransformVector(FVector::ForwardVector).GetSafeNormal();
		FVector ForwardAxis = BodyXf.TransformVector(FVector::RightVector).GetSafeNormal();
		bool bHasSkelTorsoHalfWidth = false;
		double SkelTorsoHalfWidth = 18.0;
		if (USkeletalMeshComponent* SkelBody = Cast<USkeletalMeshComponent>(BodyComponent))
		{
			auto TryGetBoneWorldLoc = [SkelBody](const TCHAR* BoneName, FVector& OutLoc) -> bool
			{
				const int32 BIdx = SkelBody->GetBoneIndex(BoneName);
				if (BIdx == INDEX_NONE) return false;
				const FVector Loc = SkelBody->GetBoneLocation(BoneName, EBoneSpaces::WorldSpace);
				if (Loc.ContainsNaN()) return false;
				OutLoc = Loc;
				return true;
			};

			FVector PelvisLoc = FVector::ZeroVector;
			FVector TopSpineLoc = FVector::ZeroVector;
			const bool bGotPelvis = TryGetBoneWorldLoc(TEXT("pelvis"), PelvisLoc) || TryGetBoneWorldLoc(TEXT("hips"), PelvisLoc);
			const bool bGotTop = TryGetBoneWorldLoc(TEXT("neck_01"), TopSpineLoc)
				|| TryGetBoneWorldLoc(TEXT("neck"), TopSpineLoc)
				|| TryGetBoneWorldLoc(TEXT("spine_05"), TopSpineLoc)
				|| TryGetBoneWorldLoc(TEXT("spine_04"), TopSpineLoc)
				|| TryGetBoneWorldLoc(TEXT("spine_03"), TopSpineLoc)
				|| TryGetBoneWorldLoc(TEXT("head"), TopSpineLoc);
			if (bGotPelvis && bGotTop && FVector::DistSquared(TopSpineLoc, PelvisLoc) > 225.0)
			{
				const FVector SkelUp = (TopSpineLoc - PelvisLoc).GetSafeNormal();
				if (!SkelUp.IsNearlyZero())
				{
					UpAxis = SkelUp;
				}
			}

			FVector ArmL = FVector::ZeroVector, ArmR = FVector::ZeroVector;
			const bool bHasUpperArms = TryGetBoneWorldLoc(TEXT("upperarm_l"), ArmL) && TryGetBoneWorldLoc(TEXT("upperarm_r"), ArmR);
			FVector ClavL = FVector::ZeroVector, ClavR = FVector::ZeroVector;
			const bool bHasClavicles = TryGetBoneWorldLoc(TEXT("clavicle_l"), ClavL) && TryGetBoneWorldLoc(TEXT("clavicle_r"), ClavR);
			if (bHasUpperArms)
			{
				const double ArmSpan = FVector::Distance(ArmL, ArmR);
				if (ArmSpan > 10.0)
				{
					SkelTorsoHalfWidth = FMath::Clamp(ArmSpan * 0.5, 16.0, 26.0);
					bHasSkelTorsoHalfWidth = true;
				}
			}
			else if (bHasClavicles)
			{
				const double ClavSpan = FVector::Distance(ClavL, ClavR);
				if (ClavSpan > 4.0)
				{
					SkelTorsoHalfWidth = FMath::Clamp(ClavSpan, 16.0, 26.0);
					bHasSkelTorsoHalfWidth = true;
				}
			}

			if (bHasClavicles || bHasUpperArms)
			{
				const FVector RawLat = bHasClavicles ? (ClavL - ClavR) : (ArmL - ArmR);
				FVector OrthLat = RawLat - UpAxis * FVector::DotProduct(RawLat, UpAxis);
				if (OrthLat.Normalize())
				{
					LateralAxis = OrthLat;
				}
			}
		}
		// Enforce strict orthonormality of {LateralAxis, ForwardAxis, UpAxis}
		LateralAxis = LateralAxis - UpAxis * FVector::DotProduct(LateralAxis, UpAxis);
		if (!LateralAxis.Normalize())
		{
			const FVector FallbackRef = (FMath::Abs(UpAxis.Z) < 0.9) ? FVector::UpVector : FVector::ForwardVector;
			LateralAxis = FVector::CrossProduct(UpAxis, FallbackRef).GetSafeNormal();
		}
		ForwardAxis = (FVector::CrossProduct(UpAxis, LateralAxis) * BodyHandedness).GetSafeNormal();

		// Build 3D uniform grid over body + optional inner-garment support triangles (multi-layer outfits)
		GarmentFitInternal::FBodyTriGrid BodyGrid;
		const double BodyHeight = FMath::Max(BodyBounds.GetSize().Z, 20.0);
		BodyGrid.Build(*BodyGeom, FMath::Clamp(BodyHeight / 32.0, 2.0, 8.0));
		Report.SupportSurfaceComponentCount = 1;
		for (UPrimitiveComponent* Extra : ValidExtraSupports)
		{
			if (const FActualGpuMeshReadbackData* ExtraGeom = Session.GetOrReadGeometry(Extra))
			{
				if (ExtraGeom->WorldPositions.Num() > 0 && ExtraGeom->Indices.Num() >= 3)
				{
					BodyGrid.AddMesh(*ExtraGeom);
					++Report.SupportSurfaceComponentCount;
				}
			}
		}

		// Identify 3D open-boundary rim vertices on the garment (edges referenced by only 1 triangle using LWC-safe welded position keys)
		const FVector WeldOrigin = BodyBounds.GetCenter();
		auto QuantizePosKey = [WeldOrigin](const FVector& P) -> FInt64Vector
		{
			return FInt64Vector(
				FMath::RoundToInt64((P.X - WeldOrigin.X) * 10.0),
				FMath::RoundToInt64((P.Y - WeldOrigin.Y) * 10.0),
				FMath::RoundToInt64((P.Z - WeldOrigin.Z) * 10.0));
		};
		TMap<FInt64Vector, int32> WeldedVertId;
		TArray<int32> OrigToWelded;
		OrigToWelded.Init(INDEX_NONE, GarmentGeom->WorldPositions.Num());
		int32 NextWeldId = 0;
		for (int32 v = 0; v < GarmentGeom->WorldPositions.Num(); ++v)
		{
			if (GarmentGeom->ValidSectionVertexMask.IsValidIndex(v) && !GarmentGeom->ValidSectionVertexMask[v]) continue;
			const FVector& GP = GarmentGeom->WorldPositions[v];
			if (GP.ContainsNaN()) continue;
			const FInt64Vector Key = QuantizePosKey(GP);
			int32* Found = WeldedVertId.Find(Key);
			if (!Found)
			{
				WeldedVertId.Add(Key, NextWeldId);
				OrigToWelded[v] = NextWeldId++;
			}
			else
			{
				OrigToWelded[v] = *Found;
			}
		}

		TMap<uint64, int32> EdgeTriCount;
		auto MakeEdgeKey = [](int32 A, int32 B) -> uint64
		{
			const uint32 Ua = static_cast<uint32>(FMath::Min(A, B));
			const uint32 Ub = static_cast<uint32>(FMath::Max(A, B));
			return (static_cast<uint64>(Ua) << 32) | Ub;
		};
		for (int32 t = 0; t + 2 < GarmentGeom->Indices.Num(); t += 3)
		{
			const int32 I0 = static_cast<int32>(GarmentGeom->Indices[t]);
			const int32 I1 = static_cast<int32>(GarmentGeom->Indices[t + 1]);
			const int32 I2 = static_cast<int32>(GarmentGeom->Indices[t + 2]);
			if (!OrigToWelded.IsValidIndex(I0) || !OrigToWelded.IsValidIndex(I1) || !OrigToWelded.IsValidIndex(I2)) continue;
			const int32 W0 = OrigToWelded[I0], W1 = OrigToWelded[I1], W2 = OrigToWelded[I2];
			if (W0 == INDEX_NONE || W1 == INDEX_NONE || W2 == INDEX_NONE || W0 == W1 || W1 == W2 || W2 == W0) continue;
			++EdgeTriCount.FindOrAdd(MakeEdgeKey(W0, W1));
			++EdgeTriCount.FindOrAdd(MakeEdgeKey(W1, W2));
			++EdgeTriCount.FindOrAdd(MakeEdgeKey(W2, W0));
		}

		TSet<int32> BoundaryWeldedIds;
		for (const auto& KV : EdgeTriCount)
		{
			if (KV.Value == 1)
			{
				BoundaryWeldedIds.Add(static_cast<int32>(KV.Key >> 32));
				BoundaryWeldedIds.Add(static_cast<int32>(KV.Key & 0xFFFFFFFFu));
			}
		}

		const FVector BodyCenter = BodyBounds.GetCenter();
		double MinBodyLat = DBL_MAX, MaxBodyLat = -DBL_MAX;
		double MinBodyUp = DBL_MAX, MaxBodyUp = -DBL_MAX;
		for (int32 i = 0; i < BodyGeom->WorldPositions.Num(); ++i)
		{
			if (BodyGeom->ValidSectionVertexMask.IsValidIndex(i) && !BodyGeom->ValidSectionVertexMask[i]) continue;
			const FVector& BP = BodyGeom->WorldPositions[i];
			if (BP.ContainsNaN()) continue;
			const FVector RelB = BP - BodyCenter;
			const double Lat = FVector::DotProduct(RelB, LateralAxis);
			const double Up = FVector::DotProduct(RelB, UpAxis);
			MinBodyLat = FMath::Min(MinBodyLat, Lat);
			MaxBodyLat = FMath::Max(MaxBodyLat, Lat);
			MinBodyUp = FMath::Min(MinBodyUp, Up);
			MaxBodyUp = FMath::Max(MaxBodyUp, Up);
		}
		const double BodyLatSpan = (MaxBodyLat > MinBodyLat) ? (MaxBodyLat - MinBodyLat) : BodyBounds.GetSize().X;
		const double TorsoHalfWidth = bHasSkelTorsoHalfWidth ? SkelTorsoHalfWidth : FMath::Max(BodyLatSpan * 0.28, 12.0);
		const bool bHasBodyUpSpan = (MaxBodyUp > MinBodyUp);
		const double BodyHeightUp = bHasBodyUpSpan ? FMath::Max(MaxBodyUp - MinBodyUp, 20.0) : BodyHeight;
		const double BodyMinZ = BodyBounds.Min.Z;

		enum EZoneIdx : int32
		{
			Zone_CollarRim = 0,
			Zone_Shoulders,
			Zone_UpperBack,
			Zone_UpperChest,
			Zone_Sleeves,
			Zone_WaistHips,
			Zone_SkirtDrape,
			Zone_Count
		};

		const TCHAR* ZoneNames[Zone_Count] = {
			TEXT("CollarRim"), TEXT("Shoulders"), TEXT("UpperBack"), TEXT("UpperChest"),
			TEXT("Sleeves"), TEXT("WaistHips"), TEXT("SkirtDrape")
		};
		const bool ZoneIsSupport[Zone_Count] = { true, true, true, bUpperChestIsSupport, false, false, false };
		const float ZoneUpperP90Mm[Zone_Count] = {
			EffCollarMax, EffShoulderMax, EffUpperBackMax, EffUpperChestMax,
			EffSleevesMax, EffWaistHipsMax, EffSkirtLampshadeMax
		};

		TArray<float> ZoneSamples[Zone_Count];
		TArray<float> UnderbustSamples;
		TArray<float> GarmentClearanceMm;
		TArray<bool> GarmentIsSupport;
		GarmentClearanceMm.Init(0.0f, GarmentGeom->WorldPositions.Num());
		GarmentIsSupport.Init(false, GarmentGeom->WorldPositions.Num());

		int32 PokeCount = 0;
		int32 HoverCount = 0;

		for (int32 v = 0; v < GarmentGeom->WorldPositions.Num(); ++v)
		{
			if (GarmentGeom->ValidSectionVertexMask.IsValidIndex(v) && !GarmentGeom->ValidSectionVertexMask[v]) continue;

			const FVector& P = GarmentGeom->WorldPositions[v];
			if (P.ContainsNaN()) continue;
			float SignedMm = 0.0f;
			if (!BodyGrid.QuerySignedClearanceMm(P, SignedMm) || !FMath::IsFinite(SignedMm)) continue;

			GarmentClearanceMm[v] = SignedMm;
			const FVector Rel = P - BodyCenter;
			const double ZFrac = bHasBodyUpSpan
				? ((FVector::DotProduct(Rel, UpAxis) - MinBodyUp) / BodyHeightUp)
				: ((P.Z - BodyMinZ) / BodyHeight);
			const double LatAbs = FMath::Abs(FVector::DotProduct(Rel, LateralAxis));
			const double FwdProj = FVector::DotProduct(Rel, ForwardAxis);
			const bool bIsBoundary = OrigToWelded.IsValidIndex(v) && BoundaryWeldedIds.Contains(OrigToWelded[v]);

			// Track anterior underbust band (ZFrac in [0.58, 0.67], anterior torso) for shrink-wrap vs drape sanity
			if (ZFrac >= 0.58 && ZFrac <= 0.67 && FwdProj > 0.0 && LatAbs <= TorsoHalfWidth * 0.95)
			{
				UnderbustSamples.Add(SignedMm);
			}

			EZoneIdx Zone = Zone_WaistHips;
			if (ZFrac >= 0.77 && bIsBoundary && LatAbs <= TorsoHalfWidth * 1.15)
			{
				Zone = Zone_CollarRim;
			}
			else if (ZFrac >= 0.76 && LatAbs <= TorsoHalfWidth * 1.45)
			{
				Zone = Zone_Shoulders;
			}
			else if (ZFrac >= 0.56 && LatAbs > TorsoHalfWidth * 1.15)
			{
				Zone = Zone_Sleeves;
			}
			else if (ZFrac >= 0.62)
			{
				Zone = (FwdProj >= 0.0) ? Zone_UpperChest : Zone_UpperBack;
			}
			else if (ZFrac >= 0.44)
			{
				Zone = Zone_WaistHips;
			}
			else
			{
				Zone = Zone_SkirtDrape;
			}

			ZoneSamples[Zone].Add(SignedMm);
			GarmentIsSupport[v] = ZoneIsSupport[Zone];

			if (SignedMm < PokeThroughFloorMm)
			{
				++PokeCount;
			}
			if (ZoneIsSupport[Zone] && SignedMm > ZoneUpperP90Mm[Zone])
			{
				++HoverCount;
			}
		}

		Report.TotalPokeThroughVertexCount = PokeCount;
		Report.TotalSupportHoverVertexCount = HoverCount;

		for (int32 z = 0; z < Zone_Count; ++z)
		{
			if (ZoneSamples[z].Num() == 0) continue;
			ZoneSamples[z].Sort();

			FGarmentZoneFitMetric ZM;
			ZM.ZoneName = ZoneNames[z];
			ZM.bIsSupportZone = ZoneIsSupport[z];
			ZM.SampleVertexCount = ZoneSamples[z].Num();
			ZM.MinClearanceMm = ZoneSamples[z][0];
			ZM.P10ClearanceMm = GarmentFitInternal::QuantileSorted(ZoneSamples[z], 0.10f);
			ZM.P50ClearanceMm = GarmentFitInternal::QuantileSorted(ZoneSamples[z], 0.50f);
			ZM.P90ClearanceMm = GarmentFitInternal::QuantileSorted(ZoneSamples[z], 0.90f);
			ZM.MaxClearanceMm = ZoneSamples[z].Last();
			ZM.UpperP90ThresholdMm = ZoneUpperP90Mm[z];

			for (float Val : ZoneSamples[z])
			{
				if (Val < PokeThroughFloorMm) ++ZM.PokeThroughVertexCount;
				if (ZM.bIsSupportZone && Val > ZM.UpperP90ThresholdMm) ++ZM.HoveringVertexCount;
			}

			ZM.bFailedPokeThrough = (ZM.MinClearanceMm < PokeThroughFloorMm && ZM.PokeThroughVertexCount > 0);
			ZM.bFailedHover = (ZM.bIsSupportZone && ZM.P90ClearanceMm > ZM.UpperP90ThresholdMm);

			if (z == Zone_CollarRim) Report.CollarRimGapP90Mm = ZM.P90ClearanceMm;
			if (z == Zone_Shoulders) Report.ShoulderSupportP90Mm = ZM.P90ClearanceMm;
			if (z == Zone_UpperBack) Report.UpperBackP90Mm = ZM.P90ClearanceMm;
			if (z == Zone_UpperChest) Report.UpperChestP90Mm = ZM.P90ClearanceMm;
			if (z == Zone_SkirtDrape)
			{
				Report.SkirtLampshadeP90Mm = ZM.P90ClearanceMm;
				if (ZM.SampleVertexCount >= 20 && ZM.P90ClearanceMm > EffSkirtLampshadeMax)
				{
					Report.bDetectedSkirtLampshade = true;
				}
			}

			if (ZM.bFailedHover)
			{
				Report.bDetectedFloatingGarment = true;
			}
			Report.ZoneMetrics.Add(ZM);
		}

		if (UnderbustSamples.Num() >= 12)
		{
			UnderbustSamples.Sort();
			Report.UnderbustDrapeP50Mm = GarmentFitInternal::QuantileSorted(UnderbustSamples, 0.50f);
			if (UnderbustMinDrapeP50Mm > 0.0f && Report.UnderbustDrapeP50Mm < UnderbustMinDrapeP50Mm)
			{
				Report.bDetectedUnderbustShrinkWrap = true;
			}
		}

		// Determine verdict & actionable failure code
		const bool bHasPoke = (Report.TotalPokeThroughVertexCount > 0);
		if (BodyGrid.Tris.Num() == 0 || Report.ZoneMetrics.Num() == 0)
		{
			Report.bPassed = false;
			Report.FailureCode = TEXT("GARMENT_NO_EVALUATED_GEOMETRY");
		}
		else if (Report.bDetectedFloatingGarment && bHasPoke)
		{
			Report.bPassed = false;
			Report.FailureCode = TEXT("GARMENT_FLOATING_AND_POKE_THROUGH");
		}
		else if (Report.bDetectedFloatingGarment)
		{
			Report.bPassed = false;
			if (Report.CollarRimGapP90Mm > EffCollarMax) Report.FailureCode = TEXT("COLLAR_RING_HOVER");
			else if (Report.ShoulderSupportP90Mm > EffShoulderMax) Report.FailureCode = TEXT("GARMENT_FLOATING_SHOULDERS");
			else Report.FailureCode = TEXT("GARMENT_FLOATING_SUPPORT_ZONE");
		}
		else if (bHasPoke)
		{
			Report.bPassed = false;
			Report.FailureCode = TEXT("GARMENT_BODY_POKE_THROUGH");
		}
		else if (Report.bDetectedSkirtLampshade)
		{
			Report.bPassed = false;
			Report.FailureCode = TEXT("GARMENT_SKIRT_LAMPSHADE_BALLOON");
		}
		else
		{
			Report.bPassed = true;
			Report.FailureCode = TEXT("PASS");
		}

		if (!OptionalCutawayStripPngPath.IsEmpty())
		{
			const FString Footer = FString::Printf(
				TEXT("%s vs %s | %s | CollarP90=%.1fmm ShldrP90=%.1fmm BackP90=%.1fmm ChestP90=%.1fmm PokeVerts=%d HoverVerts=%d"),
				*Report.GarmentComponentName,
				*Report.BodyComponentName,
				*Report.FailureCode,
				Report.CollarRimGapP90Mm,
				Report.ShoulderSupportP90Mm,
				Report.UpperBackP90Mm,
				Report.UpperChestP90Mm,
				Report.TotalPokeThroughVertexCount,
				Report.TotalSupportHoverVertexCount);

			if (GarmentFitInternal::RenderTailorCutawayPng(
				OptionalCutawayStripPngPath,
				*BodyGeom,
				*GarmentGeom,
				GarmentClearanceMm,
				GarmentIsSupport,
				BodyBounds,
				LateralAxis,
				ForwardAxis,
				UpAxis,
				Footer))
			{
				Report.CutawayStripPngPath = FPaths::ConvertRelativePathToFull(OptionalCutawayStripPngPath);
			}
		}

		Report.SummaryLog = FString::Printf(
			TEXT("[AgentDataOptics — GarmentFit] %s over %s | Verdict=%s (%s) | CollarP90=%.1fmm ShldrP90=%.1fmm BackP90=%.1fmm ChestP90=%.1fmm | PokeVerts=%d HoverVerts=%d Zones=%d"),
			*Report.GarmentComponentName,
			*Report.BodyComponentName,
			Report.bPassed ? TEXT("PASS") : TEXT("FAIL"),
			*Report.FailureCode,
			Report.CollarRimGapP90Mm,
			Report.ShoulderSupportP90Mm,
			Report.UpperBackP90Mm,
			Report.UpperChestP90Mm,
			Report.TotalPokeThroughVertexCount,
			Report.TotalSupportHoverVertexCount,
			Report.ZoneMetrics.Num());

		return Report;
	}

	FClothSettleDeltaReport RunClothSettleDeltaOptics(
		UPrimitiveComponent* BodyComponent,
		UPrimitiveComponent* ClothComponent,
		int32 PreSettleSubsteps,
		float StepDeltaSec,
		float MaxAllowedInflationHoverDeltaMm,
		float MinExpectedFreeDrapeSagMm)
	{
		FClothSettleDeltaReport Report;
		if (!BodyComponent || !ClothComponent)
		{
			Report.FailureCode = TEXT("INVALID_INPUT");
			Report.SummaryLog = TEXT("[AgentDataOptics — ClothSettle] Failed: BodyComponent or ClothComponent is null.");
			return Report;
		}

		FGCObjectScopeGuard BodyGuard(BodyComponent);
		FGCObjectScopeGuard ClothGuard(ClothComponent);
		Report.ClothComponentName = ClothComponent->GetName();

		const FGarmentFitReport PreFit = RunGarmentFitDataOptics(BodyComponent, ClothComponent);
		auto ExtractMeanSupportP50 = [](const FGarmentFitReport& Fit) -> float
		{
			double Sum = 0.0;
			int32 Count = 0;
			for (const FGarmentZoneFitMetric& Z : Fit.ZoneMetrics)
			{
				if (Z.bIsSupportZone && Z.SampleVertexCount > 0)
				{
					Sum += Z.P50ClearanceMm;
					++Count;
				}
			}
			return (Count > 0) ? static_cast<float>(Sum / static_cast<double>(Count)) : 0.0f;
		};
		// Compute vertex-derived BodyBounds (avoids stale/capsule-padded component bounds)
		FBox BodyBox(ForceInit);
		{
			FCaptureSession BodyBoundsSession(BodyComponent->GetWorld(), 128);
			BodyBoundsSession.PrepareFrameForComponents({ BodyComponent });
			if (const FActualGpuMeshReadbackData* BodyG = BodyBoundsSession.GetOrReadGeometry(BodyComponent))
			{
				for (int32 i = 0; i < BodyG->WorldPositions.Num(); ++i)
				{
					if (BodyG->ValidSectionVertexMask.IsValidIndex(i) && !BodyG->ValidSectionVertexMask[i]) continue;
					const FVector& BP = BodyG->WorldPositions[i];
					if (!BP.ContainsNaN())
					{
						BodyBox += BP;
					}
				}
			}
		}
		if (!BodyBox.IsValid)
		{
			BodyBox = BodyComponent->Bounds.GetBox();
		}

		// Record exact pre-sim skirt vertex indices so post-sim sag evaluates the identical vertex subset
		TArray<int32> SkirtVertIndices;
		float PreSkirtZCm = 0.0f;
		bool bHasPreSkirt = false;
		if (BodyBox.IsValid)
		{
			FCaptureSession PreSkirtSession(ClothComponent->GetWorld(), 128);
			PreSkirtSession.PrepareFrameForComponents({ ClothComponent });
			if (const FActualGpuMeshReadbackData* G = PreSkirtSession.GetOrReadGeometry(ClothComponent); G && G->WorldPositions.Num() > 0)
			{
				const double ThresholdZ = BodyBox.Min.Z + BodyBox.GetSize().Z * 0.45;
				double SumZ = 0.0;
				for (int32 i = 0; i < G->WorldPositions.Num(); ++i)
				{
					if (G->ValidSectionVertexMask.IsValidIndex(i) && !G->ValidSectionVertexMask[i]) continue;
					const FVector& P = G->WorldPositions[i];
					if (P.ContainsNaN()) continue;
					if (P.Z <= ThresholdZ)
					{
						SkirtVertIndices.Add(i);
						SumZ += P.Z;
					}
				}
				if (SkirtVertIndices.Num() > 0)
				{
					PreSkirtZCm = static_cast<float>(SumZ / static_cast<double>(SkirtVertIndices.Num()));
					bHasPreSkirt = true;
				}
			}
		}

		Report.PreSimSupportClearanceP50Mm = ExtractMeanSupportP50(PreFit);

		const int32 SafeSteps = FMath::Clamp(PreSettleSubsteps, 0, 240);
		const float SafeDt = FMath::Clamp(StepDeltaSec, 1.0f / 240.0f, 1.0f / 15.0f);
		UWorld* ClothWorld = ClothComponent->GetWorld();
		USkeletalMeshComponent* SkelCloth = Cast<USkeletalMeshComponent>(ClothComponent);
		const bool bPrevUpdateClothInEditor = SkelCloth ? SkelCloth->GetUpdateClothInEditor() : false;
		const EVisibilityBasedAnimTickOption PrevVisTickOption = SkelCloth
			? SkelCloth->VisibilityBasedAnimTickOption
			: EVisibilityBasedAnimTickOption::AlwaysTickPoseAndRefreshBones;
		const bool bPrevWaitForParallelClothTask = SkelCloth ? SkelCloth->bWaitForParallelClothTask : false;

		FScopedIntCVarOverrides ScopedClothSync(/*bInFlushBeforeAndAfter=*/false);
		if (ClothWorld)
		{
			if (SkelCloth)
			{
				// Avoid fatal check(Task) in USkeletalMeshComponent::UpdateClothStateAndSimulate when calling
				// TickClothing outside the tick manager: keep WaitForParallelClothTask=0 & bWaitForParallelClothTask=false,
				// then synchronize explicitly via WaitForExistingParallelClothSimulation_GameThread().
				ScopedClothSync.OverrideInt(TEXT("p.ClothPhysics.WaitForParallelClothTask"), 0);
				SkelCloth->bWaitForParallelClothTask = false;
				SkelCloth->SetUpdateClothInEditor(true);
				// Override VisibilityBasedAnimTickOption so offscreen/commandlet TickClothing simulates instead of calling ForceClothNextUpdateTeleportAndReset!
				SkelCloth->VisibilityBasedAnimTickOption = EVisibilityBasedAnimTickOption::AlwaysTickPoseAndRefreshBones;
			}
			else
			{
				// UChaosClothComponent waits synchronously inside TickComponent when WaitForParallelClothTask=1
				ScopedClothSync.OverrideInt(TEXT("p.ClothPhysics.WaitForParallelClothTask"), 1);
			}
		}

		// Reset simulated cloth state & restore component settings AFTER PostFit/PostSkirtZCm measurement
		// (and BEFORE ScopedClothSync destructs so the reset flush uses the safe WaitForParallelClothTask mode).
		ON_SCOPE_EXIT
		{
			if (ClothWorld)
			{
				if (SafeSteps > 0)
				{
					constexpr float ResetFlushDt = 1.0f / 240.0f;
					if (SkelCloth)
					{
						SkelCloth->ForceClothNextUpdateTeleportAndReset();
						if (SkelCloth->GetClothingSimulationInteractor() != nullptr)
						{
							SkelCloth->TickClothing(ResetFlushDt, SkelCloth->ClothTickFunction);
							SkelCloth->WaitForExistingParallelClothSimulation_GameThread();
						}
						SkelCloth->ForceClothNextUpdateTeleportAndReset();
						SkelCloth->MarkRenderDynamicDataDirty();
					}
					else
					{
						if (UFunction* ResetFn = ClothComponent->GetClass()->FindFunctionByName(TEXT("ForceNextUpdateTeleportAndReset")))
						{
							ClothComponent->ProcessEvent(ResetFn, nullptr);
							ClothComponent->TickComponent(ResetFlushDt, LEVELTICK_All, nullptr);
							ClothComponent->ProcessEvent(ResetFn, nullptr);
						}
						ClothComponent->MarkRenderDynamicDataDirty();
					}
					ClothWorld->SendAllEndOfFrameUpdates();
					FlushRenderingCommands();
				}
				if (SkelCloth)
				{
					SkelCloth->bWaitForParallelClothTask = bPrevWaitForParallelClothTask;
					SkelCloth->SetUpdateClothInEditor(bPrevUpdateClothInEditor);
					SkelCloth->VisibilityBasedAnimTickOption = PrevVisTickOption;
				}
			}
		};

		if (SafeSteps > 0 && !ClothWorld)
		{
			Report.bPassed = false;
			Report.FailureCode = TEXT("INVALID_INPUT");
			Report.SummaryLog = TEXT("[AgentDataOptics — ClothSettle] Failed: ClothComponent has no World for requested simulation substeps.");
			return Report;
		}

		bool bMissingSkelClothInteractor = false;
		if (ClothWorld)
		{
			if (SkelCloth && SafeSteps > 0 && SkelCloth->GetClothingSimulationInteractor() == nullptr)
			{
				// Never silently report SafeSteps simulated when no active ClothingSimulationInteractor exists!
				bMissingSkelClothInteractor = true;
				Report.SimulatedSubsteps = 0;
			}
			else
			{
				int32 ExecutedSubsteps = 0;
				for (int32 s = 0; s < SafeSteps; ++s)
				{
					if (SkelCloth)
					{
						// Only tick clothing when an active ClothingSimulationInteractor exists; never call
						// TickComponent() on a USkeletalMeshComponent here, which would advance & leak animation pose!
						if (SkelCloth->GetClothingSimulationInteractor() == nullptr)
						{
							bMissingSkelClothInteractor = true;
							break;
						}
						SkelCloth->TickClothing(SafeDt, SkelCloth->ClothTickFunction);
						SkelCloth->WaitForExistingParallelClothSimulation_GameThread();
						SkelCloth->MarkRenderDynamicDataDirty();
					}
					else
					{
						ClothComponent->TickComponent(SafeDt, LEVELTICK_All, nullptr);
						ClothComponent->MarkRenderDynamicDataDirty();
					}
					++ExecutedSubsteps;
					ClothWorld->SendAllEndOfFrameUpdates();
				}
				// Ensure any async ChaosClothComponent simulation task completes before readback
				if (!SkelCloth && ExecutedSubsteps > 0)
				{
					ClothComponent->TickComponent(0.0f, LEVELTICK_All, nullptr);
					ClothWorld->SendAllEndOfFrameUpdates();
				}
				FlushRenderingCommands();
				Report.SimulatedSubsteps = ExecutedSubsteps;
			}
		}

		const FGarmentFitReport PostFit = RunGarmentFitDataOptics(BodyComponent, ClothComponent);
		Report.PostSimSupportClearanceP50Mm = ExtractMeanSupportP50(PostFit);
		Report.SupportZoneClearanceDeltaMm = Report.PostSimSupportClearanceP50Mm - Report.PreSimSupportClearanceP50Mm;

		float PostSkirtZCm = PreSkirtZCm;
		if (bHasPreSkirt)
		{
			FCaptureSession PostSkirtSession(ClothComponent->GetWorld(), 128);
			PostSkirtSession.PrepareFrameForComponents({ ClothComponent });
			if (const FActualGpuMeshReadbackData* PostG = PostSkirtSession.GetOrReadGeometry(ClothComponent))
			{
				double SumZ = 0.0;
				int32 Cnt = 0;
				for (const int32 VIdx : SkirtVertIndices)
				{
					if (!PostG->WorldPositions.IsValidIndex(VIdx)) continue;
					if (PostG->ValidSectionVertexMask.IsValidIndex(VIdx) && !PostG->ValidSectionVertexMask[VIdx]) continue;
					const FVector& P = PostG->WorldPositions[VIdx];
					if (P.ContainsNaN()) continue;
					SumZ += P.Z;
					++Cnt;
				}
				if (Cnt > 0)
				{
					PostSkirtZCm = static_cast<float>(SumZ / static_cast<double>(Cnt));
					// Positive sag = skirt vertices moved downward (-Z) under gravity
					Report.FreeDrapeSagDeltaMm = (PreSkirtZCm - PostSkirtZCm) * 10.0f;
				}
			}
		}

		Report.bDetectedColliderInflationHover = (Report.SupportZoneClearanceDeltaMm > MaxAllowedInflationHoverDeltaMm);
		Report.bDetectedFrozenRigidCloth = bMissingSkelClothInteractor ||
			(Report.SimulatedSubsteps > 0 && bHasPreSkirt && Report.FreeDrapeSagDeltaMm < MinExpectedFreeDrapeSagMm);

		if (Report.bDetectedColliderInflationHover)
		{
			Report.bPassed = false;
			Report.FailureCode = TEXT("COLLIDER_CAPSULE_INFLATION_HOVER");
		}
		else if (Report.bDetectedFrozenRigidCloth)
		{
			Report.bPassed = false;
			Report.FailureCode = TEXT("FROZEN_RIGID_CLOTH_SIM");
		}
		else
		{
			Report.bPassed = PostFit.bPassed;
			Report.FailureCode = PostFit.FailureCode;
		}

		Report.SummaryLog = FString::Printf(
			TEXT("[AgentDataOptics — ClothSettle] %s (%d substeps%s) | Verdict=%s (%s) | SupportP50: %.1fmm -> %.1fmm (Delta=%+.1fmm) | SkirtSag=%.2fmm"),
			*Report.ClothComponentName,
			Report.SimulatedSubsteps,
			bMissingSkelClothInteractor ? TEXT(", no ClothingSimulationInteractor") : TEXT(""),
			Report.bPassed ? TEXT("PASS") : TEXT("FAIL"),
			*Report.FailureCode,
			Report.PreSimSupportClearanceP50Mm,
			Report.PostSimSupportClearanceP50Mm,
			Report.SupportZoneClearanceDeltaMm,
			Report.FreeDrapeSagDeltaMm);

		return Report;
	}
}
