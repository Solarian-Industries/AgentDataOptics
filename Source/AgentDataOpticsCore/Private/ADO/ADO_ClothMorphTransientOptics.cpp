// Copyright 2026 Solarian Industries LLC. All Rights Reserved.
// Pure-C++ Dynamic Morph-Expansion vs Chaos Cloth MaxDistance Sphere-Center Inversion ("Volcano Crater"),
// Meridian Tether Choke, Per-Substep Collider Ramp Anti-Tunneling & Two-Phase Transient Settle Optics Lens
// (ZERO UHT macros, ZERO ChaosCloth plugin link dependency, vendor-safe via ADO_NS / ADO_API).

#include "ADO/ADO_ClothMorphTransientOptics.h"

#if ADO_WITH_CLOTH_MORPH_TRANSIENT_OPTICS

#include "ADO/ADO_OpticsShared.h"
#include "ADO/ADO_PngStrip.h"
#include "ADO/ADO_RhiGuards.h"

#include "Animation/AnimInstance.h"
#include "Animation/MorphTarget.h"
#include "Animation/Skeleton.h"
#include "AnimationRuntime.h"
#include "ClothCollisionSource.h"
#include "ClothLODData.h"
#include "ClothPhysicalMeshData.h"
#include "ClothTetherData.h"
#include "ClothingAsset.h"
#include "ClothingSimulationInterface.h"
#include "ClothingSystemRuntimeTypes.h"
#include "Components/SkeletalMeshComponent.h"
#include "Components/SkinnedMeshComponent.h"
#include "Dom/JsonObject.h"
#include "Engine/SkeletalMesh.h"
#include "Engine/SkinnedAsset.h"
#include "Engine/World.h"
#include "HAL/FileManager.h"
#include "Misc/App.h"
#include "Misc/Paths.h"
#include "Misc/ScopeExit.h"
#include "PhysicsEngine/BodySetup.h"
#include "PhysicsEngine/PhysicsAsset.h"
#include "PhysicsEngine/SkeletalBodySetup.h"
#include "PointWeightMap.h"
#include "RHI.h"
#include "ReferenceSkeleton.h"
#include "SceneInterface.h"
#include "Rendering/SkeletalMeshLODRenderData.h"
#include "Rendering/SkeletalMeshRenderData.h"
#include "Rendering/SkinWeightVertexBuffer.h"
#include "Serialization/JsonSerializer.h"
#include "Serialization/JsonWriter.h"
#include "UObject/UnrealType.h"

#if WITH_EDITOR
#include "MeshDescription.h"
#include "Rendering/SkeletalMeshLODModel.h"
#include "Rendering/SkeletalMeshModel.h"
#include "SkeletalMeshAttributes.h"
#endif

namespace ADO_NS
{
	namespace ClothMorphTransientInternal
	{
		struct FBodySurfaceData
		{
			int32 ActiveLOD = 0;
			TArray<FVector3f> Positions;
			TArray<FVector3f> Normals;
			TArray<uint32> Indices;
			TBitArray<> ValidVertMask;
		};

		enum class EExpandedPrimKind : uint8
		{
			Sphere,
			Capsule,
			Box
		};

		struct FExpandedColliderPrim
		{
			EExpandedPrimKind Kind = EExpandedPrimKind::Sphere;
			FName BoneName = NAME_None;
			FVector CenterOrA = FVector::ZeroVector;
			FVector EndB = FVector::ZeroVector;
			float RadiusA = 0.0f;
			float RadiusB = 0.0f;
			FTransform BoxTransform = FTransform::Identity;
			FVector BoxHalfExtents = FVector::ZeroVector;
		};

		static FIntVector QuantizeCell3f(const FVector3f& P, float CellSize)
		{
			const float Inv = 1.0f / FMath::Max(CellSize, 1.0e-3f);
			return FIntVector(
				FMath::FloorToInt32(P.X * Inv),
				FMath::FloorToInt32(P.Y * Inv),
				FMath::FloorToInt32(P.Z * Inv));
		}

		static FVector ClosestPointOnTri3D(const FVector& P, const FVector& A, const FVector& B, const FVector& C)
		{
			const FVector AB = B - A;
			const FVector AC = C - A;
			const FVector AP = P - A;
			const double D1 = FVector::DotProduct(AB, AP);
			const double D2 = FVector::DotProduct(AC, AP);
			if (D1 <= 0.0 && D2 <= 0.0) return A;

			const FVector BP = P - B;
			const double D3 = FVector::DotProduct(AB, BP);
			const double D4 = FVector::DotProduct(AC, BP);
			if (D3 >= 0.0 && D4 <= D3) return B;

			const double VC = D1 * D4 - D3 * D2;
			if (VC <= 0.0 && D1 >= 0.0 && D3 <= 0.0)
			{
				const double Den = D1 - D3;
				return A + AB * ((FMath::Abs(Den) > 1.0e-12) ? (D1 / Den) : 0.0);
			}

			const FVector CP = P - C;
			const double D5 = FVector::DotProduct(AB, CP);
			const double D6 = FVector::DotProduct(AC, CP);
			if (D6 >= 0.0 && D5 <= D6) return C;

			const double VB = D5 * D2 - D1 * D6;
			if (VB <= 0.0 && D2 >= 0.0 && D6 <= 0.0)
			{
				const double Den = D2 - D6;
				return A + AC * ((FMath::Abs(Den) > 1.0e-12) ? (D2 / Den) : 0.0);
			}

			const double VA = D3 * D6 - D5 * D4;
			if (VA <= 0.0 && (D4 - D3) >= 0.0 && (D5 - D6) >= 0.0)
			{
				const double Den = (D4 - D3) + (D5 - D6);
				return B + (C - B) * ((FMath::Abs(Den) > 1.0e-12) ? ((D4 - D3) / Den) : 0.0);
			}

			const double Sum = VA + VB + VC;
			if (FMath::Abs(Sum) <= 1.0e-12) return A;
			const double Inv = 1.0 / Sum;
			return A + AB * (VB * Inv) + AC * (VC * Inv);
		}

		struct FBodyTriSpatialGrid
		{
			struct FTriEntry
			{
				int32 I0 = 0;
				int32 I1 = 0;
				int32 I2 = 0;
				FVector OutwardNormal = FVector::UpVector;
			};

			double CellSize = 4.0;
			TArray<FTriEntry> Tris;
			TMap<FIntVector, TArray<int32>> Buckets;

			FIntVector ToCell(const FVector& P) const
			{
				const double Inv = 1.0 / FMath::Max(CellSize, 0.25);
				return FIntVector(
					FMath::FloorToInt32(static_cast<float>(P.X * Inv)),
					FMath::FloorToInt32(static_cast<float>(P.Y * Inv)),
					FMath::FloorToInt32(static_cast<float>(P.Z * Inv)));
			}

			void Build(const TArray<FVector3f>& Pos, const TArray<FVector3f>& VNorms, const TArray<uint32>& Indices)
			{
				Tris.Reset();
				Buckets.Reset();
				const int32 NumV = Pos.Num();
				for (int32 i = 0; i + 2 < Indices.Num(); i += 3)
				{
					const uint32 u0 = Indices[i], u1 = Indices[i + 1], u2 = Indices[i + 2];
					if (u0 >= static_cast<uint32>(NumV) || u1 >= static_cast<uint32>(NumV) || u2 >= static_cast<uint32>(NumV)) continue;
					const FVector P0(Pos[u0]), P1(Pos[u1]), P2(Pos[u2]);
					if (P0.ContainsNaN() || P1.ContainsNaN() || P2.ContainsNaN() ||
						P0.GetAbsMax() > 1.0e6 || P1.GetAbsMax() > 1.0e6 || P2.GetAbsMax() > 1.0e6)
					{
						continue;
					}
					FVector Cross = FVector::CrossProduct(P2 - P0, P1 - P0);
					const double Len = Cross.Size();
					if (Len <= 1.0e-7) continue;
					FVector FN = Cross / Len;
					if (VNorms.Num() == NumV)
					{
						const FVector AvgVN = FVector(VNorms[u0] + VNorms[u1] + VNorms[u2]);
						if (!AvgVN.IsNearlyZero() && FVector::DotProduct(FN, AvgVN) < 0.0)
						{
							FN = -FN;
						}
					}
					FBox B(ForceInit);
					B += P0; B += P1; B += P2;
					const FIntVector CMin = ToCell(B.Min);
					const FIntVector CMax = ToCell(B.Max);
					if ((CMax.X - CMin.X) > 24 || (CMax.Y - CMin.Y) > 24 || (CMax.Z - CMin.Z) > 24) continue;

					const int32 TIdx = Tris.Add({ static_cast<int32>(u0), static_cast<int32>(u1), static_cast<int32>(u2), FN });
					for (int32 cz = CMin.Z; cz <= CMax.Z; ++cz)
					{
						for (int32 cy = CMin.Y; cy <= CMax.Y; ++cy)
						{
							for (int32 cx = CMin.X; cx <= CMax.X; ++cx)
							{
								Buckets.FindOrAdd(FIntVector(cx, cy, cz)).Add(TIdx);
							}
						}
					}
				}
			}

			bool QueryClosestSurfacePoint(
				const TArray<FVector3f>& Pos,
				const TArray<FVector3f>& VNorms,
				const FVector& QueryPt,
				double SearchRadiusCm,
				FVector& OutClosestPt,
				FVector& OutSurfaceNormal,
				double& OutSignedClearanceCm,
				int32* OutClosestTriIdx = nullptr) const
			{
				if (OutClosestTriIdx) *OutClosestTriIdx = INDEX_NONE;
				if (Tris.Num() == 0 || QueryPt.ContainsNaN()) return false;
				const int32 CellRad = FMath::Clamp(FMath::CeilToInt32(static_cast<float>(SearchRadiusCm / CellSize)), 1, 6);
				const FIntVector Center = ToCell(QueryPt);
				double BestD2 = SearchRadiusCm * SearchRadiusCm;
				int32 BestTri = INDEX_NONE;
				FVector BestPt = FVector::ZeroVector;

				for (int32 dz = -CellRad; dz <= CellRad; ++dz)
				{
					for (int32 dy = -CellRad; dy <= CellRad; ++dy)
					{
						for (int32 dx = -CellRad; dx <= CellRad; ++dx)
						{
							const TArray<int32>* List = Buckets.Find(Center + FIntVector(dx, dy, dz));
							if (!List) continue;
							for (const int32 TIdx : *List)
							{
								const FTriEntry& T = Tris[TIdx];
								const FVector CP = ClosestPointOnTri3D(QueryPt, FVector(Pos[T.I0]), FVector(Pos[T.I1]), FVector(Pos[T.I2]));
								const double D2 = FVector::DistSquared(QueryPt, CP);
								if (D2 < BestD2)
								{
									BestD2 = D2;
									BestTri = TIdx;
									BestPt = CP;
								}
							}
						}
					}
				}
				if (BestTri == INDEX_NONE) return false;

				const FTriEntry& Win = Tris[BestTri];
				FVector SmoothN = Win.OutwardNormal;
				if (VNorms.Num() == Pos.Num())
				{
					const FVector A(Pos[Win.I0]), B(Pos[Win.I1]), C(Pos[Win.I2]);
					const FVector Bary = FMath::ComputeBaryCentric2D(BestPt, A, B, C);
					const FVector InterpN =
						FVector(VNorms[Win.I0]) * Bary.X +
						FVector(VNorms[Win.I1]) * Bary.Y +
						FVector(VNorms[Win.I2]) * Bary.Z;
					if (!InterpN.IsNearlyZero())
					{
						SmoothN = InterpN.GetSafeNormal();
						if (FVector::DotProduct(SmoothN, Win.OutwardNormal) < 0.0)
						{
							SmoothN = -SmoothN;
						}
					}
				}
				OutClosestPt = BestPt;
				OutSurfaceNormal = SmoothN;
				if (OutClosestTriIdx) *OutClosestTriIdx = BestTri;
				const FVector Diff = QueryPt - BestPt;
				const double Dist = Diff.Size();
				const double Sign = (FVector::DotProduct(Diff, SmoothN) >= 0.0) ? 1.0 : -1.0;
				OutSignedClearanceCm = Sign * Dist;
				return true;
			}

			bool TrisShare3DVertex(const TArray<FVector3f>& Pos, int32 TriA, int32 TriB) const
			{
				if (!Tris.IsValidIndex(TriA) || !Tris.IsValidIndex(TriB)) return false;
				const int32 VA[3] = { Tris[TriA].I0, Tris[TriA].I1, Tris[TriA].I2 };
				const int32 VB[3] = { Tris[TriB].I0, Tris[TriB].I1, Tris[TriB].I2 };
				for (int32 a = 0; a < 3; ++a)
				{
					for (int32 b = 0; b < 3; ++b)
					{
						constexpr float SeamWeldTolSq = 0.03f * 0.03f; // 0.3 mm UV/sewing-seam weld tolerance
						if (VA[a] == VB[b] || FVector3f::DistSquared(Pos[VA[a]], Pos[VB[b]]) <= SeamWeldTolSq)
						{
							return true;
						}
					}
				}
				return false;
			}

			// Ray-triangle intersection along Origin + s * UnitDir (s in [-MaxBackCm, MaxFwdCm]).
			// - When bPreferNearestPositive is true (static non-expanding skin contact preview), returns the nearest forward
			//   outward exit (smallest SParam > 0), stopping early if the ray crosses open air (> AirGapBarrierCm) into an
			//   inward-facing limb entry before any outward exit.
			// - When bStopAtForwardOpenAirBarrier is true (body skin tracing), computes exact enclosing solid winding depth
			//   at Origin via the minimum forward Dyck-path prefix sum and stops when the ray is in free space (InsideDepth == 0)
			//   and encounters an inward-facing entry beyond AirGapBarrierCm — unless OptionalArrivedOverhangFilter confirms
			//   both the entry and its closing exit belong to a local morphed surface patch that slid/rotated/drooped in front
			//   of an outside cloth particle.
			bool TraceOutwardSurfaceAlongRay(
				const TArray<FVector3f>& Pos,
				const FVector& Origin,
				const FVector& UnitDir,
				double MaxBackCm,
				double MaxFwdCm,
				double& OutHitProjCm,
				FVector& OutHitPoint,
				double AirGapBarrierCm = 0.20,
				bool bStopAtForwardOpenAirBarrier = false,
				bool bPreferNearestPositive = false,
				const TArray<FVector3f>* OptionalBasePos = nullptr,
				FVector* OutHitBasePoint = nullptr,
				bool* OutHasHitBasePoint = nullptr,
				int32* OutHitTriIdx = nullptr,
				TFunctionRef<bool(int32 /*TriIdx*/, double /*HitSParam*/, const FVector& /*HitBasePt*/, bool /*bIsClosingExit*/)>* OptionalArrivedOverhangFilter = nullptr,
				double* OutOpenAirBarrierSParam = nullptr) const
			{
				if (OutHitBasePoint) *OutHitBasePoint = FVector::ZeroVector;
				if (OutHasHitBasePoint) *OutHasHitBasePoint = false;
				if (OutHitTriIdx) *OutHitTriIdx = INDEX_NONE;
				if (OutOpenAirBarrierSParam) *OutOpenAirBarrierSParam = DBL_MAX;
				if (Tris.Num() == 0 || UnitDir.IsNearlyZero()) return false;
				const bool bHasBaseCorresp = (OptionalBasePos != nullptr && OptionalBasePos->Num() == Pos.Num());
				FBox SweepBox(ForceInit);
				SweepBox += (Origin - UnitDir * MaxBackCm);
				SweepBox += (Origin + UnitDir * MaxFwdCm);
				SweepBox = SweepBox.ExpandBy(0.5);

				const FIntVector CMin = ToCell(SweepBox.Min);
				const FIntVector CMax = ToCell(SweepBox.Max);
				if ((CMax.X - CMin.X) > 24 || (CMax.Y - CMin.Y) > 24 || (CMax.Z - CMin.Z) > 24) return false;

				struct FRaySlabHit
				{
					double SParam = 0.0;
					double FacingDot = 0.0;
					int32 TriIdx = INDEX_NONE;
					FVector BasePt = FVector::ZeroVector;
					bool bHasBase = false;
					bool bDeepInterior = true;
				};
				TArray<FRaySlabHit, TInlineAllocator<16>> Hits;
				TSet<int32> TestedTris;
				for (int32 cz = CMin.Z; cz <= CMax.Z; ++cz)
				{
					for (int32 cy = CMin.Y; cy <= CMax.Y; ++cy)
					{
						for (int32 cx = CMin.X; cx <= CMax.X; ++cx)
						{
							const TArray<int32>* List = Buckets.Find(FIntVector(cx, cy, cz));
							if (!List) continue;
							for (const int32 TIdx : *List)
							{
								bool bAlready = false;
								TestedTris.Add(TIdx, &bAlready);
								if (bAlready) continue;

								const FTriEntry& T = Tris[TIdx];
								const double FacingDot = FVector::DotProduct(T.OutwardNormal, UnitDir);
								if (!bStopAtForwardOpenAirBarrier && !bPreferNearestPositive && FacingDot < 0.15)
								{
									continue;
								}
								// Symmetric +-1e-4 grazing floor so every entered closed volume pairs 1:1 with its exit in winding depth
								if (FMath::Abs(FacingDot) <= 1.0e-4)
								{
									continue;
								}

								const FVector V0(Pos[T.I0]), V1(Pos[T.I1]), V2(Pos[T.I2]);
								const FVector E1 = V1 - V0;
								const FVector E2 = V2 - V0;
								const FVector H = FVector::CrossProduct(UnitDir, E2);
								const double Det = FVector::DotProduct(E1, H);
								if (FMath::Abs(Det) <= 1.0e-8) continue;
								const double InvDet = 1.0 / Det;
								const FVector SVec = Origin - V0;
								const double U = InvDet * FVector::DotProduct(SVec, H);
								if (U < -1.0e-6 || U > 1.000001) continue;
								const FVector Q = FVector::CrossProduct(SVec, E1);
								const double V = InvDet * FVector::DotProduct(UnitDir, Q);
								if (V < -1.0e-6 || (U + V) > 1.000001) continue;

								const double SParam = InvDet * FVector::DotProduct(E2, Q);
								if (SParam < -MaxBackCm || SParam > MaxFwdCm) continue;
								if (bPreferNearestPositive && SParam <= 0.0) continue;

								const bool bDeepInterior = (U > 1.0e-5 && V > 1.0e-5 && (U + V) < 0.99999);
								FVector InterpBase = FVector::ZeroVector;
								bool bValidBase = false;
								if (bHasBaseCorresp)
								{
									const double W0 = 1.0 - U - V;
									InterpBase =
										FVector((*OptionalBasePos)[T.I0]) * W0 +
										FVector((*OptionalBasePos)[T.I1]) * U +
										FVector((*OptionalBasePos)[T.I2]) * V;
									bValidBase = !InterpBase.ContainsNaN();
								}

								Hits.Add({ SParam, FacingDot, TIdx, InterpBase, bValidBase, bDeepInterior });
							}
						}
					}
				}
				if (Hits.Num() == 0) return false;

				Hits.Sort([](const FRaySlabHit& A, const FRaySlabHit& B)
				{
					if (A.SParam != B.SParam)
					{
						return A.SParam < B.SParam;
					}
					return A.TriIdx < B.TriIdx;
				});

				// 2.0 mm default shell-seam merge floor: bridges coincident modular body/overlay shells while stopping across
				// narrow (>= 2.5 mm) open-air axillary and inter-thigh gaps.
				const double AirBarrierCm = FMath::Max(0.15, AirGapBarrierCm);

				if (!bStopAtForwardOpenAirBarrier && !bPreferNearestPositive)
				{
					for (int32 i = Hits.Num() - 1; i >= 0; --i)
					{
						if (Hits[i].FacingDot >= 0.15)
						{
							OutHitProjCm = Hits[i].SParam;
							OutHitPoint = Origin + UnitDir * Hits[i].SParam;
							if (OutHitBasePoint && Hits[i].bHasBase) *OutHitBasePoint = Hits[i].BasePt;
							if (OutHasHitBasePoint) *OutHasHitBasePoint = Hits[i].bHasBase;
							if (OutHitTriIdx) *OutHitTriIdx = Hits[i].TriIdx;
							return true;
						}
					}
					return false;
				}

				// Reduce Hits in 0.01 cm (0.1 mm) SParam clusters: folds m EXITs to max FacingDot and n ENTERs to min FacingDot,
				// and cancels any m-EXIT + n-ENTER shared-silhouette-vertex graze fan order-invariantly without touching deep
				// interior crossings on thin two-wall folds.
				TArray<FRaySlabHit, TInlineAllocator<16>> MergedHits;
				int32 ClusterStart = 0;
				while (ClusterStart < Hits.Num())
				{
					int32 ClusterEnd = ClusterStart + 1;
					while (ClusterEnd < Hits.Num() && (Hits[ClusterEnd].SParam - Hits[ClusterStart].SParam) <= 0.01)
					{
						++ClusterEnd;
					}

					bool bHasClusterExit = false, bHasClusterEnter = false;
					bool bAnyExitDeep = false, bAnyEnterDeep = false;
					FRaySlabHit BestClusterExit, BestClusterEnter;
					for (int32 k = ClusterStart; k < ClusterEnd; ++k)
					{
						const FRaySlabHit& H = Hits[k];
						if (H.FacingDot > 0.0)
						{
							bAnyExitDeep = bAnyExitDeep || H.bDeepInterior;
							if (!bHasClusterExit || H.FacingDot > BestClusterExit.FacingDot)
							{
								BestClusterExit = H;
								bHasClusterExit = true;
							}
						}
						else
						{
							bAnyEnterDeep = bAnyEnterDeep || H.bDeepInterior;
							if (!bHasClusterEnter || H.FacingDot < BestClusterEnter.FacingDot)
							{
								BestClusterEnter = H;
								bHasClusterEnter = true;
							}
						}
					}
					if (bHasClusterExit) BestClusterExit.bDeepInterior = bAnyExitDeep;
					if (bHasClusterEnter) BestClusterEnter.bDeepInterior = bAnyEnterDeep;

					if (bHasClusterExit && !bHasClusterEnter)
					{
						MergedHits.Add(BestClusterExit);
					}
					else if (bHasClusterEnter && !bHasClusterExit)
					{
						MergedHits.Add(BestClusterEnter);
					}
					else if (bHasClusterExit && bHasClusterEnter)
					{
						bool bSharedSilhouetteGraze = false;
						if (!bAnyExitDeep && !bAnyEnterDeep)
						{
							for (int32 a = ClusterStart; a < ClusterEnd && !bSharedSilhouetteGraze; ++a)
							{
								if (Hits[a].FacingDot <= 0.0) continue;
								for (int32 b = ClusterStart; b < ClusterEnd; ++b)
								{
									if (Hits[b].FacingDot > 0.0) continue;
									if (TrisShare3DVertex(Pos, Hits[a].TriIdx, Hits[b].TriIdx))
									{
										bSharedSilhouetteGraze = true;
										break;
									}
								}
							}
						}
						if (!bSharedSilhouetteGraze)
						{
							const bool bExitFirst = (BestClusterExit.SParam != BestClusterEnter.SParam)
								? (BestClusterExit.SParam < BestClusterEnter.SParam)
								: (BestClusterExit.TriIdx < BestClusterEnter.TriIdx);
							if (bExitFirst)
							{
								MergedHits.Add(BestClusterExit);
								MergedHits.Add(BestClusterEnter);
							}
							else
							{
								MergedHits.Add(BestClusterEnter);
								MergedHits.Add(BestClusterExit);
							}
						}
					}
					ClusterStart = ClusterEnd;
				}
				if (MergedHits.Num() == 0) return false;

				// Exact enclosing solid winding depth at Origin (s = 0) via minimum forward Dyck-path prefix sum:
				// immune to MaxBackCm truncation behind Origin and immune to trailing unclosed entries near MaxFwdCm.
				int32 FwdPrefix = 0;
				int32 MinFwdPrefix = 0;
				const FRaySlabHit* LastBackHit = nullptr;
				const FRaySlabHit* FirstFwdHit = nullptr;
				for (const FRaySlabHit& Hit : MergedHits)
				{
					if (Hit.SParam <= 0.0)
					{
						LastBackHit = &Hit;
						continue;
					}
					if (!FirstFwdHit)
					{
						FirstFwdHit = &Hit;
					}
					FwdPrefix += (Hit.FacingDot < 0.0) ? 1 : -1;
					MinFwdPrefix = FMath::Min(MinFwdPrefix, FwdPrefix);
				}
				int32 InsideDepth = -MinFwdPrefix;
				// If Origin sits between a local exit at s <= 0 and a forward limb entry across open air (> AirBarrierCm),
				// clamp InsideDepth = 0 so unclosed single-sided submeshes on distant limbs (e.g. open fingernails) cannot leak depth.
				if (LastBackHit && LastBackHit->FacingDot > 0.0 &&
					FirstFwdHit && FirstFwdHit->FacingDot < 0.0 &&
					FirstFwdHit->SParam > AirBarrierCm &&
					(FirstFwdHit->SParam - LastBackHit->SParam) > AirBarrierCm)
				{
					InsideDepth = 0;
				}

				if (bPreferNearestPositive)
				{
					for (const FRaySlabHit& Hit : MergedHits)
					{
						if (Hit.SParam <= 0.0) continue;
						if (Hit.FacingDot < 0.0)
						{
							if (bStopAtForwardOpenAirBarrier && InsideDepth <= 0 && Hit.SParam > AirBarrierCm)
							{
								if (OutOpenAirBarrierSParam) *OutOpenAirBarrierSParam = Hit.SParam;
								return false;
							}
							++InsideDepth;
							continue;
						}
						InsideDepth = FMath::Max(0, InsideDepth - 1);
						if (Hit.FacingDot >= 0.12 && (!bStopAtForwardOpenAirBarrier || InsideDepth == 0))
						{
							OutHitProjCm = Hit.SParam;
							OutHitPoint = Origin + UnitDir * Hit.SParam;
							if (OutHitBasePoint && Hit.bHasBase) *OutHitBasePoint = Hit.BasePt;
							if (OutHasHitBasePoint) *OutHasHitBasePoint = Hit.bHasBase;
							if (OutHitTriIdx) *OutHitTriIdx = Hit.TriIdx;
							return true;
						}
					}
					return false;
				}

				auto CanCrossArrivedLocalOverhangAt = [&](int32 EnterIdx) -> bool
				{
					if (!OptionalArrivedOverhangFilter || !MergedHits.IsValidIndex(EnterIdx)) return false;
					const FRaySlabHit& EnterH = MergedHits[EnterIdx];
					if (!EnterH.bHasBase || !(*OptionalArrivedOverhangFilter)(EnterH.TriIdx, EnterH.SParam, EnterH.BasePt, /*bIsClosingExit=*/false))
					{
						return false;
					}
					// Require a matching closing outward exit of this forward slab that is ALSO an arrived local morph surface
					int32 SlabDepth = 1;
					for (int32 j = EnterIdx + 1; j < MergedHits.Num(); ++j)
					{
						const FRaySlabHit& Cand = MergedHits[j];
						if (Cand.FacingDot < 0.0)
						{
							++SlabDepth;
						}
						else
						{
							--SlabDepth;
							if (SlabDepth <= 0)
							{
								return Cand.FacingDot >= 0.12 && Cand.bHasBase &&
									(*OptionalArrivedOverhangFilter)(Cand.TriIdx, Cand.SParam, Cand.BasePt, /*bIsClosingExit=*/true);
							}
						}
					}
					return false;
				};

				bool bHitExit = false;
				FRaySlabHit BestExit;
				for (int32 HitIdx = 0; HitIdx < MergedHits.Num(); ++HitIdx)
				{
					const FRaySlabHit& Hit = MergedHits[HitIdx];
					const bool bIsEnter = (Hit.FacingDot < 0.0);
					if (Hit.SParam <= 0.0)
					{
						if (!bIsEnter && (Hit.FacingDot >= 0.15 || !bHitExit))
						{
							BestExit = Hit;
							bHitExit = true;
						}
						continue;
					}

					if (bIsEnter)
					{
						if (InsideDepth <= 0 && Hit.SParam > AirBarrierCm && (!bHitExit || (Hit.SParam - BestExit.SParam) > AirBarrierCm))
						{
							if (!CanCrossArrivedLocalOverhangAt(HitIdx))
							{
								if (OutOpenAirBarrierSParam) *OutOpenAirBarrierSParam = Hit.SParam;
								break;
							}
						}
						++InsideDepth;
					}
					else
					{
						InsideDepth = FMath::Max(0, InsideDepth - 1);
						if (Hit.FacingDot >= 0.12 || !bHitExit)
						{
							BestExit = Hit;
							bHitExit = true;
						}
					}
				}

				if (bHitExit && BestExit.FacingDot >= 0.12)
				{
					OutHitProjCm = BestExit.SParam;
					OutHitPoint = Origin + UnitDir * BestExit.SParam;
					if (OutHitBasePoint && BestExit.bHasBase) *OutHitBasePoint = BestExit.BasePt;
					if (OutHasHitBasePoint) *OutHasHitBasePoint = BestExit.bHasBase;
					if (OutHitTriIdx) *OutHitTriIdx = BestExit.TriIdx;
					return true;
				}
				return false;
			}
		};

		// 27-neighbor welded base-mesh surface geodesic graph used to distinguish local morphed overhangs/folds that
		// swept across an outside particle's ray from separate limbs or opposing valley walls (arms, sleeves, opposite legs).
		struct FBaseSurfaceGeodesicGraph
		{
			TArray<FVector> CanonPos;
			TArray<FVector> CanonNormal;
			TArray<int32> VertToCanon;
			TArray<TArray<TPair<int32, float>, TInlineAllocator<8>>> Adj;

			void Build(const TArray<FVector3f>& BasePositions, const TArray<FVector3f>& BaseNormals, const TArray<uint32>& BaseIndices)
			{
				CanonPos.Reset();
				CanonNormal.Reset();
				VertToCanon.Init(INDEX_NONE, BasePositions.Num());
				Adj.Reset();
				if (BasePositions.Num() == 0 || BaseIndices.Num() < 3) return;
				const bool bHasNormals = (BaseNormals.Num() == BasePositions.Num());

				constexpr double CellCm = 0.15;
				constexpr double InvCell = 1.0 / CellCm;
				constexpr double WeldTolSq = 0.03 * 0.03; // 0.3 mm UV/seam weld tolerance
				TMap<FIntVector, TArray<int32>> WeldBuckets;
				auto ToWeldCell = [&](const FVector& P) -> FIntVector
				{
					return FIntVector(
						FMath::FloorToInt32(static_cast<float>(P.X * InvCell)),
						FMath::FloorToInt32(static_cast<float>(P.Y * InvCell)),
						FMath::FloorToInt32(static_cast<float>(P.Z * InvCell)));
				};

				auto EnsureCanon = [&](int32 VIdx) -> int32
				{
					if (!BasePositions.IsValidIndex(VIdx)) return INDEX_NONE;
					if (VertToCanon[VIdx] != INDEX_NONE) return VertToCanon[VIdx];
					const FVector P(BasePositions[VIdx]);
					if (P.ContainsNaN() || P.GetAbsMax() > 1.0e6) return INDEX_NONE;
					const FIntVector C = ToWeldCell(P);
					int32 Found = INDEX_NONE;
					for (int32 dz = -1; dz <= 1 && Found == INDEX_NONE; ++dz)
					{
						for (int32 dy = -1; dy <= 1 && Found == INDEX_NONE; ++dy)
						{
							for (int32 dx = -1; dx <= 1 && Found == INDEX_NONE; ++dx)
							{
								if (const TArray<int32>* Bkt = WeldBuckets.Find(C + FIntVector(dx, dy, dz)))
								{
									for (const int32 Cand : *Bkt)
									{
										if (FVector::DistSquared(P, CanonPos[Cand]) <= WeldTolSq)
										{
											Found = Cand;
											break;
										}
									}
								}
							}
						}
					}
					if (Found == INDEX_NONE)
					{
						Found = CanonPos.Add(P);
						CanonNormal.Add(FVector::ZeroVector);
						Adj.AddDefaulted();
						WeldBuckets.FindOrAdd(C).Add(Found);
					}
					if (bHasNormals)
					{
						const FVector VN(BaseNormals[VIdx]);
						if (!VN.ContainsNaN())
						{
							CanonNormal[Found] += VN;
						}
					}
					VertToCanon[VIdx] = Found;
					return Found;
				};

				auto AddUndirectedEdge = [&](int32 A, int32 B)
				{
					if (A == INDEX_NONE || B == INDEX_NONE || A == B) return;
					const float W = static_cast<float>(FVector::Dist(CanonPos[A], CanonPos[B]));
					auto AddDir = [&](int32 U, int32 V)
					{
						for (const TPair<int32, float>& E : Adj[U])
						{
							if (E.Key == V) return;
						}
						Adj[U].Emplace(V, W);
					};
					AddDir(A, B);
					AddDir(B, A);
				};

				for (int32 i = 0; i + 2 < BaseIndices.Num(); i += 3)
				{
					const int32 C0 = EnsureCanon(static_cast<int32>(BaseIndices[i]));
					const int32 C1 = EnsureCanon(static_cast<int32>(BaseIndices[i + 1]));
					const int32 C2 = EnsureCanon(static_cast<int32>(BaseIndices[i + 2]));
					if (C0 != INDEX_NONE && C1 != INDEX_NONE && C2 != INDEX_NONE)
					{
						AddUndirectedEdge(C0, C1);
						AddUndirectedEdge(C1, C2);
						AddUndirectedEdge(C2, C0);
					}
				}
				for (FVector& CN : CanonNormal)
				{
					CN = CN.GetSafeNormal();
				}
			}

			bool IsGeodesicallyLocal(
				int32 AnchorV0, int32 AnchorV1, int32 AnchorV2, const FVector& AnchorPt,
				int32 TargetV0, int32 TargetV1, int32 TargetV2, const FVector& TargetBasePt,
				const FVector& RayOutDir) const
			{
				if (!VertToCanon.IsValidIndex(AnchorV0) || !VertToCanon.IsValidIndex(AnchorV1) || !VertToCanon.IsValidIndex(AnchorV2) ||
					!VertToCanon.IsValidIndex(TargetV0) || !VertToCanon.IsValidIndex(TargetV1) || !VertToCanon.IsValidIndex(TargetV2))
				{
					return false;
				}
				const int32 AC[3] = { VertToCanon[AnchorV0], VertToCanon[AnchorV1], VertToCanon[AnchorV2] };
				const int32 TC[3] = { VertToCanon[TargetV0], VertToCanon[TargetV1], VertToCanon[TargetV2] };
				for (int32 k = 0; k < 3; ++k)
				{
					if (AC[k] == INDEX_NONE || TC[k] == INDEX_NONE) return false;
				}

				const double AnchorMaxEdge = FMath::Max3(
					FVector::Dist(CanonPos[AC[0]], CanonPos[AC[1]]),
					FVector::Dist(CanonPos[AC[1]], CanonPos[AC[2]]),
					FVector::Dist(CanonPos[AC[2]], CanonPos[AC[0]]));
				const double TargetMaxEdge = FMath::Max3(
					FVector::Dist(CanonPos[TC[0]], CanonPos[TC[1]]),
					FVector::Dist(CanonPos[TC[1]], CanonPos[TC[2]]),
					FVector::Dist(CanonPos[TC[2]], CanonPos[TC[0]]));
				const double EuclidCm = FVector::Dist(AnchorPt, TargetBasePt);
				// 1.62x (> PI/2 = 1.571 semicircle & > sqrt(2) = 1.414 right-angle fold) + half local triangle edge slack:
				// admits local chest/belly overhang folds while rejecting 2.0x+ connected axillary/shoulder/groin limb U-turns.
				const float MaxGeodesicCm = static_cast<float>(1.62 * FMath::Max(EuclidCm, 0.5) + 0.5 * (AnchorMaxEdge + TargetMaxEdge));

				struct FHeapNode
				{
					float Dist = 0.0f;
					int32 Vert = INDEX_NONE;
					bool operator<(const FHeapNode& Other) const { return Dist < Other.Dist; }
				};
				TMap<int32, float> BestDist;
				TArray<FHeapNode> Heap;
				for (int32 k = 0; k < 3; ++k)
				{
					const int32 V = AC[k];
					const float D0 = static_cast<float>(FVector::Dist(AnchorPt, CanonPos[V]));
					if (D0 <= MaxGeodesicCm)
					{
						if (const float* Existing = BestDist.Find(V))
						{
							if (D0 >= *Existing) continue;
						}
						BestDist.Add(V, D0);
						Heap.HeapPush({ D0, V });
					}
				}

				while (Heap.Num() > 0)
				{
					FHeapNode Cur;
					Heap.HeapPop(Cur, EAllowShrinking::No);
					if (Cur.Dist > MaxGeodesicCm) break;
					if (const float* Best = BestDist.Find(Cur.Vert))
					{
						if (Cur.Dist > *Best + 1.0e-5f) continue;
					}

					for (int32 m = 0; m < 3; ++m)
					{
						if (Cur.Vert == TC[m])
						{
							const float TotalDist = Cur.Dist + static_cast<float>(FVector::Dist(CanonPos[Cur.Vert], TargetBasePt));
							if (TotalDist <= MaxGeodesicCm)
							{
								return true;
							}
						}
					}

					for (const TPair<int32, float>& Edge : Adj[Cur.Vert])
					{
						// Refuse to walk across opposing-hemisphere valley walls (e.g. medial inner sleeve <-> lateral chest across axilla,
						// or inner left thigh <-> inner right thigh across groin) where base outward normals oppose RayOutDir.
						if (CanonNormal.IsValidIndex(Edge.Key) && !CanonNormal[Edge.Key].IsNearlyZero() &&
							FVector::DotProduct(CanonNormal[Edge.Key], RayOutDir) < -0.25)
						{
							continue;
						}
						const float NextD = Cur.Dist + Edge.Value;
						if (NextD > MaxGeodesicCm) continue;
						if (const float* Existing = BestDist.Find(Edge.Key))
						{
							if (NextD >= *Existing - 1.0e-5f) continue;
						}
						BestDist.Add(Edge.Key, NextD);
						Heap.HeapPush({ NextD, Edge.Key });
					}
				}
				return false;
			}
		};

		static bool TryReadFloatProperty(const UObject* Obj, const TCHAR* PropName, float& OutVal)
		{
			if (!Obj) return false;
			if (const FFloatProperty* FP = FindFProperty<FFloatProperty>(Obj->GetClass(), PropName))
			{
				OutVal = FP->GetPropertyValue_InContainer(Obj);
				return FMath::IsFinite(OutVal);
			}
			if (const FDoubleProperty* DP = FindFProperty<FDoubleProperty>(Obj->GetClass(), PropName))
			{
				OutVal = static_cast<float>(DP->GetPropertyValue_InContainer(Obj));
				return FMath::IsFinite(OutVal);
			}
			return false;
		}

		static bool TryReadWeightedValueLowHigh(const UObject* Obj, const TCHAR* PropName, float& OutLow, float& OutHigh)
		{
			if (!Obj) return false;
			if (const FStructProperty* SP = FindFProperty<FStructProperty>(Obj->GetClass(), PropName))
			{
				const void* StructPtr = SP->ContainerPtrToValuePtr<void>(Obj);
				const UScriptStruct* SS = SP->Struct;
				if (StructPtr && SS)
				{
					const FFloatProperty* LowP = FindFProperty<FFloatProperty>(SS, TEXT("Low"));
					const FFloatProperty* HighP = FindFProperty<FFloatProperty>(SS, TEXT("High"));
					if (LowP && HighP)
					{
						OutLow = LowP->GetPropertyValue_InContainer(StructPtr);
						OutHigh = HighP->GetPropertyValue_InContainer(StructPtr);
						return FMath::IsFinite(OutLow) && FMath::IsFinite(OutHigh);
					}
				}
			}
			float Scalar = 0.0f;
			if (TryReadFloatProperty(Obj, PropName, Scalar))
			{
				OutLow = Scalar;
				OutHigh = Scalar;
				return true;
			}
			return false;
		}

		static uint8 ResolveChaosWeightMapTargetId(const TCHAR* TargetEntryName, uint8 FallbackOffsetFromFirstUser)
		{
			if (const UEnum* ChaosEnum = FindFirstObject<UEnum>(TEXT("EChaosWeightMapTarget"), EFindFirstObjectOptions::EnsureIfAmbiguous))
			{
				const int64 Val = ChaosEnum->GetValueByNameString(TargetEntryName);
				if (Val != INDEX_NONE && Val >= 0 && Val <= 255)
				{
					return static_cast<uint8>(Val);
				}
			}
			return static_cast<uint8>(static_cast<uint8>(EWeightMapTargetCommon::FirstUserTarget) + FallbackOffsetFromFirstUser);
		}

		static void RecomputeSmoothNormals(const TArray<FVector3f>& Pos, const TArray<uint32>& Indices, TArray<FVector3f>& OutNormals)
		{
			const int32 NumV = Pos.Num();
			OutNormals.Init(FVector3f::ZeroVector, NumV);
			for (int32 i = 0; i + 2 < Indices.Num(); i += 3)
			{
				const uint32 i0 = Indices[i], i1 = Indices[i + 1], i2 = Indices[i + 2];
				if (i0 >= static_cast<uint32>(NumV) || i1 >= static_cast<uint32>(NumV) || i2 >= static_cast<uint32>(NumV)) continue;
				const FVector3f AreaN = FVector3f::CrossProduct(Pos[i2] - Pos[i0], Pos[i1] - Pos[i0]);
				if (!AreaN.ContainsNaN())
				{
					OutNormals[i0] += AreaN;
					OutNormals[i1] += AreaN;
					OutNormals[i2] += AreaN;
				}
			}
			for (FVector3f& N : OutNormals)
			{
				N = N.GetSafeNormal();
			}
		}

		static void BuildRefBoneCS(const FReferenceSkeleton& RefSkel, TArray<FTransform>& OutBoneCS)
		{
			const TArray<FTransform>& LocalPose = RefSkel.GetRawRefBonePose();
			const int32 NumBones = LocalPose.Num();
			OutBoneCS.SetNum(NumBones);
			for (int32 b = 0; b < NumBones; ++b)
			{
				const int32 ParentIdx = RefSkel.GetParentIndex(b);
				OutBoneCS[b] = (ParentIdx != INDEX_NONE && ParentIdx < b)
					? (LocalPose[b] * OutBoneCS[ParentIdx])
					: LocalPose[b];
			}
		}

		static void DeriveSkeletonAxes(
			const FReferenceSkeleton& RefSkel,
			const TArray<FTransform>& BoneCS,
			FVector& OutUp,
			FVector& OutLeft,
			FVector& OutFwd)
		{
			OutUp = FVector::ZAxisVector;
			OutLeft = FVector::XAxisVector;
			OutFwd = FVector::YAxisVector;
			const int32 RawNum = FMath::Min(RefSkel.GetRawBoneNum(), BoneCS.Num());
			int32 PelvisIdx = INDEX_NONE, NeckIdx = INDEX_NONE, ClavL = INDEX_NONE, ClavR = INDEX_NONE, FootL = INDEX_NONE, BallL = INDEX_NONE;
			for (int32 b = 0; b < RawNum; ++b)
			{
				const FString Low = RefSkel.GetBoneName(b).ToString().ToLower();
				if (PelvisIdx == INDEX_NONE && (Low.Contains(TEXT("pelvis")) || Low.Contains(TEXT("hips")))) PelvisIdx = b;
				if (NeckIdx == INDEX_NONE && (Low.Contains(TEXT("neck")) || Low.Contains(TEXT("head")))) NeckIdx = b;
				if (ClavL == INDEX_NONE && Low.Contains(TEXT("clavicle")) && (Low.EndsWith(TEXT("_l")) || Low.Contains(TEXT("left")))) ClavL = b;
				if (ClavR == INDEX_NONE && Low.Contains(TEXT("clavicle")) && (Low.EndsWith(TEXT("_r")) || Low.Contains(TEXT("right")))) ClavR = b;
				if (FootL == INDEX_NONE && (Low.Contains(TEXT("foot_l")) || Low.Contains(TEXT("leftfoot")))) FootL = b;
				if (BallL == INDEX_NONE && (Low.Contains(TEXT("ball_l")) || Low.Contains(TEXT("toebase")))) BallL = b;
			}
			if (PelvisIdx != INDEX_NONE && NeckIdx != INDEX_NONE)
			{
				const FVector U = (BoneCS[NeckIdx].GetTranslation() - BoneCS[PelvisIdx].GetTranslation()).GetSafeNormal();
				if (!U.IsNearlyZero()) OutUp = U;
			}
			if (ClavL != INDEX_NONE && ClavR != INDEX_NONE)
			{
				FVector L = BoneCS[ClavL].GetTranslation() - BoneCS[ClavR].GetTranslation();
				L -= OutUp * FVector::DotProduct(L, OutUp);
				if (!L.IsNearlyZero()) OutLeft = L.GetSafeNormal();
			}
			FVector F = FVector::CrossProduct(OutUp, OutLeft).GetSafeNormal();
			if (F.IsNearlyZero()) F = FVector::YAxisVector;
			if (FootL != INDEX_NONE && BallL != INDEX_NONE)
			{
				const FVector ToeDir = BoneCS[BallL].GetTranslation() - BoneCS[FootL].GetTranslation();
				if (FVector::DotProduct(ToeDir, F) < -0.25)
				{
					F = -F;
					OutLeft = -OutLeft;
				}
			}
			OutFwd = F;
		}

		static bool DoesMorphExistOnMesh(const USkeletalMesh* SkelMesh, FName MorphName, int32 ActiveLod)
		{
			if (!SkelMesh || MorphName.IsNone()) return false;
			if (const UMorphTarget* MT = SkelMesh->FindMorphTarget(MorphName))
			{
				if (MT->HasValidData()) return true;
			}
#if WITH_EDITOR
			const int32 SafeLod = FMath::Clamp(ActiveLod, 0, FMath::Max(0, SkelMesh->GetLODNum() - 1));
			if (SkelMesh->IsValidLODIndex(SafeLod) && SkelMesh->HasMeshDescription(SafeLod))
			{
				if (const FMeshDescription* MD = SkelMesh->GetMeshDescription(SafeLod); MD && !MD->IsEmpty())
				{
					FSkeletalMeshConstAttributes Attrs(*MD);
					if (Attrs.HasMorphTargetPositionsAttribute(MorphName))
					{
						return true;
					}
				}
			}
#endif
			return false;
		}

		static bool TryResolveEvaluatedComponentPoseCS(
			const USkinnedMeshComponent* SkinnedComp,
			const FReferenceSkeleton& RefSkel,
			TArray<FTransform>& OutPoseCS)
		{
			if (!IsValid(SkinnedComp)) return false;
			const int32 NumBones = RefSkel.GetRawBoneNum();
			if (NumBones <= 0) return false;

			if (SkinnedComp->GetNumComponentSpaceTransforms() >= NumBones)
			{
				const TArray<FTransform>& CompCS = SkinnedComp->GetComponentSpaceTransforms();
				OutPoseCS.SetNum(NumBones);
				for (int32 b = 0; b < NumBones; ++b)
				{
					OutPoseCS[b] = CompCS[b].ContainsNaN() ? FTransform::Identity : CompCS[b];
				}
				return true;
			}

			if (const USkinnedMeshComponent* Leader = SkinnedComp->LeaderPoseComponent.Get();
				IsValid(Leader) && Leader->GetNumComponentSpaceTransforms() > 0)
			{
				const TArray<FTransform>& LeaderCS = Leader->GetComponentSpaceTransforms();
				const TArray<int32>& LeaderMap = SkinnedComp->GetLeaderBoneMap();
				const FTransform LeaderToComp = Leader->GetComponentTransform().GetRelativeTransform(SkinnedComp->GetComponentTransform());
				if (LeaderToComp.ContainsNaN()) return false;

				const TArray<FTransform>& RefLocal = RefSkel.GetRawRefBonePose();
				BuildRefBoneCS(RefSkel, OutPoseCS);
				bool bMappedAny = false;
				for (int32 b = 0; b < NumBones; ++b)
				{
					const int32 LeaderIdx = LeaderMap.IsValidIndex(b) ? LeaderMap[b] : INDEX_NONE;
					if (LeaderCS.IsValidIndex(LeaderIdx) && !LeaderCS[LeaderIdx].ContainsNaN())
					{
						FTransform Mapped = LeaderCS[LeaderIdx] * LeaderToComp;
						Mapped.NormalizeRotation();
						if (!Mapped.ContainsNaN())
						{
							OutPoseCS[b] = Mapped;
							bMappedAny = true;
							continue;
						}
					}
					const int32 ParentIdx = RefSkel.GetParentIndex(b);
					if (ParentIdx != INDEX_NONE && ParentIdx < b && RefLocal.IsValidIndex(b))
					{
						OutPoseCS[b] = RefLocal[b] * OutPoseCS[ParentIdx];
						OutPoseCS[b].NormalizeRotation();
					}
				}
				return bMappedAny;
			}
			return false;
		}

		static bool ExtractBodyMeshSurfaceWithMorphMap(
			const USkeletalMesh* BodyMesh,
			const USkinnedMeshComponent* OptionalBodyComp,
			int32 RequestedLod,
			const TMap<FName, float>& MorphWeights,
			const FTransform& BodyToTargetSpace,
			FBodySurfaceData& OutSurface)
		{
			OutSurface = FBodySurfaceData();
			if (!BodyMesh) return false;

			const FSkeletalMeshRenderData* RD = BodyMesh->GetResourceForRendering();
			bool bFromRenderData = false;
			TArray<FMatrix44f> RefToEvalMats;
			bool bHasLiveBonePose = false;

			TArray<FTransform> ResolvedLiveCS;
			if (OptionalBodyComp && TryResolveEvaluatedComponentPoseCS(OptionalBodyComp, BodyMesh->GetRefSkeleton(), ResolvedLiveCS))
			{
				const TArray<FMatrix44f>& RefInv = BodyMesh->GetRefBasesInvMatrix();
				const int32 NumB = FMath::Min(ResolvedLiveCS.Num(), RefInv.Num());
				if (NumB > 0)
				{
					RefToEvalMats.SetNumUninitialized(NumB);
					for (int32 b = 0; b < NumB; ++b)
					{
						RefToEvalMats[b] = RefInv[b] * FMatrix44f(ResolvedLiveCS[b].ToMatrixWithScale());
					}
					bHasLiveBonePose = true;
				}
			}

			if (RD && RD->LODRenderData.Num() > 0)
			{
				const int32 SafeLod = FMath::Clamp(RequestedLod, 0, RD->LODRenderData.Num() - 1);
				OutSurface.ActiveLOD = SafeLod;
				const FSkeletalMeshLODRenderData& LodRD = RD->LODRenderData[SafeLod];
				const FPositionVertexBuffer& PosVB = LodRD.StaticVertexBuffers.PositionVertexBuffer;
				const FStaticMeshVertexBuffer& SMVB = LodRD.StaticVertexBuffers.StaticMeshVertexBuffer;
				const FSkinWeightVertexBuffer* SkinVB = LodRD.GetSkinWeightVertexBuffer();
				const uint32 NumV = PosVB.GetNumVertices();
				const bool bCanReadPos = (!FPlatformProperties::RequiresCookedData() || PosVB.GetAllowCPUAccess());
				const bool bCanReadIdx = (LodRD.MultiSizeIndexContainer.IsIndexBufferValid() &&
					(!FPlatformProperties::RequiresCookedData() || LodRD.MultiSizeIndexContainer.GetIndexBuffer()->GetNeedsCPUAccess()));

				if (bCanReadPos && bCanReadIdx && NumV >= 3)
				{
					OutSurface.Positions.SetNumUninitialized(NumV);
					OutSurface.Normals.Init(FVector3f::ZeroVector, NumV);
					OutSurface.ValidVertMask.Init(false, NumV);
					const bool bCanReadNorm = (SMVB.GetNumVertices() == NumV) && (!FPlatformProperties::RequiresCookedData() || SMVB.GetAllowCPUAccess());
					for (uint32 v = 0; v < NumV; ++v)
					{
						OutSurface.Positions[v] = PosVB.VertexPosition(v);
						if (bCanReadNorm)
						{
							const FVector4f TZ = SMVB.VertexTangentZ(v);
							OutSurface.Normals[v] = FVector3f(TZ.X, TZ.Y, TZ.Z).GetSafeNormal();
						}
					}

					const FRawStaticIndexBuffer16or32Interface* IB = LodRD.MultiSizeIndexContainer.GetIndexBuffer();
					const int32 NumIdx = IB ? IB->Num() : 0;
					for (const FSkelMeshRenderSection& Sec : LodRD.RenderSections)
					{
						if (Sec.bDisabled || Sec.NumTriangles == 0) continue;
						for (uint32 lv = 0; lv < Sec.NumVertices; ++lv)
						{
							const uint32 gv = Sec.BaseVertexIndex + lv;
							if (gv < NumV) OutSurface.ValidVertMask[gv] = true;
						}
						const uint32 EndI = Sec.BaseIndex + Sec.NumTriangles * 3u;
						if (EndI > static_cast<uint32>(NumIdx)) continue;
						for (uint32 idx = Sec.BaseIndex; idx + 2u < EndI; idx += 3u)
						{
							const uint32 i0 = IB->Get(idx), i1 = IB->Get(idx + 1u), i2 = IB->Get(idx + 2u);
							if (i0 < NumV && i1 < NumV && i2 < NumV)
							{
								OutSurface.Indices.Add(i0);
								OutSurface.Indices.Add(i1);
								OutSurface.Indices.Add(i2);
							}
						}
					}

					if (OutSurface.Indices.Num() >= 3)
					{
						bFromRenderData = true;

						// Apply requested morph weights onto un-skinned local positions
						bool bAppliedAnyMorph = false;
						for (const auto& KV : MorphWeights)
						{
							if (KV.Key.IsNone() || FMath::IsNearlyZero(KV.Value, 1.0e-5f)) continue;
							bool bAppliedThis = false;
							if (const UMorphTarget* MT = BodyMesh->FindMorphTarget(KV.Key); MT && MT->HasDataForLOD(SafeLod))
							{
								for (FMorphTargetDeltaIterator It = MT->GetDeltaIteratorForLOD(SafeLod); !It.AtEnd(); ++It)
								{
									const FMorphTargetDelta& D = *It;
									const int32 VIdx = static_cast<int32>(D.SourceIdx);
									if (OutSurface.Positions.IsValidIndex(VIdx) && !D.PositionDelta.ContainsNaN())
									{
										OutSurface.Positions[VIdx] += D.PositionDelta * KV.Value;
										bAppliedThis = true;
										bAppliedAnyMorph = true;
									}
								}
							}
#if WITH_EDITOR
							if (!bAppliedThis && SafeLod == 0 && BodyMesh->IsValidLODIndex(0) && BodyMesh->HasMeshDescription(0))
							{
								const FSkeletalMeshModel* ImpModel = BodyMesh->GetImportedModel();
								const TArray<int32>* R2I = (ImpModel && ImpModel->LODModels.Num() > 0 &&
									ImpModel->LODModels[0].MeshToImportVertexMap.Num() == static_cast<int32>(NumV))
									? &ImpModel->LODModels[0].MeshToImportVertexMap
									: nullptr;
								if (R2I)
								{
									if (const FMeshDescription* MD = BodyMesh->GetMeshDescription(0); MD && !MD->IsEmpty())
									{
										FSkeletalMeshConstAttributes Attrs(*MD);
										if (Attrs.HasMorphTargetPositionsAttribute(KV.Key))
										{
											const TVertexAttributesConstRef<FVector3f> MorphPos = Attrs.GetVertexMorphPositionDelta(KV.Key);
											if (MorphPos.IsValid())
											{
												for (uint32 rv = 0; rv < NumV; ++rv)
												{
													const FVertexID VID((*R2I)[rv]);
													if (MD->IsVertexValid(VID))
													{
														const FVector3f D = MorphPos[VID];
														if (!D.ContainsNaN() && !D.IsNearlyZero(1.0e-5f))
														{
															OutSurface.Positions[rv] += D * KV.Value;
															bAppliedAnyMorph = true;
														}
													}
												}
											}
										}
									}
								}
							}
#endif
						}

						// Skin into Component Space if BodyComp has live bone transforms
						if (bHasLiveBonePose && SkinVB && SkinVB->GetNumVertices() == NumV && (!FPlatformProperties::RequiresCookedData() || SkinVB->GetNeedsCPUAccess()))
						{
							const uint32 MaxInf = SkinVB->GetMaxBoneInfluences();
							for (const FSkelMeshRenderSection& Sec : LodRD.RenderSections)
							{
								if (Sec.bDisabled) continue;
								for (uint32 lv = 0; lv < Sec.NumVertices; ++lv)
								{
									const uint32 gv = Sec.BaseVertexIndex + lv;
									if (gv >= NumV) continue;
									const FVector3f SrcP = OutSurface.Positions[gv];
									FVector3f SkinnedP = FVector3f::ZeroVector;
									float SumW = 0.0f;
									for (uint32 inf = 0; inf < MaxInf; ++inf)
									{
										const uint16 RawW = SkinVB->GetBoneWeight(gv, inf);
										if (RawW == 0) continue;
										const float W = static_cast<float>(RawW) / 65535.0f;
										const uint16 SecBone = SkinVB->GetBoneIndex(gv, inf);
										if (!Sec.BoneMap.IsValidIndex(SecBone)) continue;
										const int32 MeshBone = Sec.BoneMap[SecBone];
										if (!RefToEvalMats.IsValidIndex(MeshBone)) continue;
										SkinnedP += RefToEvalMats[MeshBone].TransformPosition(SrcP) * W;
										SumW += W;
									}
									if (SumW > 1.0e-4f)
									{
										OutSurface.Positions[gv] = SkinnedP / SumW;
									}
								}
							}
							bAppliedAnyMorph = true;
						}

						if (!BodyToTargetSpace.Equals(FTransform::Identity, 1.0e-4) && !BodyToTargetSpace.ContainsNaN())
						{
							for (uint32 v = 0; v < NumV; ++v)
							{
								if (OutSurface.Positions[v].ContainsNaN()) continue;
								const FVector TP = BodyToTargetSpace.TransformPosition(FVector(OutSurface.Positions[v]));
								if (!TP.ContainsNaN()) OutSurface.Positions[v] = FVector3f(TP);
							}
							bAppliedAnyMorph = true;
						}

						if (bAppliedAnyMorph || OutSurface.Normals.Num() != static_cast<int32>(NumV))
						{
							RecomputeSmoothNormals(OutSurface.Positions, OutSurface.Indices, OutSurface.Normals);
						}
					}
				}
			}

#if WITH_EDITOR
			if (!bFromRenderData)
			{
				const int32 SafeLod = FMath::Clamp(RequestedLod, 0, FMath::Max(0, BodyMesh->GetLODNum() - 1));
				OutSurface.ActiveLOD = SafeLod;
				if (BodyMesh->IsValidLODIndex(SafeLod) && BodyMesh->HasMeshDescription(SafeLod))
				{
					if (const FMeshDescription* MD = BodyMesh->GetMeshDescription(SafeLod); MD && !MD->IsEmpty())
					{
						FSkeletalMeshConstAttributes Attrs(*MD);
						const TVertexAttributesConstRef<FVector3f> VPos = Attrs.GetVertexPositions();
						if (VPos.IsValid())
						{
							const int32 ArrayLen = MD->Vertices().GetArraySize();
							OutSurface.Positions.Init(FVector3f::ZeroVector, ArrayLen);
							OutSurface.ValidVertMask.Init(false, ArrayLen);
							for (const FVertexID VID : MD->Vertices().GetElementIDs())
							{
								OutSurface.Positions[VID.GetValue()] = VPos[VID];
								OutSurface.ValidVertMask[VID.GetValue()] = true;
							}
							for (const auto& KV : MorphWeights)
							{
								if (KV.Key.IsNone() || FMath::IsNearlyZero(KV.Value, 1.0e-5f)) continue;
								if (Attrs.HasMorphTargetPositionsAttribute(KV.Key))
								{
									const TVertexAttributesConstRef<FVector3f> MP = Attrs.GetVertexMorphPositionDelta(KV.Key);
									if (MP.IsValid())
									{
										for (const FVertexID VID : MD->Vertices().GetElementIDs())
										{
											const FVector3f D = MP[VID];
											if (!D.ContainsNaN()) OutSurface.Positions[VID.GetValue()] += D * KV.Value;
										}
									}
								}
							}
							for (const FTriangleID TID : MD->Triangles().GetElementIDs())
							{
								const TArrayView<const FVertexInstanceID> TriInst = MD->GetTriangleVertexInstances(TID);
								if (TriInst.Num() == 3)
								{
									OutSurface.Indices.Add(static_cast<uint32>(MD->GetVertexInstanceVertex(TriInst[0]).GetValue()));
									OutSurface.Indices.Add(static_cast<uint32>(MD->GetVertexInstanceVertex(TriInst[1]).GetValue()));
									OutSurface.Indices.Add(static_cast<uint32>(MD->GetVertexInstanceVertex(TriInst[2]).GetValue()));
								}
							}
							if (!BodyToTargetSpace.Equals(FTransform::Identity, 1.0e-4) && !BodyToTargetSpace.ContainsNaN())
							{
								for (int32 v = 0; v < OutSurface.Positions.Num(); ++v)
								{
									if (OutSurface.ValidVertMask[v] && !OutSurface.Positions[v].ContainsNaN())
									{
										OutSurface.Positions[v] = FVector3f(BodyToTargetSpace.TransformPosition(FVector(OutSurface.Positions[v])));
									}
								}
							}
							RecomputeSmoothNormals(OutSurface.Positions, OutSurface.Indices, OutSurface.Normals);
							bFromRenderData = (OutSurface.Indices.Num() >= 3);
						}
					}
				}
			}
#endif
			return bFromRenderData && OutSurface.Indices.Num() >= 3;
		}

		static void ExtractExpandedCollidersInTargetSpace(
			const UPhysicsAsset* PA,
			const FReferenceSkeleton& BodyRefSkel,
			const TArray<FTransform>& BodyBoneCS,
			const FTransform& BodyToTargetSpace,
			TArray<FExpandedColliderPrim>& OutPrims)
		{
			OutPrims.Reset();
			if (!IsValid(PA)) return;
			const float UniformScale = static_cast<float>(BodyToTargetSpace.GetScale3D().GetAbsMax());

			for (const TObjectPtr<USkeletalBodySetup>& BS : PA->SkeletalBodySetups)
			{
				if (!IsValid(BS)) continue;
				const int32 BoneIdx = BodyRefSkel.FindBoneIndex(BS->BoneName);
				if (BoneIdx == INDEX_NONE || !BodyBoneCS.IsValidIndex(BoneIdx)) continue;
				const FTransform BoneToTarget = BodyBoneCS[BoneIdx] * BodyToTargetSpace;
				const float BoneScale = FMath::Max(static_cast<float>(BoneToTarget.GetScale3D().GetAbsMax()), UniformScale > 1.0e-3f ? UniformScale : 1.0f);

				for (const FKSphereElem& Sph : BS->AggGeom.SphereElems)
				{
					FExpandedColliderPrim P;
					P.Kind = EExpandedPrimKind::Sphere;
					P.BoneName = BS->BoneName;
					P.CenterOrA = BoneToTarget.TransformPosition(Sph.Center);
					P.EndB = P.CenterOrA;
					P.RadiusA = FMath::Max(Sph.Radius * BoneScale, 0.01f);
					P.RadiusB = P.RadiusA;
					OutPrims.Add(P);
				}
				for (const FKSphylElem& Cap : BS->AggGeom.SphylElems)
				{
					const FTransform ElemTM = Cap.GetTransform() * BoneToTarget;
					const FVector AxisZ = ElemTM.GetUnitAxis(EAxis::Z);
					const double HalfLen = 0.5 * static_cast<double>(Cap.Length) * static_cast<double>(BoneScale);
					FExpandedColliderPrim P;
					P.Kind = EExpandedPrimKind::Capsule;
					P.BoneName = BS->BoneName;
					P.CenterOrA = ElemTM.GetTranslation() - AxisZ * HalfLen;
					P.EndB = ElemTM.GetTranslation() + AxisZ * HalfLen;
					P.RadiusA = FMath::Max(Cap.Radius * BoneScale, 0.01f);
					P.RadiusB = P.RadiusA;
					OutPrims.Add(P);
				}
				for (const FKTaperedCapsuleElem& TCap : BS->AggGeom.TaperedCapsuleElems)
				{
					const FTransform ElemTM = TCap.GetTransform() * BoneToTarget;
					const FVector AxisZ = ElemTM.GetUnitAxis(EAxis::Z);
					const double HalfLen = 0.5 * static_cast<double>(TCap.Length) * static_cast<double>(BoneScale);
					FExpandedColliderPrim P;
					P.Kind = EExpandedPrimKind::Capsule;
					P.BoneName = BS->BoneName;
					// UE 5.9 TaperedCapsule: Radius0 is at +Z (+0.5*Length), Radius1 is at -Z (-0.5*Length)
					P.CenterOrA = ElemTM.GetTranslation() + AxisZ * HalfLen;
					P.EndB = ElemTM.GetTranslation() - AxisZ * HalfLen;
					P.RadiusA = FMath::Max(TCap.Radius0 * BoneScale, 0.01f);
					P.RadiusB = FMath::Max(TCap.Radius1 * BoneScale, 0.01f);
					OutPrims.Add(P);
				}
				for (const FKBoxElem& Box : BS->AggGeom.BoxElems)
				{
					FExpandedColliderPrim P;
					P.Kind = EExpandedPrimKind::Box;
					P.BoneName = BS->BoneName;
					P.BoxTransform = Box.GetTransform() * BoneToTarget;
					P.CenterOrA = P.BoxTransform.GetTranslation();
					P.EndB = P.CenterOrA;
					P.BoxHalfExtents = FVector(Box.X, Box.Y, Box.Z) * (0.5 * static_cast<double>(BoneScale));
					P.RadiusA = static_cast<float>(P.BoxHalfExtents.GetMin());
					P.RadiusB = P.RadiusA;
					OutPrims.Add(P);
				}
			}
		}

		// Evaluates whether a cloth particle at AnimP with outward normal OutN and MaxDistance MD
		// is trapped behind a collider primitive's center/axis (180-deg normal flip -> square volcano crater)
		// and returns the collider's outward front surface projection along AnimP + s * OutN.
		static void EvaluateColliderHorizonAgainstParticle(
			const TArray<FExpandedColliderPrim>& Prims,
			const FVector& AnimP,
			const FVector& OutN,
			double MaxDistanceCm,
			bool& bOutCenterInverted,
			double& OutMaxColliderOuterProjCm)
		{
			bOutCenterInverted = false;
			OutMaxColliderOuterProjCm = -DBL_MAX;
			if (OutN.IsNearlyZero()) return;

			const FVector MaxHorizonPt = AnimP + OutN * FMath::Max(0.0, MaxDistanceCm);

			for (const FExpandedColliderPrim& P : Prims)
			{
				if (P.Kind == EExpandedPrimKind::Sphere || P.Kind == EExpandedPrimKind::Capsule)
				{
					// Closest axis point to MaxHorizonPt and to the ray AnimP + s * OutN
					FVector SegVec = P.EndB - P.CenterOrA;
					const double SegLenSq = SegVec.SizeSquared();
					double TAxis = 0.0;
					if (SegLenSq > 1.0e-8)
					{
						TAxis = FMath::Clamp(FVector::DotProduct(MaxHorizonPt - P.CenterOrA, SegVec) / SegLenSq, 0.0, 1.0);
					}
					const FVector AxisPt = P.CenterOrA + SegVec * TAxis;
					const double Rad = FMath::Lerp(static_cast<double>(P.RadiusA), static_cast<double>(P.RadiusB), TAxis);
					if (Rad <= 0.05) continue;

					// Lateral distance from AxisPt to the outward normal line passing through AnimP
					const FVector ToAxis = AxisPt - AnimP;
					const double CenterProj = FVector::DotProduct(ToAxis, OutN);
					const FVector LatVec = ToAxis - OutN * CenterProj;
					const double LatDistSq = LatVec.SizeSquared();
					if (LatDistSq >= Rad * Rad) continue;

					const double ChordHalf = FMath::Sqrt(FMath::Max(0.0, Rad * Rad - LatDistSq));
					const double OuterProj = CenterProj + ChordHalf;
					OutMaxColliderOuterProjCm = FMath::Max(OutMaxColliderOuterProjCm, OuterProj);

					// Volcano-crater inversion: collider center/axis sits strictly OUTWARD of AnimP (CenterProj > 0.25 cm),
					// particle lies within the central 85% dome footprint of the primitive (LatDist < 0.85 * Rad),
					// AND the particle's maximum reachable outward point (AnimP + OutN * MD) still sits BEHIND AxisPt
					// along OutN ((MaxHorizonPt - AxisPt)·OutN < -0.10 cm) while inside the collider!
					if (CenterProj > 0.25 && LatDistSq < (0.85 * Rad) * (0.85 * Rad))
					{
						const FVector FromCenter = MaxHorizonPt - AxisPt;
						if (FromCenter.SizeSquared() < Rad * Rad && FVector::DotProduct(FromCenter, OutN) < -0.10)
						{
							bOutCenterInverted = true;
						}
					}
				}
				else if (P.Kind == EExpandedPrimKind::Box)
				{
					const FVector LocalAnim = P.BoxTransform.InverseTransformPositionNoScale(AnimP);
					const FVector LocalDir = P.BoxTransform.InverseTransformVectorNoScale(OutN).GetSafeNormal();
					if (LocalDir.IsNearlyZero()) continue;
					double TMin = -1.0e6, TMax = 1.0e6;
					bool bHit = true;
					for (int32 ax = 0; ax < 3; ++ax)
					{
						const double Ext = P.BoxHalfExtents[ax];
						const double Orig = LocalAnim[ax];
						const double D = LocalDir[ax];
						if (FMath::Abs(D) < 1.0e-8)
						{
							if (FMath::Abs(Orig) > Ext) { bHit = false; break; }
						}
						else
						{
							double T1 = (-Ext - Orig) / D;
							double T2 = (Ext - Orig) / D;
							if (T1 > T2) Swap(T1, T2);
							TMin = FMath::Max(TMin, T1);
							TMax = FMath::Min(TMax, T2);
							if (TMin > TMax) { bHit = false; break; }
						}
					}
					if (bHit && TMax > 0.0)
					{
						OutMaxColliderOuterProjCm = FMath::Max(OutMaxColliderOuterProjCm, TMax);
						const double CenterProj = FVector::DotProduct(P.CenterOrA - AnimP, OutN);
						if (CenterProj > 0.25 && MaxDistanceCm < CenterProj - 0.10 && MaxDistanceCm > TMin)
						{
							bOutCenterInverted = true;
						}
					}
				}
			}
		}

		// Classify inner-wall vertices on a compiled FClothPhysicalMeshData so double-walled linings don't double-count.
		static void ClassifyInnerWallSimVertices(const FClothPhysicalMeshData& PhysMesh, TBitArray<>& OutIsInnerWall)
		{
			const int32 NumV = PhysMesh.Vertices.Num();
			OutIsInnerWall.Init(false, NumV);
			if (NumV < 12 || PhysMesh.Normals.Num() != NumV) return;

			TMap<FIntVector, TArray<int32>> Grid;
			constexpr float CellSz = 0.70f;
			FVector Cent = FVector::ZeroVector;
			int32 ValidC = 0;
			for (int32 v = 0; v < NumV; ++v)
			{
				const FVector3f& P = PhysMesh.Vertices[v];
				if (!P.ContainsNaN() && P.GetAbsMax() < 1.0e5f)
				{
					Grid.FindOrAdd(QuantizeCell3f(P, CellSz)).Add(v);
					Cent += FVector(P);
					++ValidC;
				}
			}
			if (ValidC > 0) Cent /= static_cast<double>(ValidC);

			for (int32 v = 0; v < NumV; ++v)
			{
				const FVector3f& Pv = PhysMesh.Vertices[v];
				const FVector3f& Nv = PhysMesh.Normals[v];
				if (Pv.ContainsNaN() || Nv.IsNearlyZero()) continue;
				const FIntVector C = QuantizeCell3f(Pv, CellSz);
				for (int32 dz = -1; dz <= 1 && !OutIsInnerWall[v]; ++dz)
				{
					for (int32 dy = -1; dy <= 1 && !OutIsInnerWall[v]; ++dy)
					{
						for (int32 dx = -1; dx <= 1 && !OutIsInnerWall[v]; ++dx)
						{
							const TArray<int32>* Bucket = Grid.Find(C + FIntVector(dx, dy, dz));
							if (!Bucket) continue;
							for (const int32 u : *Bucket)
							{
								if (u == v) continue;
								const FVector3f& Pu = PhysMesh.Vertices[u];
								const FVector3f& Nu = PhysMesh.Normals[u];
								if (Pu.ContainsNaN() || Nu.IsNearlyZero() || FVector3f::DotProduct(Nv, Nu) > -0.60f) continue;
								const FVector3f Diff = Pu - Pv;
								const float D2 = Diff.SizeSquared();
								if (D2 < 0.015f * 0.015f || D2 > 0.65f * 0.65f) continue;
								// Outer wall sits along -Nv when Nv points inward toward body centroid
								const FVector Radial = (FVector(Pv) - Cent).GetSafeNormal();
								if (FVector::DotProduct(FVector(Nv), Radial) < -0.15 &&
									FVector::DotProduct(FVector(Nu), Radial) > 0.15)
								{
									OutIsInnerWall[v] = true;
									break;
								}
							}
						}
					}
				}
			}
		}

		static void RenderOrthoSurfacePanel(
			TArray<FColor>& Canvas,
			int32 CanvasW,
			int32 CanvasH,
			int32 PanelX,
			int32 PanelY,
			int32 PanelRes,
			const TArray<FVector3f>& BodyPos,
			const TArray<uint32>& BodyIdx,
			const TArray<FVector3f>& ClothPos,
			const TArray<uint32>& ClothIdx,
			const TArray<float>& ClothSignedClearanceMm,
			const TBitArray<>& ClothCraterFlag,
			const FVector& FocusCenter,
			double HalfSpanCm,
			const FVector& CamRight,
			const FVector& CamUp,
			const FVector& CamFwd)
		{
			TArray<float> ZBuf;
			ZBuf.Init(-FLT_MAX, PanelRes * PanelRes);
			const double InvSpan = static_cast<double>(PanelRes) / FMath::Max(2.0 * HalfSpanCm, 1.0);

			auto RasterMesh = [&](const TArray<FVector3f>& VPos, const TArray<uint32>& VIdx, bool bIsCloth)
			{
				const int32 NumV = VPos.Num();
				for (int32 i = 0; i + 2 < VIdx.Num(); i += 3)
				{
					const uint32 i0 = VIdx[i], i1 = VIdx[i + 1], i2 = VIdx[i + 2];
					if (i0 >= static_cast<uint32>(NumV) || i1 >= static_cast<uint32>(NumV) || i2 >= static_cast<uint32>(NumV)) continue;
					const FVector P0(VPos[i0]), P1(VPos[i1]), P2(VPos[i2]);
					if (P0.ContainsNaN() || P1.ContainsNaN() || P2.ContainsNaN()) continue;

					FVector TriN = FVector::CrossProduct(P2 - P0, P1 - P0).GetSafeNormal();
					if (TriN.IsNearlyZero()) continue;
					// Camera looks along -CamFwd toward FocusCenter (positive Z = closer to viewer along CamFwd)
					if (FVector::DotProduct(TriN, CamFwd) < 0.0) TriN = -TriN;

					auto Project = [&](const FVector& P, float& OutX, float& OutY, float& OutZ)
					{
						const FVector Rel = P - FocusCenter;
						OutX = static_cast<float>((FVector::DotProduct(Rel, CamRight) + HalfSpanCm) * InvSpan);
						OutY = static_cast<float>((HalfSpanCm - FVector::DotProduct(Rel, CamUp)) * InvSpan);
						OutZ = static_cast<float>(FVector::DotProduct(Rel, CamFwd));
					};
					float X0, Y0, Z0, X1, Y1, Z1, X2, Y2, Z2;
					Project(P0, X0, Y0, Z0);
					Project(P1, X1, Y1, Z1);
					Project(P2, X2, Y2, Z2);

					const int32 MinX = FMath::Max(0, FMath::FloorToInt32(FMath::Min3(X0, X1, X2)));
					const int32 MaxX = FMath::Min(PanelRes - 1, FMath::CeilToInt32(FMath::Max3(X0, X1, X2)));
					const int32 MinY = FMath::Max(0, FMath::FloorToInt32(FMath::Min3(Y0, Y1, Y2)));
					const int32 MaxY = FMath::Min(PanelRes - 1, FMath::CeilToInt32(FMath::Max3(Y0, Y1, Y2)));
					if (MinX > MaxX || MinY > MaxY) continue;

					const float Den = (Y1 - Y2) * (X0 - X2) + (X2 - X1) * (Y0 - Y2);
					if (FMath::Abs(Den) < 1.0e-5f) continue;
					const float InvDen = 1.0f / Den;

					FColor BaseShade = ShadeClayNormal(TriN, -CamFwd, CamRight, CamUp);
					if (!bIsCloth)
					{
						// Tint underlying expanded body skin warm slate-peach so cloth poke-through stands out clearly
						BaseShade = FColor(
							static_cast<uint8>(FMath::Clamp(static_cast<int32>(BaseShade.R) * 85 / 100 + 28, 0, 255)),
							static_cast<uint8>(FMath::Clamp(static_cast<int32>(BaseShade.G) * 76 / 100 + 16, 0, 255)),
							static_cast<uint8>(FMath::Clamp(static_cast<int32>(BaseShade.B) * 72 / 100 + 14, 0, 255)),
							255);
					}
					else
					{
						const float C0 = ClothSignedClearanceMm.IsValidIndex(i0) ? ClothSignedClearanceMm[i0] : 5.0f;
						const float C1 = ClothSignedClearanceMm.IsValidIndex(i1) ? ClothSignedClearanceMm[i1] : 5.0f;
						const float C2 = ClothSignedClearanceMm.IsValidIndex(i2) ? ClothSignedClearanceMm[i2] : 5.0f;
						const float MinClear = FMath::Min3(C0, C1, C2);
						const bool bCrater =
							(ClothCraterFlag.IsValidIndex(i0) && ClothCraterFlag[i0]) ||
							(ClothCraterFlag.IsValidIndex(i1) && ClothCraterFlag[i1]) ||
							(ClothCraterFlag.IsValidIndex(i2) && ClothCraterFlag[i2]);
						if (MinClear < -0.5f)
						{
							BaseShade = FColor(245, 58, 68, 255);
						}
						else if (bCrater)
						{
							BaseShade = FColor(235, 90, 220, 255);
						}
						else
						{
							BaseShade = FColor(
								static_cast<uint8>(FMath::Clamp(static_cast<int32>(BaseShade.R) * 82 / 100 + 22, 0, 255)),
								static_cast<uint8>(FMath::Clamp(static_cast<int32>(BaseShade.G) * 92 / 100 + 26, 0, 255)),
								static_cast<uint8>(FMath::Clamp(static_cast<int32>(BaseShade.B) * 96 / 100 + 30, 0, 255)),
								255);
						}
					}

					for (int32 py = MinY; py <= MaxY; ++py)
					{
						const float FY = static_cast<float>(py) + 0.5f;
						for (int32 px = MinX; px <= MaxX; ++px)
						{
							const float FX = static_cast<float>(px) + 0.5f;
							const float W0 = ((Y1 - Y2) * (FX - X2) + (X2 - X1) * (FY - Y2)) * InvDen;
							const float W1 = ((Y2 - Y0) * (FX - X2) + (X0 - X2) * (FY - Y2)) * InvDen;
							const float W2 = 1.0f - W0 - W1;
							if (W0 < -1.0e-4f || W1 < -1.0e-4f || W2 < -1.0e-4f) continue;

							const float Z = W0 * Z0 + W1 * Z1 + W2 * Z2;
							const int32 ZIdx = py * PanelRes + px;
							if (Z > ZBuf[ZIdx])
							{
								ZBuf[ZIdx] = Z;
								const int32 CX = PanelX + px;
								const int32 CY = PanelY + py;
								if (CX >= 0 && CX < CanvasW && CY >= 0 && CY < CanvasH)
								{
									Canvas[CY * CanvasW + CX] = BaseShade;
								}
							}
						}
					}
				}
			};

			RasterMesh(BodyPos, BodyIdx, false);
			RasterMesh(ClothPos, ClothIdx, true);
		}

		static bool ComposeMorphTransientDiagnosticStripPng(
			const FString& OutputPngPath,
			int32 RequestedRes,
			const FClothMorphTransientReport& Report,
			const TArray<FVector3f>& TargetBodyPos,
			const TArray<uint32>& BodyIdx,
			const TArray<FVector3f>& BaseBodyPos,
			const TArray<FVector3f>& EarlyClothPos,
			const TArray<float>& EarlyClearanceMm,
			const TArray<FVector3f>& SettledClothPos,
			const TArray<float>& SettledClearanceMm,
			const TBitArray<>& SettledCraterMask,
			const TArray<uint32>& ClothIdx,
			const TArray<FVector3f>& ClothAnimPos,
			const TArray<FVector3f>& ClothOutNormals,
			const TArray<float>& ClothMaxDistCm,
			const TArray<FExpandedColliderPrim>& Colliders,
			const FVector& FocusCenter,
			double FocusRadiusCm,
			const FVector& CharLeft,
			const FVector& CharUp,
			const FVector& CharFwd)
		{
			if (OutputPngPath.IsEmpty()) return false;
			const FString Dir = FPaths::GetPath(OutputPngPath);
			if (!Dir.IsEmpty()) IFileManager::Get().MakeDirectory(*Dir, true);

			const int32 PanelRes = FMath::Clamp(RequestedRes, 192, 1024);
			const int32 HeaderH = 34;
			const int32 FooterH = 66;
			const int32 CanvasW = PanelRes * 4;
			const int32 CanvasH = HeaderH + PanelRes + FooterH;
			TArray<FColor> Canvas;
			Canvas.Init(FColor(18, 21, 27, 255), CanvasW * CanvasH);

			const double HalfSpan = FMath::Max(FocusRadiusCm, 12.0);
			// Viewer right = -CharLeft when viewing character from front (+CharFwd)
			const FVector ViewRight = (-CharLeft).GetSafeNormal();
			const TBitArray<> EmptyCrater(false, EarlyClothPos.Num());

			// Panel 1: Early transient (83 ms)
			RenderOrthoSurfacePanel(
				Canvas, CanvasW, CanvasH, 0, HeaderH, PanelRes,
				TargetBodyPos, BodyIdx, EarlyClothPos, ClothIdx, EarlyClearanceMm, EmptyCrater,
				FocusCenter, HalfSpan, ViewRight, CharUp, CharFwd);

			// Panel 2: Settled (1.2 s) or analytical horizon preview
			RenderOrthoSurfacePanel(
				Canvas, CanvasW, CanvasH, PanelRes, HeaderH, PanelRes,
				TargetBodyPos, BodyIdx, SettledClothPos, ClothIdx, SettledClearanceMm, SettledCraterMask,
				FocusCenter, HalfSpan, ViewRight, CharUp, CharFwd);

			// Panel 3: Sagittal Meridian Cutaway (Fwd vs Up around FocusCenter.Lat)
			{
				const int32 PX0 = PanelRes * 2;
				const double FocusLat = FVector::DotProduct(FocusCenter, CharLeft);
				const double SlabHalfLat = FMath::Max(2.2, HalfSpan * 0.14);
				const double InvSpan = static_cast<double>(PanelRes - 20) / (2.0 * HalfSpan);

				auto ToCutawayXY = [&](const FVector& P, int32& OutX, int32& OutY) -> bool
				{
					if (P.ContainsNaN()) return false;
					const double RelFwd = FVector::DotProduct(P - FocusCenter, CharFwd);
					const double RelUp = FVector::DotProduct(P - FocusCenter, CharUp);
					OutX = PX0 + 10 + FMath::RoundToInt32(static_cast<float>((RelFwd + HalfSpan) * InvSpan));
					OutY = HeaderH + 10 + FMath::RoundToInt32(static_cast<float>((HalfSpan - RelUp) * InvSpan));
					return (OutX >= PX0 + 2 && OutX < PX0 + PanelRes - 2 && OutY >= HeaderH + 2 && OutY < HeaderH + PanelRes - 2);
				};

				auto PlotSlabPoints = [&](const TArray<FVector3f>& Pts, const FColor& Col, int32 DotHalf)
				{
					for (const FVector3f& Pf : Pts)
					{
						const FVector P(Pf);
						if (P.ContainsNaN()) continue;
						if (FMath::Abs(FVector::DotProduct(P, CharLeft) - FocusLat) > SlabHalfLat) continue;
						int32 X = 0, Y = 0;
						if (!ToCutawayXY(P, X, Y)) continue;
						for (int32 dy = -DotHalf; dy <= DotHalf; ++dy)
						{
							for (int32 dx = -DotHalf; dx <= DotHalf; ++dx)
							{
								const int32 CX = X + dx, CY = Y + dy;
								if (CX >= PX0 && CX < PX0 + PanelRes && CY >= HeaderH && CY < HeaderH + PanelRes)
								{
									Canvas[CY * CanvasW + CX] = Col;
								}
							}
						}
					}
				};

				// Draw intersecting collider cross-sections + center crosshairs
				for (const FExpandedColliderPrim& C : Colliders)
				{
					if (C.Kind != EExpandedPrimKind::Sphere && C.Kind != EExpandedPrimKind::Capsule) continue;
					const FVector Mid = 0.5 * (C.CenterOrA + C.EndB);
					const double Rad = 0.5 * static_cast<double>(C.RadiusA + C.RadiusB);
					const double LatDist = FMath::Abs(FVector::DotProduct(Mid, CharLeft) - FocusLat);
					if (LatDist >= Rad) continue;
					const double SliceR = FMath::Sqrt(FMath::Max(0.0, Rad * Rad - LatDist * LatDist));
					int32 PrevX = 0, PrevY = 0;
					bool bHasPrev = false;
					for (int32 seg = 0; seg <= 32; ++seg)
					{
						const double Ang = (static_cast<double>(seg) / 32.0) * 2.0 * PI;
						const FVector RimP = Mid + CharFwd * (FMath::Cos(Ang) * SliceR) + CharUp * (FMath::Sin(Ang) * SliceR);
						int32 RX = 0, RY = 0;
						if (ToCutawayXY(RimP, RX, RY))
						{
							if (bHasPrev)
							{
								DrawLineSegment(Canvas, CanvasW, CanvasH, PrevX, PrevY, RX, RY, FColor(72, 196, 235, 255), 1);
							}
							PrevX = RX; PrevY = RY; bHasPrev = true;
						}
						else
						{
							bHasPrev = false;
						}
					}
					int32 CX = 0, CY = 0;
					if (ToCutawayXY(Mid, CX, CY))
					{
						DrawLineSegment(Canvas, CanvasW, CanvasH, FMath::Max(PX0 + 2, CX - 4), CY, FMath::Min(PX0 + PanelRes - 3, CX + 4), CY, FColor(255, 220, 70, 255), 1);
						DrawLineSegment(Canvas, CanvasW, CanvasH, CX, FMath::Max(HeaderH + 2, CY - 4), CX, FMath::Min(HeaderH + PanelRes - 3, CY + 4), FColor(255, 220, 70, 255), 1);
					}
				}

				PlotSlabPoints(BaseBodyPos, FColor(105, 112, 126, 255), 1);
				PlotSlabPoints(TargetBodyPos, FColor(235, 172, 140, 255), 1);

				// Plot MaxDistance horizon dots (green = clears expanded skin, red = choked/inverted)
				const int32 NumCA = FMath::Min3(ClothAnimPos.Num(), ClothOutNormals.Num(), ClothMaxDistCm.Num());
				for (int32 v = 0; v < NumCA; ++v)
				{
					const FVector AP(ClothAnimPos[v]);
					if (AP.ContainsNaN() || FMath::Abs(FVector::DotProduct(AP, CharLeft) - FocusLat) > SlabHalfLat) continue;
					const float MD = ClothMaxDistCm[v];
					if (MD <= 0.05f || MD > 500.0f) continue;
					const FVector OutDir = FVector(ClothOutNormals[v]).GetSafeNormal();
					const FVector HorP = AP + (OutDir.IsNearlyZero() ? CharFwd : OutDir) * static_cast<double>(MD);
					int32 HX = 0, HY = 0;
					if (ToCutawayXY(HorP, HX, HY))
					{
						bool bInv = false;
						double CollOut = -DBL_MAX;
						EvaluateColliderHorizonAgainstParticle(Colliders, AP, OutDir.IsNearlyZero() ? CharFwd : OutDir, MD, bInv, CollOut);
						const bool bBad = bInv || (CollOut > -1.0e5 && static_cast<double>(MD) < CollOut);
						const FColor HCol = bBad ? FColor(255, 64, 64, 255) : FColor(84, 232, 136, 255);
						for (int32 dy = -1; dy <= 1; ++dy)
						{
							for (int32 dx = -1; dx <= 1; ++dx)
							{
								const int32 CX = HX + dx, CY = HY + dy;
								if (CX >= PX0 && CX < PX0 + PanelRes && CY >= HeaderH && CY < HeaderH + PanelRes)
								{
									Canvas[CY * CanvasW + CX] = HCol;
								}
							}
						}
					}
				}
				PlotSlabPoints(SettledClothPos, FColor(245, 248, 255, 255), 1);
			}

			// Panel 4: Trajectory & Constraint Margin Summary Chart
			{
				const int32 PX0 = PanelRes * 3;
				const int32 PlotX0 = PX0 + 22;
				const int32 PlotX1 = PX0 + PanelRes - 16;
				const int32 PlotY0 = HeaderH + 26;
				const int32 PlotY1 = HeaderH + PanelRes - 62;
				DrawRectOutline(Canvas, CanvasW, CanvasH, PlotX0, PlotY0, PlotX1, PlotY1, FColor(68, 76, 92, 255), 1);

				if (Report.TrajectorySamples.Num() >= 2)
				{
					float MinP = FLT_MAX, MaxP = -FLT_MAX;
					float MaxT = 0.01f;
					for (const FMorphTransientTrajectorySample& S : Report.TrajectorySamples)
					{
						MinP = FMath::Min3(MinP, S.MorphedSkinApexProjCm, FMath::Min(S.MaxDistanceHorizonProjCm, S.ClothFrontProjCm));
						MaxP = FMath::Max3(MaxP, S.MorphedSkinApexProjCm, FMath::Max(S.MaxDistanceHorizonProjCm, S.ClothFrontProjCm));
						MaxT = FMath::Max(MaxT, S.TimeSec);
					}
					const float Pad = FMath::Max((MaxP - MinP) * 0.15f, 1.0f);
					MinP -= Pad;
					MaxP += Pad;
					const float SpanP = FMath::Max(MaxP - MinP, 0.5f);

					auto MapPt = [&](float T, float Val, int32& OutX, int32& OutY)
					{
						const float U = FMath::Clamp(T / MaxT, 0.0f, 1.0f);
						const float V = FMath::Clamp((Val - MinP) / SpanP, 0.0f, 1.0f);
						OutX = PlotX0 + 2 + FMath::RoundToInt32(U * static_cast<float>(PlotX1 - PlotX0 - 4));
						OutY = PlotY1 - 2 - FMath::RoundToInt32(V * static_cast<float>(PlotY1 - PlotY0 - 4));
					};

					for (int32 s = 1; s < Report.TrajectorySamples.Num(); ++s)
					{
						const FMorphTransientTrajectorySample& A = Report.TrajectorySamples[s - 1];
						const FMorphTransientTrajectorySample& B = Report.TrajectorySamples[s];
						int32 X0, Y0, X1, Y1;
						MapPt(A.TimeSec, A.MorphedSkinApexProjCm, X0, Y0);
						MapPt(B.TimeSec, B.MorphedSkinApexProjCm, X1, Y1);
						DrawLineSegment(Canvas, CanvasW, CanvasH, X0, Y0, X1, Y1, FColor(235, 172, 140, 255), 2);

						MapPt(A.TimeSec, A.MaxDistanceHorizonProjCm, X0, Y0);
						MapPt(B.TimeSec, B.MaxDistanceHorizonProjCm, X1, Y1);
						DrawLineSegment(Canvas, CanvasW, CanvasH, X0, Y0, X1, Y1,
							(Report.SphereCenterInversionVertexCount > 0 || Report.MaxDistanceSkinChokeVertexCount > 0)
								? FColor(255, 72, 72, 255) : FColor(84, 232, 136, 255), 2);

						MapPt(A.TimeSec, A.ClothFrontProjCm, X0, Y0);
						MapPt(B.TimeSec, B.ClothFrontProjCm, X1, Y1);
						DrawLineSegment(Canvas, CanvasW, CanvasH, X0, Y0, X1, Y1, FColor(110, 220, 255, 255), 2);
					}
				}

				const FString Card1 = FString::Printf(TEXT("EXP:%.0fMM INV:%d CHOKE:%d"),
					Report.PeakMorphOutwardExpansionMm, Report.SphereCenterInversionVertexCount, Report.MaxDistanceSkinChokeVertexCount);
				const FString Card2 = FString::Printf(TEXT("ARC:%.2fX TETH:%.2fX"),
					Report.RequiredMeridianArcRatio, Report.AvailableTetherScaleMax);
				const FString Card3 = FString::Printf(TEXT("MIN_SUB:%d REC_MD:%.1fCM"),
					Report.MinRequiredAntiTunnelSubsteps, Report.RecommendedMinMaxDistanceCm);
				DrawBitmapText(Canvas, CanvasW, CanvasH, Card1, PX0 + 10, PlotY1 + 8, FColor(225, 230, 240, 255), 1);
				DrawBitmapText(Canvas, CanvasW, CanvasH, Card2, PX0 + 10, PlotY1 + 24, FColor(255, 215, 130, 255), 1);
				DrawBitmapText(Canvas, CanvasW, CanvasH, Card3, PX0 + 10, PlotY1 + 40, FColor(120, 235, 255, 255), 1);
			}

			for (int32 p = 0; p < 4; ++p)
			{
				DrawRectOutline(Canvas, CanvasW, CanvasH, p * PanelRes, HeaderH, (p + 1) * PanelRes - 1, HeaderH + PanelRes - 1, FColor(58, 64, 78, 255), 1);
			}

			const int32 HdrScale = (PanelRes < 320) ? 1 : 2;
			DrawBitmapText(Canvas, CanvasW, CanvasH, TEXT("1: EARLY 83MS"), 10, 10, FColor(240, 244, 250, 255), HdrScale);
			DrawBitmapText(Canvas, CanvasW, CanvasH, TEXT("2: SETTLED"), PanelRes + 10, 10, FColor(240, 244, 250, 255), HdrScale);
			DrawBitmapText(Canvas, CanvasW, CanvasH, TEXT("3: MAXDIST SLICE"), PanelRes * 2 + 10, 10, FColor(255, 215, 130, 255), HdrScale);
			DrawBitmapText(Canvas, CanvasW, CanvasH, TEXT("4: RAMP & ARC"), PanelRes * 3 + 10, 10, FColor(120, 235, 255, 255), HdrScale);

			const FColor StatusCol = Report.bPassed ? FColor(84, 232, 136, 255) : FColor(255, 96, 96, 255);
			const FString Line1 = FString::Printf(
				TEXT("MORPH_CLOTH %s (%s) EXP=%.1fMM INV=%d CHOKE=%d(%.1fMM) ARC=%.2f/%.2f"),
				Report.bPassed ? TEXT("PASS") : TEXT("FAIL"),
				*Report.FailureCode,
				Report.PeakMorphOutwardExpansionMm,
				Report.SphereCenterInversionVertexCount,
				Report.MaxDistanceSkinChokeVertexCount,
				Report.WorstMaxDistanceShortfallMm,
				Report.RequiredMeridianArcRatio,
				Report.AvailableTetherScaleMax);
			const FString Line2 = FString::Printf(
				TEXT("EARLY_POKE=%d(%.1fMM) SETTLED_POKE=%d(%.1fMM) CRATER=%d MIN_SUBSTEPS=%d"),
				Report.EarlyTransientPokeVertexCount,
				Report.EarlyWorstPokeDepthMm,
				Report.SettledPokeVertexCount,
				Report.SettledWorstPokeDepthMm,
				Report.SettledCraterInversionVertexCount,
				Report.MinRequiredAntiTunnelSubsteps);
			const int32 S1 = (Line1.Len() * 12 + 28 <= CanvasW) ? 2 : 1;
			const int32 S2 = (Line2.Len() * 12 + 28 <= CanvasW) ? 2 : 1;
			const int32 FooterScale = FMath::Min(S1, S2);
			DrawBitmapText(Canvas, CanvasW, CanvasH, Line1, 14, HeaderH + PanelRes + 12, StatusCol, FooterScale);
			DrawBitmapText(Canvas, CanvasW, CanvasH, Line2, 14, HeaderH + PanelRes + 38, FColor(210, 218, 230, 255), FooterScale);

			return SaveColorBufferToPng(OutputPngPath, CanvasW, CanvasH, Canvas);
		}
	}

	FClothMorphTransientReport RunMorphExpansionClothTransientOptics(
		UObject* BodyMeshOrComponent,
		UObject* ClothGarmentMeshOrComponent,
		UPhysicsAsset* OptionalExpandedPhysicsAssetOverride,
		const FClothMorphTransientConfig& Config)
	{
		using namespace ClothMorphTransientInternal;

		FClothMorphTransientReport Report;
		Report.EvaluatedMorphName = Config.OptionalTargetMorphName.IsNone() ? TEXT("ActiveComponentState") : Config.OptionalTargetMorphName.ToString();

		auto FinalizeJsonAndReturn = [&](bool bBuildJson) -> FClothMorphTransientReport&
		{
			if (bBuildJson)
			{
				TSharedRef<FJsonObject> Root = MakeShared<FJsonObject>();
				Root->SetBoolField(TEXT("passed"), Report.bPassed);
				Root->SetBoolField(TEXT("used_hardware_rhi"), Report.bUsedHardwareRhi);
				Root->SetBoolField(TEXT("ran_live_transient_simulation"), Report.bRanLiveTransientSimulation);
				Root->SetStringField(TEXT("body_target"), Report.BodyTargetName);
				Root->SetStringField(TEXT("cloth_target"), Report.ClothTargetName);
				Root->SetStringField(TEXT("evaluated_morph_name"), Report.EvaluatedMorphName);
				Root->SetStringField(TEXT("failure_code"), Report.FailureCode);
				TArray<TSharedPtr<FJsonValue>> CodesArr;
				for (const FString& C : Report.FailureCodes) CodesArr.Add(MakeShared<FJsonValueString>(C));
				Root->SetArrayField(TEXT("failure_codes"), CodesArr);
				Root->SetNumberField(TEXT("evaluated_lod"), Report.EvaluatedLod);
				Root->SetNumberField(TEXT("expanding_region_cloth_vertex_count"), Report.ExpandingRegionClothVertexCount);
				Root->SetNumberField(TEXT("peak_morph_outward_expansion_mm"), Report.PeakMorphOutwardExpansionMm);
				Root->SetNumberField(TEXT("effective_collision_thickness_cm"), Report.EffectiveCollisionThicknessCm);
				Root->SetNumberField(TEXT("sphere_center_inversion_vertex_count"), Report.SphereCenterInversionVertexCount);
				Root->SetNumberField(TEXT("max_distance_skin_choke_vertex_count"), Report.MaxDistanceSkinChokeVertexCount);
				Root->SetNumberField(TEXT("worst_max_distance_shortfall_mm"), Report.WorstMaxDistanceShortfallMm);
				Root->SetNumberField(TEXT("recommended_min_max_distance_cm"), Report.RecommendedMinMaxDistanceCm);
				Root->SetNumberField(TEXT("required_meridian_arc_ratio"), Report.RequiredMeridianArcRatio);
				Root->SetNumberField(TEXT("available_tether_scale_max"), Report.AvailableTetherScaleMax);
				Root->SetNumberField(TEXT("min_required_anti_tunnel_substeps"), Report.MinRequiredAntiTunnelSubsteps);
				Root->SetNumberField(TEXT("evaluated_surface_step_per_substep_cm"), Report.EvaluatedSurfaceStepPerSubstepCm);
				Root->SetNumberField(TEXT("early_transient_poke_vertex_count"), Report.EarlyTransientPokeVertexCount);
				Root->SetNumberField(TEXT("early_worst_poke_depth_mm"), Report.EarlyWorstPokeDepthMm);
				Root->SetNumberField(TEXT("settled_poke_vertex_count"), Report.SettledPokeVertexCount);
				Root->SetNumberField(TEXT("settled_worst_poke_depth_mm"), Report.SettledWorstPokeDepthMm);
				Root->SetNumberField(TEXT("settled_crater_inversion_vertex_count"), Report.SettledCraterInversionVertexCount);
				Root->SetStringField(TEXT("diagnostic_strip_png_path"), Report.DiagnosticStripPngPath);

				FString OutStr;
				TSharedRef<TJsonWriter<>> Writer = TJsonWriterFactory<>::Create(&OutStr);
				FJsonSerializer::Serialize(Root, Writer);
				Report.SummaryJson = MoveTemp(OutStr);
			}
			return Report;
		};

		auto FailInput = [&](const TCHAR* Code, const FString& Msg) -> FClothMorphTransientReport
		{
			Report.bPassed = false;
			Report.FailureCode = Code;
			Report.FailureCodes.AddUnique(Code);
			Report.SummaryLog = FString::Printf(TEXT("[AgentDataOptics — ClothMorphTransient] FAIL (%s): %s"), Code, *Msg);
			FinalizeJsonAndReturn(true);
			return Report;
		};

		if (!IsValid(BodyMeshOrComponent) || !IsValid(ClothGarmentMeshOrComponent) ||
			BodyMeshOrComponent->HasAnyFlags(RF_ClassDefaultObject | RF_ArchetypeObject) || BodyMeshOrComponent->IsTemplate() ||
			ClothGarmentMeshOrComponent->HasAnyFlags(RF_ClassDefaultObject | RF_ArchetypeObject) || ClothGarmentMeshOrComponent->IsTemplate() ||
			(OptionalExpandedPhysicsAssetOverride != nullptr && (!IsValid(OptionalExpandedPhysicsAssetOverride) ||
			 OptionalExpandedPhysicsAssetOverride->HasAnyFlags(RF_ClassDefaultObject | RF_ArchetypeObject) || OptionalExpandedPhysicsAssetOverride->IsTemplate())))
		{
			return FailInput(TEXT("CLOTH_MORPH_INVALID_INPUT"), TEXT("Null, CDO, or template body/cloth/PhysicsAsset target."));
		}

		USkinnedMeshComponent* BodySkinned = Cast<USkinnedMeshComponent>(BodyMeshOrComponent);
		USkeletalMeshComponent* BodySkel = Cast<USkeletalMeshComponent>(BodyMeshOrComponent);
		const USkeletalMesh* BodyMesh = BodySkinned
			? Cast<USkeletalMesh>(BodySkinned->GetSkinnedAsset())
			: Cast<USkeletalMesh>(BodyMeshOrComponent);

		USkinnedMeshComponent* ClothSkinned = Cast<USkinnedMeshComponent>(ClothGarmentMeshOrComponent);
		USkeletalMeshComponent* ClothSkel = Cast<USkeletalMeshComponent>(ClothGarmentMeshOrComponent);
		const USkinnedAsset* ClothMesh = ClothSkinned
			? ClothSkinned->GetSkinnedAsset()
			: Cast<USkinnedAsset>(ClothGarmentMeshOrComponent);
		const USkeletalMesh* ClothAsSkelMesh = Cast<USkeletalMesh>(ClothMesh);
		const bool bIsDataflowChaosCloth = (ClothSkinned != nullptr && ClothSkel == nullptr && IsChaosClothComponent(ClothSkinned)) ||
			(ClothMesh != nullptr && ClothAsSkelMesh == nullptr);

		if (!IsValid(BodyMesh) || !IsValid(ClothMesh) || BodyMesh->IsCompiling() || ClothMesh->IsCompiling())
		{
			return FailInput(TEXT("CLOTH_MORPH_INVALID_INPUT"), TEXT("BodyMeshOrComponent must resolve to a compiled USkeletalMesh and ClothGarmentMeshOrComponent to a compiled USkeletalMesh or USkinnedAsset (UChaosClothAsset)."));
		}

		Report.BodyTargetName = BodySkinned ? BodySkinned->GetName() : BodyMesh->GetName();
		Report.ClothTargetName = ClothSkinned ? ClothSkinned->GetName() : ClothMesh->GetName();

		if (!Config.OptionalTargetMorphName.IsNone() && !DoesMorphExistOnMesh(BodyMesh, Config.OptionalTargetMorphName, Config.ActiveLOD))
		{
			return FailInput(TEXT("CLOTH_MORPH_INVALID_INPUT"),
				FString::Printf(TEXT("Requested MorphTarget '%s' does not exist on %s."), *Config.OptionalTargetMorphName.ToString(), *BodyMesh->GetName()));
		}

		TArray<TPair<int32, UClothingAssetCommon*>> CommonAssets;
		if (ClothAsSkelMesh)
		{
			const TArray<UClothingAssetBase*>& MeshClothes = ClothAsSkelMesh->GetMeshClothingAssets();
			for (int32 RawIdx = 0; RawIdx < MeshClothes.Num(); ++RawIdx)
			{
				if (UClothingAssetCommon* Common = Cast<UClothingAssetCommon>(MeshClothes[RawIdx]))
				{
					if (Common->LodData.Num() > 0)
					{
						CommonAssets.Emplace(RawIdx, Common);
					}
				}
			}
		}
		if (CommonAssets.Num() == 0 && !bIsDataflowChaosCloth)
		{
			return FailInput(TEXT("CLOTH_MORPH_NO_CLOTH_DATA"),
				FString::Printf(TEXT("No compiled UClothingAssetCommon found on %s."), *Report.ClothTargetName));
		}

		const FTransform BodyToCloth = (BodySkinned && ClothSkinned)
			? BodySkinned->GetComponentTransform().GetRelativeTransform(ClothSkinned->GetComponentTransform())
			: FTransform::Identity;

		const FReferenceSkeleton& BodyRefSkel = BodyMesh->GetRefSkeleton();
		TArray<FTransform> BodyBoneCS;
		if (!TryResolveEvaluatedComponentPoseCS(BodySkinned, BodyRefSkel, BodyBoneCS))
		{
			BuildRefBoneCS(BodyRefSkel, BodyBoneCS);
		}

		FVector CharUp, CharLeft, CharFwd;
		DeriveSkeletonAxes(BodyRefSkel, BodyBoneCS, CharUp, CharLeft, CharFwd);
		CharUp = BodyToCloth.TransformVectorNoScale(CharUp).GetSafeNormal();
		CharLeft = BodyToCloth.TransformVectorNoScale(CharLeft).GetSafeNormal();
		CharFwd = BodyToCloth.TransformVectorNoScale(CharFwd).GetSafeNormal();
		if (CharUp.IsNearlyZero()) CharUp = FVector::ZAxisVector;
		if (CharLeft.IsNearlyZero()) CharLeft = FVector::XAxisVector;
		if (CharFwd.IsNearlyZero()) CharFwd = FVector::YAxisVector;

		// Build Base vs Target morph weight maps
		TMap<FName, float> BaseMorphMap;
		TMap<FName, float> TargetMorphMap;
		if (BodySkel)
		{
			for (const auto& KV : BodySkel->GetMorphTargetCurves())
			{
				if (!KV.Key.IsNone() && FMath::IsFinite(KV.Value))
				{
					BaseMorphMap.Add(KV.Key, KV.Value);
					TargetMorphMap.Add(KV.Key, KV.Value);
				}
			}
		}
		if (!Config.OptionalTargetMorphName.IsNone())
		{
			BaseMorphMap.Add(Config.OptionalTargetMorphName, Config.BaseMorphWeight);
			TargetMorphMap.Add(Config.OptionalTargetMorphName, Config.TargetMorphWeight);
		}
		else
		{
			// When auditing an already-morphed component without an explicit morph name, Base is the un-morphed rest body
			BaseMorphMap.Reset();
		}

		FBodySurfaceData BaseBody;
		FBodySurfaceData TargetBody;
		if (!ExtractBodyMeshSurfaceWithMorphMap(BodyMesh, BodySkinned, Config.ActiveLOD, BaseMorphMap, BodyToCloth, BaseBody) ||
			!ExtractBodyMeshSurfaceWithMorphMap(BodyMesh, BodySkinned, Config.ActiveLOD, TargetMorphMap, BodyToCloth, TargetBody))
		{
			return FailInput(TEXT("CLOTH_MORPH_INVALID_INPUT"),
				FString::Printf(TEXT("Unable to read triangle surface geometry from %s."), *Report.BodyTargetName));
		}

		// When Hardware RHI is active and OptionalTargetMorphName is None (component already in morphed state),
		// verify/upgrade TargetBody positions from actual GPU SkinCache VRAM if sizes match!
		const bool bBodyHardwareRhi = (!GUsingNullRHI && GDynamicRHI != nullptr && FApp::CanEverRender() &&
			BodySkinned != nullptr && BodySkinned->GetWorld() != nullptr && BodySkinned->IsRegistered());
		if (bBodyHardwareRhi)
		{
			Report.bUsedHardwareRhi = true;
		}
		if (Config.OptionalTargetMorphName.IsNone() && bBodyHardwareRhi)
		{
			FActualGpuMeshReadbackData GpuBody;
			if (ReadActualGpuSkinCacheGeometryForComponent(const_cast<USkinnedMeshComponent*>(BodySkinned), GpuBody) &&
				GpuBody.bReadFromGpuVram &&
				GpuBody.ActiveLOD == TargetBody.ActiveLOD &&
				GpuBody.WorldPositions.Num() == TargetBody.Positions.Num())
			{
				const FTransform WorldToCloth = ClothSkinned
					? ClothSkinned->GetComponentTransform().Inverse()
					: BodySkinned->GetComponentTransform().Inverse();
				if (!WorldToCloth.ContainsNaN())
				{
					for (int32 v = 0; v < TargetBody.Positions.Num(); ++v)
					{
						if (GpuBody.WorldPositions[v].ContainsNaN()) continue;
						const FVector CP = WorldToCloth.TransformPosition(GpuBody.WorldPositions[v]);
						if (!CP.ContainsNaN()) TargetBody.Positions[v] = FVector3f(CP);
					}
					RecomputeSmoothNormals(TargetBody.Positions, TargetBody.Indices, TargetBody.Normals);
				}
			}
		}

		// Resolve Expanded PhysicsAsset colliders in Cloth CS
		const UPhysicsAsset* ActiveExpandedPA = OptionalExpandedPhysicsAssetOverride;
		if (!ActiveExpandedPA && ClothSkel && BodySkel)
		{
			for (const FClothCollisionSource& Src : ClothSkel->GetClothCollisionSources())
			{
				if (Src.SourceComponent.Get() == BodySkel && IsValid(Src.SourcePhysicsAsset.Get()))
				{
					ActiveExpandedPA = Src.SourcePhysicsAsset.Get();
					break;
				}
			}
		}
		if (!ActiveExpandedPA && BodySkinned) ActiveExpandedPA = BodySkinned->GetPhysicsAsset();
		if (!ActiveExpandedPA) ActiveExpandedPA = BodyMesh->GetPhysicsAsset();
		if (!ActiveExpandedPA) ActiveExpandedPA = ClothMesh->GetPhysicsAsset();

		TArray<FExpandedColliderPrim> ExpandedColliders;
		ExtractExpandedCollidersInTargetSpace(ActiveExpandedPA, BodyRefSkel, BodyBoneCS, BodyToCloth, ExpandedColliders);

		FBodyTriSpatialGrid BaseBodyGrid;
		FBodyTriSpatialGrid TargetBodyGrid;
		BaseBodyGrid.Build(BaseBody.Positions, BaseBody.Normals, BaseBody.Indices);
		TargetBodyGrid.Build(TargetBody.Positions, TargetBody.Normals, TargetBody.Indices);

		FBaseSurfaceGeodesicGraph BaseGeodesicGraph;
		if (BaseBody.Positions.Num() == TargetBody.Positions.Num())
		{
			BaseGeodesicGraph.Build(BaseBody.Positions, BaseBody.Normals, BaseBody.Indices);
		}

		// Measure peak outward skin expansion across valid body vertices
		double PeakSkinExpansionCm = 0.0;
		FVector PeakExpansionCenter = FVector::ZeroVector;
		FVector PeakExpansionOutDir = CharFwd;
		bool bFoundExpandingSkin = false;
		if (BaseBody.Positions.Num() == TargetBody.Positions.Num())
		{
			for (int32 v = 0; v < BaseBody.Positions.Num(); ++v)
			{
				if (!BaseBody.ValidVertMask[v]) continue;
				const FVector PBase(BaseBody.Positions[v]);
				const FVector PTarg(TargetBody.Positions[v]);
				if (PBase.ContainsNaN() || PTarg.ContainsNaN()) continue;
				const FVector NBase = FVector(BaseBody.Normals[v]).GetSafeNormal();
				const FVector Delta = PTarg - PBase;
				const double OutExp = NBase.IsNearlyZero() ? Delta.Size() : FVector::DotProduct(Delta, NBase);
				if (OutExp > PeakSkinExpansionCm)
				{
					PeakSkinExpansionCm = OutExp;
					PeakExpansionCenter = PTarg;
					PeakExpansionOutDir = NBase.IsNearlyZero() ? Delta.GetSafeNormal() : NBase;
					if (PeakExpansionOutDir.IsNearlyZero()) PeakExpansionOutDir = CharFwd;
					bFoundExpandingSkin = (OutExp > 0.20);
				}
			}
		}

		// Assemble Cloth ReferenceBoneSpace -> Cloth CS pose skinning matrices if ClothSkinned (or its LeaderPoseComponent) is posed
		const FReferenceSkeleton& ClothRefSkel = ClothMesh->GetRefSkeleton();
		TArray<FMatrix44f> ClothRefToEvalMats;
		bool bHasLiveClothPose = false;
		{
			TArray<FTransform> ClothCS;
			if (TryResolveEvaluatedComponentPoseCS(ClothSkinned, ClothRefSkel, ClothCS))
			{
				const TArray<FMatrix44f>& ClothRefInv = ClothMesh->GetRefBasesInvMatrix();
				const int32 NumCB = FMath::Min(ClothCS.Num(), ClothRefInv.Num());
				if (NumCB > 0)
				{
					ClothRefToEvalMats.SetNumUninitialized(NumCB);
					for (int32 b = 0; b < NumCB; ++b)
					{
						ClothRefToEvalMats[b] = ClothRefInv[b] * FMatrix44f(ClothCS[b].ToMatrixWithScale());
					}
					bHasLiveClothPose = true;
				}
			}
		}

		// Collect combined outer-wall cloth particles, MaxDistance, TetherScale, tethers, and reflected CollisionThickness
		TArray<FVector3f> CombinedAnimPos;
		TArray<FVector3f> CombinedRestPos;
		TArray<FVector3f> CombinedRestNorm;
		TArray<FVector3f> CombinedOutNorm;
		TArray<float> CombinedMaxDist;
		TArray<float> CombinedReqOutwardReach;
		TArray<uint32> CombinedClothIndices;
		TBitArray<> CombinedIsInner;
		float MaxReflectedCollThick = -1.0f;
		float MaxAvailableTetherScale = 0.0f;
		float MinExpandingTetherScale = FLT_MAX;
		float BindingOverApexTetherScale = -1.0f;
		bool bAnyTetherChokedByDynScale = false;
		bool bSawAnyActiveTethers = false;
		double MaxOverApexTetherRatio = 1.0;

		struct FClothAssetSimSlice
		{
			int32 RawAssetIdx = 0;
			const UClothingAssetCommon* Asset = nullptr;
			int32 ClothLodIdx = 0;
			int32 BaseOutV = 0;
			int32 NumSimV = 0;
		};
		TArray<FClothAssetSimSlice> AssetSlices;

		// Dataflow UChaosClothComponent / UChaosClothAsset fallback: extract active render-LOD mesh so morph-expansion
		// poke/clearance and live StepChaosClothComponentSync transient simulation work with zero link dependency on ChaosClothAssetEngine!
		if (bIsDataflowChaosCloth && CommonAssets.Num() == 0)
		{
			if (const FSkeletalMeshRenderData* DataflowRD = ClothMesh->GetResourceForRendering(); DataflowRD && DataflowRD->LODRenderData.Num() > 0)
			{
				const int32 SafeDFClothLod = FMath::Clamp(Config.ActiveLOD, 0, DataflowRD->LODRenderData.Num() - 1);
				Report.EvaluatedLod = SafeDFClothLod;
				const FSkeletalMeshLODRenderData& DFLodRD = DataflowRD->LODRenderData[SafeDFClothLod];
				const FPositionVertexBuffer& DFPosVB = DFLodRD.StaticVertexBuffers.PositionVertexBuffer;
				const FStaticMeshVertexBuffer& DFSMVB = DFLodRD.StaticVertexBuffers.StaticMeshVertexBuffer;
				const uint32 NumDFV = DFPosVB.GetNumVertices();
				const bool bCanReadDFPos = (NumDFV >= 3 && DFPosVB.GetVertexData() != nullptr && (!FPlatformProperties::RequiresCookedData() || DFPosVB.GetAllowCPUAccess()));
				const FRawStaticIndexBuffer16or32Interface* DFIB = IsMultiSizeIndexContainerCPUAccessible(DFLodRD.MultiSizeIndexContainer)
					? DFLodRD.MultiSizeIndexContainer.GetIndexBuffer()
					: nullptr;
				if (bCanReadDFPos && DFIB && DFIB->Num() >= 3)
				{
					const bool bCanReadDFNorm = IsStaticMeshTangentsCPUAccessible(DFSMVB, NumDFV);
					CombinedRestPos.Reserve(NumDFV);
					CombinedAnimPos.Reserve(NumDFV);
					CombinedRestNorm.Reserve(NumDFV);
					CombinedOutNorm.Reserve(NumDFV);
					CombinedMaxDist.Reserve(NumDFV);
					CombinedReqOutwardReach.Reserve(NumDFV);
					CombinedIsInner.Init(false, NumDFV);
					for (uint32 v = 0; v < NumDFV; ++v)
					{
						const FVector3f P = DFPosVB.VertexPosition(v);
						const FVector3f N = bCanReadDFNorm ? FVector3f(DFSMVB.VertexTangentZ(v)).GetSafeNormal() : FVector3f(0.0f, 1.0f, 0.0f);
						CombinedRestPos.Add(P);
						CombinedAnimPos.Add(P);
						CombinedRestNorm.Add(N);
						CombinedOutNorm.Add(N);
						CombinedMaxDist.Add(50.0f);
						CombinedReqOutwardReach.Add(0.0f);
					}
					// Skin CombinedAnimPos into the live cloth pose (matching BaseBody/TargetBody space) when posed!
					if (bHasLiveClothPose && ClothRefToEvalMats.Num() > 0)
					{
						const FSkinWeightVertexBuffer* DFSkinVB = DFLodRD.GetSkinWeightVertexBuffer();
						if (IsSkinWeightsCPUAccessible(DFSkinVB, NumDFV))
						{
							const uint32 MaxInf = DFSkinVB->GetMaxBoneInfluences();
							for (const FSkelMeshRenderSection& Sec : DFLodRD.RenderSections)
							{
								if (Sec.bDisabled) continue;
								for (uint32 lv = 0; lv < Sec.NumVertices; ++lv)
								{
									const uint32 gv = Sec.BaseVertexIndex + lv;
									if (gv >= NumDFV) continue;
									const FVector3f SrcP = CombinedAnimPos[gv];
									FVector3f SkinnedP = FVector3f::ZeroVector;
									float SumW = 0.0f;
									for (uint32 inf = 0; inf < MaxInf; ++inf)
									{
										const uint16 RawW = DFSkinVB->GetBoneWeight(gv, inf);
										if (RawW == 0) continue;
										const float W = static_cast<float>(RawW) / 65535.0f;
										const uint16 SecBone = DFSkinVB->GetBoneIndex(gv, inf);
										if (!Sec.BoneMap.IsValidIndex(SecBone)) continue;
										const int32 MeshBone = Sec.BoneMap[SecBone];
										if (!ClothRefToEvalMats.IsValidIndex(MeshBone)) continue;
										SkinnedP += ClothRefToEvalMats[MeshBone].TransformPosition(SrcP) * W;
										SumW += W;
									}
									if (SumW > 1.0e-4f && !SkinnedP.ContainsNaN())
									{
										CombinedAnimPos[gv] = SkinnedP / SumW;
									}
								}
							}
						}
					}
					for (const FSkelMeshRenderSection& Sec : DFLodRD.RenderSections)
					{
						if (Sec.bDisabled || Sec.NumTriangles == 0) continue;
						const uint32 StartI = Sec.BaseIndex;
						const uint32 EndI = FMath::Min<uint32>(StartI + Sec.NumTriangles * 3u, static_cast<uint32>(DFIB->Num()));
						for (uint32 i = StartI; i + 2 < EndI; i += 3)
						{
							const uint32 i0 = DFIB->Get(i), i1 = DFIB->Get(i + 1), i2 = DFIB->Get(i + 2);
							if (i0 < NumDFV && i1 < NumDFV && i2 < NumDFV)
							{
								CombinedClothIndices.Add(i0);
								CombinedClothIndices.Add(i1);
								CombinedClothIndices.Add(i2);
							}
						}
					}
					if (CombinedAnimPos.Num() >= 3 && CombinedClothIndices.Num() >= 3)
					{
						RecomputeSmoothNormals(CombinedAnimPos, CombinedClothIndices, CombinedOutNorm);
					}
				}
			}
			if (CombinedAnimPos.Num() < 3 || CombinedClothIndices.Num() < 3)
			{
				return FailInput(TEXT("CLOTH_MORPH_NO_CLOTH_DATA"),
					FString::Printf(TEXT("Failed to read render mesh geometry from Dataflow UChaosClothAsset %s."), *Report.ClothTargetName));
			}
		}

		for (const TPair<int32, UClothingAssetCommon*>& Pair : CommonAssets)
		{
			const UClothingAssetCommon* Asset = Pair.Value;
			int32 ClothLod = FMath::Clamp(Config.ActiveLOD, 0, Asset->LodData.Num() - 1);
			if (Asset->LodMap.IsValidIndex(Config.ActiveLOD) && Asset->LodData.IsValidIndex(Asset->LodMap[Config.ActiveLOD]))
			{
				ClothLod = Asset->LodMap[Config.ActiveLOD];
			}
			Report.EvaluatedLod = ClothLod;
			const FClothPhysicalMeshData& PhysMesh = Asset->LodData[ClothLod].PhysicalMeshData;
			const int32 NumSimV = PhysMesh.Vertices.Num();
			if (NumSimV < 3 || PhysMesh.Indices.Num() < 3) continue;

			const UClothConfigBase* PrimaryChaosCfg = nullptr;
			const UClothConfigBase* FallbackCfg = nullptr;
			for (const auto& ConfigKV : Asset->ClothConfigs)
			{
				const UClothConfigBase* CfgObj = ConfigKV.Value.Get();
				if (!CfgObj) continue;
				const FString ClsName = CfgObj->GetClass()->GetName();
				if (ClsName.Contains(TEXT("ChaosClothSharedSimConfig"), ESearchCase::IgnoreCase)) continue;
				if (ClsName.Contains(TEXT("ChaosClothConfig"), ESearchCase::IgnoreCase)) PrimaryChaosCfg = CfgObj;
				else if (!FallbackCfg) FallbackCfg = CfgObj;
			}
			const UClothConfigBase* MatCfg = PrimaryChaosCfg ? PrimaryChaosCfg : FallbackCfg;
			float CollThick = -1.0f;
			float TetherScaleLo = -1.0f, TetherScaleHi = -1.0f;
			float TetherStiffLo = 1.0f, TetherStiffHi = 1.0f;
			bool bUseGeodesic = true;
			if (MatCfg)
			{
				if (TryReadFloatProperty(MatCfg, TEXT("CollisionThickness"), CollThick) && CollThick >= 0.0f)
				{
					MaxReflectedCollThick = FMath::Max(MaxReflectedCollThick, CollThick);
				}
				TryReadWeightedValueLowHigh(MatCfg, TEXT("TetherScale"), TetherScaleLo, TetherScaleHi);
				TryReadWeightedValueLowHigh(MatCfg, TEXT("TetherStiffness"), TetherStiffLo, TetherStiffHi);
				if (const FBoolProperty* GeoP = FindFProperty<FBoolProperty>(MatCfg->GetClass(), TEXT("bUseGeodesicDistance")))
				{
					bUseGeodesic = GeoP->GetPropertyValue_InContainer(MatCfg);
				}
			}

			const FPointWeightMap* MaxDistMap = PhysMesh.FindWeightMap(EWeightMapTargetCommon::MaxDistance);
			const FPointWeightMap* TetherScaleMap = PhysMesh.FindWeightMap(ResolveChaosWeightMapTargetId(TEXT("TetherScale"), 1));
			const bool bHasTetherScaleMap = (TetherScaleMap != nullptr && TetherScaleMap->Num() == NumSimV && !TetherScaleMap->IsZeroed());

			TBitArray<> AssetInnerMask;
			ClassifyInnerWallSimVertices(PhysMesh, AssetInnerMask);

			const int32 BaseOutV = CombinedAnimPos.Num();
			AssetSlices.Add({ Pair.Key, Asset, ClothLod, BaseOutV, NumSimV });

			TArray<FVector3f> AssetOutNorms = PhysMesh.Normals;
			if (AssetOutNorms.Num() != NumSimV)
			{
				RecomputeSmoothNormals(PhysMesh.Vertices, PhysMesh.Indices, AssetOutNorms);
			}

			TArray<float> AssetReqOutwardAdvanceCm;
			AssetReqOutwardAdvanceCm.Init(0.0f, NumSimV);
			TArray<float> AssetVertTetherScale;
			AssetVertTetherScale.Init(1.0f, NumSimV);

			const float EffCollThick = (MaxReflectedCollThick >= 0.0f) ? MaxReflectedCollThick : 0.50f;

			for (int32 v = 0; v < NumSimV; ++v)
			{
				FVector3f AnimP = PhysMesh.Vertices[v];
				FVector3f OutN = AssetOutNorms[v];
				if (bHasLiveClothPose && PhysMesh.BoneData.Num() == NumSimV && !AnimP.ContainsNaN())
				{
					const FClothVertBoneData& BD = PhysMesh.BoneData[v];
					const int32 InfC = FMath::Clamp(BD.NumInfluences, 0, static_cast<int32>(FClothVertBoneData::MaxTotalInfluences));
					FVector3f AccP = FVector3f::ZeroVector;
					FVector3f AccN = FVector3f::ZeroVector;
					float SumW = 0.0f;
					for (int32 k = 0; k < InfC; ++k)
					{
						const float W = BD.BoneWeights[k];
						if (!FMath::IsFinite(W) || W <= 0.0f) continue;
						const int32 UsedIdx = static_cast<int32>(BD.BoneIndices[k]);
						int32 SkelBone = Asset->UsedBoneIndices.IsValidIndex(UsedIdx) ? Asset->UsedBoneIndices[UsedIdx] : INDEX_NONE;
						if (!ClothRefToEvalMats.IsValidIndex(SkelBone) && Asset->UsedBoneNames.IsValidIndex(UsedIdx))
						{
							SkelBone = ClothRefSkel.FindBoneIndex(Asset->UsedBoneNames[UsedIdx]);
						}
						if (ClothRefToEvalMats.IsValidIndex(SkelBone))
						{
							AccP += ClothRefToEvalMats[SkelBone].TransformPosition(AnimP) * W;
							AccN += ClothRefToEvalMats[SkelBone].TransformVector(OutN) * W;
							SumW += W;
						}
					}
					if (SumW > 1.0e-4f)
					{
						AnimP = AccP / SumW;
						OutN = (AccN / SumW).GetSafeNormal();
					}
				}

				const float MD = (MaxDistMap && MaxDistMap->Num() == NumSimV && FMath::IsFinite((*MaxDistMap)[v]))
					? FMath::Max(0.0f, (*MaxDistMap)[v])
					: 100.0f;

				// Determine effective TetherScale on this particle
				float VertTetherScale = 1.0f;
				if (bHasTetherScaleMap)
				{
					const float MapVal = (*TetherScaleMap)[v];
					if (TetherScaleLo >= 0.0f && TetherScaleHi >= 0.0f)
					{
						VertTetherScale = FMath::Lerp(TetherScaleLo, TetherScaleHi, FMath::Clamp(MapVal, 0.0f, 1.0f));
					}
					else if (FMath::IsFinite(MapVal) && MapVal > 0.05f)
					{
						VertTetherScale = MapVal;
					}
				}
				else if (TetherScaleLo > 0.0f)
				{
					VertTetherScale = TetherScaleLo;
				}
				AssetVertTetherScale[v] = VertTetherScale;

				// Query base & expanded body surfaces beneath AnimP
				FVector BaseCP = FVector::ZeroVector, BaseSN = FVector::ZeroVector;
				double BaseSignedClear = 0.0;
				int32 BaseClosestTriIdx = INDEX_NONE;
				const bool bFoundClosestBase = BaseBodyGrid.QueryClosestSurfacePoint(
					BaseBody.Positions, BaseBody.Normals, FVector(AnimP), 24.0, BaseCP, BaseSN, BaseSignedClear, &BaseClosestTriIdx);
				const bool bNearBase = bFoundClosestBase && FVector::DistSquared(FVector(AnimP), BaseCP) <= (16.0 * 16.0);

				FVector OutDir = bNearBase && !BaseSN.IsNearlyZero() ? BaseSN : FVector(OutN).GetSafeNormal();
				if (OutDir.IsNearlyZero()) OutDir = CharFwd;
				if (bNearBase && FVector::DotProduct(OutDir, BaseSN) < 0.0) OutDir = -OutDir;

				CombinedAnimPos.Add(AnimP);
				CombinedRestPos.Add(PhysMesh.Vertices[v]);
				CombinedRestNorm.Add(AssetOutNorms[v].GetSafeNormal());
				CombinedOutNorm.Add(FVector3f(OutDir));
				CombinedMaxDist.Add(MD);
				CombinedReqOutwardReach.Add(0.0f);
				CombinedIsInner.Add(AssetInnerMask[v]);

				if (AssetInnerMask[v] || AnimP.ContainsNaN()) continue;

				// Identical backward/forward trace ranges for both BaseBodyGrid and TargetBodyGrid so SkinDeltaCm never
				// compares mismatched fallback exits across different trace windows.
				constexpr double kOrderInvariantMaxFwdRayCm = 36.0;
				constexpr double kShellSeamAirBarrierCm = 0.20;
				const FVector ParticleOrigin(AnimP);
				double BaseSkinProjCm = bNearBase ? FVector::DotProduct(BaseCP - ParticleOrigin, OutDir) : -DBL_MAX;
				const double SharedMaxBackCm = bNearBase
					? FMath::Clamp(-BaseSkinProjCm + 4.0, 6.0, kOrderInvariantMaxFwdRayCm)
					: kOrderInvariantMaxFwdRayCm;

				int32 BaseAnchorGridTriIdx = BaseClosestTriIdx;
				FVector BaseAnchorPt = BaseCP;
				double BaseOpenAirBarrierS = DBL_MAX;
				bool bHitBaseRay = false;
				int32 BaseRayTriIdx = INDEX_NONE;
				FVector BaseRayPt = FVector::ZeroVector;
				{
					double BaseRayProj = -DBL_MAX;
					if (BaseBodyGrid.TraceOutwardSurfaceAlongRay(
						BaseBody.Positions, ParticleOrigin, OutDir, SharedMaxBackCm, kOrderInvariantMaxFwdRayCm, BaseRayProj, BaseRayPt,
						kShellSeamAirBarrierCm, /*bStopAtForwardOpenAirBarrier=*/true, /*bPreferNearestPositive=*/false,
						nullptr, nullptr, nullptr, &BaseRayTriIdx, nullptr, &BaseOpenAirBarrierS))
					{
						bHitBaseRay = true;
						BaseSkinProjCm = BaseRayProj;
						if (!bFoundClosestBase && BaseRayTriIdx != INDEX_NONE)
						{
							BaseAnchorGridTriIdx = BaseRayTriIdx;
							BaseAnchorPt = BaseRayPt;
						}
					}
				}

				const TArray<FVector3f>* MatchedBasePosPtr =
					(BaseBody.Positions.Num() == TargetBody.Positions.Num()) ? &BaseBody.Positions : nullptr;
				const bool bCanCheckArrivedOverhangs =
					(MatchedBasePosPtr != nullptr && BaseBodyGrid.Tris.IsValidIndex(BaseAnchorGridTriIdx));
				auto ArrivedOverhangLambda = [&](int32 TargetGridTriIdx, double HitSParam, const FVector& CandBasePt, bool bIsClosingExit) -> bool
				{
					if (!bCanCheckArrivedOverhangs || !TargetBodyGrid.Tris.IsValidIndex(TargetGridTriIdx)) return false;
					// Any forward slab reaching or enclosing a separate limb barrier that ALREADY sat across open air on BaseBody
					// is that pre-existing opposing limb (not a newly arrived near-field local overhang).
					if (bIsClosingExit && BaseOpenAirBarrierS < 1.0e8 && HitSParam >= (BaseOpenAirBarrierS - kShellSeamAirBarrierCm))
					{
						return false;
					}
					const FVector HitPt = ParticleOrigin + OutDir * HitSParam;
					if (FVector::DistSquared(HitPt, CandBasePt) < (0.20 * 0.20)) return false;
					// Surface must have arrived from behind/at Origin or swept sideways/vertically onto the ray (not an opposing
					// inner limb wall ahead of Origin that expanded inward toward Origin across open air).
					const FVector RelBase = CandBasePt - ParticleOrigin;
					const double BaseS = FVector::DotProduct(RelBase, OutDir);
					const double BasePerpSq = (RelBase - OutDir * BaseS).SizeSquared();
					if (BaseS > kShellSeamAirBarrierCm && BasePerpSq < (0.20 * 0.20)) return false;
					if (!bIsClosingExit)
					{
						const double MorphAdvAlongRay = FVector::DotProduct(HitPt - CandBasePt, OutDir);
						if (BaseS > kShellSeamAirBarrierCm && MorphAdvAlongRay < -0.05 && (BaseS * BaseS) > (2.25 * BasePerpSq))
						{
							return false;
						}
						// Reject opposing valley walls (e.g. medial inner-sleeve ray entering the lateral wall of an expanding breast across
						// the armpit) whose pre-morph BaseBody triangle normal ALREADY opposed OutDir before any overhang fold formed.
						const auto& ETri = TargetBodyGrid.Tris[TargetGridTriIdx];
						if (BaseBody.Positions.IsValidIndex(ETri.I0) && BaseBody.Positions.IsValidIndex(ETri.I1) && BaseBody.Positions.IsValidIndex(ETri.I2))
						{
							FVector BaseTriN = FVector::CrossProduct(
								FVector(BaseBody.Positions[ETri.I2]) - FVector(BaseBody.Positions[ETri.I0]),
								FVector(BaseBody.Positions[ETri.I1]) - FVector(BaseBody.Positions[ETri.I0])).GetSafeNormal();
							if (!BaseTriN.IsNearlyZero() && BaseBody.Normals.Num() == BaseBody.Positions.Num())
							{
								const FVector AvgBaseVN = FVector(BaseBody.Normals[ETri.I0] + BaseBody.Normals[ETri.I1] + BaseBody.Normals[ETri.I2]);
								if (!AvgBaseVN.IsNearlyZero() && FVector::DotProduct(BaseTriN, AvgBaseVN) < 0.0)
								{
									BaseTriN = -BaseTriN;
								}
							}
							if (!BaseTriN.IsNearlyZero() && FVector::DotProduct(BaseTriN, OutDir) < -0.15)
							{
								return false;
							}
						}
					}

					const auto& ATri = BaseBodyGrid.Tris[BaseAnchorGridTriIdx];
					const auto& TTri = TargetBodyGrid.Tris[TargetGridTriIdx];
					return BaseGeodesicGraph.IsGeodesicallyLocal(
						ATri.I0, ATri.I1, ATri.I2, BaseAnchorPt,
						TTri.I0, TTri.I1, TTri.I2, CandBasePt, OutDir);
				};
				TFunctionRef<bool(int32, double, const FVector&, bool)> ArrivedOverhangRef(ArrivedOverhangLambda);

				double ExpandedSkinProjCm = -DBL_MAX;
				FVector RayHitPt = FVector::ZeroVector;
				FVector HitBasePt = FVector::ZeroVector;
				bool bHasHitBasePt = false;
				int32 TargetHitTriIdx = INDEX_NONE;
				const bool bHitExpandedSkin = TargetBodyGrid.TraceOutwardSurfaceAlongRay(
					TargetBody.Positions, ParticleOrigin, OutDir, SharedMaxBackCm, kOrderInvariantMaxFwdRayCm, ExpandedSkinProjCm, RayHitPt,
					kShellSeamAirBarrierCm, /*bStopAtForwardOpenAirBarrier=*/true, /*bPreferNearestPositive=*/false,
					MatchedBasePosPtr, &HitBasePt, &bHasHitBasePt, &TargetHitTriIdx,
					bCanCheckArrivedOverhangs ? &ArrivedOverhangRef : nullptr);

				if (bHitExpandedSkin && BaseSkinProjCm <= -1.0e5 && bHasHitBasePt)
				{
					BaseSkinProjCm = FVector::DotProduct(HitBasePt - ParticleOrigin, OutDir);
				}

				bool bCenterInv = false;
				double ColliderOuterProjCm = -DBL_MAX;
				EvaluateColliderHorizonAgainstParticle(ExpandedColliders, ParticleOrigin, OutDir, MD, bCenterInv, ColliderOuterProjCm);

				// An unmoved target triangle (< 0.4 mm 3D displacement) can only represent a genuine skin horizon increase when a
				// closer occluding triangle hit along the identical ray on BaseBody moved/slid away to reveal a geodesically local
				// outer layer — preventing off-ray BaseCP or cross-feature fallbacks from fabricating expansion on stationary skin.
				bool bValidSkinHorizonDelta = true;
				if (bHitExpandedSkin && bHasHitBasePt && FVector::DistSquared(RayHitPt, HitBasePt) < (0.04 * 0.04))
				{
					bValidSkinHorizonDelta = false;
					if (bHitBaseRay && MatchedBasePosPtr != nullptr &&
						BaseBodyGrid.Tris.IsValidIndex(BaseRayTriIdx) &&
						TargetBodyGrid.Tris.IsValidIndex(TargetHitTriIdx))
					{
						const auto& BTri = BaseBodyGrid.Tris[BaseRayTriIdx];
						const auto& TTri = TargetBodyGrid.Tris[TargetHitTriIdx];
						const float MaxBaseOccluderMoveSq = FMath::Max3(
							FVector3f::DistSquared(TargetBody.Positions[BTri.I0], BaseBody.Positions[BTri.I0]),
							FVector3f::DistSquared(TargetBody.Positions[BTri.I1], BaseBody.Positions[BTri.I1]),
							FVector3f::DistSquared(TargetBody.Positions[BTri.I2], BaseBody.Positions[BTri.I2]));
						if (MaxBaseOccluderMoveSq >= (0.04f * 0.04f) &&
							BaseGeodesicGraph.IsGeodesicallyLocal(BTri.I0, BTri.I1, BTri.I2, BaseRayPt, TTri.I0, TTri.I1, TTri.I2, HitBasePt, OutDir))
						{
							bValidSkinHorizonDelta = true;
						}
					}
				}
				const double SkinDeltaCm = (bHitExpandedSkin && bValidSkinHorizonDelta && BaseSkinProjCm > -1.0e5)
					? (ExpandedSkinProjCm - BaseSkinProjCm)
					: 0.0;
				const bool bInExpandingRegion =
					(SkinDeltaCm >= 0.35) ||
					(OptionalExpandedPhysicsAssetOverride != nullptr && ColliderOuterProjCm >= 0.35);

				if (!bFoundExpandingSkin && SkinDeltaCm > PeakSkinExpansionCm)
				{
					PeakSkinExpansionCm = SkinDeltaCm;
					PeakExpansionCenter = RayHitPt;
					PeakExpansionOutDir = OutDir;
				}
				if (!bFoundExpandingSkin && ColliderOuterProjCm > PeakSkinExpansionCm && OptionalExpandedPhysicsAssetOverride != nullptr)
				{
					PeakSkinExpansionCm = ColliderOuterProjCm;
					PeakExpansionCenter = FVector(AnimP) + OutDir * ColliderOuterProjCm;
					PeakExpansionOutDir = OutDir;
				}

				if (bInExpandingRegion)
				{
					++Report.ExpandingRegionClothVertexCount;
					MaxAvailableTetherScale = FMath::Max(MaxAvailableTetherScale, VertTetherScale);
					MinExpandingTetherScale = FMath::Min(MinExpandingTetherScale, VertTetherScale);

					const double RequiredSkinReachCm = bHitExpandedSkin ? (ExpandedSkinProjCm + static_cast<double>(EffCollThick)) : -DBL_MAX;
					const double RequiredCollReachCm = (ColliderOuterProjCm > -1.0e5) ? (ColliderOuterProjCm + static_cast<double>(EffCollThick)) : -DBL_MAX;
					const double RequiredReachCm = FMath::Max(RequiredSkinReachCm, RequiredCollReachCm);
					if (RequiredReachCm > 0.0)
					{
						AssetReqOutwardAdvanceCm[v] = static_cast<float>(RequiredReachCm);
						CombinedReqOutwardReach[BaseOutV + v] = static_cast<float>(RequiredReachCm);
						Report.RecommendedMinMaxDistanceCm = FMath::Max(
							Report.RecommendedMinMaxDistanceCm,
							static_cast<float>(RequiredReachCm * 1.12 + 0.25));
					}

					if (bCenterInv)
					{
						++Report.SphereCenterInversionVertexCount;
					}

					// Choke check: MaxDistance cannot even clear expanded skin surface (or expanded collider front)
					const double HardSurfaceFloorCm = FMath::Max(
						bHitExpandedSkin ? ExpandedSkinProjCm : -DBL_MAX,
						(ColliderOuterProjCm > -1.0e5) ? ColliderOuterProjCm : -DBL_MAX);
					if (HardSurfaceFloorCm > 0.05 && static_cast<double>(MD) + 0.05 < HardSurfaceFloorCm)
					{
						++Report.MaxDistanceSkinChokeVertexCount;
						const float ShortfallMm = static_cast<float>((HardSurfaceFloorCm + static_cast<double>(EffCollThick) - static_cast<double>(MD)) * 10.0);
						Report.WorstMaxDistanceShortfallMm = FMath::Max(Report.WorstMaxDistanceShortfallMm, ShortfallMm);
					}
				}
			}

			for (int32 i = 0; i + 2 < PhysMesh.Indices.Num(); i += 3)
			{
				const uint32 i0 = PhysMesh.Indices[i], i1 = PhysMesh.Indices[i + 1], i2 = PhysMesh.Indices[i + 2];
				if (i0 < static_cast<uint32>(NumSimV) && i1 < static_cast<uint32>(NumSimV) && i2 < static_cast<uint32>(NumSimV) &&
					!AssetInnerMask[i0] && !AssetInnerMask[i1] && !AssetInnerMask[i2])
				{
					CombinedClothIndices.Add(static_cast<uint32>(BaseOutV) + i0);
					CombinedClothIndices.Add(static_cast<uint32>(BaseOutV) + i1);
					CombinedClothIndices.Add(static_cast<uint32>(BaseOutV) + i2);
				}
			}

			// Evaluate compiled tether over-apex meridian detour requirements
			const FClothTetherData& ActiveTethers = (bUseGeodesic && PhysMesh.GeodesicTethers.Tethers.Num() > 0)
				? PhysMesh.GeodesicTethers
				: (PhysMesh.EuclideanTethers.Tethers.Num() > 0 ? PhysMesh.EuclideanTethers : PhysMesh.GeodesicTethers);

			const bool bTethersStiffEnough = (FMath::Max(TetherStiffLo, TetherStiffHi) >= 0.05f);
			if (bTethersStiffEnough && ActiveTethers.Tethers.Num() > 0)
			{
				for (const TArray<TTuple<int32, int32, float>>& Batch : ActiveTethers.Tethers)
				{
					for (const TTuple<int32, int32, float>& T : Batch)
					{
						const int32 AnchorIdx = T.Get<0>();
						const int32 DynIdx = T.Get<1>();
						const float RefLen = T.Get<2>();
						if (AnchorIdx < 0 || AnchorIdx >= NumSimV || DynIdx < 0 || DynIdx >= NumSimV || RefLen < 2.0f) continue;
						if (AssetInnerMask[DynIdx]) continue;
						bSawAnyActiveTethers = true;

						const FVector AnchorP(CombinedAnimPos[BaseOutV + AnchorIdx]);
						const FVector DynBaseP(CombinedAnimPos[BaseOutV + DynIdx]);
						const FVector DynOut(CombinedOutNorm[BaseOutV + DynIdx]);
						const FVector DynReqP = DynBaseP + DynOut * static_cast<double>(AssetReqOutwardAdvanceCm[DynIdx]);

						double ReqLen = FVector::Dist(AnchorP, DynReqP);

						// If the tether chord from AnchorP (e.g. shoulder) to DynReqP (e.g. underbust/waist) lies on the SAME
						// outward hemisphere as PeakExpansionOutDir and passes behind PeakExpansionCenter, cloth must wrap OVER PeakExpansionCenter!
						const FVector AnchorOut(CombinedOutNorm[BaseOutV + AnchorIdx]);
						if (PeakSkinExpansionCm >= 1.0 &&
							FVector::DotProduct(DynOut, PeakExpansionOutDir) > 0.35 &&
							FVector::DotProduct(AnchorOut, PeakExpansionOutDir) > 0.15)
						{
							const double AnchorZ = FVector::DotProduct(AnchorP, CharUp);
							const double DynZ = FVector::DotProduct(DynReqP, CharUp);
							const double ApexZ = FVector::DotProduct(PeakExpansionCenter, CharUp);
							const double MinZ = FMath::Min(AnchorZ, DynZ);
							const double MaxZ = FMath::Max(AnchorZ, DynZ);
							const double SignedDZ = DynZ - AnchorZ;
							if (ApexZ > MinZ + 1.5 && ApexZ < MaxZ - 1.5 && FMath::Abs(SignedDZ) > 3.0)
							{
								const double SegT = FMath::Clamp((ApexZ - AnchorZ) / SignedDZ, 0.0, 1.0);
								const FVector ChordPt = FMath::Lerp(AnchorP, DynReqP, SegT);
								const double LatDiff = FMath::Abs(FVector::DotProduct(ChordPt - PeakExpansionCenter, CharLeft));
								if (LatDiff <= 4.5)
								{
									const double ApexOut = FVector::DotProduct(PeakExpansionCenter - ChordPt, PeakExpansionOutDir);
									if (ApexOut > 0.5)
									{
										const FVector OverApexPt = ChordPt + PeakExpansionOutDir * (ApexOut + static_cast<double>(EffCollThick));
										ReqLen = FMath::Max(ReqLen, FVector::Dist(AnchorP, OverApexPt) + FVector::Dist(OverApexPt, DynReqP));
									}
								}
							}
						}

						if (AssetReqOutwardAdvanceCm[DynIdx] > 0.35f || ReqLen > static_cast<double>(RefLen) * 1.03)
						{
							const double ReqRatio = ReqLen / static_cast<double>(RefLen);
							const float DynTetherScale = AssetVertTetherScale.IsValidIndex(DynIdx) ? AssetVertTetherScale[DynIdx] : 1.0f;
							// UE 5.9 FPBDLongRangeConstraintsBase::GetScale indexes TetherScale[GetEndIndex(Tether) == DynIdx]
							if (ReqRatio > static_cast<double>(DynTetherScale) + 0.04)
							{
								bAnyTetherChokedByDynScale = true;
								if (BindingOverApexTetherScale < 0.0f || (ReqRatio - static_cast<double>(DynTetherScale)) > (MaxOverApexTetherRatio - static_cast<double>(BindingOverApexTetherScale)))
								{
									BindingOverApexTetherScale = DynTetherScale;
								}
							}
							if (ReqRatio > MaxOverApexTetherRatio)
							{
								MaxOverApexTetherRatio = ReqRatio;
								if (!bAnyTetherChokedByDynScale)
								{
									BindingOverApexTetherScale = DynTetherScale;
								}
							}
						}
					}
				}
			}
		}

		Report.PeakMorphOutwardExpansionMm = static_cast<float>(FMath::Max(0.0, PeakSkinExpansionCm * 10.0));
		Report.EffectiveCollisionThicknessCm = (MaxReflectedCollThick >= 0.0f) ? FMath::Max(MaxReflectedCollThick, 0.05f) : 0.50f;
		if (BindingOverApexTetherScale > 0.0f)
		{
			Report.AvailableTetherScaleMax = BindingOverApexTetherScale;
		}
		else if (MinExpandingTetherScale < FLT_MAX * 0.5f)
		{
			Report.AvailableTetherScaleMax = MinExpandingTetherScale;
		}
		else
		{
			Report.AvailableTetherScaleMax = (MaxAvailableTetherScale > 0.0f) ? MaxAvailableTetherScale : 1.0f;
		}

		// Also compute direct 3D meridian surface arc growth across the peak-expanding lateral slice
		double SurfaceMeridianRatio = 1.0;
		if (PeakSkinExpansionCm >= 0.5 && BaseBody.Positions.Num() == TargetBody.Positions.Num())
		{
			const double PeakLat = FVector::DotProduct(PeakExpansionCenter, CharLeft);
			const double PeakZ = FVector::DotProduct(PeakExpansionCenter, CharUp);
			constexpr int32 NumBins = 18;
			constexpr double BinH = 1.5;
			const double ZStart = PeakZ - 0.5 * NumBins * BinH;
			TArray<double> BaseFront, TargFront;
			TArray<bool> HasBin;
			BaseFront.Init(-DBL_MAX, NumBins);
			TargFront.Init(-DBL_MAX, NumBins);
			HasBin.Init(false, NumBins);

			for (int32 v = 0; v < BaseBody.Positions.Num(); ++v)
			{
				if (!BaseBody.ValidVertMask[v]) continue;
				const FVector PB(BaseBody.Positions[v]);
				const FVector PT(TargetBody.Positions[v]);
				if (PB.ContainsNaN() || PT.ContainsNaN()) continue;
				if (FMath::Abs(FVector::DotProduct(PT, CharLeft) - PeakLat) > 2.5) continue;
				if (FVector::DotProduct(FVector(TargetBody.Normals[v]), CharFwd) < 0.05) continue;
				const int32 Bin = FMath::FloorToInt32(static_cast<float>((FVector::DotProduct(PT, CharUp) - ZStart) / BinH));
				if (Bin >= 0 && Bin < NumBins)
				{
					BaseFront[Bin] = FMath::Max(BaseFront[Bin], FVector::DotProduct(PB, CharFwd));
					TargFront[Bin] = FMath::Max(TargFront[Bin], FVector::DotProduct(PT, CharFwd));
					HasBin[Bin] = true;
				}
			}
			double BaseArc = 0.0, TargArc = 0.0;
			int32 PrevB = INDEX_NONE;
			for (int32 b = 0; b < NumBins; ++b)
			{
				if (!HasBin[b]) continue;
				if (PrevB != INDEX_NONE)
				{
					const double DZ = static_cast<double>(b - PrevB) * BinH;
					const double DB = BaseFront[b] - BaseFront[PrevB];
					const double DT = TargFront[b] - TargFront[PrevB];
					BaseArc += FMath::Sqrt(DZ * DZ + DB * DB);
					TargArc += FMath::Sqrt(DZ * DZ + DT * DT);
				}
				PrevB = b;
			}
			if (BaseArc >= 4.0 && TargArc > BaseArc)
			{
				SurfaceMeridianRatio = TargArc / BaseArc;
			}
		}

		Report.RequiredMeridianArcRatio = static_cast<float>(FMath::Max(SurfaceMeridianRatio, MaxOverApexTetherRatio));

		// Anti-tunneling substep requirement: per-substep outward collider/skin travel <= 0.90 * EffectiveCollisionThicknessCm
		const double SafeStepLimitCm = FMath::Max(0.90 * static_cast<double>(Report.EffectiveCollisionThicknessCm), 0.05);
		Report.MinRequiredAntiTunnelSubsteps = FMath::Max(1, FMath::CeilToInt32(static_cast<float>(PeakSkinExpansionCm / SafeStepLimitCm)));
		if (Config.ColliderRampSubsteps > 0)
		{
			Report.EvaluatedSurfaceStepPerSubstepCm = static_cast<float>(PeakSkinExpansionCm / static_cast<double>(Config.ColliderRampSubsteps));
		}

		// Prepare Early & Settled cloth geometry buffers (defaulting to analytical taut horizon preview when no live world component is available)
		TArray<FVector3f> EarlyClothPos = CombinedAnimPos;
		TArray<FVector3f> SettledClothPos = CombinedAnimPos;
		TArray<float> PreviewReach = CombinedReqOutwardReach;
		constexpr double kStaticContactPreviewMaxFwdCm = 4.0;
		for (int32 v = 0; v < CombinedAnimPos.Num(); ++v)
		{
			if (CombinedIsInner[v]) continue;
			const FVector AP(CombinedAnimPos[v]);
			const FVector OutD(CombinedOutNorm[v]);
			float DesiredReach = PreviewReach.IsValidIndex(v) ? PreviewReach[v] : 0.0f;
			if (DesiredReach <= 0.0f)
			{
				double SkinProj = -DBL_MAX;
				FVector HitPt = FVector::ZeroVector;
				if (TargetBodyGrid.TraceOutwardSurfaceAlongRay(
					TargetBody.Positions, AP, OutD, 0.0, kStaticContactPreviewMaxFwdCm, SkinProj, HitPt,
					0.20, /*bStopAtForwardOpenAirBarrier=*/true, /*bPreferNearestPositive=*/true) && SkinProj > 0.0)
				{
					DesiredReach = static_cast<float>(SkinProj + Report.EffectiveCollisionThicknessCm);
				}
			}
			if (DesiredReach > 0.0f)
			{
				PreviewReach[v] = DesiredReach;
				const float Reach = FMath::Min(CombinedMaxDist[v], DesiredReach);
				EarlyClothPos[v] = FVector3f(AP + OutD * static_cast<double>(Reach));
				SettledClothPos[v] = EarlyClothPos[v];
			}
		}
		// Sagitta chord compensation on analytical preview: ensure coarse cloth triangle faces clear convex expanding skin
		// up to each vertex's MaxDistance horizon (without lifting choked MaxDistance vertices past their cap!).
		if (CombinedClothIndices.Num() >= 3 && TargetBody.Positions.Num() == BaseBody.Positions.Num())
		{
			for (int32 pass = 0; pass < 2; ++pass)
			{
				TArray<FVector3f> PreviewNorms;
				RecomputeSmoothNormals(EarlyClothPos, CombinedClothIndices, PreviewNorms);
				for (int32 v = 0; v < PreviewNorms.Num(); ++v)
				{
					if (FVector3f::DotProduct(PreviewNorms[v], CombinedOutNorm[v]) < 0.0f) PreviewNorms[v] = -PreviewNorms[v];
				}
				FBodyTriSpatialGrid PreviewClothGrid;
				PreviewClothGrid.Build(EarlyClothPos, PreviewNorms, CombinedClothIndices);

				TArray<float> ExtraLift;
				ExtraLift.Init(0.0f, CombinedAnimPos.Num());
				bool bAnyChordLift = false;
				for (int32 bv = 0; bv < TargetBody.Positions.Num(); ++bv)
				{
					if (!TargetBody.ValidVertMask[bv]) continue;
					const FVector PT(TargetBody.Positions[bv]);
					const FVector PB(BaseBody.Positions[bv]);
					if (PT.ContainsNaN() || PB.ContainsNaN() || FVector::DistSquared(PT, PB) < 0.25 * 0.25) continue;
					FVector ClothCP, ClothSN;
					double BodyVsClothSignedCm = 0.0;
					if (PreviewClothGrid.QueryClosestSurfacePoint(EarlyClothPos, PreviewNorms, PT, 6.0, ClothCP, ClothSN, BodyVsClothSignedCm))
					{
						// BodyVsClothSignedCm > 0 means body vertex sits outside the coarse cloth triangle chord!
						const double DesiredMarginCm = static_cast<double>(Report.EffectiveCollisionThicknessCm) * 0.5;
						if (BodyVsClothSignedCm > -DesiredMarginCm)
						{
							const float LiftNeeded = static_cast<float>(BodyVsClothSignedCm + DesiredMarginCm + 0.15);
							for (int32 cv = 0; cv < EarlyClothPos.Num(); ++cv)
							{
								if (CombinedIsInner[cv]) continue;
								if (FVector::DistSquared(FVector(EarlyClothPos[cv]), ClothCP) <= 5.5 * 5.5)
								{
									ExtraLift[cv] = FMath::Max(ExtraLift[cv], LiftNeeded);
									bAnyChordLift = true;
								}
							}
						}
					}
				}
				if (!bAnyChordLift) break;
				for (int32 cv = 0; cv < CombinedAnimPos.Num(); ++cv)
				{
					if (CombinedIsInner[cv] || ExtraLift[cv] <= 0.0f) continue;
					PreviewReach[cv] += ExtraLift[cv];
					const float ClampedReach = FMath::Min(CombinedMaxDist[cv], PreviewReach[cv]);
					EarlyClothPos[cv] = FVector3f(FVector(CombinedAnimPos[cv]) + FVector(CombinedOutNorm[cv]) * static_cast<double>(ClampedReach));
					SettledClothPos[cv] = EarlyClothPos[cv];
				}
			}
		}

		const int32 TotalClothV = CombinedAnimPos.Num();
		TBitArray<> EarlyLiveVertMask(false, TotalClothV);
		TBitArray<> SettledLiveVertMask(false, TotalClothV);
		bool bCapturedLiveEarly = false;
		bool bCapturedLiveSettled = false;

		// Optional Live 120 Hz Two-Phase Transient Simulation when BodySkel & ClothSkel are registered in a valid UWorld
		UWorld* LiveWorld = ClothSkel ? ClothSkel->GetWorld() : (BodySkel ? BodySkel->GetWorld() : nullptr);
		if (IsValid(LiveWorld) && IsValid(BodySkel) && IsValid(ClothSkel) &&
			BodySkel->IsRegistered() && ClothSkel->IsRegistered() && !ClothSkel->bDisableClothSimulation)
		{
			const TMap<FName, float> SavedMorphCurves = BodySkel->GetMorphTargetCurves();
			const int32 PrevBodyForcedLod = BodySkel->GetForcedLOD();
			const int32 PrevClothForcedLod = ClothSkel->GetForcedLOD();
			const bool bPrevBodyEnableAnim = (BodySkel->bEnableAnimation != 0);
			const bool bPrevBodyEnableUro = (BodySkel->bEnableUpdateRateOptimizations != 0);
			const EVisibilityBasedAnimTickOption PrevBodyVisTick = BodySkel->VisibilityBasedAnimTickOption;
			const bool bPrevBodySuppress = (BodySkel->bSuppressNotifyEventDispatch != 0);
			const bool bPrevBodyAnimInEditor = GetSkelUpdateAnimationInEditor(BodySkel);
			const bool bPrevClothAnimInEditor = GetSkelUpdateAnimationInEditor(ClothSkel);
			const bool bPrevClothInEditor = GetSkelUpdateClothInEditor(ClothSkel);
			const EVisibilityBasedAnimTickOption PrevClothVisTick = ClothSkel->VisibilityBasedAnimTickOption;
			const bool bPrevWaitParallel = (ClothSkel->bWaitForParallelClothTask != 0);
			const bool bPrevClothSuppress = (ClothSkel->bSuppressNotifyEventDispatch != 0);
			const bool bHadSimInteractor = (ClothSkel->GetClothingSimulationInteractor() != nullptr);
			const bool bOverrideSingleMeshPA = (ClothSkel == BodySkel && OptionalExpandedPhysicsAssetOverride != nullptr &&
				BodySkel->PhysicsAssetOverride != OptionalExpandedPhysicsAssetOverride);
			UPhysicsAsset* PrevSingleMeshPAOverride = BodySkel->PhysicsAssetOverride;

			UPhysicsAsset* TempAddedPA = nullptr;
			if (OptionalExpandedPhysicsAssetOverride != nullptr && ClothSkel != BodySkel)
			{
				bool bAlreadyRegistered = false;
				for (const FClothCollisionSource& Src : ClothSkel->GetClothCollisionSources())
				{
					if (Src.SourceComponent.Get() == BodySkel && Src.SourcePhysicsAsset.Get() == OptionalExpandedPhysicsAssetOverride)
					{
						bAlreadyRegistered = true;
						break;
					}
				}
				if (!bAlreadyRegistered)
				{
					TempAddedPA = OptionalExpandedPhysicsAssetOverride;
				}
			}
			else if (ClothSkel != BodySkel && ClothSkel->GetClothCollisionSources().Num() == 0 && IsValid(BodySkel->GetPhysicsAsset()))
			{
				TempAddedPA = BodySkel->GetPhysicsAsset();
			}

			FScopedIntCVarOverrides ScopedClothSync(/*bInFlushBeforeAndAfter=*/false);
			ScopedClothSync.OverrideInt(TEXT("p.ChaosCloth.UseTimeStepSmoothing"), 0);
			ScopedClothSync.OverrideInt(TEXT("p.ClothPhysics.WaitForParallelClothTask"), 0);

			TWeakObjectPtr<USkeletalMeshComponent> WeakBody(BodySkel);
			TWeakObjectPtr<USkeletalMeshComponent> WeakCloth(ClothSkel);
			TWeakObjectPtr<UPhysicsAsset> WeakTempPA(TempAddedPA);
			TWeakObjectPtr<UPhysicsAsset> WeakPrevSinglePA(PrevSingleMeshPAOverride);
			TWeakObjectPtr<UWorld> WeakWorld(LiveWorld);
			FScopedCompanionFaceSync CompanionFaceSync(BodySkel, nullptr, nullptr, ClothSkel);

			ON_SCOPE_EXIT
			{
				USkeletalMeshComponent* B = WeakBody.Get();
				USkeletalMeshComponent* C = WeakCloth.Get();
				if (IsValid(B))
				{
					B->WaitForExistingParallelClothSimulation_GameThread();
				}
				if (IsValid(C) && C != B)
				{
					C->WaitForExistingParallelClothSimulation_GameThread();
				}
				if (Config.bRestoreStateOnExit)
				{
					B = WeakBody.Get();
					C = WeakCloth.Get();
					if (IsValid(B))
					{
						if (bOverrideSingleMeshPA)
						{
							B->SetPhysicsAsset(WeakPrevSinglePA.Get(), false);
						}
						B->SetForcedLOD(PrevBodyForcedLod);
						B->UpdateLODStatus();
						B->ClearMorphTargets();
						for (const auto& KV : SavedMorphCurves)
						{
							B->SetMorphTarget(KV.Key, KV.Value, false);
						}
						RefreshComponentMorphCurvesWithoutAnimEval(B);
					}
					CompanionFaceSync.SyncPoseFromBody(/*bMarkRenderDirty=*/true);
					C = WeakCloth.Get();
					B = WeakBody.Get();
					if (IsValid(C))
					{
						if (UPhysicsAsset* AddedPA = WeakTempPA.Get(); IsValid(AddedPA) && IsValid(B))
						{
							C->RemoveClothCollisionSource(B, AddedPA);
						}
						C->SetForcedLOD(PrevClothForcedLod);
						C->UpdateLODStatus();
						if (C != B && IsValid(B) && C->LeaderPoseComponent.Get() == B)
						{
							RefreshComponentMorphCurvesWithoutAnimEval(C);
						}
					}
				}
				// Always restore internal notify-suppression and tick-dispatch flags BEFORE RecreateClothingActors()
				// (UE 5.9 RecreateClothingActors inspects bUpdateClothInEditor to release transient Editor clothing actors).
				if (USkeletalMeshComponent* BFinal = WeakBody.Get(); IsValid(BFinal))
				{
					BFinal->bEnableAnimation = bPrevBodyEnableAnim;
					BFinal->bEnableUpdateRateOptimizations = bPrevBodyEnableUro;
					BFinal->VisibilityBasedAnimTickOption = PrevBodyVisTick;
					BFinal->bSuppressNotifyEventDispatch = bPrevBodySuppress;
					SetSkelUpdateAnimationInEditor(BFinal, bPrevBodyAnimInEditor);
				}
				if (USkeletalMeshComponent* CFinal = WeakCloth.Get(); IsValid(CFinal))
				{
					if (CFinal != WeakBody.Get())
					{
						CFinal->bSuppressNotifyEventDispatch = bPrevClothSuppress;
						SetSkelUpdateAnimationInEditor(CFinal, bPrevClothAnimInEditor);
					}
					SetSkelUpdateClothInEditor(CFinal, bPrevClothInEditor);
					CFinal->VisibilityBasedAnimTickOption = PrevClothVisTick;
					CFinal->bWaitForParallelClothTask = bPrevWaitParallel;
					if (Config.bRestoreStateOnExit)
					{
						CFinal->RecreateClothingActors();
						CFinal->UpdateClothTransform();
					}
				}
				if (UWorld* W = WeakWorld.Get(); IsValid(W))
				{
					W->SendAllEndOfFrameUpdates();
				}
			};

			BodySkel->bSuppressNotifyEventDispatch = true;
			SetSkelUpdateAnimationInEditor(BodySkel, true);
			if (Config.bTickPostProcessAnimDuringTransient && BodySkel->GetPostProcessInstance() != nullptr)
			{
				BodySkel->bEnableAnimation = true;
				BodySkel->bEnableUpdateRateOptimizations = false;
				// UE 5.9 AnimInstance.cpp:786-825 early-outs UpdateAnimation when OnlyTickMontagesWhenNotRendered && !bRecentlyRendered!
				BodySkel->VisibilityBasedAnimTickOption = EVisibilityBasedAnimTickOption::AlwaysTickPoseAndRefreshBones;
			}
			BodySkel->SetForcedLOD(TargetBody.ActiveLOD + 1);
			BodySkel->UpdateLODStatus();
			ClothSkel->SetForcedLOD(FMath::Max(0, Config.ActiveLOD) + 1);
			ClothSkel->UpdateLODStatus();
			ClothSkel->bSuppressNotifyEventDispatch = true;
			ClothSkel->bWaitForParallelClothTask = false;
			ClothSkel->VisibilityBasedAnimTickOption = EVisibilityBasedAnimTickOption::AlwaysTickPoseAndRefreshBones;
			SetSkelUpdateAnimationInEditor(ClothSkel, true);
			SetSkelUpdateClothInEditor(ClothSkel, true);

			const float SafeHz = FMath::Clamp(Config.SubstepHz, 30.0f, 240.0f);
			const float SubDt = 1.0f / SafeHz;

			auto ReadLiveClothPositionsInto = [&](TArray<FVector3f>& OutPos, TBitArray<>& OutLiveMask) -> bool
			{
				OutLiveMask.Init(false, TotalClothV);
				if (!WeakCloth.IsValid()) return false;
				TMap<int32, FClothSimulData> SimMap;
				FMatrix DummyL2W = FMatrix::Identity;
				float ClothBlendW = 0.0f;
				WeakCloth->GetUpdateClothSimulationData_AnyThread(SimMap, DummyL2W, ClothBlendW);
				if (ClothBlendW <= 1.0e-3f || SimMap.Num() == 0) return false;
				bool bCopiedAny = false;
				for (const FClothAssetSimSlice& Slice : AssetSlices)
				{
					const FClothSimulData* Sim = SimMap.Find(Slice.RawAssetIdx);
					if (!Sim || Sim->Positions.Num() != Slice.NumSimV || Sim->ComponentRelativeTransform.ContainsNaN()) continue;
					for (int32 lv = 0; lv < Slice.NumSimV; ++lv)
					{
						if (Sim->Positions[lv].ContainsNaN()) continue;
						const FVector CompP = Sim->ComponentRelativeTransform.TransformPosition(FVector(Sim->Positions[lv]));
						const int32 OutIdx = Slice.BaseOutV + lv;
						if (!CompP.ContainsNaN() && OutPos.IsValidIndex(OutIdx) && OutLiveMask.IsValidIndex(OutIdx))
						{
							OutPos[OutIdx] = FVector3f(CompP);
							OutLiveMask[OutIdx] = true;
							bCopiedAny = true;
						}
					}
				}
				return bCopiedAny;
			};

			// Step ONLY Body's PostProcessAnimInstance + sibling sim helper components while locking OptionalTargetMorphName
			// (without advancing the main AnimScriptInstance pose mid-transient!).
			// Verified against UE 5.9 SkeletalMeshComponent.cpp:1707-1725, 1782-1785, 2968-2984, 5194-5268.
			auto StepBodyPostProcessAndHelpers = [&](float LockedMorphWeight)
			{
				USkeletalMeshComponent* B = WeakBody.Get();
				if (!IsValid(B) || !Config.bTickPostProcessAnimDuringTransient) return;
				USkeletalMesh* BodyMeshAsset = B->GetSkeletalMeshAsset();
				bool bBodyMeshCompiling = false;
#if WITH_EDITOR
				bBodyMeshCompiling = (BodyMeshAsset != nullptr && BodyMeshAsset->IsCompiling());
#endif
				if (BodyMeshAsset != nullptr && !bBodyMeshCompiling && B->ShouldUpdatePostProcessInstance())
				{
					if (!Config.OptionalTargetMorphName.IsNone())
					{
						B->SetMorphTarget(Config.OptionalTargetMorphName, LockedMorphWeight, false);
					}
					RefreshComponentMorphCurvesWithoutAnimEval(B, /*bAlsoRefreshLeaderFollowers=*/false, /*bFlushEndOfFrame=*/false);
					if (!WeakBody.IsValid()) return;
					if (!B->bRequiredBonesUpToDate)
					{
						B->RecalcRequiredBones(B->GetPredictedLODLevel());
						if (!WeakBody.IsValid()) return;
					}
					// If AnimScriptInstance has never been updated yet, RefreshBoneTransforms() would call TickAnimation(0, false);
					// prime it once with dt=0 BEFORE stepping PostProcessAnimInstance by SubDt.
					if (UAnimInstance* MainInst = B->GetAnimInstance();
						IsValid(MainInst) && !MainInst->NeedsUpdate() && !MainInst->GetUpdateCounter().HasEverBeenUpdated())
					{
						B->TickAnimation(0.0f, /*bNeedsValidRootMotion=*/false);
						if (!WeakBody.IsValid()) return;
					}
					if (UAnimInstance* PostProc = B->GetPostProcessInstance(); IsValid(PostProc) && B->ShouldUpdatePostProcessInstance())
					{
						PostProc->UpdateAnimation(SubDt, /*bNeedsValidRootMotion=*/false);
						if (!WeakBody.IsValid()) return;
					}
					B->RefreshBoneTransforms(nullptr);
					if (!WeakBody.IsValid()) return;
					if (!Config.OptionalTargetMorphName.IsNone())
					{
						B->SetMorphTarget(Config.OptionalTargetMorphName, LockedMorphWeight, false);
					}
					RefreshComponentMorphCurvesWithoutAnimEval(B, /*bAlsoRefreshLeaderFollowers=*/true, /*bFlushEndOfFrame=*/false);
					if (!WeakBody.IsValid()) return;
					B->UpdateComponentToWorld();
					B->FinalizeBoneTransform();
					if (!WeakBody.IsValid()) return;
					B->RefreshFollowerComponents();
				}
				CompanionFaceSync.SyncPoseFromBody(/*bMarkRenderDirty=*/true);
				if (USkeletalMeshComponent* BAfter = WeakBody.Get(); IsValid(BAfter))
				{
					TickActorNonSkeletalHelperComponents(BAfter->GetOwner(), SubDt);
				}
			};

			// Optional GPU VRAM checkpoint overlay (dispatches Body + Face strictly BEFORE Cloth so SceneViewExtension
			// / MeshDeformer skin-contact offsets are reflected in Early & Settled checkpoints on Hardware RHI).
			// Match unskinned rest-pose PhysicalMeshData vertices + normals against unskinned LOD PositionVertexBuffer
			// so posed characters never mismatch coordinates or cross-match opposite double-wall linings!
			TUniquePtr<FCaptureSession> GpuSession;
			TWeakObjectPtr<USkinnedMeshComponent> WeakCompanionFaceForGpu;
			TArray<int32> SimVertToRenderVert;
			int32 EvalRenderLod = 0;
			int32 ExpectedRenderVertCount = 0;
			if (Config.bUseGpuVramReadback && Report.bUsedHardwareRhi && IsValid(LiveWorld))
			{
				GpuSession = MakeUnique<FCaptureSession>(LiveWorld, 256, /*bInEnableHardwareRhi=*/true);
				WeakCompanionFaceForGpu = FindCompanionFaceSkinnedComponent(BodySkel);
				const FSkeletalMeshRenderData* ClothRD = ClothMesh->GetResourceForRendering();
				EvalRenderLod = FMath::Clamp(Config.ActiveLOD, 0, ClothRD ? FMath::Max(0, ClothRD->LODRenderData.Num() - 1) : 0);
				if (ClothRD && ClothRD->LODRenderData.IsValidIndex(EvalRenderLod))
				{
					const FSkeletalMeshLODRenderData& ClothLodRD = ClothRD->LODRenderData[EvalRenderLod];
					const FPositionVertexBuffer& PosVB = ClothLodRD.StaticVertexBuffers.PositionVertexBuffer;
					const FStaticMeshVertexBuffer& SMVB = ClothLodRD.StaticVertexBuffers.StaticMeshVertexBuffer;
					const uint32 NumRV = PosVB.GetNumVertices();
					const bool bHasRenderNormals = (SMVB.GetNumVertices() == NumRV && SMVB.GetTangentData() != nullptr);
					if (NumRV > 0 && PosVB.GetVertexData() != nullptr)
					{
						ExpectedRenderVertCount = static_cast<int32>(NumRV);
						TMap<FIntVector, TArray<int32, TInlineAllocator<4>>> RenderGrid;
						constexpr float GCell = 0.5f;
						for (uint32 rv = 0; rv < NumRV; ++rv)
						{
							const FVector3f RP = PosVB.VertexPosition(rv);
							if (RP.ContainsNaN()) continue;
							RenderGrid.FindOrAdd(FIntVector(
								FMath::FloorToInt(RP.X / GCell),
								FMath::FloorToInt(RP.Y / GCell),
								FMath::FloorToInt(RP.Z / GCell))).Add(static_cast<int32>(rv));
						}
						SimVertToRenderVert.Init(INDEX_NONE, TotalClothV);
						for (int32 sv = 0; sv < TotalClothV; ++sv)
						{
							const FVector3f SP = CombinedRestPos.IsValidIndex(sv) ? CombinedRestPos[sv] : FVector3f::ZeroVector;
							const FVector3f SN = CombinedRestNorm.IsValidIndex(sv) ? CombinedRestNorm[sv] : FVector3f::ZeroVector;
							if (SP.ContainsNaN()) continue;
							const FIntVector C(FMath::FloorToInt(SP.X / GCell), FMath::FloorToInt(SP.Y / GCell), FMath::FloorToInt(SP.Z / GCell));
							int32 BestRV = INDEX_NONE;
							float BestD2 = 0.25f * 0.25f;
							for (int32 dz = -1; dz <= 1; ++dz)
								for (int32 dy = -1; dy <= 1; ++dy)
									for (int32 dx = -1; dx <= 1; ++dx)
										if (const auto* Bkt = RenderGrid.Find(C + FIntVector(dx, dy, dz)))
											for (int32 rv : *Bkt)
											{
												const float D2 = FVector3f::DistSquared(SP, PosVB.VertexPosition(static_cast<uint32>(rv)));
												if (D2 >= BestD2) continue;
												if (bHasRenderNormals && !SN.IsNearlyZero())
												{
													const FVector3f RN = FVector3f(SMVB.VertexTangentZ(static_cast<uint32>(rv))).GetSafeNormal();
													if (!RN.IsNearlyZero() && FVector3f::DotProduct(SN, RN) < 0.25f) continue;
												}
												BestD2 = D2;
												BestRV = rv;
											}
							SimVertToRenderVert[sv] = BestRV;
						}
					}
				}
			}

			auto OverlayGpuVramIntoSimPositions = [&](TArray<FVector3f>& InOutPos, TBitArray<>& InOutMask)
			{
				if (!GpuSession.IsValid() || !WeakBody.IsValid() || !WeakCloth.IsValid() ||
					SimVertToRenderVert.Num() != TotalClothV || ExpectedRenderVertCount <= 0)
				{
					return;
				}
				// Advance frame counter in unpaused live PIE so consecutive checkpoint dispatches run frame-deduped SVEs!
				if (UWorld* W = WeakWorld.Get(); IsValid(W) && W->IsGameWorld() && !W->IsPaused())
				{
					++GFrameCounter;
					if (W->Scene) W->Scene->IncrementFrameNumber();
				}
				const FActualGpuMeshReadbackData* BodyG = nullptr;
				const FActualGpuMeshReadbackData* ClothG = nullptr;
				if (!DispatchAndReadBodyBeforeGarmentGpuGeometry(
					*GpuSession, WeakBody.Get(), WeakCloth.Get(), WeakCompanionFaceForGpu.Get(), BodyG, ClothG, nullptr, /*bPrepareSession=*/true) ||
					!ClothG || !ClothG->bReadFromGpuVram || !ClothG->bVerticesInRenderOrder ||
					ClothG->ActiveLOD != EvalRenderLod ||
					ClothG->WorldPositions.Num() != ExpectedRenderVertCount ||
					!WeakCloth.IsValid())
				{
					return;
				}
				const FTransform ClothW2L = WeakCloth->GetComponentTransform().Inverse();
				int32 MappedCount = 0;
				for (int32 sv = 0; sv < TotalClothV; ++sv)
				{
					const int32 rv = SimVertToRenderVert[sv];
					if (rv != INDEX_NONE && ClothG->WorldPositions.IsValidIndex(rv) &&
						(!ClothG->ValidSectionVertexMask.IsValidIndex(rv) || ClothG->ValidSectionVertexMask[rv]))
					{
						const FVector LocP = ClothW2L.TransformPosition(ClothG->WorldPositions[rv]);
						if (!LocP.ContainsNaN())
						{
							InOutPos[sv] = FVector3f(LocP);
							InOutMask[sv] = true;
							++MappedCount;
						}
					}
				}
				if (MappedCount >= 8)
				{
					Report.bUsedGpuVramCheckpoints = true;
				}
			};

			// Warm up at Base state before snapping to Target state when an explicit morph transition was requested
			// (apply morph weights directly without TickAnimation/EvaluateAnimation so an active AnimInstance neither overwrites MorphTargetCurves nor advances pose)
			if (!Config.OptionalTargetMorphName.IsNone())
			{
				BodySkel->SetMorphTarget(Config.OptionalTargetMorphName, Config.BaseMorphWeight, false);
				RefreshComponentMorphCurvesWithoutAnimEval(BodySkel);
				if (ClothSkel != BodySkel && ClothSkel->LeaderPoseComponent.Get() == BodySkel)
				{
					RefreshComponentMorphCurvesWithoutAnimEval(ClothSkel);
				}
			}
			if (!bHadSimInteractor || !Config.OptionalTargetMorphName.IsNone())
			{
				ClothSkel->RecreateClothingActors();
				ClothSkel->UpdateClothTransform();
			}
			if (ClothSkel->GetClothingSimulationInteractor() != nullptr)
			{
				if (!Config.OptionalTargetMorphName.IsNone())
				{
					for (int32 w = 0; w < 6 && WeakCloth.IsValid(); ++w)
					{
						StepBodyPostProcessAndHelpers(Config.BaseMorphWeight);
						if (!WeakCloth.IsValid()) break;
						WeakCloth->TickClothing(SubDt, WeakCloth->ClothTickFunction);
						WeakCloth->WaitForExistingParallelClothSimulation_GameThread();
					}
				}

				// Snap/ramp to Target morphed state & register expanded PhysicsAsset collision source
				if (!Config.OptionalTargetMorphName.IsNone() && WeakBody.IsValid())
				{
					WeakBody->SetMorphTarget(Config.OptionalTargetMorphName, Config.TargetMorphWeight, false);
					RefreshComponentMorphCurvesWithoutAnimEval(WeakBody.Get());
					if (WeakCloth.IsValid() && WeakCloth.Get() != WeakBody.Get() && WeakCloth->LeaderPoseComponent.Get() == WeakBody.Get())
					{
						RefreshComponentMorphCurvesWithoutAnimEval(WeakCloth.Get());
					}
				}
				if (bOverrideSingleMeshPA && WeakBody.IsValid())
				{
					WeakBody->SetPhysicsAsset(OptionalExpandedPhysicsAssetOverride, true);
					if (WeakCloth.IsValid()) WeakCloth->UpdateClothTransform();
				}
				if (TempAddedPA && WeakCloth.IsValid() && WeakBody.IsValid())
				{
					WeakCloth->AddClothCollisionSource(WeakBody.Get(), TempAddedPA);
					WeakCloth->UpdateClothTransform();
				}

				const int32 EarlySteps = FMath::Max(1, FMath::RoundToInt32(FMath::Max(Config.EarlyTransientSettleSec, SubDt) * SafeHz));
				const int32 TotalSteps = FMath::Max(EarlySteps + 1, FMath::RoundToInt32(FMath::Clamp(Config.FullSettleDurationSec, 0.10f, 5.0f) * SafeHz));
				const int32 SampleStride = FMath::Max(1, TotalSteps / 16);

				const double MorphedApexFwd = FVector::DotProduct(PeakExpansionCenter, CharFwd);
				double MaxHorizonApexFwd = -DBL_MAX;
				for (int32 v = 0; v < CombinedAnimPos.Num(); ++v)
				{
					if (CombinedIsInner[v]) continue;
					if (FVector::DistSquared(FVector(CombinedAnimPos[v]), PeakExpansionCenter) <= 14.0 * 14.0)
					{
						const FVector HP = FVector(CombinedAnimPos[v]) + FVector(CombinedOutNorm[v]) * static_cast<double>(CombinedMaxDist[v]);
						MaxHorizonApexFwd = FMath::Max(MaxHorizonApexFwd, FVector::DotProduct(HP, CharFwd));
					}
				}
				if (MaxHorizonApexFwd <= -1.0e5) MaxHorizonApexFwd = MorphedApexFwd;

				TArray<FVector3f> TempStepPos = EarlyClothPos;
				TBitArray<> TempStepMask(false, TotalClothV);
				for (int32 step = 1; step <= TotalSteps && WeakCloth.IsValid(); ++step)
				{
					StepBodyPostProcessAndHelpers(Config.TargetMorphWeight);
					if (!WeakCloth.IsValid()) break;
					WeakCloth->TickClothing(SubDt, WeakCloth->ClothTickFunction);
					WeakCloth->WaitForExistingParallelClothSimulation_GameThread();

					const bool bIsEarly = (step == EarlySteps);
					const bool bIsFinal = (step == TotalSteps);
					if (bIsEarly || bIsFinal || (step % SampleStride == 0))
					{
						if (ReadLiveClothPositionsInto(TempStepPos, TempStepMask))
						{
							if (bIsEarly || bIsFinal)
							{
								OverlayGpuVramIntoSimPositions(TempStepPos, TempStepMask);
							}
							if (bIsEarly)
							{
								EarlyClothPos = TempStepPos;
								EarlyLiveVertMask = TempStepMask;
								bCapturedLiveEarly = true;
							}
							if (bIsFinal)
							{
								SettledClothPos = TempStepPos;
								SettledLiveVertMask = TempStepMask;
								bCapturedLiveSettled = true;
							}

							double FrontPeak = -DBL_MAX;
							int32 StepPokes = 0;
							for (int32 v = 0; v < TempStepPos.Num(); ++v)
							{
								if (CombinedIsInner[v] || !TempStepMask[v]) continue;
								const FVector P(TempStepPos[v]);
								if (FVector::DistSquared(P, PeakExpansionCenter) <= 14.0 * 14.0)
								{
									FrontPeak = FMath::Max(FrontPeak, FVector::DotProduct(P, CharFwd));
								}
								FVector CP, SN;
								double SignedClearCm = 0.0;
								if (TargetBodyGrid.QueryClosestSurfacePoint(TargetBody.Positions, TargetBody.Normals, P, 8.0, CP, SN, SignedClearCm))
								{
									if (SignedClearCm * 10.0 < -static_cast<double>(Config.MaxAllowedPokeDepthMm) && CombinedMaxDist[v] > 0.1f)
									{
										++StepPokes;
									}
								}
							}
							if (FrontPeak <= -1.0e5) FrontPeak = MorphedApexFwd;

							FMorphTransientTrajectorySample Samp;
							Samp.TimeSec = static_cast<float>(step) * SubDt;
							Samp.MorphedSkinApexProjCm = static_cast<float>(MorphedApexFwd);
							Samp.MaxDistanceHorizonProjCm = static_cast<float>(MaxHorizonApexFwd);
							Samp.ClothFrontProjCm = static_cast<float>(FrontPeak);
							Samp.PokeVertexCount = StepPokes;
							Report.TrajectorySamples.Add(Samp);
						}
					}
				}
				Report.bRanLiveTransientSimulation = (bCapturedLiveEarly || bCapturedLiveSettled);
			}
		}
		else if (bIsDataflowChaosCloth && IsValid(ClothSkinned) && IsValid(BodySkel) &&
			BodySkel->IsRegistered() && ClothSkinned->IsRegistered() && IsValid(ClothSkinned->GetWorld()))
		{
			UWorld* DataflowWorld = ClothSkinned->GetWorld();
			const TMap<FName, float> SavedBodyMorphs = BodySkel->GetMorphTargetCurves();
			FScopedChaosClothSimInEditorGuard DataflowSimGuard(ClothSkinned);
			FSkeletalAuditGuardOptions BodyGuardOpts;
			BodyGuardOpts.bEnableEditorAnimation = true;
			BodyGuardOpts.bSuppressNotifies = true;
			BodyGuardOpts.bDisableURO = true;
			BodyGuardOpts.bForceAlwaysTickPose = true;
			FScopedSkeletalAuditGuard BodyAuditGuard(BodySkel, BodyGuardOpts);
			TWeakObjectPtr<USkeletalMeshComponent> WeakDFBody(BodySkel);
			TWeakObjectPtr<USkinnedMeshComponent> WeakDFCloth(ClothSkinned);
			TWeakObjectPtr<UWorld> WeakDFWorld(DataflowWorld);
			ON_SCOPE_EXIT
			{
				if (Config.bRestoreStateOnExit)
				{
					if (USkeletalMeshComponent* B = WeakDFBody.Get(); IsValid(B))
					{
						B->ClearMorphTargets();
						for (const auto& KV : SavedBodyMorphs)
						{
							B->SetMorphTarget(KV.Key, KV.Value, false);
						}
						RefreshComponentMorphCurvesWithoutAnimEval(B, /*bAlsoRefreshLeaderFollowers=*/true, /*bFlushEndOfFrame=*/false);
					}
					if (USkinnedMeshComponent* C = WeakDFCloth.Get(); IsValid(C))
					{
						ResetClothSimulationAfterPoseRestore(C);
					}
				}
				if (UWorld* W = WeakDFWorld.Get(); IsValid(W))
				{
					W->SendAllEndOfFrameUpdates();
				}
			};

			const float SafeHz = FMath::Clamp(Config.SubstepHz, 30.0f, 240.0f);
			const float SubDt = 1.0f / SafeHz;
			const int32 EarlySteps = FMath::Max(1, FMath::RoundToInt32(FMath::Max(Config.EarlyTransientSettleSec, SubDt) * SafeHz));
			const int32 TotalSteps = FMath::Max(EarlySteps + 1, FMath::RoundToInt32(FMath::Clamp(Config.FullSettleDurationSec, 0.10f, 5.0f) * SafeHz));

			TUniquePtr<FCaptureSession> DFGpuSession;
			TWeakObjectPtr<USkinnedMeshComponent> WeakDFFace(FindCompanionFaceSkinnedComponent(BodySkel));
			if (Config.bUseGpuVramReadback && !GUsingNullRHI && GDynamicRHI != nullptr && FApp::CanEverRender())
			{
				DFGpuSession = MakeUnique<FCaptureSession>(DataflowWorld, 256, /*bInEnableHardwareRhi=*/true);
			}
			auto ReadDataflowPositionsInto = [&](TArray<FVector3f>& OutPos, TBitArray<>& OutMask) -> bool
			{
				OutMask.Init(false, TotalClothV);
				USkinnedMeshComponent* C = WeakDFCloth.Get();
				USkeletalMeshComponent* B = WeakDFBody.Get();
				if (!IsValid(C) || !IsValid(B)) return false;
				FActualGpuMeshReadbackData ReadData;
				bool bGot = false;
				if (DFGpuSession.IsValid())
				{
					const FActualGpuMeshReadbackData* BG = nullptr;
					const FActualGpuMeshReadbackData* CG = nullptr;
					if (DispatchAndReadBodyBeforeGarmentGpuGeometry(*DFGpuSession, B, C, WeakDFFace.Get(), BG, CG, nullptr, /*bPrepareSession=*/true) &&
						CG && CG->WorldPositions.Num() == TotalClothV)
					{
						ReadData = *CG;
						bGot = true;
						if (CG->bReadFromGpuVram) Report.bUsedGpuVramCheckpoints = true;
					}
				}
				if (!bGot && WeakDFCloth.IsValid())
				{
					if (ExtractActualWorldGeometryForPrimitive(WeakDFCloth.Get(), ReadData) && ReadData.WorldPositions.Num() == TotalClothV)
					{
						bGot = true;
					}
				}
				if (!bGot || !WeakDFCloth.IsValid()) return false;
				const FTransform ClothW2L = WeakDFCloth->GetComponentTransform().Inverse();
				for (int32 v = 0; v < TotalClothV; ++v)
				{
					if (!ReadData.WorldPositions[v].ContainsNaN())
					{
						const FVector LP = ClothW2L.TransformPosition(ReadData.WorldPositions[v]);
						if (!LP.ContainsNaN())
						{
							OutPos[v] = FVector3f(LP);
							OutMask[v] = true;
						}
					}
				}
				return true;
			};

			if (!Config.OptionalTargetMorphName.IsNone())
			{
				BodySkel->SetMorphTarget(Config.OptionalTargetMorphName, Config.BaseMorphWeight, false);
				RefreshComponentMorphCurvesWithoutAnimEval(BodySkel, /*bAlsoRefreshLeaderFollowers=*/true, /*bFlushEndOfFrame=*/false);
				for (int32 w = 0; w < 6 && WeakDFCloth.IsValid(); ++w)
				{
					StepChaosClothComponentSync(WeakDFCloth.Get(), SubDt);
				}
				if (WeakDFBody.IsValid())
				{
					WeakDFBody->SetMorphTarget(Config.OptionalTargetMorphName, Config.TargetMorphWeight, false);
					RefreshComponentMorphCurvesWithoutAnimEval(WeakDFBody.Get(), /*bAlsoRefreshLeaderFollowers=*/true, /*bFlushEndOfFrame=*/false);
				}
			}
			for (int32 step = 1; step <= TotalSteps && WeakDFCloth.IsValid(); ++step)
			{
				if (WeakDFBody.IsValid())
				{
					TickActorNonSkeletalHelperComponents(WeakDFBody->GetOwner(), SubDt);
				}
				if (!WeakDFCloth.IsValid()) break;
				StepChaosClothComponentSync(WeakDFCloth.Get(), SubDt);
				if (step == EarlySteps)
				{
					bCapturedLiveEarly = ReadDataflowPositionsInto(EarlyClothPos, EarlyLiveVertMask);
				}
				if (step == TotalSteps)
				{
					bCapturedLiveSettled = ReadDataflowPositionsInto(SettledClothPos, SettledLiveVertMask);
				}
			}
			Report.bRanLiveTransientSimulation = (bCapturedLiveEarly || bCapturedLiveSettled);
		}

		// Populate synthetic 2-point trajectory if live simulation did not run (asset-only / -NullRHI static audit)
		if (Report.TrajectorySamples.Num() == 0)
		{
			const double MorphedApexFwd = FVector::DotProduct(PeakExpansionCenter, CharFwd);
			const double BaseApexFwd = MorphedApexFwd - PeakSkinExpansionCm;
			const double HorFwd = MorphedApexFwd + static_cast<double>(Report.EffectiveCollisionThicknessCm) - static_cast<double>(Report.WorstMaxDistanceShortfallMm) * 0.1;
			Report.TrajectorySamples.Add({ 0.0f, static_cast<float>(BaseApexFwd), static_cast<float>(HorFwd), static_cast<float>(BaseApexFwd + Report.EffectiveCollisionThicknessCm), 0 });
			Report.TrajectorySamples.Add({ Config.FullSettleDurationSec, static_cast<float>(MorphedApexFwd), static_cast<float>(HorFwd), static_cast<float>(FMath::Min(HorFwd, MorphedApexFwd + Report.EffectiveCollisionThicknessCm)), Report.MaxDistanceSkinChokeVertexCount });
		}

		// Evaluate Early & Settled clearances + Volcano-Crater concave inversions over the expanding region
		TArray<float> EarlyClearanceMm;
		TArray<float> SettledClearanceMm;
		TBitArray<> SettledCraterMask(false, TotalClothV);
		EarlyClearanceMm.Init(10.0f, TotalClothV);
		SettledClearanceMm.Init(10.0f, TotalClothV);

		// Build cloth vertex adjacency for settled concave crater detection
		TArray<TArray<int32>> ClothAdj;
		ClothAdj.SetNum(TotalClothV);
		for (int32 i = 0; i + 2 < CombinedClothIndices.Num(); i += 3)
		{
			const int32 a = static_cast<int32>(CombinedClothIndices[i]);
			const int32 b = static_cast<int32>(CombinedClothIndices[i + 1]);
			const int32 c = static_cast<int32>(CombinedClothIndices[i + 2]);
			if (a < TotalClothV && b < TotalClothV && c < TotalClothV)
			{
				ClothAdj[a].AddUnique(b); ClothAdj[a].AddUnique(c);
				ClothAdj[b].AddUnique(a); ClothAdj[b].AddUnique(c);
				ClothAdj[c].AddUnique(a); ClothAdj[c].AddUnique(b);
			}
		}

		const double SafePokeFloorMm = -static_cast<double>(FMath::Max(Config.MaxAllowedPokeDepthMm, 0.1f));
		for (int32 v = 0; v < TotalClothV; ++v)
		{
			if (CombinedIsInner[v]) continue;

			const bool bEvalLiveEarlyV = bCapturedLiveEarly && EarlyLiveVertMask[v];
			const bool bEvalLiveSettledV = bCapturedLiveSettled && SettledLiveVertMask[v];

			FVector BaseCP = FVector::ZeroVector, BaseSN = FVector::UpVector;
			double BaseClearCm = 0.0;
			const bool bNearBase = (bEvalLiveEarlyV || bEvalLiveSettledV)
				? BaseBodyGrid.QueryClosestSurfacePoint(BaseBody.Positions, BaseBody.Normals, FVector(CombinedAnimPos[v]), 14.0, BaseCP, BaseSN, BaseClearCm)
				: false;

			if (bEvalLiveEarlyV)
			{
				if (CombinedMaxDist[v] >= 0.1f)
				{
					FVector EarlyCP, EarlySN;
					double EarlyClearCm = 0.0;
					if (TargetBodyGrid.QueryClosestSurfacePoint(TargetBody.Positions, TargetBody.Normals, FVector(EarlyClothPos[v]), 10.0, EarlyCP, EarlySN, EarlyClearCm))
					{
						const bool bRegionExpanded = !bNearBase || (FVector::Dist(EarlyCP, BaseCP) >= 0.30);
						if (bRegionExpanded)
						{
							EarlyClearanceMm[v] = static_cast<float>(EarlyClearCm * 10.0);
							if (EarlyClearCm * 10.0 < SafePokeFloorMm)
							{
								++Report.EarlyTransientPokeVertexCount;
								Report.EarlyWorstPokeDepthMm = FMath::Max(Report.EarlyWorstPokeDepthMm, static_cast<float>(-EarlyClearCm * 10.0));
							}
						}
					}
				}
			}
			else
			{
				FVector EarlyCP, EarlySN;
				double EarlyClearCm = 0.0;
				if (TargetBodyGrid.QueryClosestSurfacePoint(TargetBody.Positions, TargetBody.Normals, FVector(EarlyClothPos[v]), 10.0, EarlyCP, EarlySN, EarlyClearCm))
				{
					EarlyClearanceMm[v] = static_cast<float>(EarlyClearCm * 10.0);
				}
			}

			if (bEvalLiveSettledV)
			{
				if (CombinedMaxDist[v] >= 0.1f)
				{
					FVector SetCP, SetSN;
					double SetClearCm = 0.0;
					if (TargetBodyGrid.QueryClosestSurfacePoint(TargetBody.Positions, TargetBody.Normals, FVector(SettledClothPos[v]), 10.0, SetCP, SetSN, SetClearCm))
					{
						const bool bRegionExpanded = !bNearBase || (FVector::Dist(SetCP, BaseCP) >= 0.30);
						if (bRegionExpanded)
						{
							SettledClearanceMm[v] = static_cast<float>(SetClearCm * 10.0);
							if (SetClearCm * 10.0 < SafePokeFloorMm)
							{
								++Report.SettledPokeVertexCount;
								Report.SettledWorstPokeDepthMm = FMath::Max(Report.SettledWorstPokeDepthMm, static_cast<float>(-SetClearCm * 10.0));
							}

							// Concave volcano-crater check: settled cloth vertex pushed inward relative to both expanded skin AND its 1-ring cloth neighbors
							if (ClothAdj[v].Num() >= 3 && SetClearCm < -0.15)
							{
								FVector NeighborMean = FVector::ZeroVector;
								int32 LiveNbCount = 0;
								for (const int32 nb : ClothAdj[v])
								{
									if (SettledLiveVertMask.IsValidIndex(nb) && SettledLiveVertMask[nb])
									{
										NeighborMean += FVector(SettledClothPos[nb]);
										++LiveNbCount;
									}
								}
								if (LiveNbCount >= 3)
								{
									NeighborMean /= static_cast<double>(LiveNbCount);
									const double ConcaveDipCm = FVector::DotProduct(NeighborMean - FVector(SettledClothPos[v]), SetSN);
									if (ConcaveDipCm >= 0.25)
									{
										SettledCraterMask[v] = true;
										++Report.SettledCraterInversionVertexCount;
									}
								}
							}
						}
					}
				}
			}
			else
			{
				FVector SetCP, SetSN;
				double SetClearCm = 0.0;
				if (TargetBodyGrid.QueryClosestSurfacePoint(TargetBody.Positions, TargetBody.Normals, FVector(SettledClothPos[v]), 10.0, SetCP, SetSN, SetClearCm))
				{
					SettledClearanceMm[v] = static_cast<float>(SetClearCm * 10.0);
				}
			}
		}

		// Reverse direction check (TargetBody expanding vertices -> interior outer Cloth triangle faces) so sharp convex crowns
		// (e.g. breast apex / papilla) poking through a coarse cloth triangle chord are caught while excluding intentional bare
		// skin outside open necklines, V-necks, armholes, or hems!
		if ((bCapturedLiveEarly || bCapturedLiveSettled) && CombinedClothIndices.Num() >= 3 && TargetBody.Positions.Num() == BaseBody.Positions.Num())
		{
			// 27-neighbor welded canonical vertex map on rest outer cloth vertices for open boundary edge extraction
			TArray<int32> CanonOf;
			CanonOf.Init(INDEX_NONE, TotalClothV);
			{
				constexpr float RimWeldCellCm = 0.10f; // 1.0 mm spatial hash cell
				constexpr float RimWeldTolSq = 0.03f * 0.03f; // 0.3 mm UV/sewing-seam weld tolerance
				TMap<FIntVector, TArray<int32>> WeldGrid;
				auto QuantizeRim = [](const FVector3f& P, float Cell) -> FIntVector
				{
					return FIntVector(FMath::FloorToInt32(P.X / Cell), FMath::FloorToInt32(P.Y / Cell), FMath::FloorToInt32(P.Z / Cell));
				};
				for (int32 cv = 0; cv < TotalClothV; ++cv)
				{
					if (CombinedIsInner[cv] || CombinedAnimPos[cv].ContainsNaN()) continue;
					const FVector3f& P = CombinedAnimPos[cv];
					const FIntVector C = QuantizeRim(P, RimWeldCellCm);
					int32 FoundCanon = INDEX_NONE;
					for (int32 dx = -1; dx <= 1 && FoundCanon == INDEX_NONE; ++dx)
					{
						for (int32 dy = -1; dy <= 1 && FoundCanon == INDEX_NONE; ++dy)
						{
							for (int32 dz = -1; dz <= 1 && FoundCanon == INDEX_NONE; ++dz)
							{
								if (const TArray<int32>* Bkt = WeldGrid.Find(C + FIntVector(dx, dy, dz)))
								{
									for (const int32 cand : *Bkt)
									{
										if (FVector3f::DistSquared(P, CombinedAnimPos[cand]) <= RimWeldTolSq)
										{
											FoundCanon = cand;
											break;
										}
									}
								}
							}
						}
					}
					if (FoundCanon == INDEX_NONE)
					{
						FoundCanon = cv;
						WeldGrid.FindOrAdd(C).Add(cv);
					}
					CanonOf[cv] = FoundCanon;
				}
			}

			auto AccumulateBodyChordPokes = [&](const TArray<FVector3f>& ClothPosBuf, const TBitArray<>& LiveVertMask, int32& InOutPokeCount, float& InOutWorstPokeMm)
			{
				TArray<uint32> LiveClothIndices;
				LiveClothIndices.Reserve(CombinedClothIndices.Num());
				TMap<uint64, int32> EdgeTriCounts;
				TMap<uint64, TPair<int32, int32>> RepEdgeVerts;
				for (int32 i = 0; i + 2 < CombinedClothIndices.Num(); i += 3)
				{
					const int32 i0 = static_cast<int32>(CombinedClothIndices[i]);
					const int32 i1 = static_cast<int32>(CombinedClothIndices[i + 1]);
					const int32 i2 = static_cast<int32>(CombinedClothIndices[i + 2]);
					if (!LiveVertMask.IsValidIndex(i0) || !LiveVertMask.IsValidIndex(i1) || !LiveVertMask.IsValidIndex(i2)) continue;
					if (!LiveVertMask[i0] || !LiveVertMask[i1] || !LiveVertMask[i2]) continue;
					LiveClothIndices.Add(static_cast<uint32>(i0));
					LiveClothIndices.Add(static_cast<uint32>(i1));
					LiveClothIndices.Add(static_cast<uint32>(i2));

					const int32 c0 = CanonOf.IsValidIndex(i0) ? CanonOf[i0] : INDEX_NONE;
					const int32 c1 = CanonOf.IsValidIndex(i1) ? CanonOf[i1] : INDEX_NONE;
					const int32 c2 = CanonOf.IsValidIndex(i2) ? CanonOf[i2] : INDEX_NONE;
					if (c0 == INDEX_NONE || c1 == INDEX_NONE || c2 == INDEX_NONE || c0 == c1 || c1 == c2 || c2 == c0) continue;
					const int32 CanonPairs[3][2] = { { c0, c1 }, { c1, c2 }, { c2, c0 } };
					const int32 RawPairs[3][2] = { { i0, i1 }, { i1, i2 }, { i2, i0 } };
					for (int32 e = 0; e < 3; ++e)
					{
						const uint32 Lo = static_cast<uint32>(FMath::Min(CanonPairs[e][0], CanonPairs[e][1]));
						const uint32 Hi = static_cast<uint32>(FMath::Max(CanonPairs[e][0], CanonPairs[e][1]));
						const uint64 Key = (static_cast<uint64>(Lo) << 32) | static_cast<uint64>(Hi);
						++EdgeTriCounts.FindOrAdd(Key);
						if (!RepEdgeVerts.Contains(Key))
						{
							RepEdgeVerts.Add(Key, TPair<int32, int32>(RawPairs[e][0], RawPairs[e][1]));
						}
					}
				}
				if (LiveClothIndices.Num() < 3) return;

				TArray<TPair<int32, int32>> OpenRimEdges;
				for (const auto& EKV : EdgeTriCounts)
				{
					if (EKV.Value == 1)
					{
						if (const TPair<int32, int32>* Rep = RepEdgeVerts.Find(EKV.Key))
						{
							OpenRimEdges.Add(*Rep);
						}
					}
				}

				auto IsNearOpenRimEdge = [&](const FVector& QueryPt) -> bool
				{
					constexpr double RimMarginSq = 1.35 * 1.35; // 13.5 mm open neckline/armhole/hem boundary guard
					for (const TPair<int32, int32>& Edge : OpenRimEdges)
					{
						if (ClothPosBuf.IsValidIndex(Edge.Key) && ClothPosBuf.IsValidIndex(Edge.Value))
						{
							if (FMath::PointDistToSegmentSquared(QueryPt, FVector(ClothPosBuf[Edge.Key]), FVector(ClothPosBuf[Edge.Value])) <= RimMarginSq)
							{
								return true;
							}
						}
					}
					return false;
				};

				TArray<FVector3f> ClothNormBuf;
				RecomputeSmoothNormals(ClothPosBuf, LiveClothIndices, ClothNormBuf);
				for (int32 cv = 0; cv < ClothNormBuf.Num(); ++cv)
				{
					if (FVector3f::DotProduct(ClothNormBuf[cv], CombinedOutNorm[cv]) < 0.0f) ClothNormBuf[cv] = -ClothNormBuf[cv];
				}
				FBodyTriSpatialGrid LiveClothGrid;
				LiveClothGrid.Build(ClothPosBuf, ClothNormBuf, LiveClothIndices);

				const double PokeThreshMm = FMath::Max(static_cast<double>(Config.MaxAllowedPokeDepthMm), 0.1);
				for (int32 bv = 0; bv < TargetBody.Positions.Num(); ++bv)
				{
					if (!TargetBody.ValidVertMask[bv]) continue;
					const FVector PT(TargetBody.Positions[bv]);
					const FVector PB(BaseBody.Positions[bv]);
					if (PT.ContainsNaN() || PB.ContainsNaN()) continue;
					const FVector Delta = PT - PB;
					const double DeltaLen = Delta.Size();
					if (DeltaLen < 0.30) continue;

					const FVector BaseN = BaseBody.Normals.IsValidIndex(bv) ? FVector(BaseBody.Normals[bv]).GetSafeNormal() : FVector::ZeroVector;
					const double OutwardDispCm = BaseN.IsNearlyZero() ? DeltaLen : FVector::DotProduct(Delta, BaseN);
					if (OutwardDispCm < 0.25) continue;

					FVector BodyOut = Delta / DeltaLen;
					if (!BaseN.IsNearlyZero() && FVector::DotProduct(BodyOut, BaseN) < 0.35)
					{
						BodyOut = BaseN;
					}
					if (BodyOut.IsNearlyZero()) continue;

					// Require an interior cloth triangle directly along the body vertex's actual expansion chord PB -> PT
					// (so bare cleavage/neck/arm skin outside open necklines, V-necks, armholes, or hems never false-fires).
					const double MaxBackCm = FMath::Clamp(DeltaLen + 3.0, 6.0, 45.0);
					double ClothRayProj = 0.0;
					FVector RayHitPt = FVector::ZeroVector;
					if (!LiveClothGrid.TraceOutwardSurfaceAlongRay(ClothPosBuf, PT, BodyOut, MaxBackCm, 0.5, ClothRayProj, RayHitPt))
					{
						continue;
					}
					if (IsNearOpenRimEdge(RayHitPt)) continue;

					const double ClosestSearchCm = FMath::Clamp(FMath::Max(4.0, -ClothRayProj + 1.5), 4.0, 24.0);
					FVector ClothCP, ClothSN;
					double BodyOutsideClothCm = 0.0;
					if (LiveClothGrid.QueryClosestSurfacePoint(ClothPosBuf, ClothNormBuf, PT, ClosestSearchCm, ClothCP, ClothSN, BodyOutsideClothCm))
					{
						if (BodyOutsideClothCm * 10.0 > PokeThreshMm && !IsNearOpenRimEdge(ClothCP))
						{
							++InOutPokeCount;
							InOutWorstPokeMm = FMath::Max(InOutWorstPokeMm, static_cast<float>(BodyOutsideClothCm * 10.0));
						}
					}
				}
			};
			if (bCapturedLiveEarly)
			{
				AccumulateBodyChordPokes(EarlyClothPos, EarlyLiveVertMask, Report.EarlyTransientPokeVertexCount, Report.EarlyWorstPokeDepthMm);
			}
			if (bCapturedLiveSettled)
			{
				AccumulateBodyChordPokes(SettledClothPos, SettledLiveVertMask, Report.SettledPokeVertexCount, Report.SettledWorstPokeDepthMm);
			}
		}

		// Prioritize failure codes deterministically (separating collider-center inversion from skin-only MaxDistance choke)
		if (Report.SphereCenterInversionVertexCount > 0)
		{
			Report.FailureCodes.AddUnique(TEXT("CLOTH_MAXDISTANCE_BEHIND_EXPANDED_COLLIDER_CENTER"));
		}
		else if (Report.MaxDistanceSkinChokeVertexCount >= 2)
		{
			Report.FailureCodes.AddUnique(TEXT("CLOTH_MAXDISTANCE_CHOKES_MORPH_EXPANSION"));
		}
		if (bSawAnyActiveTethers &&
			Report.PeakMorphOutwardExpansionMm >= 12.0f &&
			Report.ExpandingRegionClothVertexCount >= 4 &&
			(bAnyTetherChokedByDynScale || Report.AvailableTetherScaleMax + 0.04f < Report.RequiredMeridianArcRatio))
		{
			Report.FailureCodes.AddUnique(TEXT("CLOTH_TETHER_CHOKES_MORPH_EXPANSION"));
		}
		if (Config.ColliderRampSubsteps > 0 &&
			Report.EvaluatedSurfaceStepPerSubstepCm > static_cast<float>(SafeStepLimitCm) + 1.0e-3f)
		{
			Report.FailureCodes.AddUnique(TEXT("CLOTH_COLLIDER_RAMP_TUNNELING_SPEED"));
		}
		if (bCapturedLiveEarly &&
			Report.EarlyTransientPokeVertexCount >= 3 &&
			Report.EarlyWorstPokeDepthMm > Config.MaxAllowedPokeDepthMm + 1.0f)
		{
			Report.FailureCodes.AddUnique(TEXT("CLOTH_MORPH_TRANSIENT_EARLY_POKE"));
		}
		if (bCapturedLiveSettled &&
			(Report.SettledPokeVertexCount >= 2 || Report.SettledCraterInversionVertexCount >= 2))
		{
			Report.FailureCodes.AddUnique(TEXT("CLOTH_MORPH_SETTLED_POKE_OR_CRATER"));
		}

		Report.bPassed = (Report.FailureCodes.Num() == 0);
		Report.FailureCode = Report.bPassed ? TEXT("NONE") : Report.FailureCodes[0];

		if (!Config.OptionalDiagnosticStripPngPath.IsEmpty())
		{
			FVector FocusPt = PeakExpansionCenter;
			if (FocusPt.IsNearlyZero() && TargetBody.Positions.Num() > 0)
			{
				FBox B(ForceInit);
				for (int32 v = 0; v < TargetBody.Positions.Num(); ++v)
				{
					if (TargetBody.ValidVertMask[v] && !TargetBody.Positions[v].ContainsNaN()) B += FVector(TargetBody.Positions[v]);
				}
				FocusPt = B.GetCenter();
			}
			if (ComposeMorphTransientDiagnosticStripPng(
				Config.OptionalDiagnosticStripPngPath,
				Config.StripResolution,
				Report,
				TargetBody.Positions,
				TargetBody.Indices,
				BaseBody.Positions,
				EarlyClothPos,
				EarlyClearanceMm,
				SettledClothPos,
				SettledClearanceMm,
				SettledCraterMask,
				CombinedClothIndices,
				CombinedAnimPos,
				CombinedOutNorm,
				CombinedMaxDist,
				ExpandedColliders,
				FocusPt,
				24.0,
				CharLeft,
				CharUp,
				CharFwd))
			{
				Report.DiagnosticStripPngPath = Config.OptionalDiagnosticStripPngPath;
			}
		}

		Report.SummaryLog = FString::Printf(
			TEXT("[AgentDataOptics — ClothMorphTransient] %s (%s) Body=%s Cloth=%s Morph=%s PeakExp=%.1fmm CenterInv=%d SkinChoke=%d(Shortfall=%.1fmm, RecMD=%.1fcm) ArcRatio=%.2f/AvailTether=%.2f MinRampSubsteps=%d LiveSim=%d EarlyPoke=%d(%.1fmm) SettledPoke=%d(%.1fmm) Crater=%d"),
			Report.bPassed ? TEXT("PASS") : TEXT("FAIL"),
			*Report.FailureCode,
			*Report.BodyTargetName,
			*Report.ClothTargetName,
			*Report.EvaluatedMorphName,
			Report.PeakMorphOutwardExpansionMm,
			Report.SphereCenterInversionVertexCount,
			Report.MaxDistanceSkinChokeVertexCount,
			Report.WorstMaxDistanceShortfallMm,
			Report.RecommendedMinMaxDistanceCm,
			Report.RequiredMeridianArcRatio,
			Report.AvailableTetherScaleMax,
			Report.MinRequiredAntiTunnelSubsteps,
			Report.bRanLiveTransientSimulation ? 1 : 0,
			Report.EarlyTransientPokeVertexCount,
			Report.EarlyWorstPokeDepthMm,
			Report.SettledPokeVertexCount,
			Report.SettledWorstPokeDepthMm,
			Report.SettledCraterInversionVertexCount);

		FinalizeJsonAndReturn(true);
		return Report;
	}
}

#endif // ADO_WITH_CLOTH_MORPH_TRANSIENT_OPTICS
