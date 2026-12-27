// Copyright 2026 Solarian Industries LLC. All Rights Reserved.

#include "ADO/ADO_DeformationDiff.h"

#if ADO_WITH_DEFORMATION_DIFF

#include "ADO/ADO_OptionalBackends.h"
#include "ADO/ADO_PngStrip.h"
#include "ADO/ADO_RhiGuards.h"

#include "Components/DynamicMeshComponent.h"
#include "Components/PrimitiveComponent.h"
#include "Components/SkeletalMeshComponent.h"
#include "Components/StaticMeshComponent.h"
#include "Engine/SkeletalMesh.h"
#include "Engine/StaticMesh.h"
#include "Misc/Paths.h"
#include "PreviewScene.h"
#include "UObject/GCObjectScopeGuard.h"

#if ADO_WITH_GEOMETRY_CACHE
	#include "ADO/ADO_GeoCacheImpl.inl"
#endif

namespace ADO_NS
{
#if ADO_WITH_GEOMETRY_CACHE
	namespace GeoCacheStaticRegistrarInternal
	{
		struct FStaticGeoCacheBackendRegistrar
		{
			FStaticGeoCacheBackendRegistrar()
			{
				FGeoCacheBackendHooks Hooks;
				Hooks.CompareMeshToGeometryCache = &GeoCacheImpl::CompareMeshToGeometryCacheImpl;
				RegisterGeoCacheBackend(Hooks);
			}
		};
		static FStaticGeoCacheBackendRegistrar GStaticGeoCacheBackendRegistrar;
	}
#endif
	namespace DeformationDiffInternal
	{
		struct FSpatialPointCloud
		{
			TArray<FVector> Points;
			TArray<FVector> Normals;
			TMap<FInt64Vector, TArray<int32>> Cells;
			FVector Origin = FVector::ZeroVector;
			double CellSizeCm = 2.0;

			void Build(const TArray<FVector>& InPoints, const TArray<FVector>& InNormals, double InCellSizeCm)
			{
				Points = InPoints;
				Normals = InNormals;
				Origin = (Points.Num() > 0) ? Points[0] : FVector::ZeroVector;
				CellSizeCm = FMath::Max(InCellSizeCm, 0.5);
				Cells.Reset();
				for (int32 i = 0; i < Points.Num(); ++i)
				{
					Cells.FindOrAdd(ToCell(Points[i])).Add(i);
				}
			}

			FInt64Vector ToCell(const FVector& P) const
			{
				return FInt64Vector(
					FMath::FloorToInt64((P.X - Origin.X) / CellSizeCm),
					FMath::FloorToInt64((P.Y - Origin.Y) / CellSizeCm),
					FMath::FloorToInt64((P.Z - Origin.Z) / CellSizeCm));
			}

			int32 QueryNearestIndex(const FVector& Q, double& OutDistCm, int32 MaxRadius = 4, const FVector* OptionalTargetNormal = nullptr) const
			{
				OutDistCm = 0.0;
				if (Points.Num() == 0) return INDEX_NONE;
				const FInt64Vector Base = ToCell(Q);
				double BestD2 = DBL_MAX;
				double BestDist = DBL_MAX;
				double BestAbsDot = -1.0;
				double BestSignedDot = -2.0;
				int32 BestIdx = INDEX_NONE;

				const bool bUseNormTieBreak = (OptionalTargetNormal != nullptr &&
					!OptionalTargetNormal->ContainsNaN() &&
					!OptionalTargetNormal->IsNearlyZero() &&
					Normals.Num() == Points.Num());
				const FVector TargetNorm = bUseNormTieBreak ? OptionalTargetNormal->GetSafeNormal() : FVector::ZeroVector;
				constexpr double CoLocatedDistTolCm = 1.0e-3; // 0.01 mm linear distance band (invariant to query distance d)

				auto ConsiderCandidate = [&](int32 Idx)
				{
					const double D2 = FVector::DistSquared(Q, Points[Idx]);
					if (!FMath::IsFinite(D2)) return;
					if (!bUseNormTieBreak)
					{
						if (D2 < BestD2)
						{
							BestD2 = D2;
							BestDist = FMath::Sqrt(D2);
							BestIdx = Idx;
						}
						return;
					}
					const double Dist = FMath::Sqrt(D2);
					const FVector& CandN = Normals[Idx];
					const bool bHasValidCandN = (!CandN.ContainsNaN() && !CandN.IsNearlyZero());
					const double SignedDot = bHasValidCandN
						? FMath::Clamp(FVector::DotProduct(CandN.GetSafeNormal(), TargetNorm), -1.0, 1.0)
						: -1.5;
					// Prefer collinear face alignment (|Dot|) first so a 180-deg inverted/folded triangle on a
					// hard-edged mesh still matches its own baseline face (-1.0) rather than an orthogonal neighbor (0.0);
					// use signed Dot only to break |Dot| ties (e.g. true +-N zero-thickness double-sided shells).
					const double AbsDot = bHasValidCandN ? FMath::Abs(SignedDot) : -1.0;
					if (BestIdx == INDEX_NONE || Dist + CoLocatedDistTolCm < BestDist)
					{
						BestD2 = D2;
						BestDist = Dist;
						BestAbsDot = AbsDot;
						BestSignedDot = SignedDot;
						BestIdx = Idx;
					}
					else if (FMath::Abs(Dist - BestDist) <= CoLocatedDistTolCm)
					{
						const bool bBetterAlign =
							(AbsDot > BestAbsDot + 1.0e-4) ||
							(FMath::Abs(AbsDot - BestAbsDot) <= 1.0e-4 &&
								(SignedDot > BestSignedDot + 1.0e-4 ||
									(FMath::Abs(SignedDot - BestSignedDot) <= 1.0e-4 && D2 < BestD2)));
						if (bBetterAlign)
						{
							BestD2 = D2;
							BestDist = Dist;
							BestAbsDot = AbsDot;
							BestSignedDot = SignedDot;
							BestIdx = Idx;
						}
					}
				};

				for (int32 r = 0; r <= MaxRadius; ++r)
				{
					for (int32 dz = -r; dz <= r; ++dz)
					{
						for (int32 dy = -r; dy <= r; ++dy)
						{
							for (int32 dx = -r; dx <= r; ++dx)
							{
								if (r > 0 && FMath::Abs(dx) != r && FMath::Abs(dy) != r && FMath::Abs(dz) != r) continue;
								if (const TArray<int32>* Bucket = Cells.Find(FInt64Vector(Base.X + dx, Base.Y + dy, Base.Z + dz)))
								{
									for (int32 Idx : *Bucket)
									{
										ConsiderCandidate(Idx);
									}
								}
							}
						}
					}
					const double Bound = FMath::Max(0.0, static_cast<double>(r) * CellSizeCm);
					// When normal tie-breaking is active, search at least the 27-cell neighborhood (r >= 1)
					// so coincident split vertices straddling a cell boundary are never skipped.
					if (BestIdx != INDEX_NONE && (!bUseNormTieBreak || r >= 1) && (BestDist + CoLocatedDistTolCm) <= Bound) break;
				}
				const double MaxBound = FMath::Max(0.0, static_cast<double>(MaxRadius) * CellSizeCm);
				if (BestIdx == INDEX_NONE || (BestDist + CoLocatedDistTolCm) > MaxBound)
				{
					for (int32 i = 0; i < Points.Num(); ++i)
					{
						ConsiderCandidate(i);
					}
				}
				OutDistCm = (BestIdx != INDEX_NONE) ? BestDist : 0.0;
				return BestIdx;
			}
		};

		static float QuantileSorted(const TArray<float>& Sorted, float Q)
		{
			if (Sorted.Num() == 0) return 0.0f;
			const int32 Idx = FMath::Clamp(FMath::FloorToInt32(Q * static_cast<float>(Sorted.Num() - 1)), 0, Sorted.Num() - 1);
			return Sorted[Idx];
		}

		static bool ResolveComponentForAssetOrComp(
			UObject* Obj,
			TUniquePtr<FPreviewScene>& OwnedScene,
			UPrimitiveComponent*& OutComp,
			const FTransform& SpawnTransform = FTransform::Identity)
		{
			OutComp = nullptr;
			if (!Obj) return false;
			if (UPrimitiveComponent* Prim = Cast<UPrimitiveComponent>(Obj))
			{
				OutComp = Prim;
				return true;
			}
			if (!OwnedScene.IsValid())
			{
				FPreviewScene::ConstructionValues CV;
				CV.SetTransactional(false);
				CV.SetCreatePhysicsScene(false);
				OwnedScene = MakeUnique<FPreviewScene>(CV);
			}
			if (USkeletalMesh* SkelM = Cast<USkeletalMesh>(Obj))
			{
				USkeletalMeshComponent* Comp = NewObject<USkeletalMeshComponent>(GetTransientPackage(), NAME_None, RF_Transient);
				Comp->SetSkeletalMesh(SkelM);
				OwnedScene->AddComponent(Comp, SpawnTransform);
				Comp->InitAnim(true);
				Comp->RefreshBoneTransforms();
				OutComp = Comp;
				return true;
			}
			if (UStaticMesh* StaticM = Cast<UStaticMesh>(Obj))
			{
				UStaticMeshComponent* Comp = NewObject<UStaticMeshComponent>(GetTransientPackage(), NAME_None, RF_Transient);
				Comp->SetStaticMesh(StaticM);
				OwnedScene->AddComponent(Comp, SpawnTransform);
				OutComp = Comp;
				return true;
			}
			return false;
		}
	}

	FGeometryCacheRmseReport CompareMeshToGeometryCacheOptics(
		UPrimitiveComponent* TargetComponent,
		UObject* GroundTruthCache,
		int32 SampleIndex,
		float SampleTimeSec,
		int32 TrackIndex,
		bool bCachePositionsInComponentSpace,
		float MaxAllowedRmseMm,
		float MaxAllowedErrorMm,
		int32 Resolution,
		const FString& OptionalDiagnosticStripPngPath)
	{
#if ADO_WITH_GEOMETRY_CACHE
		return GeoCacheImpl::CompareMeshToGeometryCacheImpl(
			TargetComponent,
			GroundTruthCache,
			SampleIndex,
			SampleTimeSec,
			TrackIndex,
			bCachePositionsInComponentSpace,
			MaxAllowedRmseMm,
			MaxAllowedErrorMm,
			Resolution,
			OptionalDiagnosticStripPngPath);
#else
		FGeoCacheBackendHooks Backend;
		if (TryGetGeoCacheBackend(Backend) && Backend.CompareMeshToGeometryCache)
		{
			return Backend.CompareMeshToGeometryCache(
				TargetComponent,
				GroundTruthCache,
				SampleIndex,
				SampleTimeSec,
				TrackIndex,
				bCachePositionsInComponentSpace,
				MaxAllowedRmseMm,
				MaxAllowedErrorMm,
				Resolution,
				OptionalDiagnosticStripPngPath);
		}

		FGeometryCacheRmseReport Report;
		Report.TrackIndex = TrackIndex;
		Report.SampleIndex = SampleIndex;
		Report.FailureCode = TEXT("GEOCACHE_PLUGIN_NOT_ENABLED");
		Report.SummaryLog = TEXT("[AgentDataOptics — GeometryCacheRMSE] GEOCACHE_PLUGIN_NOT_ENABLED: Enable Unreal Engine's built-in 'GeometryCache' plugin (and restart Editor) to use GeometryCache RMSE Data Optics.");
		return Report;
#endif
	}

	FSurfaceDeformationDiffReport CompareMeshSurfaceDeformationOptics(
		UObject* BaselineMeshOrComponent,
		UObject* DeformedMeshOrComponent,
		FVector OptionalFocusCenterWorld,
		float PinnedBorderOutsideRadiusCm,
		float MaxAllowedPinnedBorderDriftMm,
		float MinExpectedPeakDisplacementMm,
		int32 Resolution,
		const FString& OptionalDiagnosticStripPngPath)
	{
		FSurfaceDeformationDiffReport Report;
		if (!BaselineMeshOrComponent || !DeformedMeshOrComponent)
		{
			Report.FailureCode = TEXT("DEFORM_INVALID_INPUT");
			Report.SummaryLog = TEXT("[AgentDataOptics — DeformationDiff] Failed: Baseline or Deformed target is null.");
			return Report;
		}

		FGCObjectScopeGuard BaseGuard(BaselineMeshOrComponent);
		FGCObjectScopeGuard DefGuard(DeformedMeshOrComponent);
		Report.BaselineName = BaselineMeshOrComponent->GetName();
		Report.DeformedName = DeformedMeshOrComponent->GetName();

		// When comparing a raw mesh asset against a live scene component, spawn the transient asset component
		// at the live component's exact world transform so world-space positions and focus spheres align 1:1.
		FTransform AssetSpawnTransform = FTransform::Identity;
		if (const UPrimitiveComponent* LiveDef = Cast<UPrimitiveComponent>(DeformedMeshOrComponent))
		{
			AssetSpawnTransform = LiveDef->GetComponentTransform();
		}
		else if (const UPrimitiveComponent* LiveBase = Cast<UPrimitiveComponent>(BaselineMeshOrComponent))
		{
			AssetSpawnTransform = LiveBase->GetComponentTransform();
		}

		TUniquePtr<FPreviewScene> BaseScene, DefScene;
		UPrimitiveComponent* BaseComp = nullptr;
		UPrimitiveComponent* DefComp = nullptr;
		if (!DeformationDiffInternal::ResolveComponentForAssetOrComp(BaselineMeshOrComponent, BaseScene, BaseComp, AssetSpawnTransform) ||
			!DeformationDiffInternal::ResolveComponentForAssetOrComp(DeformedMeshOrComponent, DefScene, DefComp, AssetSpawnTransform))
		{
			Report.FailureCode = TEXT("DEFORM_INVALID_INPUT");
			Report.SummaryLog = TEXT("[AgentDataOptics — DeformationDiff] Failed: Targets must be UPrimitiveComponent, USkeletalMesh, or UStaticMesh.");
			return Report;
		}

		const int32 SafeRes = FMath::Clamp(Resolution, 128, 1024);
		FCaptureSession BaseSession(BaseComp->GetWorld(), SafeRes);
		FCaptureSession DefSession(DefComp->GetWorld(), SafeRes);
		Report.bUsedHardwareRhi = DefSession.HasHardwareRhi();

		BaseSession.PrepareFrameForComponents({ BaseComp });
		DefSession.PrepareFrameForComponents({ DefComp });
		Report.bFallbackMaterialDetected = CheckComponentHasFallbackOrInvalidMaterial(DefComp, DefSession.HasHardwareRhi());
		const FActualGpuMeshReadbackData* BaseGeom = BaseSession.GetOrReadGeometry(BaseComp);
		const FActualGpuMeshReadbackData* DefGeom = DefSession.GetOrReadGeometry(DefComp);

		if (!BaseGeom || BaseGeom->WorldPositions.Num() == 0 || !DefGeom || DefGeom->WorldPositions.Num() == 0)
		{
			Report.FailureCode = TEXT("DEFORM_INVALID_INPUT");
			Report.SummaryLog = TEXT("[AgentDataOptics — DeformationDiff] Failed: Could not extract baseline or deformed geometry.");
			return Report;
		}

		const int32 NumBaseV = BaseGeom->WorldPositions.Num();
		const int32 NumDefV = DefGeom->WorldPositions.Num();
		Report.BaselineVertexCount = NumBaseV;
		Report.DeformedVertexCount = NumDefV;

		const bool bExactMatch = (NumBaseV == NumDefV);
		const bool bExactTriTopology = bExactMatch && (BaseGeom->Indices.Num() == DefGeom->Indices.Num());

		// Check whether DefGeom->WorldNormals are real varied normals across valid unmasked vertices
		// (vs. dummy uniform UpVector fallback when CPU tangents are stripped).
		bool bDefNormalsNonUniform = false;
		if (DefGeom->WorldNormals.Num() == NumDefV && NumDefV > 1)
		{
			bool bHaveFirstN = false;
			FVector FirstN = FVector::ZeroVector;
			for (int32 vi = 0; vi < NumDefV; ++vi)
			{
				if (DefGeom->ValidSectionVertexMask.IsValidIndex(vi) && !DefGeom->ValidSectionVertexMask[vi]) continue;
				const FVector& RawN = DefGeom->WorldNormals[vi];
				if (RawN.ContainsNaN()) continue;
				const FVector N = RawN.GetSafeNormal();
				if (N.IsNearlyZero()) continue;
				if (!bHaveFirstN)
				{
					FirstN = N;
					bHaveFirstN = true;
				}
				else if (FVector::DotProduct(FirstN, N) < 0.999)
				{
					bDefNormalsNonUniform = true;
					break;
				}
			}
		}

		// Build baseline spatial point cloud before triangle fold evaluation whenever any triangle cannot be
		// matched 1:1 by exact triplet & active baseline vertex mask (non-matching, subdivided, or reindexed
		// same-vertex-count meshes — including planar sheets with uniform deformed vertex normals).
		bool bAllTrisMatchBaseExact = bExactMatch && bExactTriTopology;
		if (bAllTrisMatchBaseExact)
		{
			for (int32 t = 0; t + 2 < DefGeom->Indices.Num(); t += 3)
			{
				const int32 I0 = static_cast<int32>(DefGeom->Indices[t]);
				const int32 I1 = static_cast<int32>(DefGeom->Indices[t + 1]);
				const int32 I2 = static_cast<int32>(DefGeom->Indices[t + 2]);
				if ((DefGeom->ValidSectionVertexMask.IsValidIndex(I0) && !DefGeom->ValidSectionVertexMask[I0]) ||
					(DefGeom->ValidSectionVertexMask.IsValidIndex(I1) && !DefGeom->ValidSectionVertexMask[I1]) ||
					(DefGeom->ValidSectionVertexMask.IsValidIndex(I2) && !DefGeom->ValidSectionVertexMask[I2]))
				{
					continue;
				}
				if (static_cast<int32>(BaseGeom->Indices[t]) != I0 ||
					static_cast<int32>(BaseGeom->Indices[t + 1]) != I1 ||
					static_cast<int32>(BaseGeom->Indices[t + 2]) != I2 ||
					(BaseGeom->ValidSectionVertexMask.IsValidIndex(I0) && !BaseGeom->ValidSectionVertexMask[I0]) ||
					(BaseGeom->ValidSectionVertexMask.IsValidIndex(I1) && !BaseGeom->ValidSectionVertexMask[I1]) ||
					(BaseGeom->ValidSectionVertexMask.IsValidIndex(I2) && !BaseGeom->ValidSectionVertexMask[I2]))
				{
					bAllTrisMatchBaseExact = false;
					break;
				}
			}
		}

		DeformationDiffInternal::FSpatialPointCloud BaseCloud;
		bool bBaseNormalsConsistentWithFaces = false;
		if (!bAllTrisMatchBaseExact)
		{
			FBox BaseBox(ForceInit);
			TArray<FVector> ValidBasePos;
			TArray<FVector> ValidBaseNorm;
			ValidBasePos.Reserve(NumBaseV);
			ValidBaseNorm.Reserve(NumBaseV);
			for (int32 v = 0; v < NumBaseV; ++v)
			{
				if (BaseGeom->ValidSectionVertexMask.IsValidIndex(v) && !BaseGeom->ValidSectionVertexMask[v]) continue;
				const FVector& BP = BaseGeom->WorldPositions[v];
				if (BP.ContainsNaN()) continue;
				BaseBox += BP;
				ValidBasePos.Add(BP);
				const FVector RawBN = BaseGeom->WorldNormals.IsValidIndex(v) ? BaseGeom->WorldNormals[v] : FVector::ZeroVector;
				ValidBaseNorm.Add(RawBN.ContainsNaN() ? FVector::ZeroVector : RawBN.GetSafeNormal());
			}
			if (ValidBasePos.Num() > 0 && BaseBox.IsValid)
			{
				BaseCloud.Build(ValidBasePos, ValidBaseNorm, FMath::Clamp(BaseBox.GetSize().GetMax() / 40.0, 0.8, 5.0));
			}
			// Verify baseline normals agree with baseline triangle winding (distinguishes real planar normals from dummy UpVector)
			int32 BaseAgree = 0, BaseChecked = 0;
			for (int32 bt = 0; bt + 2 < BaseGeom->Indices.Num(); bt += 3)
			{
				const int32 BI0 = static_cast<int32>(BaseGeom->Indices[bt]);
				const int32 BI1 = static_cast<int32>(BaseGeom->Indices[bt + 1]);
				const int32 BI2 = static_cast<int32>(BaseGeom->Indices[bt + 2]);
				if (!BaseGeom->WorldPositions.IsValidIndex(BI0) || !BaseGeom->WorldPositions.IsValidIndex(BI1) || !BaseGeom->WorldPositions.IsValidIndex(BI2)) continue;
				if (!BaseGeom->WorldNormals.IsValidIndex(BI0) || !BaseGeom->WorldNormals.IsValidIndex(BI1) || !BaseGeom->WorldNormals.IsValidIndex(BI2)) continue;
				if ((BaseGeom->ValidSectionVertexMask.IsValidIndex(BI0) && !BaseGeom->ValidSectionVertexMask[BI0]) ||
					(BaseGeom->ValidSectionVertexMask.IsValidIndex(BI1) && !BaseGeom->ValidSectionVertexMask[BI1]) ||
					(BaseGeom->ValidSectionVertexMask.IsValidIndex(BI2) && !BaseGeom->ValidSectionVertexMask[BI2])) continue;
				const FVector BCross = FVector::CrossProduct(BaseGeom->WorldPositions[BI2] - BaseGeom->WorldPositions[BI0], BaseGeom->WorldPositions[BI1] - BaseGeom->WorldPositions[BI0]);
				if (BCross.ContainsNaN() || BCross.SizeSquared() < 1.0e-12) continue;
				const FVector BAvgN = BaseGeom->WorldNormals[BI0] + BaseGeom->WorldNormals[BI1] + BaseGeom->WorldNormals[BI2];
				if (BAvgN.ContainsNaN() || BAvgN.IsNearlyZero()) continue;
				++BaseChecked;
				if (FVector::DotProduct(BCross.GetSafeNormal(), BAvgN.GetSafeNormal()) > 0.25) ++BaseAgree;
			}
			bBaseNormalsConsistentWithFaces = (BaseChecked > 0 && BaseAgree * 4 >= BaseChecked * 3);
		}

		// Precompute per-vertex incident triangle area (cm^2) on deformed mesh for accurate volume integral
		// and exact 2D Base->Deformed triangle Jacobian SVD (AreaDef/AreaBase stretch & sigma_max/sigma_min oval anisotropy).
		TArray<double> PerVertAreaCm2;
		PerVertAreaCm2.Init(0.0, NumDefV);
		TArray<float> RelAreaStretchSamples;
		TArray<float> RelAnisotropySamples;
		for (int32 t = 0; t + 2 < DefGeom->Indices.Num(); t += 3)
		{
			const int32 I0 = static_cast<int32>(DefGeom->Indices[t]);
			const int32 I1 = static_cast<int32>(DefGeom->Indices[t + 1]);
			const int32 I2 = static_cast<int32>(DefGeom->Indices[t + 2]);
			if (!DefGeom->WorldPositions.IsValidIndex(I0) || !DefGeom->WorldPositions.IsValidIndex(I1) || !DefGeom->WorldPositions.IsValidIndex(I2)) continue;
			if ((DefGeom->ValidSectionVertexMask.IsValidIndex(I0) && !DefGeom->ValidSectionVertexMask[I0]) ||
				(DefGeom->ValidSectionVertexMask.IsValidIndex(I1) && !DefGeom->ValidSectionVertexMask[I1]) ||
				(DefGeom->ValidSectionVertexMask.IsValidIndex(I2) && !DefGeom->ValidSectionVertexMask[I2]))
			{
				continue;
			}
			const FVector& P0 = DefGeom->WorldPositions[I0];
			const FVector& P1 = DefGeom->WorldPositions[I1];
			const FVector& P2 = DefGeom->WorldPositions[I2];
			if (P0.ContainsNaN() || P1.ContainsNaN() || P2.ContainsNaN())
			{
				++Report.FoldedOrDegenerateTriangleCount;
				continue;
			}
			const FVector RawCross = FVector::CrossProduct(P2 - P0, P1 - P0);
			const double TwiceArea = RawCross.Size();
			bool bBaselineAlreadyDegenerate = false;
			FVector BaseCross = FVector::ZeroVector;
			bool bHasValidBaseTri = false;
			const bool bSameTriIndices = bExactTriTopology &&
				static_cast<int32>(BaseGeom->Indices[t]) == I0 &&
				static_cast<int32>(BaseGeom->Indices[t + 1]) == I1 &&
				static_cast<int32>(BaseGeom->Indices[t + 2]) == I2;
			const bool bBaseTriVerticesValid = bSameTriIndices &&
				BaseGeom->WorldPositions.IsValidIndex(I0) && BaseGeom->WorldPositions.IsValidIndex(I1) && BaseGeom->WorldPositions.IsValidIndex(I2) &&
				(!BaseGeom->ValidSectionVertexMask.IsValidIndex(I0) || BaseGeom->ValidSectionVertexMask[I0]) &&
				(!BaseGeom->ValidSectionVertexMask.IsValidIndex(I1) || BaseGeom->ValidSectionVertexMask[I1]) &&
				(!BaseGeom->ValidSectionVertexMask.IsValidIndex(I2) || BaseGeom->ValidSectionVertexMask[I2]);
			if (bBaseTriVerticesValid)
			{
				const FVector& B0 = BaseGeom->WorldPositions[I0];
				const FVector& B1 = BaseGeom->WorldPositions[I1];
				const FVector& B2 = BaseGeom->WorldPositions[I2];
				if (!B0.ContainsNaN() && !B1.ContainsNaN() && !B2.ContainsNaN())
				{
					BaseCross = FVector::CrossProduct(B2 - B0, B1 - B0);
					bBaselineAlreadyDegenerate = (BaseCross.Size() < 1.0e-7);
					bHasValidBaseTri = !bBaselineAlreadyDegenerate;
				}
			}
			if (!FMath::IsFinite(TwiceArea) || TwiceArea < 1.0e-7)
			{
				// Do not flag authored baseline-degenerate pole triangles (e.g. UV spheres) as newly folded deformation triangles.
				if (!bBaselineAlreadyDegenerate || !FMath::IsFinite(TwiceArea))
				{
					++Report.FoldedOrDegenerateTriangleCount;
				}
				continue;
			}
			const FVector FaceN = RawCross / TwiceArea;
			bool bTriangleFolded = false;
			FVector RefBaseNForArea = FVector::ZeroVector;
			if (bHasValidBaseTri)
			{
				RefBaseNForArea = BaseCross.GetSafeNormal();
				if (FVector::DotProduct(FaceN, RefBaseNForArea) < -0.25)
				{
					bTriangleFolded = true;
				}
			}
			else
			{
				if (bDefNormalsNonUniform &&
					DefGeom->WorldNormals.IsValidIndex(I0) && DefGeom->WorldNormals.IsValidIndex(I1) && DefGeom->WorldNormals.IsValidIndex(I2))
				{
					const FVector RawAvgVN = DefGeom->WorldNormals[I0] + DefGeom->WorldNormals[I1] + DefGeom->WorldNormals[I2];
					if (!RawAvgVN.ContainsNaN())
					{
						const FVector AvgVN = RawAvgVN.GetSafeNormal();
						if (!AvgVN.IsNearlyZero() && FVector::DotProduct(FaceN, AvgVN) < -0.25)
						{
							bTriangleFolded = true;
						}
					}
				}
				if (bBaseNormalsConsistentWithFaces && BaseCloud.Points.Num() > 0)
				{
					double CentroidDistCm = 0.0;
					const int32 NearB = BaseCloud.QueryNearestIndex((P0 + P1 + P2) / 3.0, CentroidDistCm, 4, &FaceN);
					if (NearB != INDEX_NONE && BaseCloud.Normals.IsValidIndex(NearB))
					{
						const FVector& RefBN = BaseCloud.Normals[NearB];
						if (!RefBN.ContainsNaN() && !RefBN.IsNearlyZero())
						{
							RefBaseNForArea = RefBN.GetSafeNormal();
							// Run baseline-normal flip check independently of bDefNormalsNonUniform so remeshed/dynamic
							// meshes that recompute smooth normals from folded triangles are still caught!
							if (!bTriangleFolded && FVector::DotProduct(FaceN, RefBaseNForArea) < -0.25)
							{
								bTriangleFolded = true;
							}
						}
					}
				}
			}
			if (bTriangleFolded)
			{
				++Report.FoldedOrDegenerateTriangleCount;
			}
			// Integrate displaced volume over baseline area (exact for matched topology; projected onto baseline normal
			// for remeshed surfaces) so steep slopes never inflate DisplacedVolumeCm3 by 1/cos(theta)!
			const double EffectiveTwiceBaseArea = bHasValidBaseTri
				? BaseCross.Size()
				: (!RefBaseNForArea.IsNearlyZero() ? FMath::Abs(FVector::DotProduct(RawCross, RefBaseNForArea)) : TwiceArea);
			const double ThirdArea = EffectiveTwiceBaseArea / 6.0;
			PerVertAreaCm2[I0] += ThirdArea;
			PerVertAreaCm2[I1] += ThirdArea;
			PerVertAreaCm2[I2] += ThirdArea;

			if (bHasValidBaseTri)
			{
				const FVector& B0 = BaseGeom->WorldPositions[I0];
				const FVector& B1 = BaseGeom->WorldPositions[I1];
				const FVector& B2 = BaseGeom->WorldPositions[I2];
				const double BaseTwiceA = BaseCross.Size();
				if (BaseTwiceA > 1.0e-5 && TwiceArea > 1.0e-6)
				{
					const float AreaRatio = static_cast<float>(TwiceArea / BaseTwiceA);
					if (FMath::IsFinite(AreaRatio))
					{
						RelAreaStretchSamples.Add(AreaRatio);
					}
					// Exact 2x2 deformation gradient F mapping baseline triangle plane -> deformed triangle plane.
					const FVector BE1 = B1 - B0;
					const double BX11 = BE1.Size();
					const FVector DE1 = P1 - P0;
					const double DX11 = DE1.Size();
					if (BX11 > 1.0e-4 && DX11 > 1.0e-4)
					{
						const FVector BE1Hat = BE1 / BX11;
						const FVector BNHat = BaseCross / BaseTwiceA;
						const FVector BE2Hat = FVector::CrossProduct(BE1Hat, BNHat);
						const FVector BE2 = B2 - B0;
						const double BX12 = FVector::DotProduct(BE2, BE1Hat);
						const double BX22 = FMath::Abs(FVector::DotProduct(BE2, BE2Hat));

						const FVector DE1Hat = DE1 / DX11;
						const FVector DNHat = FaceN;
						const FVector DE2Hat = FVector::CrossProduct(DE1Hat, DNHat);
						const FVector DE2 = P2 - P0;
						const double DX12 = FVector::DotProduct(DE2, DE1Hat);
						const double DX22 = FMath::Abs(FVector::DotProduct(DE2, DE2Hat));

						if (BX22 > 1.0e-4 && DX22 > 1.0e-4)
						{
							const double InvDetB = 1.0 / (BX11 * BX22);
							const double F00 = (DX11 * BX22) * InvDetB;
							const double F01 = (-DX11 * BX12 + DX12 * BX11) * InvDetB;
							const double F10 = 0.0;
							const double F11 = (DX22 * BX11) * InvDetB;
							const double TrC = F00 * F00 + F01 * F01 + F10 * F10 + F11 * F11;
							const double DetC = FMath::Square(F00 * F11 - F01 * F10);
							const double Disc = FMath::Sqrt(FMath::Max(0.0, TrC * TrC - 4.0 * DetC));
							const double SigMax = FMath::Sqrt(FMath::Max(0.0, 0.5 * (TrC + Disc)));
							const double SigMin = FMath::Sqrt(FMath::Max(0.0, 0.5 * (TrC - Disc)));
							if (SigMin > 1.0e-4)
							{
								RelAnisotropySamples.Add(static_cast<float>(FMath::Clamp(SigMax / SigMin, 1.0, 100.0)));
							}
						}
					}
				}
			}
		}

		if (RelAreaStretchSamples.Num() > 0)
		{
			RelAreaStretchSamples.Sort();
			Report.MaxRelativeUvAreaStretchRatio = RelAreaStretchSamples.Last();
			Report.P95RelativeUvAreaStretchRatio = DeformationDiffInternal::QuantileSorted(RelAreaStretchSamples, 0.95f);
		}
		if (RelAnisotropySamples.Num() > 0)
		{
			RelAnisotropySamples.Sort();
			Report.MaxRelativeUvAnisotropyRatio = DeformationDiffInternal::QuantileSorted(RelAnisotropySamples, 0.95f);
		}

		const bool bCheckPinnedBorder = (PinnedBorderOutsideRadiusCm > 0.1f);
		const double PinnedRadSq = FMath::Square(static_cast<double>(PinnedBorderOutsideRadiusCm));

		TArray<float> PerVertDispMm;
		PerVertDispMm.Init(0.0f, NumDefV);
		TArray<float> AllDispMm;
		AllDispMm.Reserve(NumDefV);
		double DispSumMm = 0.0;
		double VolSumCm3 = 0.0;
		FBox Bounds(ForceInit);

		for (int32 v = 0; v < NumDefV; ++v)
		{
			if (DefGeom->ValidSectionVertexMask.IsValidIndex(v) && !DefGeom->ValidSectionVertexMask[v]) continue;
			const FVector& DP = DefGeom->WorldPositions[v];
			if (DP.ContainsNaN())
			{
				++Report.FoldedOrDegenerateTriangleCount;
				continue;
			}
			Bounds += DP;

			FVector BP = DP;
			FVector BN = DefGeom->WorldNormals.IsValidIndex(v) ? DefGeom->WorldNormals[v] : FVector::UpVector;
			double DispCm = 0.0;
			if (bAllTrisMatchBaseExact)
			{
				if (BaseGeom->ValidSectionVertexMask.IsValidIndex(v) && !BaseGeom->ValidSectionVertexMask[v]) continue;
				BP = BaseGeom->WorldPositions[v];
				if (BP.ContainsNaN()) continue;
				BN = BaseGeom->WorldNormals.IsValidIndex(v) ? BaseGeom->WorldNormals[v] : BN;
				DispCm = FVector::Distance(BP, DP);
			}
			else
			{
				const FVector* DefNormalPtr = DefGeom->WorldNormals.IsValidIndex(v) ? &DefGeom->WorldNormals[v] : nullptr;
				const int32 NearB = BaseCloud.QueryNearestIndex(DP, DispCm, 4, DefNormalPtr);
				if (NearB == INDEX_NONE) continue;
				BP = BaseCloud.Points[NearB];
				if (BaseCloud.Normals.IsValidIndex(NearB)) BN = BaseCloud.Normals[NearB];
			}

			const float DispMm = static_cast<float>(DispCm * 10.0);
			if (!FMath::IsFinite(DispMm))
			{
				++Report.FoldedOrDegenerateTriangleCount;
				continue;
			}
			PerVertDispMm[v] = DispMm;
			AllDispMm.Add(DispMm);
			DispSumMm += static_cast<double>(DispMm);

			const bool bIsPinned = bCheckPinnedBorder && (FVector::DistSquared(BP, OptionalFocusCenterWorld) > PinnedRadSq);
			if (bIsPinned)
			{
				++Report.PinnedBorderVertexCount;
				Report.PinnedBorderMaxDriftMm = FMath::Max(Report.PinnedBorderMaxDriftMm, DispMm);
			}
			else
			{
				if (DispMm > Report.PeakDisplacementMm)
				{
					Report.PeakDisplacementMm = DispMm;
					Report.WorstDisplacementWorldLocation = DP;
				}
				if (DispMm > 0.1f)
				{
					++Report.DisplacedVertexCount;
					const FVector BNN = BN.ContainsNaN() ? FVector::ZeroVector : BN.GetSafeNormal();
					const double NormalDispCm = !BNN.IsNearlyZero()
						? FMath::Abs(FVector::DotProduct(DP - BP, BNN))
						: DispCm;
					if (FMath::IsFinite(NormalDispCm))
					{
						VolSumCm3 += NormalDispCm * PerVertAreaCm2[v];
					}
					if (DefGeom->WorldNormals.IsValidIndex(v))
					{
						const FVector& RawDN = DefGeom->WorldNormals[v];
						if (!RawDN.ContainsNaN() && !BNN.IsNearlyZero())
						{
							const FVector DN = RawDN.GetSafeNormal();
							if (!DN.IsNearlyZero())
							{
								const float TiltDeg = static_cast<float>(FMath::RadiansToDegrees(FMath::Acos(FMath::Clamp(FVector::DotProduct(BNN, DN), -1.0, 1.0))));
								if (FMath::IsFinite(TiltDeg))
								{
									Report.RimNormalTiltGainDeg = FMath::Max(Report.RimNormalTiltGainDeg, TiltDeg);
								}
							}
						}
					}
				}
			}
		}

		Report.DisplacedVolumeCm3 = static_cast<float>(VolSumCm3);
		if (AllDispMm.Num() > 0)
		{
			AllDispMm.Sort();
			Report.MeanDisplacementMm = static_cast<float>(DispSumMm / static_cast<double>(AllDispMm.Num()));
			Report.P95DisplacementMm = DeformationDiffInternal::QuantileSorted(AllDispMm, 0.95f);
		}

		if (AllDispMm.Num() == 0) Report.FailureCode = TEXT("DEFORM_INVALID_INPUT");
		else if (Report.bFallbackMaterialDetected) Report.FailureCode = TEXT("WORLD_GRID_FALLBACK_MATERIAL");
		else if (bCheckPinnedBorder && Report.PinnedBorderVertexCount > 0 && Report.PinnedBorderMaxDriftMm > MaxAllowedPinnedBorderDriftMm)
		{
			Report.FailureCode = TEXT("DEFORM_PINNED_BORDER_DRIFT");
		}
		else if (Report.FoldedOrDegenerateTriangleCount > 0) Report.FailureCode = TEXT("DEFORM_FOLDED_TRIANGLES");
		else if (MinExpectedPeakDisplacementMm > 0.0f && Report.PeakDisplacementMm < MinExpectedPeakDisplacementMm)
		{
			Report.FailureCode = TEXT("DEFORM_NO_DISPLACEMENT_DETECTED");
		}
		else Report.FailureCode = TEXT("NONE");

		Report.bPassed = (Report.FailureCode == TEXT("NONE"));

		if (Bounds.IsValid && DefSession.HasHardwareRhi() && BaseSession.HasHardwareRhi())
		{
			const FVector Center = Bounds.GetCenter();
			const float Span = FMath::Max(static_cast<float>(Bounds.GetSize().GetMax()), 20.0f);
			const FVector RCamLoc = Center + FVector(0.0, Span * 1.8, Span * 1.4);
			const FRotator RCamRot = (Center - RCamLoc).Rotation();
			const float OrthoW = Span * 1.35f;

			auto EvalRoughMean = [&](FCaptureSession& Sess, UPrimitiveComponent* Comp) -> float
			{
				FAovFrame DepthAov;
				TArray<FLinearColor> RoughPix;
				if (!Sess.CaptureAovFrame({ Comp }, RCamLoc, RCamRot, /*bOrtho=*/true, OrthoW, /*bBase=*/false, /*bHdr=*/false, DepthAov) ||
					!Sess.CaptureBufferVisualizationPass({ Comp }, RCamLoc, RCamRot, /*bOrtho=*/true, OrthoW, FName(TEXT("Roughness")), RoughPix) ||
					DepthAov.DepthPixels.Num() != RoughPix.Num())
				{
					return -1.0f;
				}
				double Sum = 0.0;
				int32 Cnt = 0;
				for (int32 pi = 0; pi < RoughPix.Num(); ++pi)
				{
					const float D = DepthAov.DepthPixels[pi].R;
					if (FMath::IsFinite(D) && D > 0.5f && D < 65000.0f && FMath::IsFinite(RoughPix[pi].R))
					{
						Sum += FMath::Clamp(RoughPix[pi].R, 0.0f, 1.0f);
						++Cnt;
					}
				}
				return (Cnt > 0) ? static_cast<float>(Sum / static_cast<double>(Cnt)) : -1.0f;
			};

			Report.BaseRoughnessMean = EvalRoughMean(BaseSession, BaseComp);
			Report.DeformedRoughnessMean = EvalRoughMean(DefSession, DefComp);
			if (Report.BaseRoughnessMean >= 0.0f && Report.DeformedRoughnessMean >= 0.0f)
			{
				Report.RoughnessStrainDelta = Report.DeformedRoughnessMean - Report.BaseRoughnessMean;
			}
		}

		if (!OptionalDiagnosticStripPngPath.IsEmpty() && Bounds.IsValid)
		{
			const FVector Center = Bounds.GetCenter();
			const float Span = FMath::Max(static_cast<float>(Bounds.GetSize().GetMax()), 20.0f);
			const FVector CamLoc = Center + FVector(0.0, Span * 1.8, Span * 1.4);
			const FRotator CamRot = (Center - CamLoc).Rotation();
			FAovFrame Aov;
			if (DefSession.HasHardwareRhi())
			{
				DefSession.CaptureAovFrame({ DefComp }, CamLoc, CamRot, /*bOrtho=*/true, Span * 1.35f, /*bBase=*/true, /*bHdr=*/true, Aov);
			}
			else
			{
				FCaptureSession::SoftwareRasterizeAovFrame({ DefGeom }, CamLoc, CamRot, /*bOrtho=*/true, Span * 1.35f, SafeRes, Aov);
			}

			const FString Footer = FString::Printf(
				TEXT("DEFORM DIFF: %s | PEAK=%.1fMM VOL=%.1fCM3 RIM=%.1fDEG PINDRIFT=%.2fMM FOLD=%d"),
				Report.bPassed ? TEXT("PASS") : *Report.FailureCode,
				Report.PeakDisplacementMm,
				Report.DisplacedVolumeCm3,
				Report.RimNormalTiltGainDeg,
				Report.PinnedBorderMaxDriftMm,
				Report.FoldedOrDegenerateTriangleCount);
			if (ComposeDiagnosticStripPng(
				OptionalDiagnosticStripPngPath,
				Aov,
				DefGeom,
				nullptr,
				&PerVertDispMm,
				nullptr,
				nullptr,
				Report.bFallbackMaterialDetected,
				Footer))
			{
				Report.DiagnosticStripPngPath = FPaths::ConvertRelativePathToFull(OptionalDiagnosticStripPngPath);
			}
		}

		Report.SummaryLog = FString::Printf(
			TEXT("[AgentDataOptics — DeformationDiff] %s -> %s (%s, RHI=%s) | PeakDisp=%.2fmm P95=%.2fmm Vol=%.2fcm3 RimTilt=%.1fdeg | PinnedDrift=%.3fmm (%d verts) Folded=%d Fallback=%s"),
			*Report.BaselineName,
			*Report.DeformedName,
			Report.bPassed ? TEXT("PASS") : *Report.FailureCode,
			Report.bUsedHardwareRhi ? TEXT("GPU") : TEXT("CPU"),
			Report.PeakDisplacementMm,
			Report.P95DisplacementMm,
			Report.DisplacedVolumeCm3,
			Report.RimNormalTiltGainDeg,
			Report.PinnedBorderMaxDriftMm,
			Report.PinnedBorderVertexCount,
			Report.FoldedOrDegenerateTriangleCount,
			Report.bFallbackMaterialDetected ? TEXT("YES") : TEXT("NO"));

		return Report;
	}
}

#endif // ADO_WITH_DEFORMATION_DIFF
