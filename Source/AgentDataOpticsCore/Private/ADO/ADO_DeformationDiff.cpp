// Copyright 2026 Solarian Industries LLC. All Rights Reserved.

#include "ADO/ADO_DeformationDiff.h"

#if ADO_WITH_DEFORMATION_DIFF

#include "ADO/ADO_OptionalBackends.h"
#include "ADO/ADO_OpticsShared.h"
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
			if (USkinnedAsset* SkinnedCloth = Cast<USkinnedAsset>(Obj))
			{
				if (USkinnedMeshComponent* Comp = SpawnTransientChaosClothComponent(SkinnedCloth, *OwnedScene))
				{
					Comp->SetWorldTransform(SpawnTransform);
					Comp->UpdateBounds();
					OutComp = Comp;
					return true;
				}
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

		auto PrepareAndPreDispatchCompanion = [](FCaptureSession& S, UPrimitiveComponent* TargetPrim)
		{
			USkinnedMeshComponent* PreBody = FindCompanionBodySkinnedComponent(TargetPrim);
			USkinnedMeshComponent* PreFace = PreBody ? FindCompanionFaceSkinnedComponent(PreBody) : nullptr;
			TArray<UPrimitiveComponent*> Prep;
			if (IsValid(PreBody) && PreBody != TargetPrim) Prep.AddUnique(PreBody);
			if (IsValid(PreFace) && PreFace != TargetPrim) Prep.AddUnique(PreFace);
			Prep.AddUnique(TargetPrim);
			SortComponentsBodyFaceFirst(Prep);
			S.PrepareFrameForComponents(Prep);
			if (S.HasHardwareRhi())
			{
				for (UPrimitiveComponent* PreC : Prep)
				{
					if (IsValid(PreC) && PreC != TargetPrim)
					{
						(void)S.GetOrReadGeometry(PreC);
					}
				}
			}
		};
		PrepareAndPreDispatchCompanion(BaseSession, BaseComp);
		PrepareAndPreDispatchCompanion(DefSession, DefComp);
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

		FNormalGatedPointCloud BaseCloud;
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
					const FVector TriCentroid = (P0 + P1 + P2) / 3.0;
					const double MaxTriVertRadCm = FMath::Max3(
						FVector::Distance(TriCentroid, P0),
						FVector::Distance(TriCentroid, P1),
						FVector::Distance(TriCentroid, P2));
					double CentroidDistCm = 0.0;
					int32 NearB = BaseCloud.QueryNearestIndex(
						TriCentroid,
						CentroidDistCm,
						4,
						&FaceN,
						ENearestNormalPolicy::CollinearCoLocatedTieBreak);
					// Only check SameHemispherePreferred when the triangle is NOT co-located in-place on an opposing
					// baseline surface (none of P0/P1/P2 sit within 1 mm of an opposing baseline vertex) AND bound
					// SameHemiDistCm locally so a flipped triangle on a closed mesh can never jump to the far wall!
					if (NearB != INDEX_NONE &&
						BaseCloud.Normals.IsValidIndex(NearB) &&
						FVector::DotProduct(FaceN, BaseCloud.Normals[NearB].GetSafeNormal()) < -0.25)
					{
						bool bAnyTriVertCoLocatedWithOpposingBase = false;
						const FVector TriCorners[3] = { P0, P1, P2 };
						for (int32 c = 0; c < 3; ++c)
						{
							double CornerDistCm = 0.0;
							const int32 CornerBaseIdx = BaseCloud.QueryNearestIndex(
								TriCorners[c],
								CornerDistCm,
								2,
								&FaceN,
								ENearestNormalPolicy::CollinearCoLocatedTieBreak);
							if (CornerBaseIdx != INDEX_NONE && CornerDistCm <= 0.10 &&
								BaseCloud.Normals.IsValidIndex(CornerBaseIdx) &&
								FVector::DotProduct(FaceN, BaseCloud.Normals[CornerBaseIdx].GetSafeNormal()) < -0.25)
							{
								bAnyTriVertCoLocatedWithOpposingBase = true;
								break;
							}
						}
						if (!bAnyTriVertCoLocatedWithOpposingBase)
						{
							double SameHemiDistCm = 0.0;
							const int32 SameHemiIdx = BaseCloud.QueryNearestIndex(
								TriCentroid,
								SameHemiDistCm,
								4,
								&FaceN,
								ENearestNormalPolicy::SameHemispherePreferred,
								-0.25);
							const double MaxAllowedSameHemiCm = FMath::Max(CentroidDistCm * 4.5, MaxTriVertRadCm + 5.0);
							if (SameHemiIdx != INDEX_NONE &&
								SameHemiDistCm <= MaxAllowedSameHemiCm &&
								BaseCloud.Normals.IsValidIndex(SameHemiIdx) &&
								FVector::DotProduct(FaceN, BaseCloud.Normals[SameHemiIdx].GetSafeNormal()) >= -0.25)
							{
								NearB = SameHemiIdx;
							}
						}
					}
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
			Report.MaxRelativeUvAnisotropyRatio = RelAnisotropySamples.Last();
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
				// Prefer same-hemisphere baseline vertices when normals are valid so displaced surfaces never jump
				// across an air gap onto an opposing limb or rear wall.
				const ENearestNormalPolicy VertPolicy = (bBaseNormalsConsistentWithFaces && bDefNormalsNonUniform)
					? ENearestNormalPolicy::SameHemispherePreferred
					: ENearestNormalPolicy::CollinearCoLocatedTieBreak;
				const int32 NearB = BaseCloud.QueryNearestIndex(DP, DispCm, 4, DefNormalPtr, VertPolicy, -0.25);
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
				if (DispMm > MaxAllowedPinnedBorderDriftMm)
				{
					FOpticsVertexOffender Off;
					Off.VertexIndex = v;
					Off.IssueType = TEXT("DEFORM_PINNED_BORDER_DRIFT");
					Off.RegionName = TEXT("PinnedBorder");
					Off.LocationCm = DP;
					Off.SeverityMm = DispMm;
					Off.SecondaryMetricMm = MaxAllowedPinnedBorderDriftMm;
					Off.Detail = FString::Printf(TEXT("Pinned border vertex %d drifted %.2f mm (limit %.2f mm)."), v, DispMm, MaxAllowedPinnedBorderDriftMm);
					PushBoundedOpticsOffender(Report.TopOffenders, MoveTemp(Off), 64);
				}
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

		{
			if (Report.TopOffenders.Num() < 16 && Report.PeakDisplacementMm > 0.1f)
			{
				const float DispFloorMm = FMath::Max(Report.P95DisplacementMm, 0.5f);
				for (int32 v = 0; v < PerVertDispMm.Num() && v < DefGeom->WorldPositions.Num(); ++v)
				{
					const float DMm = PerVertDispMm[v];
					if (FMath::IsFinite(DMm) && DMm >= DispFloorMm)
					{
						FOpticsVertexOffender Off;
						Off.VertexIndex = v;
						Off.IssueType = TEXT("DEFORM_PEAK_DISPLACEMENT");
						Off.RegionName = TEXT("DeformedSurface");
						Off.LocationCm = DefGeom->WorldPositions[v];
						Off.SeverityMm = DMm;
						Off.SecondaryMetricMm = Report.MeanDisplacementMm;
						Off.Detail = FString::Printf(TEXT("Vertex %d displaced %.2f mm."), v, DMm);
						PushBoundedOpticsOffender(Report.TopOffenders, MoveTemp(Off), 64);
					}
				}
			}
			if (Report.FoldedOrDegenerateTriangleCount > 0)
			{
				FOpticsVertexOffender Off;
				Off.IssueType = TEXT("DEFORM_FOLDED_TRIANGLES");
				Off.RegionName = TEXT("DeformedSurface");
				Off.LocationCm = Report.WorstDisplacementWorldLocation;
				Off.SeverityMm = static_cast<float>(Report.FoldedOrDegenerateTriangleCount) * 10.0f;
				Off.Detail = FString::Printf(TEXT("%d folded or degenerate triangles detected."), Report.FoldedOrDegenerateTriangleCount);
				Report.TopOffenders.Add(MoveTemp(Off));
			}
			FinalizeTopOpticsOffenders(Report.TopOffenders, 16);
			TArray<FString> DefCodes;
			if (!Report.FailureCode.IsEmpty() && Report.FailureCode != TEXT("NONE")) DefCodes.Add(Report.FailureCode);
			const FOpticsJsonMetric Metrics[] = {
				FOpticsJsonMetric::Str(TEXT("baselineName"), Report.BaselineName),
				FOpticsJsonMetric::Str(TEXT("deformedName"), Report.DeformedName),
				FOpticsJsonMetric::Bool(TEXT("usedHardwareRhi"), Report.bUsedHardwareRhi),
				FOpticsJsonMetric::Number(TEXT("displacedVertexCount"), Report.DisplacedVertexCount),
				FOpticsJsonMetric::Number(TEXT("peakDisplacementMm"), Report.PeakDisplacementMm),
				FOpticsJsonMetric::Number(TEXT("p95DisplacementMm"), Report.P95DisplacementMm),
				FOpticsJsonMetric::Number(TEXT("meanDisplacementMm"), Report.MeanDisplacementMm),
				FOpticsJsonMetric::Number(TEXT("displacedVolumeCm3"), Report.DisplacedVolumeCm3),
				FOpticsJsonMetric::Number(TEXT("rimNormalTiltGainDeg"), Report.RimNormalTiltGainDeg),
				FOpticsJsonMetric::Number(TEXT("pinnedBorderMaxDriftMm"), Report.PinnedBorderMaxDriftMm),
				FOpticsJsonMetric::Number(TEXT("foldedOrDegenerateTriangleCount"), Report.FoldedOrDegenerateTriangleCount),
				FOpticsJsonMetric::Bool(TEXT("fallbackMaterialDetected"), Report.bFallbackMaterialDetected)
			};
			Report.SummaryJson = BuildOpticsSummaryJson(
				TEXT("CompareMeshSurfaceDeformationOptics"),
				Report.bPassed,
				Report.FailureCode.IsEmpty() ? TEXT("NONE") : Report.FailureCode,
				DefCodes,
				Metrics,
				Report.TopOffenders,
				16);
		}

		FIntrinsicCharacterFrame DiffCamFrame;
		bool bHasDiffCamFrame = false;
		if (const USkinnedMeshComponent* DefSk = Cast<USkinnedMeshComponent>(DefComp))
		{
			DiffCamFrame = DeriveIntrinsicCharacterFrame(DefSk, /*bAllowRefPoseFallback=*/true);
			bHasDiffCamFrame = true;
		}
		else if (DefComp && DefComp->GetOwner())
		{
			DiffCamFrame = DeriveActorLookdevFrame(DefComp->GetOwner());
			bHasDiffCamFrame = true;
		}
		const FVector CamFwdAxis = (bHasDiffCamFrame && !DiffCamFrame.FwdAxis.IsNearlyZero())
			? DiffCamFrame.FwdAxis
			: (DefComp ? DefComp->GetComponentQuat().RotateVector(FVector::RightVector).GetSafeNormal() : FVector::RightVector);
		const FVector CamUpAxis = (bHasDiffCamFrame && !DiffCamFrame.UpAxis.IsNearlyZero())
			? DiffCamFrame.UpAxis
			: FVector::UpVector;

		if (Bounds.IsValid && DefSession.HasHardwareRhi() && BaseSession.HasHardwareRhi())
		{
			const FVector Center = Bounds.GetCenter();
			const float Span = FMath::Max(static_cast<float>(Bounds.GetSize().GetMax()), 20.0f);
			const FVector RCamLoc = Center + CamFwdAxis * (Span * 1.8) + CamUpAxis * (Span * 1.4);
			const FRotator RCamRot = FRotationMatrix::MakeFromXZ((Center - RCamLoc).GetSafeNormal(), CamUpAxis).Rotator();
			const float OrthoW = Span * 1.35f;

			// Deferred G-Buffer Roughness only has valid data on opaque/masked pixels written by GPU SceneDepth;
			// never merge software translucent depth here or background clear 0.0 pixels will poison the roughness mean.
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
			const FVector CamLoc = Center + CamFwdAxis * (Span * 1.8) + CamUpAxis * (Span * 1.4);
			const FRotator CamRot = FRotationMatrix::MakeFromXZ((Center - CamLoc).GetSafeNormal(), CamUpAxis).Rotator();
			FAovFrame Aov;
			if (DefSession.HasHardwareRhi())
			{
				DefSession.CaptureAovFrame({ DefComp }, CamLoc, CamRot, /*bOrtho=*/true, Span * 1.35f, /*bBase=*/true, /*bHdr=*/true, Aov);
				if (DefGeom && DefGeom->Indices.Num() >= 3 && DoesComponentUseAnyTranslucentMaterial(DefComp))
				{
					const float DefBias = IsComponentPurelyTranslucentMaterial(DefComp) ? 0.0f : 0.25f;
					MergeSoftwareTranslucentIntoAovFrame(Aov, { DefGeom }, CamLoc, CamRot, /*bOrthographic=*/true, Span * 1.35f, SafeRes, Span * 6.0f + 100.0f, /*bPreserveExistingHdr=*/true, nullptr, DefBias);
				}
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
