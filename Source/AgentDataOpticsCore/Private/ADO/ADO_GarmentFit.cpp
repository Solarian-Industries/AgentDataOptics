// Copyright 2026 Solarian Industries LLC. All Rights Reserved.

#include "ADO/ADO_GarmentFit.h"
#include "ADO/ADO_OpticsShared.h"
#include "ADO/ADO_PngStrip.h"
#include "ADO/ADO_RhiGuards.h"

#include "Components/PrimitiveComponent.h"
#include "Components/SkeletalMeshComponent.h"
#include "ContentStreaming.h"
#include "Dom/JsonObject.h"
#include "Engine/SkeletalMesh.h"
#include "Engine/SkinnedAsset.h"
#include "Engine/World.h"
#include "HAL/FileManager.h"
#include "HAL/IConsoleManager.h"
#include "Misc/Paths.h"
#include "Misc/ScopeExit.h"
#include "Rendering/SkeletalMeshRenderData.h"
#include "RenderingThread.h"
#include "Serialization/JsonSerializer.h"
#include "Serialization/JsonWriter.h"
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
			double AngleA = 1.0;
			double AngleB = 1.0;
			double AngleC = 1.0;
			uint8 OpenEdgeMask = 0; // bit 0=AB, bit 1=AC, bit 2=BC
			uint8 OpenVertMask = 0; // bit 0=A, bit 1=B, bit 2=C
		};

		// 27-neighbor spatial vertex welder (0.5 mm tolerance): prevents UV-seam vertices straddling a grid plane
		// from failing to weld and fabricating spurious open boundary edges.
		static void WeldMeshPositions27Neighbor(
			const FActualGpuMeshReadbackData& Mesh,
			const FVector& WeldOrigin,
			double WeldTolCm,
			TArray<int32>& OutOrigToWelded,
			TArray<FVector>& OutWeldedPositions)
		{
			OutOrigToWelded.Init(INDEX_NONE, Mesh.WorldPositions.Num());
			OutWeldedPositions.Reset();
			const double SafeCell = FMath::Max(WeldTolCm, 1.0e-3);
			const double TolSq = SafeCell * SafeCell;
			TMap<FInt64Vector, TArray<int32, TInlineAllocator<4>>> Grid;

			for (int32 v = 0; v < Mesh.WorldPositions.Num(); ++v)
			{
				if (Mesh.ValidSectionVertexMask.IsValidIndex(v) && !Mesh.ValidSectionVertexMask[v]) continue;
				const FVector& P = Mesh.WorldPositions[v];
				if (P.ContainsNaN()) continue;
				const FInt64Vector Cell(
					FMath::FloorToInt64((P.X - WeldOrigin.X) / SafeCell),
					FMath::FloorToInt64((P.Y - WeldOrigin.Y) / SafeCell),
					FMath::FloorToInt64((P.Z - WeldOrigin.Z) / SafeCell));

				int32 FoundId = INDEX_NONE;
				double BestD2 = TolSq;
				for (int64 dz = -1; dz <= 1; ++dz)
				{
					for (int64 dy = -1; dy <= 1; ++dy)
					{
						for (int64 dx = -1; dx <= 1; ++dx)
						{
							if (const auto* Bucket = Grid.Find(FInt64Vector(Cell.X + dx, Cell.Y + dy, Cell.Z + dz)))
							{
								for (int32 CandId : *Bucket)
								{
									const double D2 = FVector::DistSquared(P, OutWeldedPositions[CandId]);
									if (D2 <= BestD2)
									{
										BestD2 = D2;
										FoundId = CandId;
									}
								}
							}
						}
					}
				}
				if (FoundId == INDEX_NONE)
				{
					FoundId = OutWeldedPositions.Add(P);
					Grid.FindOrAdd(Cell).Add(FoundId);
				}
				OutOrigToWelded[v] = FoundId;
			}
		}

		// Returns closest point on triangle (A, B, C) and Voronoi feature code:
		// 0=VertA, 1=VertB, 2=VertC, 3=EdgeAB, 4=EdgeAC, 5=EdgeBC, 6=Interior.
		FVector ClosestPointOnTriangle(const FVector& P, const FVector& A, const FVector& B, const FVector& C, int32& OutFeature)
		{
			const FVector AB = B - A;
			const FVector AC = C - A;
			const FVector AP = P - A;
			const double d1 = FVector::DotProduct(AB, AP);
			const double d2 = FVector::DotProduct(AC, AP);
			if (d1 <= 0.0 && d2 <= 0.0) { OutFeature = 0; return A; }

			const FVector BP = P - B;
			const double d3 = FVector::DotProduct(AB, BP);
			const double d4 = FVector::DotProduct(AC, BP);
			if (d3 >= 0.0 && d4 <= d3) { OutFeature = 1; return B; }

			const double vc = d1 * d4 - d3 * d2;
			if (vc <= 0.0 && d1 >= 0.0 && d3 <= 0.0)
			{
				OutFeature = 3;
				const double v = d1 / FMath::Max(d1 - d3, 1.0e-12);
				return A + AB * v;
			}

			const FVector CP = P - C;
			const double d5 = FVector::DotProduct(AB, CP);
			const double d6 = FVector::DotProduct(AC, CP);
			if (d6 >= 0.0 && d5 <= d6) { OutFeature = 2; return C; }

			const double vb = d5 * d2 - d1 * d6;
			if (vb <= 0.0 && d2 >= 0.0 && d6 <= 0.0)
			{
				OutFeature = 4;
				const double w = d2 / FMath::Max(d2 - d6, 1.0e-12);
				return A + AC * w;
			}

			const double va = d3 * d6 - d5 * d4;
			if (va <= 0.0 && (d4 - d3) >= 0.0 && (d5 - d6) >= 0.0)
			{
				OutFeature = 5;
				const double w = (d4 - d3) / FMath::Max((d4 - d3) + (d5 - d6), 1.0e-12);
				return B + (C - B) * w;
			}

			OutFeature = 6;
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

			void AddMesh(const FActualGpuMeshReadbackData& BodyGeom, const TBitArray<>* OptionalExcludedVertMask = nullptr)
			{
				if (BodyGeom.WorldPositions.Num() == 0 || BodyGeom.Indices.Num() < 3) return;
				auto IsVertAllowed = [&](int32 VIdx) -> bool
				{
					if (!BodyGeom.WorldPositions.IsValidIndex(VIdx)) return false;
					if (BodyGeom.ValidSectionVertexMask.IsValidIndex(VIdx) && !BodyGeom.ValidSectionVertexMask[VIdx]) return false;
					if (OptionalExcludedVertMask && OptionalExcludedVertMask->IsValidIndex(VIdx) && (*OptionalExcludedVertMask)[VIdx]) return false;
					return !BodyGeom.WorldPositions[VIdx].ContainsNaN();
				};
				if (!bHasOrigin)
				{
					for (int32 i = 0; i < BodyGeom.WorldPositions.Num(); ++i)
					{
						if (IsVertAllowed(i))
						{
							Origin = BodyGeom.WorldPositions[i];
							bHasOrigin = true;
							break;
						}
					}
				}
				if (!bHasOrigin) return;

				// Identify open boundary edges on this support mesh so garments overhanging open modular cuts
				// (e.g., headless MetaHuman collarbone rim) do not flip into false negative poke-through.
				TArray<int32> OrigToWelded;
				TArray<FVector> WeldedPts;
				WeldMeshPositions27Neighbor(BodyGeom, Origin, 0.05, OrigToWelded, WeldedPts);

				auto MakeEdgeKey = [](int32 A, int32 B) -> uint64
				{
					const uint32 Lo = static_cast<uint32>(FMath::Min(A, B));
					const uint32 Hi = static_cast<uint32>(FMath::Max(A, B));
					return (static_cast<uint64>(Lo) << 32) | Hi;
				};
				TMap<uint64, int32> EdgeIncidence;
				EdgeIncidence.Reserve(BodyGeom.Indices.Num());
				for (int32 t = 0; t + 2 < BodyGeom.Indices.Num(); t += 3)
				{
					const int32 I0 = static_cast<int32>(BodyGeom.Indices[t]);
					const int32 I1 = static_cast<int32>(BodyGeom.Indices[t + 1]);
					const int32 I2 = static_cast<int32>(BodyGeom.Indices[t + 2]);
					if (!IsVertAllowed(I0) || !IsVertAllowed(I1) || !IsVertAllowed(I2)) continue;
					if (!OrigToWelded.IsValidIndex(I0) || !OrigToWelded.IsValidIndex(I1) || !OrigToWelded.IsValidIndex(I2)) continue;
					const int32 W0 = OrigToWelded[I0], W1 = OrigToWelded[I1], W2 = OrigToWelded[I2];
					if (W0 == INDEX_NONE || W1 == INDEX_NONE || W2 == INDEX_NONE || W0 == W1 || W1 == W2 || W2 == W0) continue;
					++EdgeIncidence.FindOrAdd(MakeEdgeKey(W0, W1));
					++EdgeIncidence.FindOrAdd(MakeEdgeKey(W1, W2));
					++EdgeIncidence.FindOrAdd(MakeEdgeKey(W2, W0));
				}
				TSet<int32> OpenWeldedVerts;
				for (const auto& EKV : EdgeIncidence)
				{
					if (EKV.Value == 1)
					{
						OpenWeldedVerts.Add(static_cast<int32>(EKV.Key >> 32));
						OpenWeldedVerts.Add(static_cast<int32>(EKV.Key & 0xFFFFFFFFu));
					}
				}

				Tris.Reserve(Tris.Num() + BodyGeom.Indices.Num() / 3);

				for (int32 t = 0; t + 2 < BodyGeom.Indices.Num(); t += 3)
				{
					const int32 I0 = static_cast<int32>(BodyGeom.Indices[t]);
					const int32 I1 = static_cast<int32>(BodyGeom.Indices[t + 1]);
					const int32 I2 = static_cast<int32>(BodyGeom.Indices[t + 2]);
					if (!IsVertAllowed(I0) || !IsVertAllowed(I1) || !IsVertAllowed(I2)) continue;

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

					// Precompute exact interior angles for Baerentzen-Aanaes angle-weighted vertex pseudonormals
					const FVector Eab = (Tri.B - Tri.A).GetSafeNormal();
					const FVector Eac = (Tri.C - Tri.A).GetSafeNormal();
					const FVector Eba = -Eab;
					const FVector Ebc = (Tri.C - Tri.B).GetSafeNormal();
					const FVector Eca = -Eac;
					const FVector Ecb = -Ebc;
					Tri.AngleA = FMath::Acos(FMath::Clamp(FVector::DotProduct(Eab, Eac), -1.0, 1.0));
					Tri.AngleB = FMath::Acos(FMath::Clamp(FVector::DotProduct(Eba, Ebc), -1.0, 1.0));
					Tri.AngleC = FMath::Acos(FMath::Clamp(FVector::DotProduct(Eca, Ecb), -1.0, 1.0));

					const int32 W0 = OrigToWelded[I0], W1 = OrigToWelded[I1], W2 = OrigToWelded[I2];
					if (W0 != INDEX_NONE && W1 != INDEX_NONE && W2 != INDEX_NONE)
					{
						if (EdgeIncidence.FindRef(MakeEdgeKey(W0, W1)) == 1) Tri.OpenEdgeMask |= 1u;
						if (EdgeIncidence.FindRef(MakeEdgeKey(W0, W2)) == 1) Tri.OpenEdgeMask |= 2u;
						if (EdgeIncidence.FindRef(MakeEdgeKey(W1, W2)) == 1) Tri.OpenEdgeMask |= 4u;
						if (OpenWeldedVerts.Contains(W0)) Tri.OpenVertMask |= 1u;
						if (OpenWeldedVerts.Contains(W1)) Tri.OpenVertMask |= 2u;
						if (OpenWeldedVerts.Contains(W2)) Tri.OpenVertMask |= 4u;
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

			void Build(const FActualGpuMeshReadbackData& BodyGeom, double InCellSizeCm = 5.0, const TBitArray<>* OptionalExcludedVertMask = nullptr)
			{
				Reset(InCellSizeCm);
				AddMesh(BodyGeom, OptionalExcludedVertMask);
			}

			FInt64Vector ToCell(const FVector& P) const
			{
				return FInt64Vector(
					FMath::FloorToInt64((P.X - Origin.X) / CellSizeCm),
					FMath::FloorToInt64((P.Y - Origin.Y) / CellSizeCm),
					FMath::FloorToInt64((P.Z - Origin.Z) / CellSizeCm));
			}

			bool QuerySignedClearanceMm(
				const FVector& P,
				float& OutSignedClearanceMm,
				int32 MaxCellRadius = 4,
				bool* OutAllOnOpenBoundary = nullptr,
				FVector* OutClosestPoint = nullptr) const
			{
				if (Tris.Num() == 0 || P.ContainsNaN()) return false;

				struct FTieCandidate
				{
					int32 TriIdx;
					double DistSq;
					int32 Feature;
				};

				// Dynamic tie tolerance scales with float32 GPU readback ULP at large world coordinates
				// (~0.1 mm at contact, ~0.2 mm at 2 cm) so shared edges & concave folds always tie cleanly.
				auto ComputeTieEpsSq = [](double RefDistSq) -> double
				{
					return FMath::Max(1.0e-4, RefDistSq * 2.0e-3 + 1.0e-4);
				};

				const FInt64Vector BaseC = ToCell(P);
				double BestDistSq = 1.0e18;
				int32 BestTriIdx = INDEX_NONE;
				FVector BestClosest = P;
				TArray<FTieCandidate, TInlineAllocator<12>> TiedCands;

				auto ConsiderTri = [&](int32 TIdx)
				{
					const FBodyTri& Tri = Tris[TIdx];
					const double CurTieEpsSq = (BestTriIdx != INDEX_NONE) ? ComputeTieEpsSq(BestDistSq) : 1.0e-3;
					const double BoxDistSq = Tri.Bounds.ComputeSquaredDistanceToPoint(P);
					if (BoxDistSq > BestDistSq + CurTieEpsSq) return;
					int32 Feature = 6;
					const FVector Cl = ClosestPointOnTriangle(P, Tri.A, Tri.B, Tri.C, Feature);
					const double D2 = FVector::DistSquared(P, Cl);
					const double NewTieEpsSq = (BestTriIdx != INDEX_NONE) ? ComputeTieEpsSq(FMath::Min(BestDistSq, D2)) : 1.0e-3;
					if (D2 > BestDistSq + NewTieEpsSq) return;

					if (D2 < BestDistSq)
					{
						BestDistSq = D2;
						BestTriIdx = TIdx;
						BestClosest = Cl;
						const double PruneEps = ComputeTieEpsSq(BestDistSq);
						for (int32 ci = TiedCands.Num() - 1; ci >= 0; --ci)
						{
							if (TiedCands[ci].DistSq > BestDistSq + PruneEps)
							{
								TiedCands.RemoveAtSwap(ci, EAllowShrinking::No);
							}
						}
					}
					for (FTieCandidate& Existing : TiedCands)
					{
						if (Existing.TriIdx == TIdx)
						{
							if (D2 < Existing.DistSq)
							{
								Existing.DistSq = D2;
								Existing.Feature = Feature;
							}
							return;
						}
					}
					TiedCands.Add({ TIdx, D2, Feature });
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
					const double ShellLowerBound = FMath::Max(0.0, static_cast<double>(Radius) * CellSizeCm);
					if (BestTriIdx != INDEX_NONE && (BestDistSq + ComputeTieEpsSq(BestDistSq)) <= ShellLowerBound * ShellLowerBound)
					{
						break;
					}
				}

				const double MaxBound = FMath::Max(0.0, static_cast<double>(MaxCellRadius) * CellSizeCm);
				if (BestTriIdx == INDEX_NONE || (BestDistSq + ComputeTieEpsSq(BestDistSq)) > MaxBound * MaxBound)
				{
					for (int32 t = 0; t < Tris.Num(); ++t)
					{
						ConsiderTri(t);
					}
				}

				if (BestTriIdx == INDEX_NONE) return false;

				const double FinalTieEpsSq = ComputeTieEpsSq(BestDistSq);
				const FVector& BestFaceN = Tris[BestTriIdx].FaceNormal;
				FVector SignNormal = FVector::ZeroVector;
				bool bAllOnOpenBoundary = true;
				int32 UsedSameSurfaceCands = 0;

				for (const FTieCandidate& Cand : TiedCands)
				{
					if (Cand.DistSq > BestDistSq + FinalTieEpsSq) continue;
					const FBodyTri& CTri = Tris[Cand.TriIdx];
					// Reject opposing concave walls (e.g. left vs right breast across cleavage or arm vs torso across armpit)
					// so opposite faces never cancel or invert the sign normal in narrow valleys!
					if (Cand.TriIdx != BestTriIdx && FVector::DotProduct(CTri.FaceNormal, BestFaceN) < -0.15)
					{
						continue;
					}
					double FeatureWeight = UE_DOUBLE_PI;
					bool bCandOpenBoundary = false;
					switch (Cand.Feature)
					{
					case 0: FeatureWeight = CTri.AngleA; bCandOpenBoundary = ((CTri.OpenVertMask & 1u) != 0); break;
					case 1: FeatureWeight = CTri.AngleB; bCandOpenBoundary = ((CTri.OpenVertMask & 2u) != 0); break;
					case 2: FeatureWeight = CTri.AngleC; bCandOpenBoundary = ((CTri.OpenVertMask & 4u) != 0); break;
					case 3: FeatureWeight = UE_DOUBLE_PI; bCandOpenBoundary = ((CTri.OpenEdgeMask & 1u) != 0); break;
					case 4: FeatureWeight = UE_DOUBLE_PI; bCandOpenBoundary = ((CTri.OpenEdgeMask & 2u) != 0); break;
					case 5: FeatureWeight = UE_DOUBLE_PI; bCandOpenBoundary = ((CTri.OpenEdgeMask & 4u) != 0); break;
					default: FeatureWeight = UE_DOUBLE_TWO_PI; bCandOpenBoundary = false; break;
					}
					SignNormal += CTri.FaceNormal * FeatureWeight;
					if (!bCandOpenBoundary) bAllOnOpenBoundary = false;
					++UsedSameSurfaceCands;
				}
				if (!SignNormal.Normalize())
				{
					SignNormal = BestFaceN;
				}
				const FVector Delta = P - BestClosest;
				const double UnsignedCm = FMath::Sqrt(BestDistSq);
				double Sign = 1.0;
				if (UnsignedCm > 1.0e-5)
				{
					const double DotNorm = FVector::DotProduct(Delta / UnsignedCm, SignNormal);
					// Over an open mesh cut (e.g. headless MetaHuman collarbone seam), vertices floating tangentially
					// past the open rim can have slightly negative dot product despite sitting cleanly outside the body.
					const double NegThreshold = (bAllOnOpenBoundary && UsedSameSurfaceCands > 0) ? -0.35 : 0.0;
					Sign = (DotNorm >= NegThreshold) ? 1.0 : -1.0;
				}
				OutSignedClearanceMm = static_cast<float>(Sign * UnsignedCm * 10.0);
				if (OutAllOnOpenBoundary)
				{
					*OutAllOnOpenBoundary = (bAllOnOpenBoundary && UsedSameSurfaceCands > 0);
				}
				if (OutClosestPoint)
				{
					*OutClosestPoint = BestClosest;
				}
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
			const TArray<const FActualGpuMeshReadbackData*>& ExtraSupportGeoms,
			const FActualGpuMeshReadbackData& GarmentGeom,
			const TArray<float>& GarmentClearanceMm,
			const TArray<bool>& GarmentIsSupport,
			const TArray<float>& GarmentUpperLimitMm,
			float PokeThroughFloorMm,
			const FBox& BodyBounds,
			const FVector& TorsoCenter,
			double TorsoHalfWidth,
			const FVector& LateralAxis,
			const FVector& ForwardAxis,
			const FVector& UpAxis,
			const double RingUpOffsets[3],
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
			const double BodyUpSpan =
				FMath::Abs(UpAxis.X) * BodySize.X +
				FMath::Abs(UpAxis.Y) * BodySize.Y +
				FMath::Abs(UpAxis.Z) * BodySize.Z;
			const double BodyHeight = FMath::Max(BodyUpSpan, 40.0);
			const double BodyHalfWidth = FMath::Max(TorsoHalfWidth * 1.35, 18.0);

			// Use P98 garment radial extent so a single outlier spike cannot crush Panel 4 into a tiny dot
			TArray<double> GarmentRadials;
			GarmentRadials.Reserve(GarmentGeom.WorldPositions.Num());
			double UnionHeight = BodyHeight;
			for (int32 gv = 0; gv < GarmentGeom.WorldPositions.Num(); ++gv)
			{
				if (GarmentGeom.ValidSectionVertexMask.IsValidIndex(gv) && !GarmentGeom.ValidSectionVertexMask[gv]) continue;
				const FVector& GP = GarmentGeom.WorldPositions[gv];
				if (GP.ContainsNaN()) continue;
				const FVector Rel = GP - TorsoCenter;
				const double LatAbs = FMath::Abs(FVector::DotProduct(Rel, LateralAxis));
				const double FwdAbs = FMath::Abs(FVector::DotProduct(Rel, ForwardAxis));
				GarmentRadials.Add(FMath::Max(LatAbs, FwdAbs));
				UnionHeight = FMath::Max(UnionHeight, FMath::Abs(FVector::DotProduct(GP - BodyCenter, UpAxis)) * 2.0);
			}
			double P98GarmentHalfWidth = BodyHalfWidth;
			if (GarmentRadials.Num() > 0)
			{
				GarmentRadials.Sort();
				const int32 P98Idx = FMath::Clamp(static_cast<int32>(GarmentRadials.Num() * 98 / 100), 0, GarmentRadials.Num() - 1);
				P98GarmentHalfWidth = FMath::Max(BodyHalfWidth, GarmentRadials[P98Idx] * 1.08);
			}
			const double FitHalfWidth = FMath::Clamp(P98GarmentHalfWidth, BodyHalfWidth, BodyHalfWidth * 2.5);
			const double FitHeight = FMath::Clamp(UnionHeight, BodyHeight, BodyHeight * 1.5);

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

			// Slice Panel 2 cleanly through the mid-clavicle / breast mound (not elbow in T-pose!)
			const double ShoulderOffsetLat = FMath::Clamp(TorsoHalfWidth * 0.62, 6.0, 22.0);
			const FVector SagittalCenter = TorsoCenter + UpAxis * FVector::DotProduct(BodyCenter - TorsoCenter, UpAxis);
			const FVector UpperTorsoFocus = TorsoCenter;

			const FSliceSpec Slices[4] = {
				{
					TEXT("1: MID-SAGITTAL Y-Z (COLLAR/CHEST/BACK)"),
					SagittalCenter,
					LateralAxis,
					ForwardAxis,
					UpAxis,
					FMath::Max(FitHeight * 0.65, FitHalfWidth * 2.3),
					FitHeight * 1.08,
					SagittalCenter
				},
				{
					TEXT("2: LATERAL SHOULDER Y-Z (DRAPE/TENTING)"),
					SagittalCenter + LateralAxis * ShoulderOffsetLat,
					LateralAxis,
					ForwardAxis,
					UpAxis,
					FMath::Max(FitHeight * 0.65, FitHalfWidth * 2.3),
					FitHeight * 1.08,
					SagittalCenter + LateralAxis * ShoulderOffsetLat
				},
				{
					TEXT("3: CORONAL X-Z (SHOULDERS/WAIST/SKIRT)"),
					SagittalCenter,
					ForwardAxis,
					LateralAxis,
					UpAxis,
					FMath::Max(FitHeight * 0.78, FitHalfWidth * 2.3),
					FitHeight * 1.08,
					SagittalCenter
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
						const float C0 = GarmentClearanceMm[I0];
						const float C1 = GarmentClearanceMm[I1];
						const float C2 = GarmentClearanceMm[I2];
						const float MinC = FMath::Min3(C0, C1, C2);
						const float MaxC = FMath::Max3(C0, C1, C2);
						const bool bSup = GarmentIsSupport.IsValidIndex(I0) && GarmentIsSupport.IsValidIndex(I1) && GarmentIsSupport.IsValidIndex(I2) &&
							(GarmentIsSupport[I0] || GarmentIsSupport[I1] || GarmentIsSupport[I2]);
						const float UpperLim = (GarmentUpperLimitMm.IsValidIndex(I0) && GarmentUpperLimitMm.IsValidIndex(I1) && GarmentUpperLimitMm.IsValidIndex(I2))
							? FMath::Max3(GarmentUpperLimitMm[I0], GarmentUpperLimitMm[I1], GarmentUpperLimitMm[I2])
							: 18.0f;
						// Preserve local poke-through (never average a poking vertex away into green!) and match exact report thresholds.
						const float RepClear = (MinC < PokeThroughFloorMm)
							? MinC
							: ((bSup && MaxC > UpperLim) ? MaxC : ((C0 + C1 + C2) / 3.0f));
						Col = ColorFromSignedClearanceMm(RepClear, bSup, UpperLim, PokeThroughFloorMm);
					}
					DrawClippedLineInPanel(ClipX0, ClipY0, ClipX1, ClipY1, x0, y0, x1, y1, Col, bIsGarment ? 3 : 2);
				}
			};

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
					for (const FActualGpuMeshReadbackData* ExtraG : ExtraSupportGeoms)
					{
						if (ExtraG) DrawMeshSlice(p, *ExtraG, Slices[p], false, Slices[p].PlaneOrigin, FColor(195, 184, 166, 255));
					}
					DrawMeshSlice(p, GarmentGeom, Slices[p], true, Slices[p].PlaneOrigin, FColor(44, 196, 112, 255));
				}
				else
				{
					// Panel 4 draws 3 anatomical horizontal rings (Collar, Bust, Waist) derived from skeleton or full body bounds
					const FColor BodyRingColors[3] = {
						FColor(235, 220, 195, 255),
						FColor(185, 175, 158, 255),
						FColor(135, 128, 116, 255)
					};
					for (int32 r = 0; r < 3; ++r)
					{
						const FVector RingOrigin = TorsoCenter + UpAxis * RingUpOffsets[r];
						DrawMeshSlice(p, BodyGeom, Slices[p], false, RingOrigin, BodyRingColors[r]);
						for (const FActualGpuMeshReadbackData* ExtraG : ExtraSupportGeoms)
						{
							if (ExtraG) DrawMeshSlice(p, *ExtraG, Slices[p], false, RingOrigin, BodyRingColors[r]);
						}
						DrawMeshSlice(p, GarmentGeom, Slices[p], true, RingOrigin, FColor(44, 196, 112, 255));
					}
				}
			}

			DrawBitmapText(Canvas, TotalW, TotalH, TEXT("LEGEND: CREAM=BODY | RED=POKE | GREEN=CONTACT | YELLOW=EASE | CYAN=DRAPE>30MM | MAGENTA=HOVER FAIL"), Pad + 6, HeaderH + PanelH + 2, FColor(220, 226, 238, 255), 1);
			const int32 MaxFooterChars = FMath::Max(80, (TotalW - Pad * 2 - 12) / 6);
			DrawBitmapText(Canvas, TotalW, TotalH, FooterText.Left(MaxFooterChars), Pad + 6, HeaderH + PanelH + 14, FColor(175, 212, 245, 255), 1);
			return SaveColorBufferToPng(FPaths::ConvertRelativePathToFull(OutputPngPath), TotalW, TotalH, Canvas);
		}
	}

	namespace GarmentFitInternal
	{
		static FGarmentFitReport RunGarmentFitWithSession(
			FCaptureSession& Session,
			UPrimitiveComponent* BodyComponent,
			UPrimitiveComponent* GarmentComponent,
			const FString& OptionalCutawayStripPngPath,
			float CollarMaxP90Mm,
			float ShoulderMaxP90Mm,
			float UpperBackMaxP90Mm,
			float UpperChestMaxP90Mm,
			float PokeThroughFloorMm,
			const FString& GarmentStyle,
			const TArray<UPrimitiveComponent*>& OptionalAdditionalSupportComponents,
			bool bPrepareSession)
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
			bool bLooseUpperDrape = false;

			if (StyleLower == TEXT("fitted"))
			{
				EffCollarMax = 12.0f; EffShoulderMax = 14.0f; EffUpperBackMax = 18.0f; EffUpperChestMax = 18.0f;
				EffSleevesMax = 25.0f; EffWaistHipsMax = 35.0f; EffSkirtLampshadeMax = 140.0f;
			}
			else if (StyleLower == TEXT("tunic"))
			{
				EffCollarMax = 12.0f; EffShoulderMax = 14.0f; EffUpperBackMax = 20.0f; EffUpperChestMax = 24.0f;
				EffSleevesMax = 45.0f; EffWaistHipsMax = 70.0f; EffSkirtLampshadeMax = 220.0f;
				UnderbustMinDrapeP50Mm = 12.0f;
				bLooseUpperDrape = true;
			}
			else if (StyleLower == TEXT("robe"))
			{
				EffCollarMax = 15.0f; EffShoulderMax = 16.0f; EffUpperBackMax = 28.0f; EffUpperChestMax = 32.0f;
				EffSleevesMax = 80.0f; EffWaistHipsMax = 120.0f; EffSkirtLampshadeMax = 300.0f;
				UnderbustMinDrapeP50Mm = 15.0f;
				bLooseUpperDrape = true;
			}
			else if (StyleLower == TEXT("cape"))
			{
				EffCollarMax = 15.0f; EffShoulderMax = 18.0f; EffUpperBackMax = 30.0f; EffUpperChestMax = 300.0f;
				bUpperChestIsSupport = false; EffSkirtLampshadeMax = 400.0f;
				bLooseUpperDrape = true;
			}

			if (!IsValid(BodyComponent) || !IsValid(GarmentComponent))
			{
				Report.FailureCode = TEXT("INVALID_INPUT");
				Report.SummaryLog = TEXT("[AgentDataOptics — GarmentFit] Failed: BodyComponent or GarmentComponent is null or invalid.");
				return Report;
			}

			Report.BodyComponentName = BodyComponent->GetName();
			Report.GarmentComponentName = GarmentComponent->GetName();
			Report.bUsedHardwareRhi = Session.HasHardwareRhi();

			TWeakObjectPtr<UPrimitiveComponent> WeakBody(BodyComponent);
			TWeakObjectPtr<UPrimitiveComponent> WeakGarment(GarmentComponent);
			TArray<UPrimitiveComponent*> Comps = { BodyComponent };
			TArray<TWeakObjectPtr<UPrimitiveComponent>> WeakExtraSupports;
			TArray<TUniquePtr<FGCObjectScopeGuard>> ExtraGuards;
			for (UPrimitiveComponent* Extra : OptionalAdditionalSupportComponents)
			{
				if (IsValid(Extra) && Extra != BodyComponent && Extra != GarmentComponent)
				{
					Comps.AddUnique(Extra);
					if (!WeakExtraSupports.Contains(Extra))
					{
						WeakExtraSupports.Add(Extra);
						ExtraGuards.Add(MakeUnique<FGCObjectScopeGuard>(Extra));
					}
				}
			}
			// Auto-discover companion Face/Head mesh on modular headless MetaHuman actors so truncated neck-seam
			// cuts never cause boy-who-cried-wolf CollarP90 hover or hollow-neck chord pokes.
			TWeakObjectPtr<USkinnedMeshComponent> AutoCompanionFaceComp;
			if (USkinnedMeshComponent* CompanionFace = FindCompanionFaceSkinnedComponent(BodyComponent);
				IsValid(CompanionFace) && CompanionFace != BodyComponent && CompanionFace != GarmentComponent &&
				!WeakExtraSupports.Contains(CompanionFace))
			{
				Comps.AddUnique(CompanionFace);
				WeakExtraSupports.Add(CompanionFace);
				ExtraGuards.Add(MakeUnique<FGCObjectScopeGuard>(CompanionFace));
				AutoCompanionFaceComp = CompanionFace;
				Report.bAutoIncludedCompanionFace = true;
			}
			Comps.AddUnique(GarmentComponent);
			if (bPrepareSession)
			{
				Session.PrepareFrameForComponents(Comps);
			}
			if (!WeakBody.IsValid() || !WeakGarment.IsValid())
			{
				Report.FailureCode = TEXT("GARMENT_NO_EVALUATED_GEOMETRY");
				Report.SummaryLog = TEXT("[AgentDataOptics — GarmentFit] Failed: BodyComponent or GarmentComponent became invalid during frame preparation.");
				return Report;
			}

			// Dispatch Body and companion Face/Support FGPUSkinCache strictly BEFORE Garment so any
			// FSceneViewExtension GPU deformer (e.g., cloth skin-contact) reads fresh current-frame obstacle VRAM.
			const FActualGpuMeshReadbackData* BodyGeom = Session.GetOrReadGeometry(WeakBody.Get());
			TArray<const FActualGpuMeshReadbackData*> ExtraSupportGeoms;
			TArray<TWeakObjectPtr<UPrimitiveComponent>> ExtraSupportComps;
			for (const TWeakObjectPtr<UPrimitiveComponent>& WeakExtra : WeakExtraSupports)
			{
				if (UPrimitiveComponent* Extra = WeakExtra.Get(); IsValid(Extra))
				{
					if (const FActualGpuMeshReadbackData* ExtraGeom = Session.GetOrReadGeometry(Extra))
					{
						if (ExtraGeom->WorldPositions.Num() > 0 && ExtraGeom->Indices.Num() >= 3)
						{
							ExtraSupportGeoms.Add(ExtraGeom);
							ExtraSupportComps.Add(Extra);
						}
					}
				}
			}
			const FActualGpuMeshReadbackData* GarmentGeom = WeakGarment.IsValid() ? Session.GetOrReadGeometry(WeakGarment.Get()) : nullptr;
			if (!BodyGeom || !GarmentGeom || BodyGeom->WorldPositions.Num() == 0 || GarmentGeom->WorldPositions.Num() == 0)
			{
				Report.FailureCode = TEXT("GARMENT_NO_EVALUATED_GEOMETRY");
				Report.SummaryLog = TEXT("[AgentDataOptics — GarmentFit] Failed: Unable to read body or garment geometry.");
				return Report;
			}
			if (!WeakBody.IsValid() || !WeakGarment.IsValid())
			{
				Report.FailureCode = TEXT("GARMENT_NO_EVALUATED_GEOMETRY");
				Report.SummaryLog = TEXT("[AgentDataOptics — GarmentFit] Failed: BodyComponent or GarmentComponent became invalid during geometry readback.");
				return Report;
			}

			// Compute combined support BodyBounds (Body + ExtraSupports such as MetaHuman FaceMesh) so headless
			// modular Body components do not collapse ZFrac heights downward by ~25 cm!
			FBox BodyBounds(ForceInit);
			auto AccumBounds = [&BodyBounds](const FActualGpuMeshReadbackData& G)
			{
				for (int32 i = 0; i < G.WorldPositions.Num(); ++i)
				{
					if (!G.ValidSectionVertexMask.IsValidIndex(i) || G.ValidSectionVertexMask[i])
					{
						const FVector& BP = G.WorldPositions[i];
						if (!BP.ContainsNaN())
						{
							BodyBounds += BP;
						}
					}
				}
			};
			AccumBounds(*BodyGeom);
			for (const FActualGpuMeshReadbackData* ExtraG : ExtraSupportGeoms)
			{
				if (ExtraG) AccumBounds(*ExtraG);
			}
			if (!BodyBounds.IsValid)
			{
				Report.FailureCode = TEXT("GARMENT_NO_EVALUATED_GEOMETRY");
				Report.SummaryLog = TEXT("[AgentDataOptics — GarmentFit] Failed: Invalid body bounds.");
				return Report;
			}

			// Determine orthonormal anatomical basis {LateralAxis, ForwardAxis, UpAxis} and skeleton landmarks
			const FTransform BodyXf = BodyComponent->GetComponentTransform();
			const double BodyHandedness = (BodyXf.GetDeterminant() < 0.0) ? -1.0 : 1.0;
			FVector UpAxis = BodyXf.TransformVector(FVector::UpVector).GetSafeNormal();
			if (UpAxis.IsNearlyZero()) UpAxis = FVector::UpVector;
			FVector LateralAxis = BodyXf.TransformVector(FVector::ForwardVector).GetSafeNormal();
			FVector ForwardAxis = BodyXf.TransformVector(FVector::RightVector).GetSafeNormal();

			bool bHasSkelTorsoHalfWidth = false;
			double SkelTorsoHalfWidth = 18.0;
			bool bHasSkelLandmarks = false;
			FVector SkelPelvisLoc = FVector::ZeroVector;
			FVector SkelClavicleMidLoc = FVector::ZeroVector;
			FVector SkelTorsoCenter = BodyBounds.GetCenter();
			bool bHasSkelTorsoCenter = false;

			if (const USkinnedMeshComponent* SkelBody = Cast<USkinnedMeshComponent>(WeakBody.Get()))
			{
				FHumanoidSkeletonLandmarks Landmarks;
				ResolveHumanoidSkeletonLandmarks(SkelBody, Landmarks, /*bAllowRefPoseFallback=*/true);

				FVector TopSpineLoc = FVector::ZeroVector;
				const bool bGotTop = Landmarks.bHasNeck
					? (TopSpineLoc = Landmarks.NeckLoc, true)
					: (Landmarks.bHasSpineTop
						? (TopSpineLoc = Landmarks.SpineTopLoc, true)
						: (Landmarks.bHasHead ? (TopSpineLoc = Landmarks.HeadWorldTransform.GetLocation(), true) : false));
				if (Landmarks.bHasPelvis && bGotTop && FVector::DistSquared(TopSpineLoc, Landmarks.PelvisLoc) > 100.0)
				{
					const FVector SkelUp = (TopSpineLoc - Landmarks.PelvisLoc).GetSafeNormal();
					if (!SkelUp.IsNearlyZero())
					{
						UpAxis = SkelUp;
					}
				}

				if (Landmarks.bHasUpperArms)
				{
					const double ArmSpan = FVector::Distance(Landmarks.UpperArmLLoc, Landmarks.UpperArmRLoc);
					if (ArmSpan > 4.0)
					{
						// Malformed-asset sanity bounds only (supports petite/chibi through giant characters)
						SkelTorsoHalfWidth = FMath::Clamp(ArmSpan * 0.5, 4.0, 80.0);
						bHasSkelTorsoHalfWidth = true;
					}
				}
				else if (Landmarks.bHasClavicles)
				{
					const double ClavSpan = FVector::Distance(Landmarks.ClavicleLLoc, Landmarks.ClavicleRLoc);
					if (ClavSpan > 2.0)
					{
						SkelTorsoHalfWidth = FMath::Clamp(ClavSpan, 4.0, 80.0);
						bHasSkelTorsoHalfWidth = true;
					}
				}

				if (Landmarks.bHasClavicles || Landmarks.bHasUpperArms)
				{
					const FVector RawLat = Landmarks.bHasClavicles
						? (Landmarks.ClavicleLLoc - Landmarks.ClavicleRLoc)
						: (Landmarks.UpperArmLLoc - Landmarks.UpperArmRLoc);
					FVector OrthLat = RawLat - UpAxis * FVector::DotProduct(RawLat, UpAxis);
					if (OrthLat.Normalize())
					{
						LateralAxis = OrthLat;
					}
				}

				if (Landmarks.bHasPelvis)
				{
					SkelPelvisLoc = Landmarks.PelvisLoc;
					if (Landmarks.bHasClavicles)
					{
						SkelClavicleMidLoc = 0.5 * (Landmarks.ClavicleLLoc + Landmarks.ClavicleRLoc);
						bHasSkelLandmarks = true;
					}
					else if (Landmarks.bHasUpperArms)
					{
						SkelClavicleMidLoc = 0.5 * (Landmarks.UpperArmLLoc + Landmarks.UpperArmRLoc);
						bHasSkelLandmarks = true;
					}
					else if (Landmarks.bHasNeck)
					{
						SkelClavicleMidLoc = Landmarks.NeckLoc;
						bHasSkelLandmarks = true;
					}
					if (bHasSkelLandmarks)
					{
						// Derive coronal torso centerline from spine/pelvis midpoint so feet/hands never bias FwdProj!
						FVector SpineMid = 0.5 * (SkelPelvisLoc + SkelClavicleMidLoc);
						if (Landmarks.bHasSpineMid)
						{
							SpineMid = 0.5 * (SpineMid + Landmarks.SpineMidLoc);
						}
						SkelTorsoCenter = SpineMid;
						bHasSkelTorsoCenter = true;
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

			// Detect gravity-inverted torso poses (e.g., All-Fours / deep forward bow >= 45 deg facing down toward -WorldZ)
			// so standing-fit anterior chest hover gates do not false-fail physically correct downward gravity tenting.
			Report.DetectedTorsoPitchFromUpDeg = static_cast<float>(FMath::RadiansToDegrees(
				FMath::Acos(FMath::Clamp(FVector::DotProduct(UpAxis, FVector::UpVector), -1.0, 1.0))));
			const bool bTorsoFacingDown = (FVector::DotProduct(ForwardAxis, -FVector::UpVector) > 0.35);
			Report.bDetectedGravityInvertedPose = (Report.DetectedTorsoPitchFromUpDeg >= 45.0f && bTorsoFacingDown);

			// Build 3D uniform grid over body + optional inner-garment/face support triangles,
			// excluding MetaHuman invisible M_Hide / Face internal shell slots (LODMaterialMap-aware).
			GarmentFitInternal::FBodyTriGrid BodyGrid;
			const double BodyHeight = FMath::Max(BodyBounds.GetSize().Z, 20.0);
			TBitArray<> BodyHiddenMask;
			const bool bHasBodyHiddenMask = BodyGeom->bVerticesInRenderOrder &&
				BuildExcludedHiddenMaterialVertexMask(WeakBody.Get(), BodyGeom->ActiveLOD, BodyHiddenMask, /*bIsCompanionFaceMesh=*/false) &&
				(BodyHiddenMask.Num() == BodyGeom->WorldPositions.Num());
			if (!bHasBodyHiddenMask) BodyHiddenMask.Empty();
			BodyGrid.Build(*BodyGeom, FMath::Clamp(BodyHeight / 32.0, 2.0, 8.0), bHasBodyHiddenMask ? &BodyHiddenMask : nullptr);
			Report.SupportSurfaceComponentCount = 1;
			TArray<TBitArray<>> ExtraHiddenMasks;
			ExtraHiddenMasks.SetNum(ExtraSupportGeoms.Num());
			for (int32 ei = 0; ei < ExtraSupportGeoms.Num(); ++ei)
			{
				if (const FActualGpuMeshReadbackData* ExtraG = ExtraSupportGeoms[ei])
				{
					bool bHasExtraHidden = false;
					if (ExtraG->bVerticesInRenderOrder && ExtraSupportComps.IsValidIndex(ei) && ExtraSupportComps[ei].IsValid())
					{
						const FString ELow = ExtraSupportComps[ei]->GetName().ToLower();
						const bool bLooksFace = (AutoCompanionFaceComp.IsValid() && ExtraSupportComps[ei].Get() == AutoCompanionFaceComp.Get()) ||
							ELow.Contains(TEXT("face")) || ELow.Contains(TEXT("head"));
						bHasExtraHidden = BuildExcludedHiddenMaterialVertexMask(ExtraSupportComps[ei].Get(), ExtraG->ActiveLOD, ExtraHiddenMasks[ei], bLooksFace) &&
							(ExtraHiddenMasks[ei].Num() == ExtraG->WorldPositions.Num());
					}
					if (!bHasExtraHidden) ExtraHiddenMasks[ei].Empty();
					BodyGrid.AddMesh(*ExtraG, bHasExtraHidden ? &ExtraHiddenMasks[ei] : nullptr);
					++Report.SupportSurfaceComponentCount;
				}
			}

			// Identify 3D open-boundary rim vertices on the garment via 27-neighbor 0.5 mm welding
			// (prevents UV-seam vertices straddling a quantization plane from creating false CollarRim edges)
			const FVector TorsoCenter = bHasSkelTorsoCenter ? SkelTorsoCenter : BodyBounds.GetCenter();
			TArray<int32> OrigToWelded;
			TArray<FVector> WeldedPositions;
			GarmentFitInternal::WeldMeshPositions27Neighbor(*GarmentGeom, TorsoCenter, 0.05, OrigToWelded, WeldedPositions);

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

			double MinBodyLat = DBL_MAX, MaxBodyLat = -DBL_MAX;
			double MinBodyUp = DBL_MAX, MaxBodyUp = -DBL_MAX;
			auto AccumUpLat = [&](const FActualGpuMeshReadbackData& G, const TBitArray<>* OptionalHiddenMask)
			{
				for (int32 i = 0; i < G.WorldPositions.Num(); ++i)
				{
					if (G.ValidSectionVertexMask.IsValidIndex(i) && !G.ValidSectionVertexMask[i]) continue;
					if (OptionalHiddenMask && OptionalHiddenMask->IsValidIndex(i) && (*OptionalHiddenMask)[i]) continue;
					const FVector& BP = G.WorldPositions[i];
					if (BP.ContainsNaN()) continue;
					const FVector RelB = BP - TorsoCenter;
					const double Lat = FVector::DotProduct(RelB, LateralAxis);
					const double Up = FVector::DotProduct(RelB, UpAxis);
					MinBodyLat = FMath::Min(MinBodyLat, Lat);
					MaxBodyLat = FMath::Max(MaxBodyLat, Lat);
					MinBodyUp = FMath::Min(MinBodyUp, Up);
					MaxBodyUp = FMath::Max(MaxBodyUp, Up);
				}
			};
			AccumUpLat(*BodyGeom, bHasBodyHiddenMask ? &BodyHiddenMask : nullptr);
			for (int32 ei = 0; ei < ExtraSupportGeoms.Num(); ++ei)
			{
				if (const FActualGpuMeshReadbackData* ExtraG = ExtraSupportGeoms[ei])
				{
					const TBitArray<>* MaskPtr = (ExtraHiddenMasks.IsValidIndex(ei) && ExtraHiddenMasks[ei].Num() > 0) ? &ExtraHiddenMasks[ei] : nullptr;
					AccumUpLat(*ExtraG, MaskPtr);
				}
			}
			const double BodyLatSpan = (MaxBodyLat > MinBodyLat) ? (MaxBodyLat - MinBodyLat) : BodyBounds.GetSize().X;
			const double TorsoHalfWidth = bHasSkelTorsoHalfWidth ? SkelTorsoHalfWidth : FMath::Max(BodyLatSpan * 0.28, 12.0);
			const bool bHasBodyUpSpan = (MaxBodyUp > MinBodyUp);
			const double BodyHeightUp = bHasBodyUpSpan ? FMath::Max(MaxBodyUp - MinBodyUp, 20.0) : BodyHeight;

			// Compute anatomical zone heights along UpAxis relative to TorsoCenter:
			// Prefer skeleton landmarks (immune to headless MetaHuman Body bounds!) with full-body ZFrac fallback.
			double CollarZMin = MinBodyUp + BodyHeightUp * 0.77;
			double ShoulderZMin = MinBodyUp + BodyHeightUp * 0.76;
			double UpperBackZMin = MinBodyUp + BodyHeightUp * 0.62;
			double UpperChestZMin = MinBodyUp + BodyHeightUp * (bLooseUpperDrape ? 0.67 : 0.62);
			double UnderbustZMin = MinBodyUp + BodyHeightUp * 0.58;
			double UnderbustZMax = MinBodyUp + BodyHeightUp * 0.67;
			double WaistHipsZMin = MinBodyUp + BodyHeightUp * 0.44;
			double SleeveZMin = MinBodyUp + BodyHeightUp * 0.46;
			double RingUpOffsets[3] = {
				MinBodyUp + BodyHeightUp * 0.81,
				MinBodyUp + BodyHeightUp * 0.72,
				MinBodyUp + BodyHeightUp * 0.58
			};

			if (bHasSkelLandmarks)
			{
				const double PelvisUp = FVector::DotProduct(SkelPelvisLoc - TorsoCenter, UpAxis);
				const double ClavicleUp = FVector::DotProduct(SkelClavicleMidLoc - TorsoCenter, UpAxis);
				const double TorsoSpan = ClavicleUp - PelvisUp;
				if (TorsoSpan > 10.0)
				{
					CollarZMin = ClavicleUp - TorsoSpan * 0.04;
					ShoulderZMin = ClavicleUp - TorsoSpan * 0.08;
					const double BustApexUp = PelvisUp + TorsoSpan * 0.62;
					const double UnderbustUp = PelvisUp + TorsoSpan * 0.44;
					UnderbustZMin = UnderbustUp;
					UnderbustZMax = BustApexUp;
					UpperBackZMin = PelvisUp + TorsoSpan * 0.50;
					// For loose styles (tunic/robe), UpperChest grades the infraclavicular/upper-bust yoke above the
					// underbust waterfall so UnderbustMinDrapeP50Mm and UpperChestMaxP90Mm never contradict each other!
					UpperChestZMin = bLooseUpperDrape ? BustApexUp : UnderbustUp;
					WaistHipsZMin = PelvisUp - TorsoSpan * 0.25;
					SleeveZMin = PelvisUp - TorsoSpan * 0.35;
					RingUpOffsets[0] = ClavicleUp + TorsoSpan * 0.02;
					RingUpOffsets[1] = BustApexUp;
					RingUpOffsets[2] = PelvisUp + TorsoSpan * 0.22;
				}
			}

			// Scale loose-garment UpperBack support ceiling smoothly from measured live stride / arm-swing
			// displacement (0 mm in standing idle -> up to +6 mm during mid-stride spine arch / scapular protraction).
			if (bLooseUpperDrape && StyleLower == TEXT("tunic"))
			{
				if (const USkinnedMeshComponent* BodySkinnedForPose = Cast<USkinnedMeshComponent>(WeakBody.Get()); IsValid(BodySkinnedForPose))
				{
					FVector KneeL = FVector::ZeroVector, KneeR = FVector::ZeroVector;
					FVector ArmL = FVector::ZeroVector, ArmR = FVector::ZeroVector;
					double DynamicMotionCm = 0.0;
					const bool bGotKnees =
						(TryGetValidBoneWorldLocation(BodySkinnedForPose, TEXT("calf_l"), KneeL, false) ||
						 TryGetValidBoneWorldLocation(BodySkinnedForPose, TEXT("LeftLeg"), KneeL, false)) &&
						(TryGetValidBoneWorldLocation(BodySkinnedForPose, TEXT("calf_r"), KneeR, false) ||
						 TryGetValidBoneWorldLocation(BodySkinnedForPose, TEXT("RightLeg"), KneeR, false));
					if (bGotKnees)
					{
						DynamicMotionCm = FMath::Max(DynamicMotionCm, FMath::Abs(FVector::DotProduct(KneeL - KneeR, ForwardAxis)));
					}
					const bool bGotArms =
						(TryGetValidBoneWorldLocation(BodySkinnedForPose, TEXT("lowerarm_l"), ArmL, false) ||
						 TryGetValidBoneWorldLocation(BodySkinnedForPose, TEXT("LeftForeArm"), ArmL, false)) &&
						(TryGetValidBoneWorldLocation(BodySkinnedForPose, TEXT("lowerarm_r"), ArmR, false) ||
						 TryGetValidBoneWorldLocation(BodySkinnedForPose, TEXT("RightForeArm"), ArmR, false));
					if (bGotArms)
					{
						DynamicMotionCm = FMath::Max(DynamicMotionCm, FMath::Abs(FVector::DotProduct(ArmL - ArmR, ForwardAxis)));
					}
					const float DynamicBackBonusMm = static_cast<float>(FMath::SmoothStep(8.0, 32.0, DynamicMotionCm) * 6.0);
					EffUpperBackMax += DynamicBackBonusMm;
				}
			}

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
			const bool bUpperChestSupportActive = bUpperChestIsSupport && !(Report.bDetectedGravityInvertedPose && bLooseUpperDrape);
			const bool ZoneIsSupport[Zone_Count] = { true, true, true, bUpperChestSupportActive, false, false, false };
			const float ZoneUpperP90Mm[Zone_Count] = {
				EffCollarMax, EffShoulderMax, EffUpperBackMax, EffUpperChestMax,
				EffSleevesMax, EffWaistHipsMax, EffSkirtLampshadeMax
			};

			// Evaluate clearance once per welded 3D vertex (avoids double/triple counting UV-seam duplicates!)
			const int32 NumWelded = WeldedPositions.Num();
			TArray<float> WeldedClearanceMm;
			TArray<uint8> WeldedHasClearance;
			TArray<EZoneIdx> WeldedZone;
			WeldedClearanceMm.Init(0.0f, NumWelded);
			WeldedHasClearance.Init(0, NumWelded);
			WeldedZone.Init(Zone_WaistHips, NumWelded);

			TArray<float> ZoneSamples[Zone_Count];
			TArray<float> UnderbustSamples;
			TArray<float> BustConvexCrestSamples;
			TArray<float> BustApexCapSamples;
			TArray<float> HipTrochanterSamples;
			double GarmentBustLateralPeakFwd = -DBL_MAX;
			double GarmentBustSternumFwd = -DBL_MAX;
			int32 PokeCount = 0;
			int32 HoverCount = 0;

			// Measure underlying body anterior bust prominence & exact bilateral breast-apex coordinates
			// so Flat-chest phantom cups, broad crest halos, and tight front-apex air buffers derive from live geometry.
			double BodyBustLateralPeakFwd = -DBL_MAX;
			double BodyBustSternumFwd = -DBL_MAX;
			double BodyLeftApexFwd = -DBL_MAX, BodyLeftApexUp = 0.0, BodyLeftApexLat = 0.0;
			double BodyRightApexFwd = -DBL_MAX, BodyRightApexUp = 0.0, BodyRightApexLat = 0.0;
			const double BustBandMinUp = UnderbustZMin;
			const double BustBandMaxUp = FMath::Max(UnderbustZMax + (CollarZMin - UnderbustZMin) * 0.40, UnderbustZMin + 6.0);
			for (int32 bi = 0; bi < BodyGeom->WorldPositions.Num(); ++bi)
			{
				if (BodyGeom->ValidSectionVertexMask.IsValidIndex(bi) && !BodyGeom->ValidSectionVertexMask[bi]) continue;
				if (bHasBodyHiddenMask && BodyHiddenMask.IsValidIndex(bi) && BodyHiddenMask[bi]) continue;
				const FVector& BP = BodyGeom->WorldPositions[bi];
				if (BP.ContainsNaN()) continue;
				const FVector RelB = BP - TorsoCenter;
				const double UpB = FVector::DotProduct(RelB, UpAxis);
				if (UpB < BustBandMinUp || UpB > BustBandMaxUp) continue;
				const double FwdB = FVector::DotProduct(RelB, ForwardAxis);
				if (FwdB <= 0.0) continue;
				const double LatB = FVector::DotProduct(RelB, LateralAxis);
				const double LatAbsB = FMath::Abs(LatB);
				if (LatAbsB <= TorsoHalfWidth * 0.14)
				{
					BodyBustSternumFwd = FMath::Max(BodyBustSternumFwd, FwdB);
				}
				else if (LatAbsB >= TorsoHalfWidth * 0.18 && LatAbsB <= TorsoHalfWidth * 0.78)
				{
					BodyBustLateralPeakFwd = FMath::Max(BodyBustLateralPeakFwd, FwdB);
					if (LatB > 0.0 && FwdB > BodyLeftApexFwd)
					{
						BodyLeftApexFwd = FwdB;
						BodyLeftApexUp = UpB;
						BodyLeftApexLat = LatB;
					}
					else if (LatB < 0.0 && FwdB > BodyRightApexFwd)
					{
						BodyRightApexFwd = FwdB;
						BodyRightApexUp = UpB;
						BodyRightApexLat = LatB;
					}
				}
			}
			const float BodyBustProminenceMm = (BodyBustLateralPeakFwd > -DBL_MAX * 0.5 && BodyBustSternumFwd > -DBL_MAX * 0.5)
				? static_cast<float>(FMath::Max(0.0, (BodyBustLateralPeakFwd - BodyBustSternumFwd) * 10.0))
				: 0.0f;
			const bool bHasBilateralBodyApex = (BodyBustProminenceMm >= 12.0f && BodyLeftApexFwd > -DBL_MAX * 0.5 && BodyRightApexFwd > -DBL_MAX * 0.5);
			const double BustApexHalfSepCm = bHasBilateralBodyApex ? FMath::Clamp(0.5 * (BodyLeftApexLat - BodyRightApexLat), 4.5, 14.0) : (TorsoHalfWidth * 0.45);
			const double BustApexCapRadiusCm = FMath::Clamp((BustBandMaxUp - UnderbustZMin) * 0.28, 1.8, 4.5);
			const double BustApexCapRadiusSq = BustApexCapRadiusCm * BustApexCapRadiusCm;
			// On prominent bilateral busts under loose woven drape, exclude the central inter-bust cleavage valley bridge
			// (which naturally bridges straight across L-R crests!) from BustConvexCrestSamples so skin-flush XL drape
			// (ApexP50 <= 5 mm) does not false-fail GARMENT_BUST_AIR_BUBBLE_HALO!
			const double BustCrestMinLatAbs = (bHasBilateralBodyApex && bLooseUpperDrape && BodyBustProminenceMm >= 25.0f)
				? FMath::Max(TorsoHalfWidth * 0.18, BustApexHalfSepCm * 0.58)
				: (TorsoHalfWidth * 0.18);
			TArray<FOpticsVertexOffender> FitOffenders;
			FitOffenders.Reserve(32);

			for (int32 w = 0; w < NumWelded; ++w)
			{
				const FVector& P = WeldedPositions[w];
				if (P.ContainsNaN()) continue;
				float SignedMm = 0.0f;
				bool bClosestOpenBoundary = false;
				FVector ClosestBodyPt = P;
				if (!BodyGrid.QuerySignedClearanceMm(P, SignedMm, 4, &bClosestOpenBoundary, &ClosestBodyPt) || !FMath::IsFinite(SignedMm)) continue;

				const FVector Rel = P - TorsoCenter;
				const double UpProj = FVector::DotProduct(Rel, UpAxis);
				const double LatProj = FVector::DotProduct(Rel, LateralAxis);
				const double LatAbs = FMath::Abs(LatProj);
				const double FwdProj = FVector::DotProduct(Rel, ForwardAxis);
				const bool bIsBoundary = BoundaryWeldedIds.Contains(w);

				// On standalone headless bodies with an open truncated neck rim (no Face/extra support attached),
				// vertices floating directly over the empty open neck opening can see negative normal dot against the
				// cut rim; treat open-neck cavity as non-poke without hiding real neck-seam pokes when Face IS present!
				const bool bIsStandaloneHeadlessNeckRim = !Report.bAutoIncludedCompanionFace && ExtraSupportGeoms.Num() == 0;
				if (bIsStandaloneHeadlessNeckRim && SignedMm < 0.0f && bClosestOpenBoundary && UpProj >= CollarZMin - 2.5 &&
					FVector::DotProduct(P - ClosestBodyPt, UpAxis) > 0.20)
				{
					SignedMm = FMath::Abs(SignedMm);
				}

				WeldedClearanceMm[w] = SignedMm;
				WeldedHasClearance[w] = 1;

				if (UpProj >= UnderbustZMin && UpProj <= UnderbustZMax && FwdProj > 0.0 && LatAbs <= TorsoHalfWidth * 0.95)
				{
					UnderbustSamples.Add(SignedMm);
				}

				if (UpProj >= BustBandMinUp && UpProj <= BustBandMaxUp && FwdProj > 0.0)
				{
					if (LatAbs <= TorsoHalfWidth * 0.14)
					{
						GarmentBustSternumFwd = FMath::Max(GarmentBustSternumFwd, FwdProj);
					}
					else if (LatAbs >= BustCrestMinLatAbs && LatAbs <= TorsoHalfWidth * 0.78)
					{
						BustConvexCrestSamples.Add(SignedMm);
						GarmentBustLateralPeakFwd = FMath::Max(GarmentBustLateralPeakFwd, FwdProj);
					}
				}
				if (bHasBilateralBodyApex && FwdProj > 0.0)
				{
					const double DistLSq = FMath::Square(UpProj - BodyLeftApexUp) + FMath::Square(LatProj - BodyLeftApexLat);
					const double DistRSq = FMath::Square(UpProj - BodyRightApexUp) + FMath::Square(LatProj - BodyRightApexLat);
					if (DistLSq <= BustApexCapRadiusSq || DistRSq <= BustApexCapRadiusSq)
					{
						BustApexCapSamples.Add(SignedMm);
					}
				}
				if (UpProj >= WaistHipsZMin && UpProj < UnderbustZMin && LatAbs >= TorsoHalfWidth * 0.72 && LatAbs <= TorsoHalfWidth * 1.45)
				{
					HipTrochanterSamples.Add(SignedMm);
				}

				EZoneIdx Zone = Zone_WaistHips;
				// Check Sleeves BEFORE Shoulders so upper sleeves outside the shoulder joint span are never graded as 14 mm shoulders!
				if (UpProj >= SleeveZMin && LatAbs > TorsoHalfWidth * 1.05)
				{
					Zone = Zone_Sleeves;
				}
				else if (UpProj >= CollarZMin && bIsBoundary && LatAbs <= TorsoHalfWidth * 0.95)
				{
					Zone = Zone_CollarRim;
				}
				else if (UpProj >= ShoulderZMin && LatAbs <= TorsoHalfWidth * 1.05)
				{
					Zone = Zone_Shoulders;
				}
				else if (FwdProj >= 0.0 && UpProj >= UpperChestZMin)
				{
					Zone = Zone_UpperChest;
				}
				else if (FwdProj < 0.0 && UpProj >= UpperBackZMin)
				{
					Zone = Zone_UpperBack;
				}
				else if (UpProj >= WaistHipsZMin)
				{
					Zone = Zone_WaistHips;
				}
				else
				{
					Zone = Zone_SkirtDrape;
				}

				WeldedZone[w] = Zone;
				ZoneSamples[Zone].Add(SignedMm);

				if (SignedMm < PokeThroughFloorMm)
				{
					++PokeCount;
					FOpticsVertexOffender Off;
					Off.VertexIndex = w;
					Off.IssueType = TEXT("POKE_THROUGH");
					Off.RegionName = ZoneNames[Zone];
					Off.LocationCm = P;
					Off.SeverityMm = -SignedMm;
					Off.SecondaryMetricMm = SignedMm;
					Off.Detail = FString::Printf(TEXT("WeldedV=%d Zone=%s Clear=%.2fmm World=(%.1f,%.1f,%.1f)"), w, ZoneNames[Zone], SignedMm, P.X, P.Y, P.Z);
					FitOffenders.Add(MoveTemp(Off));
				}
				if (ZoneIsSupport[Zone] && SignedMm > ZoneUpperP90Mm[Zone])
				{
					++HoverCount;
					if (FitOffenders.Num() < 64)
					{
						FOpticsVertexOffender Off;
						Off.VertexIndex = w;
						Off.IssueType = TEXT("SUPPORT_HOVER");
						Off.RegionName = ZoneNames[Zone];
						Off.LocationCm = P;
						Off.SeverityMm = SignedMm - ZoneUpperP90Mm[Zone];
						Off.SecondaryMetricMm = SignedMm;
						Off.Detail = FString::Printf(TEXT("WeldedV=%d Zone=%s Clear=%.2fmm (limit %.1fmm) World=(%.1f,%.1f,%.1f)"), w, ZoneNames[Zone], SignedMm, ZoneUpperP90Mm[Zone], P.X, P.Y, P.Z);
						FitOffenders.Add(MoveTemp(Off));
					}
				}
			}

			// Map welded clearances/thresholds back to render vertices for Tailor's Cutaway PNG
			TArray<float> GarmentClearanceMm;
			TArray<bool> GarmentIsSupport;
			TArray<float> GarmentUpperLimitMm;
			GarmentClearanceMm.Init(0.0f, GarmentGeom->WorldPositions.Num());
			GarmentIsSupport.Init(false, GarmentGeom->WorldPositions.Num());
			GarmentUpperLimitMm.Init(18.0f, GarmentGeom->WorldPositions.Num());
			for (int32 v = 0; v < GarmentGeom->WorldPositions.Num(); ++v)
			{
				const int32 w = OrigToWelded.IsValidIndex(v) ? OrigToWelded[v] : INDEX_NONE;
				if (w != INDEX_NONE && WeldedHasClearance[w])
				{
					GarmentClearanceMm[v] = WeldedClearanceMm[w];
					GarmentIsSupport[v] = ZoneIsSupport[WeldedZone[w]];
					GarmentUpperLimitMm[v] = ZoneUpperP90Mm[WeldedZone[w]];
				}
			}

			Report.TotalPokeThroughVertexCount = PokeCount;
			Report.TotalSupportHoverVertexCount = HoverCount;

			// 13-point Lipschitz-culled sub-triangle chord poke-through + upper-bust tabletop shelf & underbust folded flap scan.
			{
				static constexpr double ChordBarys[10][3] = {
					{ 0.50, 0.50, 0.00 }, { 0.00, 0.50, 0.50 }, { 0.50, 0.00, 0.50 },
					{ 0.75, 0.25, 0.00 }, { 0.25, 0.75, 0.00 },
					{ 0.00, 0.75, 0.25 }, { 0.00, 0.25, 0.75 },
					{ 0.75, 0.00, 0.25 }, { 0.25, 0.00, 0.75 },
					{ 1.0 / 3.0, 1.0 / 3.0, 1.0 / 3.0 }
				};

				TArray<float> UpperBustSlopeSamplesDeg;
				const double UpperBustShelfMinUp = 0.5 * (UnderbustZMin + BustBandMaxUp);
				const double UpperBustShelfMaxUp = CollarZMin;
				struct FUnderbustTriSample { FVector P0, P1, P2; FVector Cent; FVector Norm; bool bIsWaistBand = false; };
				TArray<FUnderbustTriSample> OutwardUnderbustTris;
				TArray<FUnderbustTriSample> CandidateFlapTris;

				for (int32 t = 0; t + 2 < GarmentGeom->Indices.Num(); t += 3)
				{
					const int32 I0 = static_cast<int32>(GarmentGeom->Indices[t]);
					const int32 I1 = static_cast<int32>(GarmentGeom->Indices[t + 1]);
					const int32 I2 = static_cast<int32>(GarmentGeom->Indices[t + 2]);
					if (!OrigToWelded.IsValidIndex(I0) || !OrigToWelded.IsValidIndex(I1) || !OrigToWelded.IsValidIndex(I2)) continue;
					const int32 W0 = OrigToWelded[I0], W1 = OrigToWelded[I1], W2 = OrigToWelded[I2];
					if (W0 == INDEX_NONE || W1 == INDEX_NONE || W2 == INDEX_NONE || W0 == W1 || W1 == W2 || W2 == W0) continue;
					if (!WeldedHasClearance[W0] || !WeldedHasClearance[W1] || !WeldedHasClearance[W2]) continue;

					const FVector& P0 = WeldedPositions[W0];
					const FVector& P1 = WeldedPositions[W1];
					const FVector& P2 = WeldedPositions[W2];
					const float C0 = WeldedClearanceMm[W0];
					const float C1 = WeldedClearanceMm[W1];
					const float C2 = WeldedClearanceMm[W2];
					const float MinCornerMm = FMath::Min3(C0, C1, C2);
					const float MaxEdgeMm = static_cast<float>(10.0 * FMath::Sqrt(FMath::Max3(
						FVector::DistSquared(P0, P1),
						FVector::DistSquared(P1, P2),
						FVector::DistSquared(P2, P0))));

					// Exact triangle-chord Lipschitz lower bound: every point inside a triangle of maximum edge length L lies
					// within at most L / sqrt(3) (~0.57735 * L, acute circumradius bound) of its nearest corner, so using 0.60 * L
					// guarantees zero false-negative culls on acute triangles while skipping safely elevated triangles.
					if (MaxEdgeMm > 0.5f && (MinCornerMm - 0.60f * MaxEdgeMm) < PokeThroughFloorMm)
					{
						bool bTriChordPoked = false;
						float TriWorstMm = MinCornerMm;
						for (int32 s = 0; s < 10; ++s)
						{
							const FVector SampleP = P0 * ChordBarys[s][0] + P1 * ChordBarys[s][1] + P2 * ChordBarys[s][2];
							float SampleMm = 0.0f;
							bool bSampleOpenBoundary = false;
							FVector SampleClosestPt = SampleP;
							if (BodyGrid.QuerySignedClearanceMm(SampleP, SampleMm, 4, &bSampleOpenBoundary, &SampleClosestPt) && FMath::IsFinite(SampleMm))
							{
								const double SampleUp = FVector::DotProduct(SampleP - TorsoCenter, UpAxis);
								const bool bIsStandaloneHeadlessNeckRim = !Report.bAutoIncludedCompanionFace && ExtraSupportGeoms.Num() == 0;
								if (bIsStandaloneHeadlessNeckRim && SampleMm < 0.0f && bSampleOpenBoundary && SampleUp >= CollarZMin - 2.5 &&
									FVector::DotProduct(SampleP - SampleClosestPt, UpAxis) > 0.20)
								{
									continue;
								}
								TriWorstMm = FMath::Min(TriWorstMm, SampleMm);
								if (SampleMm < PokeThroughFloorMm)
								{
									bTriChordPoked = true;
								}
							}
						}
						if (bTriChordPoked)
						{
							++Report.SubTriangleChordPokeCount;
							Report.WorstChordPokeMm = FMath::Min(Report.WorstChordPokeMm, TriWorstMm);
						}
					}

					const FVector Centroid = (P0 + P1 + P2) / 3.0;
					const FVector RelC = Centroid - TorsoCenter;
					const double UpC = FVector::DotProduct(RelC, UpAxis);
					const double FwdC = FVector::DotProduct(RelC, ForwardAxis);
					const double LatAbsC = FMath::Abs(FVector::DotProduct(RelC, LateralAxis));
					if (FwdC > 0.0 && LatAbsC <= TorsoHalfWidth * 0.85)
					{
						FVector TriN = FVector::CrossProduct(P2 - P0, P1 - P0).GetSafeNormal();
						if (!TriN.IsNearlyZero())
						{
							if (UpC >= WaistHipsZMin - 2.0 && UpC <= UnderbustZMax + 1.5 && FVector::DotProduct(TriN, ForwardAxis) > 0.15)
							{
								OutwardUnderbustTris.Add({ P0, P1, P2, Centroid, TriN, UpC < UnderbustZMin - 2.0 });
							}
							// Candidate inverted underbust folded flap (filtered below against double-wall inner linings!).
							if (LatAbsC <= TorsoHalfWidth * 0.80 &&
								UpC >= UnderbustZMin - 2.0 && UpC <= UnderbustZMax &&
								FVector::DotProduct(TriN, ForwardAxis) < -0.25 &&
								FVector::DotProduct(TriN, UpAxis) > 0.30)
							{
								CandidateFlapTris.Add({ P0, P1, P2, Centroid, TriN, /*bIsWaistBand=*/false });
							}
							// Candidate anterior waist/abdomen pouch overhang fold lip (catches buckled pouches tucked sharply
							// backward above the lower belly while still filtering double-wall inner linings!).
							else if (LatAbsC <= TorsoHalfWidth * 0.78 &&
								UpC >= WaistHipsZMin && UpC < UnderbustZMin - 2.0 &&
								FVector::DotProduct(TriN, ForwardAxis) < -0.25 &&
								(FVector::DotProduct(TriN, UpAxis) > 0.25 || FVector::DotProduct(TriN, UpAxis) < -0.35))
							{
								CandidateFlapTris.Add({ P0, P1, P2, Centroid, TriN, /*bIsWaistBand=*/true });
							}
							// Measure upper-bust garment slope from vertical (0 deg = vertical wall, 90 deg = horizontal tabletop shelf).
							if (LatAbsC <= TorsoHalfWidth * 0.80 &&
								UpC >= UpperBustShelfMinUp && UpC <= UpperBustShelfMaxUp &&
								LatAbsC >= TorsoHalfWidth * 0.16 &&
								FVector::DotProduct(TriN, ForwardAxis) > 0.05)
							{
								const double UpDot = FMath::Clamp(FVector::DotProduct(TriN, UpAxis), 0.0, 1.0);
								UpperBustSlopeSamplesDeg.Add(static_cast<float>(FMath::RadiansToDegrees(FMath::Asin(UpDot))));
							}
						}
					}
				}

				if (CandidateFlapTris.Num() > 0)
				{
					constexpr double FlapCellCm = 2.0;
					TMap<FInt64Vector, TArray<int32>> OutwardGrid;
					for (int32 oi = 0; oi < OutwardUnderbustTris.Num(); ++oi)
					{
						const FVector& OC = OutwardUnderbustTris[oi].Cent;
						OutwardGrid.FindOrAdd(FInt64Vector(
							FMath::FloorToInt64((OC.X - TorsoCenter.X) / FlapCellCm),
							FMath::FloorToInt64((OC.Y - TorsoCenter.Y) / FlapCellCm),
							FMath::FloorToInt64((OC.Z - TorsoCenter.Z) / FlapCellCm))).Add(oi);
					}
					for (const FUnderbustTriSample& Cand : CandidateFlapTris)
					{
						bool bCoveredByDoubleWallOuterShell = false;
						const FInt64Vector CK(
							FMath::FloorToInt64((Cand.Cent.X - TorsoCenter.X) / FlapCellCm),
							FMath::FloorToInt64((Cand.Cent.Y - TorsoCenter.Y) / FlapCellCm),
							FMath::FloorToInt64((Cand.Cent.Z - TorsoCenter.Z) / FlapCellCm));
						for (int64 dz = -1; dz <= 1 && !bCoveredByDoubleWallOuterShell; ++dz)
						{
							for (int64 dy = -1; dy <= 1 && !bCoveredByDoubleWallOuterShell; ++dy)
							{
								for (int64 dx = -1; dx <= 1 && !bCoveredByDoubleWallOuterShell; ++dx)
								{
									const TArray<int32>* Bucket = OutwardGrid.Find(CK + FInt64Vector(dx, dy, dz));
									if (!Bucket) continue;
									for (int32 oi : *Bucket)
									{
										const FUnderbustTriSample& OutT = OutwardUnderbustTris[oi];
										if (FVector::DotProduct(Cand.Norm, OutT.Norm) > -0.45) continue;
										// Point-to-triangle distance handles diagonal-flipped / coarser inner linings without
										// needing a wide centroid search that would swallow 10..25 mm folded cloth pouches!
										const FVector ClosestOnOut = FMath::ClosestPointOnTriangleToPoint(Cand.Cent, OutT.P0, OutT.P1, OutT.P2);
										const FVector Delta = ClosestOnOut - Cand.Cent;
										const double Along = FVector::DotProduct(Delta, OutT.Norm);
										if (Along >= -0.05 && Along <= 0.85)
										{
											const double TangSq = FMath::Max(0.0, Delta.SizeSquared() - Along * Along);
											if (TangSq <= 0.50 * 0.50)
											{
												bCoveredByDoubleWallOuterShell = true;
												break;
											}
										}
									}
								}
							}
						}
						if (!bCoveredByDoubleWallOuterShell)
						{
							if (Cand.bIsWaistBand)
							{
								++Report.WaistFoldedFlapCount;
							}
							else
							{
								++Report.UnderbustFoldedFlapCount;
							}
						}
					}
				}

				if (UpperBustSlopeSamplesDeg.Num() >= 6)
				{
					UpperBustSlopeSamplesDeg.Sort();
					Report.UpperBustSlopeShelfDeg = GarmentFitInternal::QuantileSorted(UpperBustSlopeSamplesDeg, 0.85f);
				}
			}

			if (BustConvexCrestSamples.Num() >= 6)
			{
				BustConvexCrestSamples.Sort();
				Report.BustConvexCrestGapP90Mm = GarmentFitInternal::QuantileSorted(BustConvexCrestSamples, 0.90f);
			}
			if (BustApexCapSamples.Num() >= 4)
			{
				BustApexCapSamples.Sort();
				Report.BustApexCapGapP50Mm = GarmentFitInternal::QuantileSorted(BustApexCapSamples, 0.50f);
				Report.BustApexCapGapP90Mm = GarmentFitInternal::QuantileSorted(BustApexCapSamples, 0.90f);
			}
			if (HipTrochanterSamples.Num() >= 6)
			{
				HipTrochanterSamples.Sort();
				Report.HipTrochanterGapP90Mm = GarmentFitInternal::QuantileSorted(HipTrochanterSamples, 0.90f);
			}
			const float GarmentBustProminenceMm = (GarmentBustLateralPeakFwd > -DBL_MAX * 0.5 && GarmentBustSternumFwd > -DBL_MAX * 0.5)
				? static_cast<float>(FMath::Max(0.0, (GarmentBustLateralPeakFwd - GarmentBustSternumFwd) * 10.0))
				: 0.0f;
			if (BodyBustProminenceMm < 12.0f &&
				Report.BustConvexCrestGapP90Mm > 22.0f &&
				GarmentBustProminenceMm > 16.0f)
			{
				Report.bDetectedFlatMorphPhantomCup = true;
			}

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
			const bool bHasVertexPoke = (Report.TotalPokeThroughVertexCount > 0);
			const bool bHasChordOnlyPoke = (!bHasVertexPoke && Report.SubTriangleChordPokeCount > 0);
			const bool bHasAnyPoke = (bHasVertexPoke || bHasChordOnlyPoke);
			const bool bIsCapeStyle = Report.AppliedGarmentStyle.Equals(TEXT("cape"), ESearchCase::IgnoreCase);
			const bool bIsRobeStyle = Report.AppliedGarmentStyle.Equals(TEXT("robe"), ESearchCase::IgnoreCase);
			const bool bGravityInvertedLooseExempt = (Report.bDetectedGravityInvertedPose && bLooseUpperDrape);
			const float BustAirBubbleLimitMm = FMath::Max(EffUpperChestMax * 1.45f, bLooseUpperDrape ? 42.0f : 32.0f);
			const bool bHasBustAirBubble = !bIsCapeStyle && !bIsRobeStyle && !bGravityInvertedLooseExempt &&
				(BustConvexCrestSamples.Num() >= 8) &&
				(Report.BustConvexCrestGapP90Mm > BustAirBubbleLimitMm);
			// Tight anterior bust-apex contact cap: even loose woven tunics hang FROM the front-most breast apex
			// and must not float 15-25+ mm off the apex peak in mid-air; under "custom" scale with caller EffUpperChestMax.
			const float ApexCapP50LimitMm = (StyleLower == TEXT("fitted"))
				? 10.0f
				: (StyleLower == TEXT("tunic") ? 14.0f : FMath::Max(14.0f, EffUpperChestMax * 0.65f));
			const float ApexCapP90LimitMm = (StyleLower == TEXT("fitted"))
				? 16.0f
				: (StyleLower == TEXT("tunic") ? 20.0f : FMath::Max(20.0f, EffUpperChestMax * 0.90f));
			const bool bHasBustApexAirBuffer = !bIsCapeStyle && !bIsRobeStyle && !bGravityInvertedLooseExempt &&
				bHasBilateralBodyApex &&
				(BustApexCapSamples.Num() >= 6) &&
				(Report.BustApexCapGapP50Mm > ApexCapP50LimitMm || Report.BustApexCapGapP90Mm > ApexCapP90LimitMm);
			const bool bHasTabletopShelf = !bIsCapeStyle && !bGravityInvertedLooseExempt &&
				(BodyBustProminenceMm >= 25.0f) &&
				(Report.UpperBustSlopeShelfDeg > 72.0f) &&
				(Report.BustConvexCrestGapP90Mm > 18.0f);
			const bool bHasUnderbustFlap = (Report.UnderbustFoldedFlapCount >= 3);
			const bool bHasWaistFoldLip = !bIsCapeStyle && !bIsRobeStyle && (Report.WaistFoldedFlapCount >= 3);
			const float HipSaddlebagLimitMm = FMath::Max(EffWaistHipsMax * 1.65f + 15.0f, 58.0f);
			const bool bHasHipSaddlebag = !bIsCapeStyle && !bIsRobeStyle &&
				(HipTrochanterSamples.Num() >= 8) &&
				(Report.HipTrochanterGapP90Mm > HipSaddlebagLimitMm);

			if (BodyGrid.Tris.Num() == 0 || Report.ZoneMetrics.Num() == 0)
			{
				Report.bPassed = false;
				Report.FailureCode = TEXT("GARMENT_NO_EVALUATED_GEOMETRY");
			}
			else if (Report.bDetectedFloatingGarment && bHasAnyPoke)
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
			else if (bHasVertexPoke)
			{
				Report.bPassed = false;
				Report.FailureCode = TEXT("GARMENT_BODY_POKE_THROUGH");
			}
			else if (bHasChordOnlyPoke)
			{
				Report.bPassed = false;
				Report.FailureCode = TEXT("GARMENT_TRIANGLE_CHORD_POKE_THROUGH");
			}
			else if (Report.bDetectedFlatMorphPhantomCup)
			{
				Report.bPassed = false;
				Report.FailureCode = TEXT("GARMENT_FLAT_MORPH_PHANTOM_CUP_TENTPOLE");
			}
			else if (bHasUnderbustFlap)
			{
				Report.bPassed = false;
				Report.FailureCode = TEXT("GARMENT_UNDERBUST_FOLDED_FLAP");
			}
			else if (bHasWaistFoldLip)
			{
				Report.bPassed = false;
				Report.FailureCode = TEXT("GARMENT_WAIST_POUCH_FOLD_LIP");
			}
			else if (bHasTabletopShelf)
			{
				Report.bPassed = false;
				Report.FailureCode = TEXT("GARMENT_UPPER_BUST_TABLETOP_SHELF");
			}
			else if (bHasBustApexAirBuffer)
			{
				Report.bPassed = false;
				Report.FailureCode = TEXT("GARMENT_BUST_APEX_AIR_BUFFER");
			}
			else if (bHasBustAirBubble)
			{
				Report.bPassed = false;
				Report.FailureCode = TEXT("GARMENT_BUST_AIR_BUBBLE_HALO");
			}
			else if (bHasHipSaddlebag)
			{
				Report.bPassed = false;
				Report.FailureCode = TEXT("GARMENT_HIP_SADDLEBAG_FLOAT");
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
					TEXT("%s vs %s | %s (%s) | CollarP90=%.1fmm ShldrP90=%.1fmm BackP90=%.1fmm ChestP90=%.1fmm UnderbustP50=%.1fmm PokeV=%d HoverV=%d"),
					*Report.GarmentComponentName,
					*Report.BodyComponentName,
					*Report.FailureCode,
					*Report.AppliedGarmentStyle,
					Report.CollarRimGapP90Mm,
					Report.ShoulderSupportP90Mm,
					Report.UpperBackP90Mm,
					Report.UpperChestP90Mm,
					Report.UnderbustDrapeP50Mm,
					Report.TotalPokeThroughVertexCount,
					Report.TotalSupportHoverVertexCount);

				if (GarmentFitInternal::RenderTailorCutawayPng(
					OptionalCutawayStripPngPath,
					*BodyGeom,
					ExtraSupportGeoms,
					*GarmentGeom,
					GarmentClearanceMm,
					GarmentIsSupport,
					GarmentUpperLimitMm,
					PokeThroughFloorMm,
					BodyBounds,
					TorsoCenter,
					TorsoHalfWidth,
					LateralAxis,
					ForwardAxis,
					UpAxis,
					RingUpOffsets,
					Footer))
				{
					Report.CutawayStripPngPath = FPaths::ConvertRelativePathToFull(OptionalCutawayStripPngPath);
				}
			}

			FitOffenders.Sort([](const FOpticsVertexOffender& A, const FOpticsVertexOffender& B)
			{
				const bool bAPoke = (A.IssueType == TEXT("POKE_THROUGH"));
				const bool bBPoke = (B.IssueType == TEXT("POKE_THROUGH"));
				if (bAPoke != bBPoke) return bAPoke;
				return A.SeverityMm > B.SeverityMm;
			});
			for (int32 i = 0; i < FMath::Min(FitOffenders.Num(), 8); ++i)
			{
				Report.TopOffenders.Add(FitOffenders[i]);
			}

			{
				TSharedRef<FJsonObject> JRoot = MakeShared<FJsonObject>();
				JRoot->SetBoolField(TEXT("passed"), Report.bPassed);
				JRoot->SetStringField(TEXT("failure_code"), Report.FailureCode);
				JRoot->SetStringField(TEXT("style"), Report.AppliedGarmentStyle);
				JRoot->SetBoolField(TEXT("auto_included_companion_face"), Report.bAutoIncludedCompanionFace);
				JRoot->SetBoolField(TEXT("detected_gravity_inverted_pose"), Report.bDetectedGravityInvertedPose);
				JRoot->SetNumberField(TEXT("detected_torso_pitch_from_up_deg"), Report.DetectedTorsoPitchFromUpDeg);
				JRoot->SetNumberField(TEXT("collar_rim_gap_p90_mm"), Report.CollarRimGapP90Mm);
				JRoot->SetNumberField(TEXT("shoulder_support_p90_mm"), Report.ShoulderSupportP90Mm);
				JRoot->SetNumberField(TEXT("upper_back_p90_mm"), Report.UpperBackP90Mm);
				JRoot->SetNumberField(TEXT("upper_chest_p90_mm"), Report.UpperChestP90Mm);
				JRoot->SetNumberField(TEXT("bust_apex_cap_gap_p50_mm"), Report.BustApexCapGapP50Mm);
				JRoot->SetNumberField(TEXT("bust_apex_cap_gap_p90_mm"), Report.BustApexCapGapP90Mm);
				JRoot->SetNumberField(TEXT("bust_convex_crest_gap_p90_mm"), Report.BustConvexCrestGapP90Mm);
				JRoot->SetNumberField(TEXT("total_poke_through_vertex_count"), Report.TotalPokeThroughVertexCount);
				JRoot->SetNumberField(TEXT("sub_triangle_chord_poke_count"), Report.SubTriangleChordPokeCount);
				TArray<TSharedPtr<FJsonValue>> JOffs;
				for (const FOpticsVertexOffender& Off : Report.TopOffenders)
				{
					TSharedRef<FJsonObject> JO = MakeShared<FJsonObject>();
					JO->SetNumberField(TEXT("vertex_index"), Off.VertexIndex);
					JO->SetStringField(TEXT("issue_type"), Off.IssueType);
					JO->SetStringField(TEXT("region"), Off.RegionName);
					JO->SetNumberField(TEXT("severity_mm"), Off.SeverityMm);
					JO->SetNumberField(TEXT("clearance_mm"), Off.SecondaryMetricMm);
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

			Report.SummaryLog = FString::Printf(
				TEXT("[AgentDataOptics — GarmentFit] %s over %s (%s%s%s) | Verdict=%s (%s) | CollarP90=%.1fmm ShldrP90=%.1fmm BackP90=%.1fmm ChestP90=%.1fmm BustApexP50=%.1fmm(P90=%.1fmm) BustCrestP90=%.1fmm HipTrochP90=%.1fmm UnderbustP50=%.1fmm%s | PokeVerts=%d ChordPokes=%d(%.1fmm) WaistFlaps=%d HoverVerts=%d Zones=%d"),
				*Report.GarmentComponentName,
				*Report.BodyComponentName,
				*Report.AppliedGarmentStyle,
				Report.bAutoIncludedCompanionFace ? TEXT("+AutoFace") : TEXT(""),
				Report.bDetectedGravityInvertedPose ? TEXT(",GravityInverted:UseExtremePose") : TEXT(""),
				Report.bPassed ? TEXT("PASS") : TEXT("FAIL"),
				*Report.FailureCode,
				Report.CollarRimGapP90Mm,
				Report.ShoulderSupportP90Mm,
				Report.UpperBackP90Mm,
				Report.UpperChestP90Mm,
				Report.BustApexCapGapP50Mm,
				Report.BustApexCapGapP90Mm,
				Report.BustConvexCrestGapP90Mm,
				Report.HipTrochanterGapP90Mm,
				Report.UnderbustDrapeP50Mm,
				Report.bDetectedUnderbustShrinkWrap ? TEXT(" [ShrinkWrapWarn]") : TEXT(""),
				Report.TotalPokeThroughVertexCount,
				Report.SubTriangleChordPokeCount,
				Report.WorstChordPokeMm,
				Report.WaistFoldedFlapCount,
				Report.TotalSupportHoverVertexCount,
				Report.ZoneMetrics.Num());

			return Report;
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
		if (!IsValid(BodyComponent) || !IsValid(GarmentComponent))
		{
			FGarmentFitReport Report;
			Report.FailureCode = TEXT("INVALID_INPUT");
			Report.SummaryLog = TEXT("[AgentDataOptics — GarmentFit] Failed: BodyComponent or GarmentComponent is null or invalid.");
			return Report;
		}
		FGCObjectScopeGuard BodyGuard(BodyComponent);
		FGCObjectScopeGuard GarmentGuard(GarmentComponent);
		FCaptureSession Session(BodyComponent->GetWorld(), FMath::Clamp(Resolution, 128, 1024));
		return GarmentFitInternal::RunGarmentFitWithSession(
			Session,
			BodyComponent,
			GarmentComponent,
			OptionalCutawayStripPngPath,
			CollarMaxP90Mm,
			ShoulderMaxP90Mm,
			UpperBackMaxP90Mm,
			UpperChestMaxP90Mm,
			PokeThroughFloorMm,
			GarmentStyle,
			OptionalAdditionalSupportComponents,
			/*bPrepareSession=*/true);
	}

	FClothSettleDeltaReport RunClothSettleDeltaOptics(
		UPrimitiveComponent* BodyComponent,
		UPrimitiveComponent* ClothComponent,
		int32 PreSettleSubsteps,
		float StepDeltaSec,
		float MaxAllowedInflationHoverDeltaMm,
		float MinExpectedFreeDrapeSagMm,
		const FString& GarmentStyle,
		const TArray<UPrimitiveComponent*>& OptionalAdditionalSupportComponents)
	{
		FClothSettleDeltaReport Report;
		if (!IsValid(BodyComponent) || !IsValid(ClothComponent))
		{
			Report.bPassed = false;
			Report.FailureCode = TEXT("INVALID_INPUT");
			Report.SummaryLog = TEXT("[AgentDataOptics — ClothSettle] Failed: BodyComponent or ClothComponent is null or invalid.");
			return Report;
		}

		FGCObjectScopeGuard BodyGuard(BodyComponent);
		FGCObjectScopeGuard ClothGuard(ClothComponent);
		TWeakObjectPtr<UPrimitiveComponent> WeakBodyComp(BodyComponent);
		TWeakObjectPtr<UPrimitiveComponent> WeakClothComp(ClothComponent);
		TArray<TWeakObjectPtr<UPrimitiveComponent>> WeakExtraSupports;
		WeakExtraSupports.Reserve(OptionalAdditionalSupportComponents.Num());
		for (UPrimitiveComponent* Extra : OptionalAdditionalSupportComponents)
		{
			if (IsValid(Extra))
			{
				WeakExtraSupports.Add(Extra);
			}
		}
		auto ResolveLiveExtraSupports = [&WeakExtraSupports]() -> TArray<UPrimitiveComponent*>
		{
			TArray<UPrimitiveComponent*> Live;
			Live.Reserve(WeakExtraSupports.Num());
			for (const TWeakObjectPtr<UPrimitiveComponent>& W : WeakExtraSupports)
			{
				if (UPrimitiveComponent* P = W.Get(); IsValid(P))
				{
					Live.Add(P);
				}
			}
			return Live;
		};
		Report.ClothComponentName = ClothComponent->GetName();

		const int32 SafeSteps = FMath::Clamp(PreSettleSubsteps, 0, 240);
		const float SafeDt = FMath::IsFinite(StepDeltaSec)
			? FMath::Clamp(StepDeltaSec, 1.0f / 240.0f, 1.0f / 15.0f)
			: (1.0f / 60.0f);
		UWorld* ClothWorld = ClothComponent->GetWorld();
		TWeakObjectPtr<UWorld> WeakClothWorld(ClothWorld);
		USkinnedMeshComponent* SkinnedCloth = Cast<USkinnedMeshComponent>(ClothComponent);
		// Resolve the component that actually owns the Chaos Cloth simulation when bound to a leader component
		// (UE 5.9 SkeletalMeshComponentPhysics.cpp:3854-3868 uses LeaderPoseComponent; ClothComponent.h:505 &
		// ClothComponent.cpp:580,633-646 use LeaderClothComponent — NOT LeaderPoseComponent! When bound with a
		// missing/wrong-type leader, UE outputs empty cloth data so we must mark bMissingBoundLeader = true.)
		UPrimitiveComponent* SimTargetComp = ClothComponent;
		bool bMissingBoundLeader = false;
		if (USkeletalMeshComponent* FollowerSkel = Cast<USkeletalMeshComponent>(ClothComponent))
		{
			if (FollowerSkel->IsClothBoundToLeaderComponent())
			{
				if (USkeletalMeshComponent* LeaderSkel = Cast<USkeletalMeshComponent>(FollowerSkel->LeaderPoseComponent.Get()); IsValid(LeaderSkel))
				{
					SimTargetComp = LeaderSkel;
				}
				else
				{
					bMissingBoundLeader = true;
				}
			}
		}
		else if (IsChaosClothComponent(ClothComponent))
		{
			if (const FBoolProperty* BindProp = CastField<FBoolProperty>(ClothComponent->GetClass()->FindPropertyByName(TEXT("bBindToLeaderComponent"))))
			{
				if (BindProp->GetPropertyValue_InContainer(ClothComponent))
				{
					UPrimitiveComponent* ResolvedChaosLeader = nullptr;
					if (const FWeakObjectProperty* LeaderClothProp = CastField<FWeakObjectProperty>(ClothComponent->GetClass()->FindPropertyByName(TEXT("LeaderClothComponent"))))
					{
						UObject* LeaderObj = LeaderClothProp->GetObjectPropertyValue_InContainer(ClothComponent);
						if (UPrimitiveComponent* LeaderPrim = Cast<UPrimitiveComponent>(LeaderObj); IsValid(LeaderPrim) && IsChaosClothComponent(LeaderPrim))
						{
							ResolvedChaosLeader = LeaderPrim;
						}
					}
					if (ResolvedChaosLeader)
					{
						SimTargetComp = ResolvedChaosLeader;
					}
					else
					{
						bMissingBoundLeader = true;
					}
				}
			}
		}
		FGCObjectScopeGuard SimTargetGuard(SimTargetComp);
		TWeakObjectPtr<UPrimitiveComponent> WeakSimClothComp(SimTargetComp);
		USkeletalMeshComponent* SkelCloth = Cast<USkeletalMeshComponent>(SimTargetComp);
		const bool bIsSimTargetChaosCloth = (!SkelCloth && IsChaosClothComponent(SimTargetComp));
		const bool bIsUnsupportedNonClothPrimitive = bMissingBoundLeader || (!SkelCloth && !bIsSimTargetChaosCloth);
		if (SafeSteps > 0 && !IsValid(ClothWorld))
		{
			Report.bPassed = false;
			Report.FailureCode = TEXT("INVALID_INPUT");
			Report.SummaryLog = TEXT("[AgentDataOptics — ClothSettle] Failed: ClothComponent has no World for requested simulation substeps.");
			return Report;
		}

#if WITH_EDITOR
		const bool bPrevUpdateClothInEditor = SkelCloth ? SkelCloth->GetUpdateClothInEditor() : false;
#endif
		const EVisibilityBasedAnimTickOption PrevVisTickOption = SkelCloth
			? SkelCloth->VisibilityBasedAnimTickOption
			: EVisibilityBasedAnimTickOption::AlwaysTickPoseAndRefreshBones;
		const bool bPrevWaitForParallelClothTask = SkelCloth ? SkelCloth->bWaitForParallelClothTask : false;
		const bool bPrevSuppressNotifies = SkelCloth ? static_cast<bool>(SkelCloth->bSuppressNotifyEventDispatch) : false;
		FScopedChaosClothSimInEditorGuard ChaosSimEditorGuard(bIsSimTargetChaosCloth ? Cast<USkinnedMeshComponent>(SimTargetComp) : nullptr);
		int32 PrevForcedLodModel = 0;
		int32 PrevPredictedLod = 0;
		float PrevMaxDistanceFactor = 0.0f;
		bool bLockedClothLod = false;
		if (SkinnedCloth)
		{
			PrevPredictedLod = SkinnedCloth->GetPredictedLODLevel();
			PrevMaxDistanceFactor = SkinnedCloth->MaxDistanceFactor;
			if (const FIntProperty* ForcedLodProp = FindFProperty<FIntProperty>(USkinnedMeshComponent::StaticClass(), TEXT("ForcedLodModel")))
			{
				PrevForcedLodModel = ForcedLodProp->GetPropertyValue_InContainer(SkinnedCloth);
			}
			else
			{
				PrevForcedLodModel = SkinnedCloth->GetForcedLOD();
			}
			// Preserve caller-forced LOD (SetForcedLOD does not update PredictedLODLevel until next tick);
			// only lock rendered LOD when LOD is currently auto (PrevForcedLodModel <= 0).
			if (PrevForcedLodModel <= 0)
			{
				const int32 LockLod = FMath::Max(0, PrevPredictedLod);
				static_cast<ILODSyncInterface*>(SkinnedCloth)->SetForceRenderedLOD(LockLod);
				SkinnedCloth->UpdateLODStatus();
				bLockedClothLod = true;
			}
		}
		bool bCreatedTempClothActors = false;

		FScopedIntCVarOverrides ScopedClothSync(/*bInFlushBeforeAndAfter=*/false);
		if (IsValid(ClothWorld))
		{
			// Disable UE 5.9 Chaos Cloth dt smoothing during deterministic settle/reset flushes so 1/240 reset
			// flushes do not silently advance ~15 ms via SmoothedDeltaTime!
			ScopedClothSync.OverrideInt(TEXT("p.ChaosCloth.UseTimeStepSmoothing"), 0);
			if (SkelCloth)
			{
				// Avoid fatal check(Task) in USkeletalMeshComponent::UpdateClothStateAndSimulate when calling
				// TickClothing outside the tick manager: keep WaitForParallelClothTask=0 & bWaitForParallelClothTask=false,
				// then synchronize explicitly via WaitForExistingParallelClothSimulation_GameThread().
				ScopedClothSync.OverrideInt(TEXT("p.ClothPhysics.WaitForParallelClothTask"), 0);
				SkelCloth->bWaitForParallelClothTask = false;
				SkelCloth->bSuppressNotifyEventDispatch = true;
#if WITH_EDITOR
				SkelCloth->SetUpdateClothInEditor(true);
#endif
				// Override VisibilityBasedAnimTickOption so offscreen/commandlet TickClothing simulates instead of calling ForceClothNextUpdateTeleportAndReset!
				SkelCloth->VisibilityBasedAnimTickOption = EVisibilityBasedAnimTickOption::AlwaysTickPoseAndRefreshBones;
				if (SkelCloth->GetClothingSimulationInteractor() == nullptr)
				{
					if (USkeletalMesh* ClothSkelMesh = SkelCloth->GetSkeletalMeshAsset();
						ClothSkelMesh && !ClothSkelMesh->IsCompiling() && ClothSkelMesh->GetMeshClothingAssets().Num() > 0 && !SkelCloth->bDisableClothSimulation)
					{
						SkelCloth->RecreateClothingActors();
						bCreatedTempClothActors = (SkelCloth->GetClothingSimulationInteractor() != nullptr);
					}
				}
			}
			else if (bIsSimTargetChaosCloth)
			{
				// UChaosClothComponent waits synchronously inside TickComponent when WaitForParallelClothTask=1
				ScopedClothSync.OverrideInt(TEXT("p.ClothPhysics.WaitForParallelClothTask"), 1);
			}
		}

		auto IsGlobalClothPhysicsEnabled = []() -> bool
		{
			const IConsoleVariable* ClothCVar = IConsoleManager::Get().FindConsoleVariable(TEXT("p.ClothPhysics"));
			return !ClothCVar || ClothCVar->GetInt() != 0;
		};
		auto IsChaosClothCompSimDisabled = [](UPrimitiveComponent* Comp, bool bCheckBlendWeight) -> bool
		{
			if (!IsValid(Comp) || !IsChaosClothComponent(Comp)) return false;
			if (UFunction* EnFn = Comp->GetClass()->FindFunctionByName(TEXT("IsSimulationEnabled")))
			{
				if (FBoolProperty* RetProp = CastField<FBoolProperty>(EnFn->GetReturnProperty()); RetProp && EnFn->ParmsSize > 0)
				{
					TArray<uint8, TInlineAllocator<16>> Parms;
					Parms.SetNumZeroed(EnFn->ParmsSize);
					Comp->ProcessEvent(EnFn, Parms.GetData());
					if (!RetProp->GetPropertyValue_InContainer(Parms.GetData())) return true;
				}
			}
			if (UFunction* SuspFn = Comp->GetClass()->FindFunctionByName(TEXT("IsSimulationSuspended")))
			{
				if (FBoolProperty* RetProp = CastField<FBoolProperty>(SuspFn->GetReturnProperty()); RetProp && SuspFn->ParmsSize > 0)
				{
					TArray<uint8, TInlineAllocator<16>> Parms;
					Parms.SetNumZeroed(SuspFn->ParmsSize);
					Comp->ProcessEvent(SuspFn, Parms.GetData());
					if (RetProp->GetPropertyValue_InContainer(Parms.GetData())) return true;
				}
			}
			if (bCheckBlendWeight)
			{
				if (const FNumericProperty* BlendProp = CastField<FNumericProperty>(Comp->GetClass()->FindPropertyByName(TEXT("BlendWeight"))))
				{
					const double BW = BlendProp->GetFloatingPointPropertyValue(BlendProp->ContainerPtrToValuePtr<void>(Comp));
					if (BW <= static_cast<double>(KINDA_SMALL_NUMBER)) return true;
				}
			}
			return false;
		};

		// UE 5.9 ClothComponent.cpp:636 & SkeletalMeshComponentPhysics.cpp:3857 apply the FOLLOWER's
		// ClothBlendWeight / BlendWeight (not the leader's) when reading leader-bound cloth data.
		bool bFollowerBlendZero = false;
		if (const USkeletalMeshComponent* FollowerSkelCheck = Cast<USkeletalMeshComponent>(ClothComponent))
		{
			bFollowerBlendZero = (FollowerSkelCheck->ClothBlendWeight <= KINDA_SMALL_NUMBER);
		}
		else if (IsChaosClothComponent(ClothComponent))
		{
			if (const FNumericProperty* BlendProp = CastField<FNumericProperty>(ClothComponent->GetClass()->FindPropertyByName(TEXT("BlendWeight"))))
			{
				const double BW = BlendProp->GetFloatingPointPropertyValue(BlendProp->ContainerPtrToValuePtr<void>(ClothComponent));
				bFollowerBlendZero = (BW <= static_cast<double>(KINDA_SMALL_NUMBER));
			}
		}

		const bool bGlobalClothEnabled = IsGlobalClothPhysicsEnabled();
		const bool bSkelClothCompiling = (SkelCloth != nullptr && SkelCloth->GetSkeletalMeshAsset() != nullptr && SkelCloth->GetSkeletalMeshAsset()->IsCompiling());
		const bool bSkelClothSimDisabled = !bGlobalClothEnabled || bIsUnsupportedNonClothPrimitive || bFollowerBlendZero ||
			((SkelCloth != nullptr) &&
			 (SkelCloth->bDisableClothSimulation ||
			  SkelCloth->IsClothingSimulationSuspended() ||
			  bSkelClothCompiling)) ||
			(bIsSimTargetChaosCloth && IsChaosClothCompSimDisabled(SimTargetComp, /*bCheckBlendWeight=*/(SimTargetComp == ClothComponent)));

		auto ResetClothToFrameZero = [&]()
		{
			UWorld* LiveWorld = WeakClothWorld.Get();
			UPrimitiveComponent* LiveSim = WeakSimClothComp.Get();
			if (!IsValid(LiveWorld) || !IsValid(LiveSim) || SafeSteps <= 0 || bSkelClothSimDisabled) return;
			constexpr float ResetFlushDt = 1.0f / 240.0f;
			if (USkeletalMeshComponent* LiveSkelCloth = Cast<USkeletalMeshComponent>(LiveSim))
			{
				if (LiveSkelCloth->GetClothingSimulationInteractor() != nullptr)
				{
					LiveSkelCloth->ForceClothNextUpdateTeleportAndReset();
					LiveSkelCloth->TickClothing(ResetFlushDt, LiveSkelCloth->ClothTickFunction);
					LiveSkelCloth->WaitForExistingParallelClothSimulation_GameThread();
					if (WeakSimClothComp.IsValid())
					{
						LiveSkelCloth->ForceClothNextUpdateTeleportAndReset();
						LiveSkelCloth->MarkRenderDynamicDataDirty();
					}
				}
			}
			else if (bIsSimTargetChaosCloth)
			{
				if (UFunction* ResetFn = LiveSim->GetClass()->FindFunctionByName(TEXT("ForceNextUpdateTeleportAndReset")))
				{
					LiveSim->ProcessEvent(ResetFn, nullptr);
					if (WeakSimClothComp.IsValid())
					{
						LiveSim->TickComponent(ResetFlushDt, LEVELTICK_All, nullptr);
					}
					if (WeakSimClothComp.IsValid())
					{
						LiveSim->ProcessEvent(ResetFn, nullptr);
					}
				}
				if (WeakSimClothComp.IsValid())
				{
					LiveSim->MarkRenderDynamicDataDirty();
				}
			}
			if (UPrimitiveComponent* LiveFollower = WeakClothComp.Get(); IsValid(LiveFollower) && LiveFollower != LiveSim)
			{
				LiveFollower->MarkRenderDynamicDataDirty();
			}
			if (WeakClothWorld.IsValid())
			{
				LiveWorld->SendAllEndOfFrameUpdates();
			}
			FlushRenderingCommands();
		};

		// Track whether cloth simulation was already live/active before this read-only audit began:
		// when true, keep the settled post-substep simulation state on exit instead of snapping settled cloth back to Frame 0!
		bool bWasClothSimAlreadyActiveBeforeCall = false;
		if (!bSkelClothSimDisabled && !bCreatedTempClothActors && IsValid(ClothWorld))
		{
			if (SkelCloth != nullptr)
			{
				const bool bEditorSimWasOn =
#if WITH_EDITOR
					bPrevUpdateClothInEditor;
#else
					false;
#endif
				bWasClothSimAlreadyActiveBeforeCall =
					(SkelCloth->GetClothingSimulationInteractor() != nullptr) &&
					(ClothWorld->IsGameWorld() || bEditorSimWasOn || SkelCloth->GetCurrentClothingData_AnyThread().Num() > 0);
			}
			else if (bIsSimTargetChaosCloth)
			{
				// UChaosClothComponent leaves PrimaryComponentTick enabled by default even when idle in Level Editor!
				// Only treat simulation as already running when IsSimulationEnabled && !IsSimulationSuspended && (GameWorld || bSimulateInEditor).
				auto ReadZeroArgBoolFn = [](UObject* Obj, const TCHAR* FnName, bool bFallback) -> bool
				{
					if (!IsValid(Obj)) return bFallback;
					if (UFunction* Fn = Obj->GetClass()->FindFunctionByName(FnName))
					{
						if (const FBoolProperty* RetP = CastField<FBoolProperty>(Fn->GetReturnProperty()); RetP && Fn->ParmsSize > 0)
						{
							TArray<uint8, TInlineAllocator<16>> Parms;
							Parms.SetNumZeroed(Fn->ParmsSize);
							Obj->ProcessEvent(Fn, Parms.GetData());
							return RetP->GetPropertyValue_InContainer(Parms.GetData());
						}
					}
					return bFallback;
				};
				const bool bSimEnabled = ReadZeroArgBoolFn(SimTargetComp, TEXT("IsSimulationEnabled"), true);
				const bool bSimSuspended = ReadZeroArgBoolFn(SimTargetComp, TEXT("IsSimulationSuspended"), false);
				bool bChaosSimInEditor = false;
				if (const FBoolProperty* SimEdP = FindFProperty<FBoolProperty>(SimTargetComp->GetClass(), TEXT("bSimulateInEditor")))
				{
					bChaosSimInEditor = SimEdP->GetPropertyValue_InContainer(SimTargetComp);
				}
				bWasClothSimAlreadyActiveBeforeCall =
					bSimEnabled && !bSimSuspended && (ClothWorld->IsGameWorld() || bChaosSimInEditor);
			}
		}

		// Restore cloth state & component flags cleanly on exit (BEFORE ScopedClothSync destructs!)
		ON_SCOPE_EXIT
		{
			UWorld* LiveWorld = WeakClothWorld.Get();
			UPrimitiveComponent* LiveSim = WeakSimClothComp.Get();
			if (IsValid(LiveWorld) && IsValid(LiveSim))
			{
				if (SafeSteps > 0 && (bCreatedTempClothActors || !bWasClothSimAlreadyActiveBeforeCall))
				{
					ResetClothToFrameZero();
				}
			}
			UPrimitiveComponent* LiveCloth = WeakClothComp.Get();
			if (IsValid(LiveCloth) && bLockedClothLod)
			{
				if (USkinnedMeshComponent* LiveSkinned = Cast<USkinnedMeshComponent>(LiveCloth))
				{
					// Restore rendered-LOD override, PredictedLODLevel, and MaxDistanceFactor directly without
					// calling UpdateLODStatus(), which would overwrite PredictedLODLevel with the close-up capture
					// LOD from MeshObject->MinDesiredLODLevel or double-apply r.SkeletalMeshLODBias.
					// MarkRenderStateDirty() + SendAllEndOfFrameUpdates() rebuilds MeshObject from these restored values.
					static_cast<ILODSyncInterface*>(LiveSkinned)->SetForceRenderedLOD(PrevForcedLodModel - 1);
					LiveSkinned->SetPredictedLODLevel(PrevPredictedLod);
					LiveSkinned->MaxDistanceFactor = PrevMaxDistanceFactor;
					LiveSkinned->MarkRenderStateDirty();
				}
			}
			LiveSim = WeakSimClothComp.Get();
			if (IsValid(LiveSim))
			{
				if (USkeletalMeshComponent* LiveSkelCloth = Cast<USkeletalMeshComponent>(LiveSim))
				{
					LiveSkelCloth->bWaitForParallelClothTask = bPrevWaitForParallelClothTask;
					LiveSkelCloth->bSuppressNotifyEventDispatch = bPrevSuppressNotifies;
#if WITH_EDITOR
					LiveSkelCloth->SetUpdateClothInEditor(bPrevUpdateClothInEditor);
#endif
					LiveSkelCloth->VisibilityBasedAnimTickOption = PrevVisTickOption;
					if (bCreatedTempClothActors)
					{
						// Releases temporary Editor cloth simulation instances when bUpdateClothInEditor is restored to false
						LiveSkelCloth->RecreateClothingActors();
					}
				}
			}
			if (bLockedClothLod || bCreatedTempClothActors)
			{
				if (UWorld* EndWorld = WeakClothWorld.Get(); IsValid(EndWorld))
				{
					EndWorld->SendAllEndOfFrameUpdates();
				}
			}
		};

		// Reset cloth to Frame 0 BEFORE measuring PreFit when SafeSteps > 0 so an already-settled actor
		// measures genuine t=0 -> t=N*dt settle delta (catching BOTH collider inflation AND frozen cloth!).
		if (SafeSteps > 0 && IsValid(WeakClothWorld.Get()) && !bSkelClothSimDisabled && !(SkelCloth && SkelCloth->GetClothingSimulationInteractor() == nullptr))
		{
			ResetClothToFrameZero();
		}
		if (!WeakBodyComp.IsValid() || !WeakClothComp.IsValid())
		{
			Report.bPassed = false;
			Report.FailureCode = TEXT("GARMENT_NO_EVALUATED_GEOMETRY");
			Report.SummaryLog = TEXT("[AgentDataOptics — ClothSettle] Failed: BodyComponent or ClothComponent became invalid during cloth reset.");
			return Report;
		}

		// Reuse a SINGLE FCaptureSession across Pre and Post measurements (eliminates 5x RecreateRenderState thrash)
		FCaptureSession Session(WeakBodyComp->GetWorld(), 256);

		const FGarmentFitReport PreFit = GarmentFitInternal::RunGarmentFitWithSession(
			Session,
			WeakBodyComp.Get(),
			WeakClothComp.Get(),
			TEXT(""),
			18.0f, 14.0f, 22.0f, 28.0f, -1.0f,
			GarmentStyle,
			ResolveLiveExtraSupports(),
			/*bPrepareSession=*/true);

		const bool bMissingClothInteractor = (SafeSteps > 0) &&
			(bSkelClothSimDisabled || (SkelCloth && SkelCloth->GetClothingSimulationInteractor() == nullptr));
		if (PreFit.FailureCode == TEXT("GARMENT_NO_EVALUATED_GEOMETRY") || PreFit.FailureCode == TEXT("INVALID_INPUT"))
		{
			Report.bPassed = false;
			if (bMissingClothInteractor)
			{
				Report.SimulatedSubsteps = 0;
				Report.bDetectedFrozenRigidCloth = true;
				Report.FailureCode = TEXT("FROZEN_RIGID_CLOTH_SIM");
				Report.SummaryLog = TEXT("[AgentDataOptics — ClothSettle] Failed: cloth simulation is disabled, unsupported, or missing a clothing interactor.");
			}
			else
			{
				Report.FailureCode = TEXT("GARMENT_NO_EVALUATED_GEOMETRY");
				Report.SummaryLog = TEXT("[AgentDataOptics — ClothSettle] Failed: Pre-settle garment fit could not read body or cloth geometry.");
			}
			return Report;
		}

		if (!WeakBodyComp.IsValid() || !WeakClothComp.IsValid())
		{
			Report.bPassed = false;
			Report.FailureCode = TEXT("GARMENT_NO_EVALUATED_GEOMETRY");
			Report.SummaryLog = TEXT("[AgentDataOptics — ClothSettle] Failed: component became invalid after pre-settle capture.");
			return Report;
		}

		// Determine anatomical UpAxis (for selecting lower 45% free-drape hem vertices) and world gravity axis
		// (for measuring physical gravity sag, even on tilted/prone/Z-flipped characters).
		FVector AnatomicalUpAxis = WeakBodyComp->GetComponentTransform().TransformVector(FVector::UpVector).GetSafeNormal();
		if (AnatomicalUpAxis.IsNearlyZero()) AnatomicalUpAxis = FVector::UpVector;
		if (WeakBodyComp->GetComponentTransform().GetScale3D().Z < 0.0)
		{
			AnatomicalUpAxis = -AnatomicalUpAxis;
		}
		if (const USkinnedMeshComponent* SkelBody = Cast<USkinnedMeshComponent>(WeakBodyComp.Get()))
		{
			FHumanoidSkeletonLandmarks Landmarks;
			ResolveHumanoidSkeletonLandmarks(SkelBody, Landmarks, /*bAllowRefPoseFallback=*/true);
			FVector TopLoc = FVector::ZeroVector;
			const bool bGotTop = Landmarks.bHasNeck
				? (TopLoc = Landmarks.NeckLoc, true)
				: (Landmarks.bHasSpineTop
					? (TopLoc = Landmarks.SpineTopLoc, true)
					: (Landmarks.bHasHead ? (TopLoc = Landmarks.HeadWorldTransform.GetLocation(), true) : false));
			if (Landmarks.bHasPelvis && bGotTop && FVector::DistSquared(TopLoc, Landmarks.PelvisLoc) > 100.0)
			{
				const FVector SkelUp = (TopLoc - Landmarks.PelvisLoc).GetSafeNormal();
				if (!SkelUp.IsNearlyZero())
				{
					AnatomicalUpAxis = SkelUp;
				}
			}
		}
		const FVector GravityUpAxis = (!IsValid(WeakClothWorld.Get()) || WeakClothWorld->GetGravityZ() <= 0.0f)
			? FVector::UpVector
			: -FVector::UpVector;
		const FTransform PreClothXf = WeakClothComp->GetComponentTransform();
		const bool bHasInvertiblePreClothXf = PreClothXf.GetScale3D().GetAbsMin() > 1.0e-4;

		TArray<int32> DrapeVertIndices;
		TArray<FVector> PreDrapeVertPositions;
		int32 PreClothVertCount = 0;
		int32 PreClothActiveLod = INDEX_NONE;
		bool bHasPreDrape = false;
		if (const FActualGpuMeshReadbackData* PreClothG = Session.GetOrReadGeometry(WeakClothComp.Get());
			PreClothG && PreClothG->WorldPositions.Num() > 0)
		{
			PreClothVertCount = PreClothG->WorldPositions.Num();
			PreClothActiveLod = PreClothG->ActiveLOD;
			double MinClothUp = DBL_MAX, MaxClothUp = -DBL_MAX;
			for (int32 i = 0; i < PreClothG->WorldPositions.Num(); ++i)
			{
				if (PreClothG->ValidSectionVertexMask.IsValidIndex(i) && !PreClothG->ValidSectionVertexMask[i]) continue;
				const FVector& P = PreClothG->WorldPositions[i];
				if (P.ContainsNaN()) continue;
				const double UpVal = FVector::DotProduct(P, AnatomicalUpAxis);
				MinClothUp = FMath::Min(MinClothUp, UpVal);
				MaxClothUp = FMath::Max(MaxClothUp, UpVal);
			}
			if (MaxClothUp > MinClothUp + 1.0)
			{
				const double DrapeUpThreshold = MinClothUp + (MaxClothUp - MinClothUp) * 0.45;
				for (int32 i = 0; i < PreClothG->WorldPositions.Num(); ++i)
				{
					if (PreClothG->ValidSectionVertexMask.IsValidIndex(i) && !PreClothG->ValidSectionVertexMask[i]) continue;
					const FVector& P = PreClothG->WorldPositions[i];
					if (P.ContainsNaN()) continue;
					const double UpVal = FVector::DotProduct(P, AnatomicalUpAxis);
					if (UpVal <= DrapeUpThreshold)
					{
						DrapeVertIndices.Add(i);
						PreDrapeVertPositions.Add(P);
					}
				}
				bHasPreDrape = (DrapeVertIndices.Num() > 0);
			}
		}

		bool bMissingOrDisabledSkelClothSim = false;
		if (IsValid(WeakClothWorld.Get()) && WeakSimClothComp.IsValid())
		{
			if (SafeSteps > 0 && (bSkelClothSimDisabled || (SkelCloth && SkelCloth->GetClothingSimulationInteractor() == nullptr)))
			{
				// Never silently report SafeSteps simulated when cloth is disabled, suspended, blended out, or missing an interactor!
				bMissingOrDisabledSkelClothSim = true;
				Report.SimulatedSubsteps = 0;
			}
			else
			{
				int32 ExecutedSubsteps = 0;
				for (int32 s = 0; s < SafeSteps; ++s)
				{
					UPrimitiveComponent* LiveSim = WeakSimClothComp.Get();
					UWorld* LiveWorld = WeakClothWorld.Get();
					if (!IsValid(LiveSim) || !IsValid(LiveWorld))
					{
						break;
					}
					TickActorNonSkeletalHelperComponents(LiveSim->GetOwner(), SafeDt);
					LiveSim = WeakSimClothComp.Get();
					LiveWorld = WeakClothWorld.Get();
					if (!IsValid(LiveSim) || !IsValid(LiveWorld))
					{
						break;
					}
					if (USkeletalMeshComponent* LiveSkelCloth = Cast<USkeletalMeshComponent>(LiveSim))
					{
						if (!IsGlobalClothPhysicsEnabled() || LiveSkelCloth->bDisableClothSimulation || LiveSkelCloth->IsClothingSimulationSuspended() || LiveSkelCloth->GetClothingSimulationInteractor() == nullptr)
						{
							bMissingOrDisabledSkelClothSim = true;
							break;
						}
						LiveSkelCloth->TickClothing(SafeDt, LiveSkelCloth->ClothTickFunction);
						LiveSkelCloth->WaitForExistingParallelClothSimulation_GameThread();
						if (!WeakSimClothComp.IsValid()) break;
						LiveSkelCloth->MarkRenderDynamicDataDirty();
					}
					else if (bIsSimTargetChaosCloth)
					{
						if (!IsGlobalClothPhysicsEnabled() || IsChaosClothCompSimDisabled(LiveSim, /*bCheckBlendWeight=*/(LiveSim == WeakClothComp.Get())))
						{
							bMissingOrDisabledSkelClothSim = true;
							break;
						}
						LiveSim->TickComponent(SafeDt, LEVELTICK_All, nullptr);
						if (!WeakSimClothComp.IsValid()) break;
						LiveSim->MarkRenderDynamicDataDirty();
					}
					else
					{
						bMissingOrDisabledSkelClothSim = true;
						break;
					}
					if (UPrimitiveComponent* LiveFollower = WeakClothComp.Get(); IsValid(LiveFollower) && LiveFollower != LiveSim)
					{
						LiveFollower->MarkRenderDynamicDataDirty();
					}
					++ExecutedSubsteps;
					if (WeakClothWorld.IsValid())
					{
						LiveWorld->SendAllEndOfFrameUpdates();
					}
				}
				if (bIsSimTargetChaosCloth && ExecutedSubsteps > 0 && WeakSimClothComp.IsValid() && WeakClothWorld.IsValid())
				{
					WeakSimClothComp->TickComponent(0.0f, LEVELTICK_All, nullptr);
					if (WeakClothWorld.IsValid())
					{
						WeakClothWorld->SendAllEndOfFrameUpdates();
					}
				}
				FlushRenderingCommands();
				Report.SimulatedSubsteps = ExecutedSubsteps;
			}
		}

		if (!WeakBodyComp.IsValid() || !WeakClothComp.IsValid())
		{
			Report.bPassed = false;
			Report.FailureCode = TEXT("GARMENT_NO_EVALUATED_GEOMETRY");
			Report.SummaryLog = TEXT("[AgentDataOptics — ClothSettle] Failed: BodyComponent or ClothComponent was destroyed during cloth simulation.");
			return Report;
		}

		// Re-prepare the shared session so GPU SkinCache dispatches fresh post-settle cloth VRAM!
		const FGarmentFitReport PostFit = GarmentFitInternal::RunGarmentFitWithSession(
			Session,
			WeakBodyComp.Get(),
			WeakClothComp.Get(),
			TEXT(""),
			18.0f, 14.0f, 22.0f, 28.0f, -1.0f,
			GarmentStyle,
			ResolveLiveExtraSupports(),
			/*bPrepareSession=*/true);

		if (PostFit.FailureCode == TEXT("GARMENT_NO_EVALUATED_GEOMETRY") || PostFit.FailureCode == TEXT("INVALID_INPUT"))
		{
			Report.bPassed = false;
			Report.FailureCode = TEXT("GARMENT_NO_EVALUATED_GEOMETRY");
			Report.SummaryLog = TEXT("[AgentDataOptics — ClothSettle] Failed: Post-settle garment fit could not read body or cloth geometry.");
			return Report;
		}

		// Compare support-zone P50 clearance strictly over the INTERSECTION of support zones present in BOTH
		// PreFit and PostFit so vertices shifting across zone Z-boundaries never create false inflation spikes.
		double MatchedPreSupportSum = 0.0;
		double MatchedPostSupportSum = 0.0;
		int32 MatchedSupportZoneCount = 0;
		for (const FGarmentZoneFitMetric& PreZ : PreFit.ZoneMetrics)
		{
			if (!PreZ.bIsSupportZone || PreZ.SampleVertexCount <= 0) continue;
			for (const FGarmentZoneFitMetric& PostZ : PostFit.ZoneMetrics)
			{
				if (PostZ.bIsSupportZone && PostZ.SampleVertexCount > 0 && PostZ.ZoneName == PreZ.ZoneName)
				{
					MatchedPreSupportSum += PreZ.P50ClearanceMm;
					MatchedPostSupportSum += PostZ.P50ClearanceMm;
					++MatchedSupportZoneCount;
					break;
				}
			}
		}
		if (MatchedSupportZoneCount > 0)
		{
			Report.PreSimSupportClearanceP50Mm = static_cast<float>(MatchedPreSupportSum / static_cast<double>(MatchedSupportZoneCount));
			Report.PostSimSupportClearanceP50Mm = static_cast<float>(MatchedPostSupportSum / static_cast<double>(MatchedSupportZoneCount));
			Report.SupportZoneClearanceDeltaMm = Report.PostSimSupportClearanceP50Mm - Report.PreSimSupportClearanceP50Mm;
		}
		else
		{
			Report.PreSimSupportClearanceP50Mm = 0.0f;
			Report.PostSimSupportClearanceP50Mm = 0.0f;
			Report.SupportZoneClearanceDeltaMm = 0.0f;
		}

		float FreeDrapeDispP75Mm = 0.0f;
		bool bMeasuredDrapeDelta = false;
		if (bHasPreDrape && WeakClothComp.IsValid())
		{
			const FTransform PostClothXf = WeakClothComp->GetComponentTransform();
			const bool bRemoveRigidDelta = bHasInvertiblePreClothXf && PostClothXf.GetScale3D().GetAbsMin() > 1.0e-4;
			if (const FActualGpuMeshReadbackData* PostG = Session.GetOrReadGeometry(WeakClothComp.Get());
				PostG && PostG->WorldPositions.Num() == PreClothVertCount && PostG->ActiveLOD == PreClothActiveLod)
			{
				double MatchedPreGravSum = 0.0;
				double PostGravSum = 0.0;
				TArray<float> DispSamplesMm;
				DispSamplesMm.Reserve(DrapeVertIndices.Num());
				int32 Cnt = 0;
				for (int32 k = 0; k < DrapeVertIndices.Num(); ++k)
				{
					const int32 VIdx = DrapeVertIndices[k];
					if (!PostG->WorldPositions.IsValidIndex(VIdx)) continue;
					if (PostG->ValidSectionVertexMask.IsValidIndex(VIdx) && !PostG->ValidSectionVertexMask[VIdx]) continue;
					const FVector& RawP = PostG->WorldPositions[VIdx];
					if (RawP.ContainsNaN()) continue;
					// Remove any rigid component transform motion between pre and post settle so rigid shifts
					// never inflate FreeDrapeDispP75Mm or hide genuinely frozen cloth.
					const FVector P = bRemoveRigidDelta
						? PreClothXf.TransformPosition(PostClothXf.InverseTransformPosition(RawP))
						: RawP;
					if (P.ContainsNaN()) continue;
					MatchedPreGravSum += FVector::DotProduct(PreDrapeVertPositions[k], GravityUpAxis);
					PostGravSum += FVector::DotProduct(P, GravityUpAxis);
					DispSamplesMm.Add(static_cast<float>(FVector::Distance(P, PreDrapeVertPositions[k]) * 10.0));
					++Cnt;
				}
				if (Cnt > 0)
				{
					const double PreMeanGrav = MatchedPreGravSum / static_cast<double>(Cnt);
					const double PostMeanGrav = PostGravSum / static_cast<double>(Cnt);
					// Positive sag = free drape moved downward (-GravityUpAxis) under world gravity
					Report.FreeDrapeSagDeltaMm = static_cast<float>((PreMeanGrav - PostMeanGrav) * 10.0);
					DispSamplesMm.Sort();
					FreeDrapeDispP75Mm = GarmentFitInternal::QuantileSorted(DispSamplesMm, 0.75f);
					bMeasuredDrapeDelta = true;
				}
			}
		}

		Report.bDetectedColliderInflationHover = (MatchedSupportZoneCount > 0) && (Report.SupportZoneClearanceDeltaMm > MaxAllowedInflationHoverDeltaMm);
		// Woven inextensible linen skirts drape radially inward with small vertical stretch; require BOTH downward sag
		// AND 3D P75 free-drape displacement to stay below MinExpectedFreeDrapeSagMm before flagging frozen cloth!
		Report.bDetectedFrozenRigidCloth = bMissingOrDisabledSkelClothSim ||
			(Report.SimulatedSubsteps > 0 && bMeasuredDrapeDelta &&
			 Report.FreeDrapeSagDeltaMm < MinExpectedFreeDrapeSagMm &&
			 FreeDrapeDispP75Mm < MinExpectedFreeDrapeSagMm);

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

		Report.TopOffenders = PostFit.TopOffenders;
		if (Report.bDetectedColliderInflationHover)
		{
			FOpticsVertexOffender Off;
			Off.IssueType = TEXT("COLLIDER_CAPSULE_INFLATION_HOVER");
			Off.RegionName = TEXT("SupportZones");
			Off.LocationCm = ClothComponent->GetComponentLocation();
			Off.SeverityMm = Report.SupportZoneClearanceDeltaMm;
			Off.SecondaryMetricMm = Report.PostSimSupportClearanceP50Mm;
			Off.Detail = FString::Printf(TEXT("Support-zone P50 clearance inflated by %+.2f mm (%.1f -> %.1f mm)."),
				Report.SupportZoneClearanceDeltaMm, Report.PreSimSupportClearanceP50Mm, Report.PostSimSupportClearanceP50Mm);
			Report.TopOffenders.Add(MoveTemp(Off));
		}
		if (Report.bDetectedFrozenRigidCloth)
		{
			FOpticsVertexOffender Off;
			Off.IssueType = TEXT("FROZEN_RIGID_CLOTH_SIM");
			Off.RegionName = TEXT("FreeDrape");
			Off.LocationCm = ClothComponent->GetComponentLocation();
			Off.SeverityMm = FMath::Max(0.0f, MinExpectedFreeDrapeSagMm - FMath::Max(Report.FreeDrapeSagDeltaMm, FreeDrapeDispP75Mm));
			Off.SecondaryMetricMm = Report.FreeDrapeSagDeltaMm;
			Off.Detail = FString::Printf(TEXT("Frozen/rigid cloth sim: sag=%.2f mm, P75 disp=%.2f mm over %d substeps."),
				Report.FreeDrapeSagDeltaMm, FreeDrapeDispP75Mm, Report.SimulatedSubsteps);
			Report.TopOffenders.Add(MoveTemp(Off));
		}
		FinalizeTopOpticsOffenders(Report.TopOffenders, 16);
		{
			TArray<FString> SettleCodes;
			if (!Report.FailureCode.IsEmpty() && Report.FailureCode != TEXT("NONE")) SettleCodes.Add(Report.FailureCode);
			const FOpticsJsonMetric Metrics[] = {
				FOpticsJsonMetric::Str(TEXT("clothComponentName"), Report.ClothComponentName),
				FOpticsJsonMetric::Number(TEXT("simulatedSubsteps"), Report.SimulatedSubsteps),
				FOpticsJsonMetric::Number(TEXT("preSimSupportClearanceP50Mm"), Report.PreSimSupportClearanceP50Mm),
				FOpticsJsonMetric::Number(TEXT("postSimSupportClearanceP50Mm"), Report.PostSimSupportClearanceP50Mm),
				FOpticsJsonMetric::Number(TEXT("supportZoneClearanceDeltaMm"), Report.SupportZoneClearanceDeltaMm),
				FOpticsJsonMetric::Number(TEXT("freeDrapeSagDeltaMm"), Report.FreeDrapeSagDeltaMm),
				FOpticsJsonMetric::Bool(TEXT("detectedColliderInflationHover"), Report.bDetectedColliderInflationHover),
				FOpticsJsonMetric::Bool(TEXT("detectedFrozenRigidCloth"), Report.bDetectedFrozenRigidCloth)
			};
			Report.SummaryJson = BuildOpticsSummaryJson(
				TEXT("RunClothSettleDeltaOptics"),
				Report.bPassed,
				Report.FailureCode.IsEmpty() ? TEXT("NONE") : Report.FailureCode,
				SettleCodes,
				Metrics,
				Report.TopOffenders,
				16);
		}

		Report.SummaryLog = FString::Printf(
			TEXT("[AgentDataOptics — ClothSettle] %s (%d substeps%s) | Verdict=%s (%s) | SupportP50: %.1fmm -> %.1fmm (Delta=%+.1fmm) | SkirtSag=%.2fmm DrapeDispP75=%.2fmm"),
			*Report.ClothComponentName,
			Report.SimulatedSubsteps,
			bMissingOrDisabledSkelClothSim ? TEXT(", cloth sim inactive/missing") : TEXT(""),
			Report.bPassed ? TEXT("PASS") : TEXT("FAIL"),
			*Report.FailureCode,
			Report.PreSimSupportClearanceP50Mm,
			Report.PostSimSupportClearanceP50Mm,
			Report.SupportZoneClearanceDeltaMm,
			Report.FreeDrapeSagDeltaMm,
			FreeDrapeDispP75Mm);

		return Report;
	}

	FGarmentDeformerAblationReport RunGarmentDeformerAblationOptics(
		UPrimitiveComponent* BodyComponent,
		UPrimitiveComponent* GarmentComponent,
		const FString& OptionalStripPngPath,
		int32 Resolution,
		float MaxAllowedDeformerPushMm,
		float MaxAllowedNormalFlipDeg,
		float MaxAllowedRescuePostClearanceMm,
		float MaxAllowedCollarRimOverPushMm)
	{
		FGarmentDeformerAblationReport Report;
		if (!IsValid(BodyComponent) || !IsValid(GarmentComponent))
		{
			Report.FailureCode = TEXT("DEFORMER_ABLATION_INVALID_INPUT");
			Report.SummaryLog = TEXT("[AgentDataOptics — DeformerAblation] Failed: BodyComponent or GarmentComponent is null.");
			return Report;
		}

		FGCObjectScopeGuard BodyGuard(BodyComponent);
		FGCObjectScopeGuard GarmentGuard(GarmentComponent);
		TWeakObjectPtr<UPrimitiveComponent> WeakBody(BodyComponent);
		TWeakObjectPtr<UPrimitiveComponent> WeakGarment(GarmentComponent);
		Report.BodyComponentName = BodyComponent->GetName();
		Report.GarmentComponentName = GarmentComponent->GetName();

		// Lock Garment rendered LOD via ILODSyncInterface::SetForceRenderedLOD (UE 5.9 SkinnedMeshComponent.cpp:4827)
		// instead of SetForcedLOD(), because SetForcedLOD() calls SetForceStreamedLOD() -> MarkRenderStateDirty()
		// which destroys FPrimitiveSceneProxy and wipes warmed FGPUSkinCache entries!
		USkinnedMeshComponent* GSkinnedInit = Cast<USkinnedMeshComponent>(WeakGarment.Get());
		const IConsoleVariable* GlobalForceLodVar = IConsoleManager::Get().FindConsoleVariable(TEXT("r.SkeletalMeshForceLOD"));
		const bool bGlobalForceLodActive = (GlobalForceLodVar != nullptr && GlobalForceLodVar->GetInt() >= 0);
		int32 PrevForcedLod = 0;
		if (GSkinnedInit)
		{
			if (const FIntProperty* ForcedLodProp = FindFProperty<FIntProperty>(USkinnedMeshComponent::StaticClass(), TEXT("ForcedLodModel")))
			{
				PrevForcedLod = ForcedLodProp->GetPropertyValue_InContainer(GSkinnedInit);
			}
			else
			{
				PrevForcedLod = GSkinnedInit->GetForcedLOD();
			}
		}
		bool bChangedForcedLod = false;
		if (GSkinnedInit)
		{
			if (!bGlobalForceLodActive)
			{
				USkinnedAsset* GAsset = GSkinnedInit->GetSkinnedAsset();
				const FSkeletalMeshRenderData* GRD = GSkinnedInit->GetSkeletalMeshRenderData();
				if (GAsset && GRD && GRD->LODRenderData.Num() > 0)
				{
					const int32 MaxLodIndex = GRD->LODRenderData.Num() - 1;
					const int32 MinLodIndex = FMath::Clamp(GSkinnedInit->ComputeMinLOD(), 0, MaxLodIndex);
					// Preserve caller's explicit ForcedLOD when already set (instead of clobbering it with a stale PredictedLODLevel).
					const int32 BaseLod = (PrevForcedLod > 0) ? (PrevForcedLod - 1) : GSkinnedInit->GetPredictedLODLevel();
					int32 EffectiveGpuLod = FMath::Clamp(BaseLod, MinLodIndex, MaxLodIndex);
					if (GSkinnedInit->GetMeshObject() != nullptr)
					{
						const bool bStreamable = GAsset->IsStreamable();
						if (bStreamable || !IStreamingManager::Get().IsRenderAssetStreamingEnabled(EStreamableRenderAssetType::SkeletalMesh))
						{
							EffectiveGpuLod = FMath::Max<int32>(EffectiveGpuLod, GRD->PendingFirstLODIdx);
						}
						if (bStreamable)
						{
							EffectiveGpuLod = FMath::Max<int32>(EffectiveGpuLod, GRD->CurrentFirstLODIdx);
						}
					}
					EffectiveGpuLod = FMath::Clamp(EffectiveGpuLod, 0, MaxLodIndex);
					const int32 DesiredForcedLod = EffectiveGpuLod + 1;
					if (PrevForcedLod != DesiredForcedLod)
					{
						static_cast<ILODSyncInterface*>(GSkinnedInit)->SetForceRenderedLOD(EffectiveGpuLod);
						bChangedForcedLod = true;
					}
				}
			}
			if (USkinnedMeshComponent* GLeader = Cast<USkinnedMeshComponent>(GSkinnedInit->LeaderPoseComponent.Get()); IsValid(GLeader))
			{
				GLeader->UpdateLODStatus();
			}
			GSkinnedInit->UpdateLODStatus();
		}
		ON_SCOPE_EXIT
		{
			if (bChangedForcedLod)
			{
				if (USkinnedMeshComponent* GRestore = Cast<USkinnedMeshComponent>(WeakGarment.Get()); IsValid(GRestore))
				{
					static_cast<ILODSyncInterface*>(GRestore)->SetForceRenderedLOD(PrevForcedLod - 1);
					if (USkinnedMeshComponent* GLeader = Cast<USkinnedMeshComponent>(GRestore->LeaderPoseComponent.Get()); IsValid(GLeader))
					{
						GLeader->UpdateLODStatus();
					}
					GRestore->UpdateLODStatus();
				}
			}
		};

		// Prepare SkinCache/follower/morph state ONCE BEFORE both CPU and GPU captures so EnsureComponentSkinCacheReady
		// cannot mutate garment bones/morphs between CpuGarmentGeom and GarmentGpu!
		TWeakObjectPtr<USkinnedMeshComponent> WeakCompanionFace = FindCompanionFaceSkinnedComponent(WeakBody.Get());
		FCaptureSession Session(WeakGarment->GetWorld(), FMath::Clamp(Resolution, 128, 1024));
		Report.bUsedHardwareRhi = Session.HasHardwareRhi();
		{
			TArray<UPrimitiveComponent*> PrepComps;
			PrepComps.Add(WeakBody.Get());
			if (WeakCompanionFace.IsValid() && WeakCompanionFace.Get() != WeakBody.Get() && WeakCompanionFace.Get() != WeakGarment.Get())
			{
				PrepComps.Add(WeakCompanionFace.Get());
			}
			if (WeakGarment.Get() != WeakBody.Get())
			{
				PrepComps.Add(WeakGarment.Get());
			}
			Session.PrepareFrameForComponents(PrepComps);
		}
		if (!WeakBody.IsValid() || !WeakGarment.IsValid())
		{
			Report.FailureCode = TEXT("DEFORMER_ABLATION_UNREADABLE_GEOMETRY");
			Report.SummaryLog = TEXT("[AgentDataOptics — DeformerAblation] Failed: Body or Garment became invalid during frame preparation.");
			return Report;
		}

		// 1. Pre-deformer CPU geometry at the exact prepared & locked LOD (includes live Chaos Cloth without GPU MeshDeformer / SceneViewExtension).
		FActualGpuMeshReadbackData CpuGarmentGeom;
		if (!ExtractActualWorldGeometryForPrimitive(WeakGarment.Get(), CpuGarmentGeom) || CpuGarmentGeom.WorldPositions.Num() == 0)
		{
			Report.FailureCode = TEXT("DEFORMER_ABLATION_UNREADABLE_GEOMETRY");
			Report.SummaryLog = TEXT("[AgentDataOptics — DeformerAblation] Failed: Unable to extract pre-deformer CPU geometry.");
			return Report;
		}

		// 2. Post-deformer live GPU FGPUSkinCache geometry at the exact same prepared & locked LOD (Body + companion Face strictly BEFORE Garment).
		const FActualGpuMeshReadbackData* BodyGpu = nullptr;
		const FActualGpuMeshReadbackData* GarmentGpu = nullptr;
		const FActualGpuMeshReadbackData* FaceGpu = nullptr;
		if (!DispatchAndReadBodyBeforeGarmentGpuGeometry(
			Session,
			WeakBody.Get(),
			WeakGarment.Get(),
			WeakCompanionFace.Get(),
			BodyGpu,
			GarmentGpu,
			&FaceGpu,
			/*bPrepareSession=*/false) ||
			!BodyGpu || !GarmentGpu || BodyGpu->WorldPositions.Num() == 0 || GarmentGpu->WorldPositions.Num() == 0)
		{
			Report.FailureCode = TEXT("DEFORMER_ABLATION_UNREADABLE_GEOMETRY");
			Report.SummaryLog = TEXT("[AgentDataOptics — DeformerAblation] Failed: Unable to read live Body/Garment geometry.");
			return Report;
		}
		if (!WeakBody.IsValid() || !WeakGarment.IsValid())
		{
			Report.FailureCode = TEXT("DEFORMER_ABLATION_UNREADABLE_GEOMETRY");
			Report.SummaryLog = TEXT("[AgentDataOptics — DeformerAblation] Failed: Body or Garment became invalid during GPU capture.");
			return Report;
		}
		if (CpuGarmentGeom.ActiveLOD != GarmentGpu->ActiveLOD ||
			CpuGarmentGeom.bVerticesInRenderOrder != GarmentGpu->bVerticesInRenderOrder ||
			CpuGarmentGeom.WorldPositions.Num() != GarmentGpu->WorldPositions.Num())
		{
			Report.FailureCode = TEXT("DEFORMER_ABLATION_UNREADABLE_GEOMETRY");
			Report.SummaryLog = FString::Printf(
				TEXT("[AgentDataOptics — DeformerAblation] Failed: CPU vs GPU vertex layout mismatch (CPU LOD=%d RenderOrder=%d V=%d vs GPU LOD=%d RenderOrder=%d V=%d)."),
				CpuGarmentGeom.ActiveLOD, CpuGarmentGeom.bVerticesInRenderOrder ? 1 : 0, CpuGarmentGeom.WorldPositions.Num(),
				GarmentGpu->ActiveLOD, GarmentGpu->bVerticesInRenderOrder ? 1 : 0, GarmentGpu->WorldPositions.Num());
			return Report;
		}

		// Build signed-clearance BodyGrid (Body + auto companion Face), excluding MetaHuman M_Hide / Face internal shells
		GarmentFitInternal::FBodyTriGrid BodyGrid;
		FBox BodyBounds(ForceInit);
		for (const FVector& P : BodyGpu->WorldPositions)
		{
			if (!P.ContainsNaN()) BodyBounds += P;
		}
		if (FaceGpu)
		{
			for (const FVector& P : FaceGpu->WorldPositions)
			{
				if (!P.ContainsNaN()) BodyBounds += P;
			}
		}
		const double BodyHeight = BodyBounds.IsValid ? FMath::Max(BodyBounds.GetSize().Z, 20.0) : 165.0;
		TBitArray<> AblBodyHiddenMask;
		const bool bHasAblBodyHidden = BodyGpu->bVerticesInRenderOrder &&
			BuildExcludedHiddenMaterialVertexMask(WeakBody.Get(), BodyGpu->ActiveLOD, AblBodyHiddenMask, /*bIsCompanionFaceMesh=*/false) &&
			(AblBodyHiddenMask.Num() == BodyGpu->WorldPositions.Num());
		if (!bHasAblBodyHidden) AblBodyHiddenMask.Empty();
		BodyGrid.Build(*BodyGpu, FMath::Clamp(BodyHeight / 32.0, 2.0, 8.0), bHasAblBodyHidden ? &AblBodyHiddenMask : nullptr);
		if (FaceGpu && FaceGpu->Indices.Num() >= 3)
		{
			TBitArray<> AblFaceHiddenMask;
			const bool bHasAblFaceHidden = FaceGpu->bVerticesInRenderOrder && WeakCompanionFace.IsValid() &&
				BuildExcludedHiddenMaterialVertexMask(WeakCompanionFace.Get(), FaceGpu->ActiveLOD, AblFaceHiddenMask, /*bIsCompanionFaceMesh=*/true) &&
				(AblFaceHiddenMask.Num() == FaceGpu->WorldPositions.Num());
			if (!bHasAblFaceHidden) AblFaceHiddenMask.Empty();
			BodyGrid.AddMesh(*FaceGpu, bHasAblFaceHidden ? &AblFaceHiddenMask : nullptr);
		}

		const FIntrinsicCharacterFrame Frame = DeriveIntrinsicCharacterFrame(Cast<USkinnedMeshComponent>(WeakBody.Get()), true);
		const FVector Origin = Frame.bDerivedFromSkeleton ? Frame.Origin : (BodyBounds.IsValid ? BodyBounds.GetCenter() : FVector::ZeroVector);

		// Resolve skeleton-landmark-anchored bilateral breast apexes (immune to headless MetaHuman Body bounds!)
		FAnatomicalBustRegion BustRegion;
		ResolveAnatomicalBustRegion(Cast<USkinnedMeshComponent>(WeakBody.Get()), *BodyGpu, FaceGpu, Frame, BustRegion);
		const double CollarNeckUp = BustRegion.bValid ? BustRegion.CollarUp : (BodyHeight * 0.30);
		const double BustApexCapRadiusSq = BustRegion.bValid ? FMath::Square(BustRegion.BustApexCapRadiusCm) : (3.5 * 3.5);
		const float SafeRescuePostClrMm = FMath::Max(MaxAllowedRescuePostClearanceMm, 1.0f);

		const int32 NumCommon = GarmentGpu->WorldPositions.Num();
		const bool bStandaloneHeadlessNeckFilter = (FaceGpu == nullptr);

		// Identify collar/neckline open-boundary rim vertices AND their 1-ring bevel neighbors via 27-neighbor
		// welding so localized neckline bevel slides (e.g. 16 mm sideways collar push with 0 deg normal flip)
		// are caught by MaxAllowedCollarRimOverPushMm instead of hiding beneath the global 25 mm AirOver gate!
		TBitArray<> CollarRimVertMask(false, NumCommon);
		if (CpuGarmentGeom.Indices.Num() >= 3)
		{
			TArray<int32> GOrigToWelded;
			TArray<FVector> GWeldedPts;
			GarmentFitInternal::WeldMeshPositions27Neighbor(CpuGarmentGeom, Origin, 0.05, GOrigToWelded, GWeldedPts);
			auto MakeEdgeKey = [](int32 A, int32 B) -> uint64
			{
				const uint32 Lo = static_cast<uint32>(FMath::Min(A, B));
				const uint32 Hi = static_cast<uint32>(FMath::Max(A, B));
				return (static_cast<uint64>(Lo) << 32) | Hi;
			};
			TMap<uint64, int32> EdgeInc;
			EdgeInc.Reserve(CpuGarmentGeom.Indices.Num());
			for (int32 t = 0; t + 2 < CpuGarmentGeom.Indices.Num(); t += 3)
			{
				const int32 I0 = static_cast<int32>(CpuGarmentGeom.Indices[t]);
				const int32 I1 = static_cast<int32>(CpuGarmentGeom.Indices[t + 1]);
				const int32 I2 = static_cast<int32>(CpuGarmentGeom.Indices[t + 2]);
				if (!GOrigToWelded.IsValidIndex(I0) || !GOrigToWelded.IsValidIndex(I1) || !GOrigToWelded.IsValidIndex(I2)) continue;
				const int32 W0 = GOrigToWelded[I0], W1 = GOrigToWelded[I1], W2 = GOrigToWelded[I2];
				if (W0 == INDEX_NONE || W1 == INDEX_NONE || W2 == INDEX_NONE || W0 == W1 || W1 == W2 || W2 == W0) continue;
				++EdgeInc.FindOrAdd(MakeEdgeKey(W0, W1));
				++EdgeInc.FindOrAdd(MakeEdgeKey(W1, W2));
				++EdgeInc.FindOrAdd(MakeEdgeKey(W2, W0));
			}
			const double NeckBandMinUp = BustRegion.bValid ? BustRegion.BustApexUp : (CollarNeckUp - 16.0);
			const double NeckBandMaxLat = BustRegion.bValid ? (BustRegion.TorsoHalfWidthCm * 0.85) : 16.0;
			TSet<int32> CollarBoundaryWelded;
			for (const TPair<uint64, int32>& KV : EdgeInc)
			{
				if (KV.Value != 1) continue;
				const int32 WA = static_cast<int32>(KV.Key >> 32);
				const int32 WB = static_cast<int32>(KV.Key & 0xFFFFFFFFu);
				auto InNeckRim = [&](int32 W) -> bool
				{
					if (!GWeldedPts.IsValidIndex(W)) return false;
					const FVector Rel = GWeldedPts[W] - Origin;
					const double U = FVector::DotProduct(Rel, Frame.UpAxis);
					const double LA = FMath::Abs(FVector::DotProduct(Rel, Frame.LeftAxis));
					return (U >= NeckBandMinUp && LA <= NeckBandMaxLat);
				};
				if (InNeckRim(WA)) CollarBoundaryWelded.Add(WA);
				if (InNeckRim(WB)) CollarBoundaryWelded.Add(WB);
			}
			// Expand by 1 topological ring to cover inner/outer V-neck bevel vertices immediately adjacent to the rim
			TSet<int32> CollarOneRingWelded = CollarBoundaryWelded;
			if (CollarBoundaryWelded.Num() > 0)
			{
				for (int32 t = 0; t + 2 < CpuGarmentGeom.Indices.Num(); t += 3)
				{
					const int32 I0 = static_cast<int32>(CpuGarmentGeom.Indices[t]);
					const int32 I1 = static_cast<int32>(CpuGarmentGeom.Indices[t + 1]);
					const int32 I2 = static_cast<int32>(CpuGarmentGeom.Indices[t + 2]);
					if (!GOrigToWelded.IsValidIndex(I0) || !GOrigToWelded.IsValidIndex(I1) || !GOrigToWelded.IsValidIndex(I2)) continue;
					const int32 W0 = GOrigToWelded[I0], W1 = GOrigToWelded[I1], W2 = GOrigToWelded[I2];
					if (CollarBoundaryWelded.Contains(W0) || CollarBoundaryWelded.Contains(W1) || CollarBoundaryWelded.Contains(W2))
					{
						if (W0 != INDEX_NONE) CollarOneRingWelded.Add(W0);
						if (W1 != INDEX_NONE) CollarOneRingWelded.Add(W1);
						if (W2 != INDEX_NONE) CollarOneRingWelded.Add(W2);
					}
				}
				for (int32 v = 0; v < NumCommon; ++v)
				{
					if (GOrigToWelded.IsValidIndex(v) && CollarOneRingWelded.Contains(GOrigToWelded[v]))
					{
						CollarRimVertMask[v] = true;
					}
				}
			}
		}
		TArray<float> DispMmList;
		DispMmList.Reserve(NumCommon);
		TArray<float> PreApexClearMm, PostApexClearMm;
		TArray<float> PerVertDispMm;
		PerVertDispMm.Init(0.0f, GarmentGpu->WorldPositions.Num());
		TArray<FOpticsVertexOffender> AblOffenders;
		AblOffenders.Reserve(32);

		for (int32 v = 0; v < NumCommon; ++v)
		{
			if (GarmentGpu->ValidSectionVertexMask.IsValidIndex(v) && !GarmentGpu->ValidSectionVertexMask[v]) continue;
			if (CpuGarmentGeom.ValidSectionVertexMask.IsValidIndex(v) && !CpuGarmentGeom.ValidSectionVertexMask[v]) continue;
			const FVector& PreP = CpuGarmentGeom.WorldPositions[v];
			const FVector& PostP = GarmentGpu->WorldPositions[v];
			if (PreP.ContainsNaN() || PostP.ContainsNaN()) continue;

			++Report.ComparedVertexCount;
			const float DispMm = static_cast<float>(FVector::Distance(PreP, PostP) * 10.0);
			if (FMath::IsFinite(DispMm))
			{
				PerVertDispMm[v] = DispMm;
				DispMmList.Add(DispMm);
				Report.MaxDeformerDisplacementMm = FMath::Max(Report.MaxDeformerDisplacementMm, DispMm);
				if (DispMm >= 0.25f)
				{
					++Report.DeformedVertexCount;
				}
			}

			float FlipDeg = 0.0f;
			if (CpuGarmentGeom.WorldNormals.IsValidIndex(v) && GarmentGpu->WorldNormals.IsValidIndex(v))
			{
				const FVector PreN = CpuGarmentGeom.WorldNormals[v].GetSafeNormal();
				const FVector PostN = GarmentGpu->WorldNormals[v].GetSafeNormal();
				if (!PreN.IsNearlyZero() && !PostN.IsNearlyZero())
				{
					FlipDeg = static_cast<float>(FMath::RadiansToDegrees(
						FMath::Acos(FMath::Clamp(FVector::DotProduct(PreN, PostN), -1.0, 1.0))));
					Report.MaxDeformerNormalFlipDeg = FMath::Max(Report.MaxDeformerNormalFlipDeg, FlipDeg);
					if (FlipDeg >= 105.0f)
					{
						++Report.DeformerInvertedNormalCount;
					}
				}
			}

			float PreClear = 0.0f, PostClear = 0.0f;
			bool bPreOpen = false, bPostOpen = false;
			FVector PreClosest = PreP, PostClosest = PostP;
			const bool bGotPre = BodyGrid.QuerySignedClearanceMm(PreP, PreClear, 4, &bPreOpen, &PreClosest) && FMath::IsFinite(PreClear);
			const bool bGotPost = BodyGrid.QuerySignedClearanceMm(PostP, PostClear, 4, &bPostOpen, &PostClosest) && FMath::IsFinite(PostClear);
			const bool bSkipPreNeckRim = bStandaloneHeadlessNeckFilter && bPreOpen &&
				FVector::DotProduct(PreP - Origin, Frame.UpAxis) >= CollarNeckUp - 2.5 &&
				FVector::DotProduct(PreP - PreClosest, Frame.UpAxis) > 0.20;
			const bool bSkipPostNeckRim = bStandaloneHeadlessNeckFilter && bPostOpen &&
				FVector::DotProduct(PostP - Origin, Frame.UpAxis) >= CollarNeckUp - 2.5 &&
				FVector::DotProduct(PostP - PostClosest, Frame.UpAxis) > 0.20;
			if (bGotPre && !bSkipPreNeckRim && PreClear < -1.0f) ++Report.PreDeformerPokeVertexCount;
			const bool bIsPostPoke = (bGotPost && !bSkipPostNeckRim && PostClear < -1.0f);
			if (bIsPostPoke) ++Report.PostDeformerPokeVertexCount;

			// Separate legitimate pre-deformer burial rescue (e.g. PreClr=-27mm armpit LBS shear -> PostClr=+2mm seated)
			// from excessive air-gap over-push (pushing already-outside cloth, overshooting far past skin, or tangential
			// explosion!) using a continuous rescue budget with zero binary cliff at -1.0 mm.
			bool bVertexBurialRescue = false;
			float AirGapPushMm = 0.0f;
			if (FMath::IsFinite(DispMm) && DispMm >= 0.25f)
			{
				const float BurialDepthMm = (bGotPre && PreClear < 0.0f) ? -PreClear : 0.0f;
				const float RescueBudgetMm = BurialDepthMm + FMath::SmoothStep(0.0f, 1.0f, BurialDepthMm) * SafeRescuePostClrMm;
				const float PostOvershootMm = (bGotPre && bGotPost && PreClear < 0.0f)
					? FMath::Max(0.0f, PostClear - SafeRescuePostClrMm)
					: 0.0f;
				AirGapPushMm = FMath::Max(FMath::Max(0.0f, DispMm - RescueBudgetMm), PostOvershootMm);
				if (bGotPre && bGotPost && PreClear < -1.0f && PostClear >= -0.5f && PostClear <= SafeRescuePostClrMm && DispMm <= RescueBudgetMm)
				{
					bVertexBurialRescue = true;
					++Report.BurialRescueVertexCount;
					Report.MaxBurialRescueDisplacementMm = FMath::Max(Report.MaxBurialRescueDisplacementMm, DispMm);
				}
				else
				{
					if (AirGapPushMm > Report.MaxAirGapOverPushMm)
					{
						Report.MaxAirGapOverPushMm = AirGapPushMm;
					}
					if (MaxAllowedDeformerPushMm > 0.0f && AirGapPushMm > MaxAllowedDeformerPushMm)
					{
						++Report.AirGapOverPushVertexCount;
					}
					if (CollarRimVertMask.IsValidIndex(v) && CollarRimVertMask[v])
					{
						Report.MaxCollarRimOverPushMm = FMath::Max(Report.MaxCollarRimOverPushMm, AirGapPushMm);
						if (MaxAllowedCollarRimOverPushMm > 0.0f && AirGapPushMm > MaxAllowedCollarRimOverPushMm)
						{
							++Report.CollarRimOverPushVertexCount;
						}
					}
				}
			}

			const bool bIsCollarRimOverPush = (!bVertexBurialRescue && CollarRimVertMask.IsValidIndex(v) && CollarRimVertMask[v] &&
				MaxAllowedCollarRimOverPushMm > 0.0f && AirGapPushMm > MaxAllowedCollarRimOverPushMm);
			if (bIsPostPoke || FlipDeg >= 75.0f || bIsCollarRimOverPush || DispMm >= 12.0f)
			{
				const FVector RelPostO = PostP - Origin;
				const double UO = FVector::DotProduct(RelPostO, Frame.UpAxis);
				const double LO = FVector::DotProduct(RelPostO, Frame.LeftAxis);
				const double FO = FVector::DotProduct(RelPostO, Frame.FwdAxis);
				FOpticsVertexOffender Off;
				Off.VertexIndex = v;
				Off.LocationCm = PostP;
				Off.bIsBurialRescue = bVertexBurialRescue;
				if (bIsPostPoke)
				{
					Off.IssueType = TEXT("RESIDUAL_POKE");
					Off.SeverityMm = -PostClear;
				}
				else if (FlipDeg >= 75.0f)
				{
					Off.IssueType = TEXT("NORMAL_FLIP");
					Off.SeverityMm = FlipDeg;
				}
				else if (bIsCollarRimOverPush)
				{
					Off.IssueType = TEXT("COLLAR_RIM_OVERPUSH");
					Off.SeverityMm = AirGapPushMm;
				}
				else if (bVertexBurialRescue)
				{
					Off.IssueType = TEXT("BURIAL_RESCUE");
					Off.SeverityMm = DispMm;
				}
				else
				{
					Off.IssueType = TEXT("AIR_GAP_OVERPUSH");
					Off.SeverityMm = AirGapPushMm;
				}
				Off.SecondaryMetricMm = bGotPost ? PostClear : 0.0f;
				Off.RegionName = bIsCollarRimOverPush
					? TEXT("CollarRim")
					: ((BustRegion.bValid && UO >= BustRegion.UnderbustUp && UO <= BustRegion.CollarUp && FO > 0.0 && FMath::Abs(LO) <= BustRegion.TorsoHalfWidthCm * 0.92)
						? TEXT("Bust")
						: ((BustRegion.bValid && FMath::Abs(LO) > BustRegion.TorsoHalfWidthCm * 0.85 && UO >= BustRegion.UnderbustUp - 6.0) ? TEXT("AxillaOrSleeve") : TEXT("Garment")));
				Off.Detail = FString::Printf(
					TEXT("v=%d %s Disp=%.2fmm PreClr=%.2fmm PostClr=%.2fmm Flip=%.1fdeg Rel(L=%.1f,F=%.1f,U=%.1f) World=(%.1f,%.1f,%.1f)"),
					v, *Off.IssueType, DispMm, PreClear, PostClear, FlipDeg, LO, FO, UO, PostP.X, PostP.Y, PostP.Z);
				AblOffenders.Add(MoveTemp(Off));
			}

			const FVector RelPost = PostP - Origin;
			const double U = FVector::DotProduct(RelPost, Frame.UpAxis);
			const double F = FVector::DotProduct(RelPost, Frame.FwdAxis);
			const double L = FVector::DotProduct(RelPost, Frame.LeftAxis);
			bool bInBustApexCap = false;
			if (BustRegion.bValid && BustRegion.bHasBilateralApex && F > 0.0)
			{
				const double D2L = FMath::Square(U - BustRegion.LeftApexUp) + FMath::Square(L - BustRegion.LeftApexLat);
				const double D2R = FMath::Square(U - BustRegion.RightApexUp) + FMath::Square(L - BustRegion.RightApexLat);
				bInBustApexCap = (D2L <= BustApexCapRadiusSq || D2R <= BustApexCapRadiusSq);
			}
			else if (BustRegion.bValid && F > 0.0)
			{
				bInBustApexCap = (FMath::Abs(U - BustRegion.BustApexUp) <= 3.5 && FMath::Abs(FMath::Abs(L) - BustRegion.BustApexLatHalfSepCm) <= 4.0);
			}
			if (bInBustApexCap)
			{
				if (bGotPre) PreApexClearMm.Add(PreClear);
				if (bGotPost) PostApexClearMm.Add(PostClear);
			}
		}

		AblOffenders.Sort([](const FOpticsVertexOffender& A, const FOpticsVertexOffender& B)
		{
			auto GetPri = [](const FOpticsVertexOffender& O) -> int32
			{
				if (O.IssueType == TEXT("RESIDUAL_POKE")) return 4;
				if (O.IssueType == TEXT("NORMAL_FLIP")) return 3;
				if (O.IssueType == TEXT("COLLAR_RIM_OVERPUSH")) return 2;
				return O.bIsBurialRescue ? 0 : 1;
			};
			const int32 PriA = GetPri(A);
			const int32 PriB = GetPri(B);
			if (PriA != PriB) return PriA > PriB;
			return A.SeverityMm > B.SeverityMm;
		});
		for (int32 i = 0; i < FMath::Min(AblOffenders.Num(), 8); ++i)
		{
			Report.TopOffenders.Add(AblOffenders[i]);
		}

		if (DispMmList.Num() > 0)
		{
			DispMmList.Sort();
			Report.P95DeformerDisplacementMm = GarmentFitInternal::QuantileSorted(DispMmList, 0.95f);
		}
		if (PreApexClearMm.Num() >= 2)
		{
			PreApexClearMm.Sort();
			Report.BustApexPreDeformerGapMm = GarmentFitInternal::QuantileSorted(PreApexClearMm, 0.50f);
		}
		if (PostApexClearMm.Num() >= 2)
		{
			PostApexClearMm.Sort();
			Report.BustApexPostDeformerGapMm = GarmentFitInternal::QuantileSorted(PostApexClearMm, 0.50f);
		}
		Report.bDetectedActiveGpuDeformer = (Report.bUsedHardwareRhi && GarmentGpu->bReadFromGpuVram && Report.MaxDeformerDisplacementMm >= 0.25f);

		if (Report.PostDeformerPokeVertexCount > 0)
		{
			Report.bPassed = false;
			Report.FailureCode = TEXT("DEFORMER_RESIDUAL_POKE_THROUGH");
		}
		else if (Report.DeformerInvertedNormalCount >= 3 ||
			(MaxAllowedNormalFlipDeg > 0.0f && Report.MaxDeformerNormalFlipDeg > MaxAllowedNormalFlipDeg && Report.MaxDeformerDisplacementMm >= 1.0f))
		{
			Report.bPassed = false;
			Report.FailureCode = TEXT("DEFORMER_SHADING_NORMAL_INVERSION");
		}
		else if (MaxAllowedDeformerPushMm > 0.0f && Report.MaxAirGapOverPushMm > MaxAllowedDeformerPushMm)
		{
			Report.bPassed = false;
			Report.FailureCode = TEXT("DEFORMER_EXCESSIVE_GPU_PUSH_OFFSET");
		}
		else if (MaxAllowedCollarRimOverPushMm > 0.0f && Report.MaxCollarRimOverPushMm > MaxAllowedCollarRimOverPushMm)
		{
			Report.bPassed = false;
			Report.FailureCode = TEXT("DEFORMER_COLLAR_RIM_OVERPUSH");
		}
		else
		{
			Report.bPassed = true;
			Report.FailureCode = TEXT("NONE");
		}

		if (!OptionalStripPngPath.IsEmpty())
		{
			const int32 PanelRes = FMath::Clamp(Resolution, 192, 768);
			const int32 HeaderH = 30;
			const int32 FooterH = 44;
			const int32 CanvasW = PanelRes * 4;
			const int32 CanvasH = HeaderH + PanelRes + FooterH;
			TArray<FColor> Canvas;
			Canvas.Init(FColor(18, 20, 26, 255), CanvasW * CanvasH);
			for (int32 y = 0; y < HeaderH; ++y)
				for (int32 x = 0; x < CanvasW; ++x)
					Canvas[y * CanvasW + x] = FColor(28, 32, 40, 255);

			FBox GBox(ForceInit);
			for (const FVector& P : GarmentGpu->WorldPositions) if (!P.ContainsNaN()) GBox += P;
			const FVector Center = GBox.IsValid ? GBox.GetCenter() : Origin;
			const double HalfSpan = GBox.IsValid ? FMath::Max(GBox.GetExtent().GetMax() * 1.15, 25.0) : 60.0;
			const double PxPerCm = static_cast<double>(PanelRes - 20) / (2.0 * HalfSpan);

			auto PlotCloud = [&](int32 PanelIdx, const FActualGpuMeshReadbackData& Mesh, bool bSideView, bool bColorByDisp)
			{
				const int32 X0 = PanelIdx * PanelRes;
				const int32 CX = X0 + PanelRes / 2;
				const int32 CY = HeaderH + PanelRes / 2;
				const FVector HAxis = bSideView ? Frame.FwdAxis : Frame.LeftAxis;
				for (int32 v = 0; v < Mesh.WorldPositions.Num(); ++v)
				{
					if (Mesh.ValidSectionVertexMask.IsValidIndex(v) && !Mesh.ValidSectionVertexMask[v]) continue;
					const FVector Rel = Mesh.WorldPositions[v] - Center;
					if (Rel.ContainsNaN()) continue;
					const int32 PX = FMath::Clamp(CX + FMath::RoundToInt(FVector::DotProduct(Rel, HAxis) * PxPerCm), X0 + 3, X0 + PanelRes - 4);
					const int32 PY = FMath::Clamp(CY - FMath::RoundToInt(FVector::DotProduct(Rel, Frame.UpAxis) * PxPerCm), HeaderH + 3, HeaderH + PanelRes - 4);
					FColor Col(95, 195, 240, 255);
					if (bColorByDisp && PerVertDispMm.IsValidIndex(v))
					{
						const float T = FMath::Clamp(PerVertDispMm[v] / FMath::Max(MaxAllowedDeformerPushMm * 0.6f, 8.0f), 0.0f, 1.0f);
						Col = FColor(
							static_cast<uint8>(FMath::Lerp(60.0f, 255.0f, T)),
							static_cast<uint8>(FMath::Lerp(150.0f, 70.0f, T)),
							static_cast<uint8>(FMath::Lerp(245.0f, 55.0f, T)),
							255);
					}
					else if (!bColorByDisp && &Mesh == BodyGpu)
					{
						Col = FColor(175, 128, 102, 255);
					}
					for (int32 dy = -1; dy <= 1; ++dy)
						for (int32 dx = -1; dx <= 1; ++dx)
							Canvas[(PY + dy) * CanvasW + (PX + dx)] = Col;
				}
			};

			PlotCloud(0, *BodyGpu, false, false);
			PlotCloud(0, CpuGarmentGeom, false, false);
			PlotCloud(1, *BodyGpu, false, false);
			PlotCloud(1, *GarmentGpu, false, true);
			PlotCloud(2, *BodyGpu, true, false);
			PlotCloud(2, *GarmentGpu, true, true);
			// Panel 4: side pre-vs-post overlay (cyan = pre CPU, orange/red = post GPU)
			PlotCloud(3, *BodyGpu, true, false);
			PlotCloud(3, CpuGarmentGeom, true, false);
			PlotCloud(3, *GarmentGpu, true, true);

			for (int32 p = 0; p < 4; ++p)
			{
				DrawRectOutline(Canvas, CanvasW, CanvasH, p * PanelRes, HeaderH, (p + 1) * PanelRes - 1, HeaderH + PanelRes - 1, FColor(56, 64, 78, 255), 1);
			}
			DrawBitmapText(Canvas, CanvasW, CanvasH, TEXT("1: PRE-DEFORMER CPU"), 8, 8, FColor(220, 230, 242, 255), 1);
			DrawBitmapText(Canvas, CanvasW, CanvasH, TEXT("2: POST-DEFORMER FRONT"), PanelRes + 8, 8, FColor(255, 210, 120, 255), 1);
			DrawBitmapText(Canvas, CanvasW, CanvasH, TEXT("3: POST-DEFORMER SIDE"), PanelRes * 2 + 8, 8, FColor(255, 150, 100, 255), 1);
			DrawBitmapText(Canvas, CanvasW, CanvasH, TEXT("4: CPU VS GPU OVERLAY"), PanelRes * 3 + 8, 8, FColor(120, 235, 255, 255), 1);

			const FString Footer = FString::Printf(
				TEXT("DEFORMER ABLATION %s (%s) | MAX=%.1fMM P95=%.1fMM DEF_V=%d | APEX=%.1f->%.1fMM | POKE=%d->%d | NFLIP=%.1fDEG(%d)"),
				Report.bPassed ? TEXT("PASS") : TEXT("FAIL"),
				*Report.FailureCode,
				Report.MaxDeformerDisplacementMm,
				Report.P95DeformerDisplacementMm,
				Report.DeformedVertexCount,
				Report.BustApexPreDeformerGapMm,
				Report.BustApexPostDeformerGapMm,
				Report.PreDeformerPokeVertexCount,
				Report.PostDeformerPokeVertexCount,
				Report.MaxDeformerNormalFlipDeg,
				Report.DeformerInvertedNormalCount);
			DrawBitmapText(Canvas, CanvasW, CanvasH, Footer, 10, HeaderH + PanelRes + 14,
				Report.bPassed ? FColor(84, 232, 136, 255) : FColor(255, 96, 96, 255), 1);

			const FString FullPath = FPaths::ConvertRelativePathToFull(OptionalStripPngPath);
			IFileManager::Get().MakeDirectory(*FPaths::GetPath(FullPath), true);
			if (SaveColorBufferToPng(FullPath, CanvasW, CanvasH, Canvas))
			{
				Report.DiagnosticStripPngPath = FullPath;
			}
		}

		{
			TSharedRef<FJsonObject> JRoot = MakeShared<FJsonObject>();
			JRoot->SetBoolField(TEXT("passed"), Report.bPassed);
			JRoot->SetBoolField(TEXT("used_hardware_rhi"), Report.bUsedHardwareRhi);
			JRoot->SetBoolField(TEXT("detected_active_gpu_deformer"), Report.bDetectedActiveGpuDeformer);
			JRoot->SetStringField(TEXT("failure_code"), Report.FailureCode);
			JRoot->SetNumberField(TEXT("compared_vertex_count"), Report.ComparedVertexCount);
			JRoot->SetNumberField(TEXT("deformed_vertex_count"), Report.DeformedVertexCount);
			JRoot->SetNumberField(TEXT("max_deformer_displacement_mm"), Report.MaxDeformerDisplacementMm);
			JRoot->SetNumberField(TEXT("p95_deformer_displacement_mm"), Report.P95DeformerDisplacementMm);
			JRoot->SetNumberField(TEXT("max_air_gap_over_push_mm"), Report.MaxAirGapOverPushMm);
			JRoot->SetNumberField(TEXT("max_burial_rescue_displacement_mm"), Report.MaxBurialRescueDisplacementMm);
			JRoot->SetNumberField(TEXT("burial_rescue_vertex_count"), Report.BurialRescueVertexCount);
			JRoot->SetNumberField(TEXT("air_gap_over_push_vertex_count"), Report.AirGapOverPushVertexCount);
			JRoot->SetNumberField(TEXT("max_collar_rim_over_push_mm"), Report.MaxCollarRimOverPushMm);
			JRoot->SetNumberField(TEXT("collar_rim_over_push_vertex_count"), Report.CollarRimOverPushVertexCount);
			JRoot->SetNumberField(TEXT("bust_apex_pre_deformer_gap_mm"), Report.BustApexPreDeformerGapMm);
			JRoot->SetNumberField(TEXT("bust_apex_post_deformer_gap_mm"), Report.BustApexPostDeformerGapMm);
			JRoot->SetNumberField(TEXT("pre_deformer_poke_vertex_count"), Report.PreDeformerPokeVertexCount);
			JRoot->SetNumberField(TEXT("post_deformer_poke_vertex_count"), Report.PostDeformerPokeVertexCount);
			JRoot->SetNumberField(TEXT("max_deformer_normal_flip_deg"), Report.MaxDeformerNormalFlipDeg);
			JRoot->SetNumberField(TEXT("deformer_inverted_normal_count"), Report.DeformerInvertedNormalCount);
			TArray<TSharedPtr<FJsonValue>> JOffs;
			for (const FOpticsVertexOffender& Off : Report.TopOffenders)
			{
				TSharedRef<FJsonObject> JO = MakeShared<FJsonObject>();
				JO->SetNumberField(TEXT("vertex_index"), Off.VertexIndex);
				JO->SetStringField(TEXT("issue_type"), Off.IssueType);
				JO->SetStringField(TEXT("region"), Off.RegionName);
				JO->SetBoolField(TEXT("is_burial_rescue"), Off.bIsBurialRescue);
				JO->SetNumberField(TEXT("severity_mm"), Off.SeverityMm);
				JO->SetNumberField(TEXT("post_clearance_mm"), Off.SecondaryMetricMm);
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

		Report.SummaryLog = FString::Printf(
			TEXT("[AgentDataOptics — DeformerAblation] %s (%s) RHI=%s Active=%d | MaxPush=%.2fmm(AirOver=%.2fmm,CollarOver=%.2fmm/%dV,Rescue=%.2fmm/%dV) P95=%.2fmm DefVerts=%d/%d | BustApexGap=%.1f->%.1fmm | Poke=%d->%d | MaxNormFlip=%.1fdeg(Inv=%d)"),
			Report.bPassed ? TEXT("PASS") : TEXT("FAIL"),
			*Report.FailureCode,
			Report.bUsedHardwareRhi ? TEXT("HardwareGPU") : TEXT("SoftwareCPU"),
			Report.bDetectedActiveGpuDeformer ? 1 : 0,
			Report.MaxDeformerDisplacementMm,
			Report.MaxAirGapOverPushMm,
			Report.MaxCollarRimOverPushMm,
			Report.CollarRimOverPushVertexCount,
			Report.MaxBurialRescueDisplacementMm,
			Report.BurialRescueVertexCount,
			Report.P95DeformerDisplacementMm,
			Report.DeformedVertexCount,
			Report.ComparedVertexCount,
			Report.BustApexPreDeformerGapMm,
			Report.BustApexPostDeformerGapMm,
			Report.PreDeformerPokeVertexCount,
			Report.PostDeformerPokeVertexCount,
			Report.MaxDeformerNormalFlipDeg,
			Report.DeformerInvertedNormalCount);
		return Report;
	}
}
