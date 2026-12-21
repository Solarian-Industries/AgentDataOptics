// Copyright Solarian Industries LLC. MIT License.

#include "ADO/ADO_DeformationDiff.h"

#if ADO_WITH_DEFORMATION_DIFF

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
#include "Rendering/SkeletalMeshLODModel.h"
#include "Rendering/SkeletalMeshModel.h"
#include "UObject/GCObjectScopeGuard.h"

#if ADO_WITH_GEOMETRY_CACHE
	#include "GeometryCache.h"
	#include "GeometryCacheMeshData.h"
	#include "GeometryCacheTrack.h"
#endif

namespace ADO_NS
{
	namespace DeformationDiffInternal
	{
		struct FSpatialPointCloud
		{
			TArray<FVector> Points;
			TArray<FVector> Normals;
			TMap<FIntVector, TArray<int32>> Cells;
			double CellSizeCm = 2.0;

			void Build(const TArray<FVector>& InPoints, const TArray<FVector>& InNormals, double InCellSizeCm)
			{
				Points = InPoints;
				Normals = InNormals;
				CellSizeCm = FMath::Max(InCellSizeCm, 0.5);
				Cells.Reset();
				for (int32 i = 0; i < Points.Num(); ++i)
				{
					Cells.FindOrAdd(ToCell(Points[i])).Add(i);
				}
			}

			FIntVector ToCell(const FVector& P) const
			{
				return FIntVector(
					FMath::FloorToInt(P.X / CellSizeCm),
					FMath::FloorToInt(P.Y / CellSizeCm),
					FMath::FloorToInt(P.Z / CellSizeCm));
			}

			int32 QueryNearestIndex(const FVector& Q, double& OutDistCm, int32 MaxRadius = 4) const
			{
				OutDistCm = 0.0;
				if (Points.Num() == 0) return INDEX_NONE;
				const FIntVector Base = ToCell(Q);
				double BestD2 = 1.0e18;
				int32 BestIdx = INDEX_NONE;

				for (int32 r = 0; r <= MaxRadius; ++r)
				{
					for (int32 dz = -r; dz <= r; ++dz)
					{
						for (int32 dy = -r; dy <= r; ++dy)
						{
							for (int32 dx = -r; dx <= r; ++dx)
							{
								if (r > 0 && FMath::Abs(dx) != r && FMath::Abs(dy) != r && FMath::Abs(dz) != r) continue;
								if (const TArray<int32>* Bucket = Cells.Find(FIntVector(Base.X + dx, Base.Y + dy, Base.Z + dz)))
								{
									for (int32 Idx : *Bucket)
									{
										const double D2 = FVector::DistSquared(Q, Points[Idx]);
										if (D2 < BestD2)
										{
											BestD2 = D2;
											BestIdx = Idx;
										}
									}
								}
							}
						}
					}
					const double Bound = FMath::Max(0.0, static_cast<double>(r) * CellSizeCm);
					if (BestIdx != INDEX_NONE && BestD2 <= Bound * Bound) break;
				}
				if (BestIdx == INDEX_NONE)
				{
					for (int32 i = 0; i < Points.Num(); ++i)
					{
						const double D2 = FVector::DistSquared(Q, Points[i]);
						if (D2 < BestD2)
						{
							BestD2 = D2;
							BestIdx = i;
						}
					}
				}
				OutDistCm = (BestIdx != INDEX_NONE) ? FMath::Sqrt(BestD2) : 0.0;
				return BestIdx;
			}
		};

		static float QuantileSorted(const TArray<float>& Sorted, float Q)
		{
			if (Sorted.Num() == 0) return 0.0f;
			const int32 Idx = FMath::Clamp(FMath::FloorToInt(Q * static_cast<float>(Sorted.Num() - 1)), 0, Sorted.Num() - 1);
			return Sorted[Idx];
		}

		static bool ResolveComponentForAssetOrComp(
			UObject* Obj,
			TUniquePtr<FPreviewScene>& OwnedScene,
			UPrimitiveComponent*& OutComp)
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
				OwnedScene->AddComponent(Comp, FTransform::Identity);
				Comp->InitAnim(true);
				Comp->RefreshBoneTransforms();
				OutComp = Comp;
				return true;
			}
			if (UStaticMesh* StaticM = Cast<UStaticMesh>(Obj))
			{
				UStaticMeshComponent* Comp = NewObject<UStaticMeshComponent>(GetTransientPackage(), NAME_None, RF_Transient);
				Comp->SetStaticMesh(StaticM);
				OwnedScene->AddComponent(Comp, FTransform::Identity);
				OutComp = Comp;
				return true;
			}
			return false;
		}
	}

#if ADO_WITH_GEOMETRY_CACHE
	FGeometryCacheRmseReport CompareMeshToGeometryCacheOptics(
		UPrimitiveComponent* TargetComponent,
		UGeometryCache* GroundTruthCache,
		int32 SampleIndex,
		float SampleTimeSec,
		int32 TrackIndex,
		bool bCachePositionsInComponentSpace,
		float MaxAllowedRmseMm,
		float MaxAllowedErrorMm,
		int32 Resolution,
		const FString& OptionalDiagnosticStripPngPath)
	{
		FGeometryCacheRmseReport Report;
		Report.TrackIndex = TrackIndex;
		Report.SampleIndex = SampleIndex;

		if (!TargetComponent || !GroundTruthCache)
		{
			Report.FailureCode = TEXT("GEOCACHE_INVALID_OR_EMPTY");
			Report.SummaryLog = TEXT("[AgentDataOptics — GeometryCacheRMSE] Failed: TargetComponent or GroundTruthCache is null.");
			return Report;
		}

		FGCObjectScopeGuard CompGuard(TargetComponent);
		FGCObjectScopeGuard CacheGuard(GroundTruthCache);
		Report.ComponentName = TargetComponent->GetName();
		Report.GeometryCacheName = GroundTruthCache->GetName();

		if (!GroundTruthCache->Tracks.IsValidIndex(TrackIndex) || !GroundTruthCache->Tracks[TrackIndex])
		{
			Report.FailureCode = TEXT("GEOCACHE_INVALID_OR_EMPTY");
			Report.SummaryLog = FString::Printf(
				TEXT("[AgentDataOptics — GeometryCacheRMSE] %s vs %s: Invalid TrackIndex=%d (num tracks=%d)."),
				*Report.ComponentName, *Report.GeometryCacheName, TrackIndex, GroundTruthCache->Tracks.Num());
			return Report;
		}

		UGeometryCacheTrack* Track = GroundTruthCache->Tracks[TrackIndex];
		FGeometryCacheMeshData CacheData;
		const bool bGotCache = (SampleIndex >= 0)
			? Track->GetMeshDataAtSampleIndex(SampleIndex, CacheData)
			: Track->GetMeshDataAtTime(SampleTimeSec, CacheData);
		if (!bGotCache || CacheData.Positions.Num() == 0)
		{
			Report.FailureCode = TEXT("GEOCACHE_INVALID_OR_EMPTY");
			Report.SummaryLog = FString::Printf(
				TEXT("[AgentDataOptics — GeometryCacheRMSE] %s vs %s: Failed to read sample (SampleIdx=%d, Time=%.3fs)."),
				*Report.ComponentName, *Report.GeometryCacheName, SampleIndex, SampleTimeSec);
			return Report;
		}

		const int32 SafeRes = FMath::Clamp(Resolution, 128, 1024);
		FCaptureSession Session(TargetComponent->GetWorld(), SafeRes);
		Report.bUsedHardwareRhi = Session.HasHardwareRhi();
		TArray<UPrimitiveComponent*> Comps = { TargetComponent };
		Session.PrepareFrameForComponents(Comps);

		const FActualGpuMeshReadbackData* TargetGeom = Session.GetOrReadGeometry(TargetComponent);
		if (!TargetGeom || TargetGeom->WorldPositions.Num() == 0)
		{
			Report.FailureCode = TEXT("GEOCACHE_INVALID_OR_EMPTY");
			Report.SummaryLog = FString::Printf(
				TEXT("[AgentDataOptics — GeometryCacheRMSE] %s: Could not extract target mesh geometry."),
				*Report.ComponentName);
			return Report;
		}

		const FTransform CompXf = TargetComponent->GetComponentTransform();
		const int32 NumTargetV = TargetGeom->WorldPositions.Num();
		const int32 NumCacheV = CacheData.Positions.Num();
		Report.TargetVertexCount = NumTargetV;
		Report.CacheVertexCount = NumCacheV;
		Report.bVertexCountMismatch = (NumTargetV != NumCacheV);
		Report.bUsedExactVertexIndexMatch = !Report.bVertexCountMismatch;

		TArray<FVector> CacheWorldPos;
		TArray<FVector> CacheWorldNorm;
		CacheWorldPos.SetNumUninitialized(NumCacheV);
		const bool bHasCacheNormals = (CacheData.TangentsZ.Num() == NumCacheV);
		if (bHasCacheNormals)
		{
			CacheWorldNorm.SetNumUninitialized(NumCacheV);
		}
		for (int32 i = 0; i < NumCacheV; ++i)
		{
			const FVector RawP(CacheData.Positions[i]);
			CacheWorldPos[i] = bCachePositionsInComponentSpace ? CompXf.TransformPosition(RawP) : RawP;
			if (bHasCacheNormals)
			{
				const FVector RawN = FVector(CacheData.TangentsZ[i].ToFVector3f()).GetSafeNormal();
				CacheWorldNorm[i] = bCachePositionsInComponentSpace
					? CompXf.TransformVectorNoScale(RawN).GetSafeNormal()
					: RawN;
			}
		}

		// UE 5.9 UGeometryCacheTrackStreamable / FOptimizeGeometryCachePreprocessor reorders vertices for GPU
		// vertex-cache locality and stores the original vertex ID in CacheData.ImportedVertexNumbers.
		// Build an exact target-vertex -> cache-vertex correspondence map whenever ImportedVertexNumbers is present!
		TArray<int32> TargetToCacheIdx;
		bool bUseIndexedMapping = false;
		if (CacheData.ImportedVertexNumbers.Num() == NumCacheV)
		{
			TMap<uint32, int32> ImportNumToCacheIdx;
			ImportNumToCacheIdx.Reserve(NumCacheV);
			for (int32 ci = 0; ci < NumCacheV; ++ci)
			{
				ImportNumToCacheIdx.FindOrAdd(CacheData.ImportedVertexNumbers[ci]) = ci;
			}

			// Optional SkeletalMesh render-vertex -> imported-vertex lookup (handles UE chunked render vertex buffers)
			const TArray<int32>* SkelRenderToImport = nullptr;
			if (const USkeletalMeshComponent* SkelComp = Cast<USkeletalMeshComponent>(TargetComponent))
			{
				if (const USkeletalMesh* SkelMesh = SkelComp->GetSkeletalMeshAsset())
				{
					if (const FSkeletalMeshModel* ImpModel = SkelMesh->GetImportedModel())
					{
						if (ImpModel->LODModels.IsValidIndex(TargetGeom->ActiveLOD) &&
							ImpModel->LODModels[TargetGeom->ActiveLOD].MeshToImportVertexMap.Num() == NumTargetV)
						{
							SkelRenderToImport = &ImpModel->LODModels[TargetGeom->ActiveLOD].MeshToImportVertexMap;
						}
					}
				}
			}

			TargetToCacheIdx.Init(INDEX_NONE, NumTargetV);
			int32 DirectMatches = 0;
			int32 SkelMappedMatches = 0;
			for (int32 v = 0; v < NumTargetV; ++v)
			{
				if (ImportNumToCacheIdx.Contains(static_cast<uint32>(v))) ++DirectMatches;
				if (SkelRenderToImport && (*SkelRenderToImport)[v] >= 0 &&
					ImportNumToCacheIdx.Contains(static_cast<uint32>((*SkelRenderToImport)[v])))
				{
					++SkelMappedMatches;
				}
			}

			const bool bUseSkelImportMap = (SkelRenderToImport != nullptr) && (SkelMappedMatches >= DirectMatches) && (SkelMappedMatches >= NumTargetV / 2);
			if (bUseSkelImportMap)
			{
				for (int32 v = 0; v < NumTargetV; ++v)
				{
					const int32 ImpId = (*SkelRenderToImport)[v];
					if (ImpId >= 0)
					{
						if (const int32* Found = ImportNumToCacheIdx.Find(static_cast<uint32>(ImpId)))
						{
							TargetToCacheIdx[v] = *Found;
						}
					}
				}
				bUseIndexedMapping = true;
			}
			else if (DirectMatches >= NumTargetV / 2)
			{
				for (int32 v = 0; v < NumTargetV; ++v)
				{
					if (const int32* Found = ImportNumToCacheIdx.Find(static_cast<uint32>(v)))
					{
						TargetToCacheIdx[v] = *Found;
					}
				}
				bUseIndexedMapping = true;
			}
		}
		else if (!Report.bVertexCountMismatch)
		{
			TargetToCacheIdx.SetNumUninitialized(NumTargetV);
			for (int32 v = 0; v < NumTargetV; ++v) TargetToCacheIdx[v] = v;
			bUseIndexedMapping = true;
		}
		Report.bUsedExactVertexIndexMatch = bUseIndexedMapping;

		TArray<float> PerVertErrMm;
		PerVertErrMm.Init(0.0f, NumTargetV);
		TArray<float> ErrSamplesMm;
		ErrSamplesMm.Reserve(NumTargetV);
		double SqSumMm = 0.0;
		double SumMm = 0.0;
		double NormErrSumDeg = 0.0;
		int32 NormErrCount = 0;
		FBox Bounds(ForceInit);

		if (bUseIndexedMapping)
		{
			for (int32 v = 0; v < NumTargetV; ++v)
			{
				if (TargetGeom->ValidSectionVertexMask.IsValidIndex(v) && !TargetGeom->ValidSectionVertexMask[v]) continue;
				const int32 CacheIdx = TargetToCacheIdx[v];
				if (!CacheWorldPos.IsValidIndex(CacheIdx)) continue;
				const FVector& TP = TargetGeom->WorldPositions[v];
				Bounds += TP;
				const float ErrMm = static_cast<float>(FVector::Distance(TP, CacheWorldPos[CacheIdx]) * 10.0);
				PerVertErrMm[v] = ErrMm;
				ErrSamplesMm.Add(ErrMm);
				SqSumMm += static_cast<double>(ErrMm) * static_cast<double>(ErrMm);
				SumMm += static_cast<double>(ErrMm);
				if (ErrMm > Report.MaxErrorMm)
				{
					Report.MaxErrorMm = ErrMm;
					Report.WorstErrorWorldLocation = TP;
				}
				if (bHasCacheNormals && TargetGeom->WorldNormals.IsValidIndex(v))
				{
					const FVector TN = TargetGeom->WorldNormals[v].GetSafeNormal();
					const FVector& CN = CacheWorldNorm[CacheIdx];
					if (!TN.IsNearlyZero() && !CN.IsNearlyZero())
					{
						const float Ang = static_cast<float>(FMath::RadiansToDegrees(FMath::Acos(FMath::Clamp(FVector::DotProduct(TN, CN), -1.0, 1.0))));
						NormErrSumDeg += Ang;
						++NormErrCount;
						Report.MaxNormalErrorDeg = FMath::Max(Report.MaxNormalErrorDeg, Ang);
					}
				}
			}
		}
		else
		{
			FBox CacheBox(ForceInit);
			for (const FVector& CP : CacheWorldPos) CacheBox += CP;
			const double CellCm = FMath::Clamp(CacheBox.GetSize().GetMax() / 40.0, 0.8, 5.0);
			DeformationDiffInternal::FSpatialPointCloud Cloud;
			Cloud.Build(CacheWorldPos, CacheWorldNorm, CellCm);

			for (int32 v = 0; v < NumTargetV; ++v)
			{
				if (TargetGeom->ValidSectionVertexMask.IsValidIndex(v) && !TargetGeom->ValidSectionVertexMask[v]) continue;
				const FVector& TP = TargetGeom->WorldPositions[v];
				Bounds += TP;
				double DistCm = 0.0;
				const int32 NearIdx = Cloud.QueryNearestIndex(TP, DistCm);
				if (NearIdx == INDEX_NONE) continue;
				const float ErrMm = static_cast<float>(DistCm * 10.0);
				PerVertErrMm[v] = ErrMm;
				ErrSamplesMm.Add(ErrMm);
				SqSumMm += static_cast<double>(ErrMm) * static_cast<double>(ErrMm);
				SumMm += static_cast<double>(ErrMm);
				if (ErrMm > Report.MaxErrorMm)
				{
					Report.MaxErrorMm = ErrMm;
					Report.WorstErrorWorldLocation = TP;
				}
				if (bHasCacheNormals && TargetGeom->WorldNormals.IsValidIndex(v) && Cloud.Normals.IsValidIndex(NearIdx))
				{
					const FVector TN = TargetGeom->WorldNormals[v].GetSafeNormal();
					const FVector& CN = Cloud.Normals[NearIdx];
					if (!TN.IsNearlyZero() && !CN.IsNearlyZero())
					{
						const float Ang = static_cast<float>(FMath::RadiansToDegrees(FMath::Acos(FMath::Clamp(FVector::DotProduct(TN, CN), -1.0, 1.0))));
						NormErrSumDeg += Ang;
						++NormErrCount;
						Report.MaxNormalErrorDeg = FMath::Max(Report.MaxNormalErrorDeg, Ang);
					}
				}
			}
		}

		Report.ComparedVertexCount = ErrSamplesMm.Num();
		if (Report.ComparedVertexCount > 0)
		{
			ErrSamplesMm.Sort();
			Report.RmseMm = static_cast<float>(FMath::Sqrt(SqSumMm / static_cast<double>(Report.ComparedVertexCount)));
			Report.MeanErrorMm = static_cast<float>(SumMm / static_cast<double>(Report.ComparedVertexCount));
			Report.P95ErrorMm = DeformationDiffInternal::QuantileSorted(ErrSamplesMm, 0.95f);
		}
		if (NormErrCount > 0)
		{
			Report.MeanNormalErrorDeg = static_cast<float>(NormErrSumDeg / static_cast<double>(NormErrCount));
		}

		if (Report.ComparedVertexCount == 0) Report.FailureCode = TEXT("GEOCACHE_INVALID_OR_EMPTY");
		else if (MaxAllowedRmseMm > 0.0f && Report.RmseMm > MaxAllowedRmseMm) Report.FailureCode = TEXT("GEOCACHE_RMSE_EXCEEDED");
		else if (MaxAllowedErrorMm > 0.0f && Report.MaxErrorMm > MaxAllowedErrorMm) Report.FailureCode = TEXT("GEOCACHE_MAX_ERROR_EXCEEDED");
		else Report.FailureCode = TEXT("NONE");

		Report.bPassed = (Report.ComparedVertexCount > 0 && Report.FailureCode == TEXT("NONE"));

		if (!OptionalDiagnosticStripPngPath.IsEmpty() && Bounds.IsValid)
		{
			const FVector Center = Bounds.GetCenter();
			const float Span = FMath::Max(static_cast<float>(Bounds.GetSize().GetMax()), 20.0f);
			const FVector CamDir = TargetComponent->GetComponentQuat().RotateVector(FVector::RightVector).GetSafeNormal();
			const FVector CamLoc = Center + CamDir * FMath::Max(Span * 2.4f, 90.0f);
			const FRotator CamRot = (Center - CamLoc).Rotation();
			FAovFrame Aov;
			if (Session.HasHardwareRhi())
			{
				Session.CaptureAovFrame(Comps, CamLoc, CamRot, /*bOrtho=*/true, Span * 1.25f, /*bBase=*/true, /*bHdr=*/true, Aov);
			}
			else
			{
				FCaptureSession::SoftwareRasterizeAovFrame({ TargetGeom }, CamLoc, CamRot, /*bOrtho=*/true, Span * 1.25f, SafeRes, Aov);
			}

			const FString Footer = FString::Printf(
				TEXT("GEOCACHE RMSE: %s | %s | RMSE=%.2fMM P95=%.2fMM MAX=%.2fMM NORM=%.1fDEG"),
				*Report.ComponentName,
				Report.bPassed ? TEXT("PASS") : *Report.FailureCode,
				Report.RmseMm,
				Report.P95ErrorMm,
				Report.MaxErrorMm,
				Report.MeanNormalErrorDeg);
			if (ComposeDiagnosticStripPng(
				OptionalDiagnosticStripPngPath,
				Aov,
				TargetGeom,
				nullptr,
				&PerVertErrMm,
				nullptr,
				nullptr,
				false,
				Footer))
			{
				Report.DiagnosticStripPngPath = FPaths::ConvertRelativePathToFull(OptionalDiagnosticStripPngPath);
			}
		}

		Report.SummaryLog = FString::Printf(
			TEXT("[AgentDataOptics — GeometryCacheRMSE] %s vs %s (%s, Match=%s, N=%d) | RMSE=%.3fmm Mean=%.3fmm P95=%.3fmm Max=%.3fmm | NormMean=%.2fdeg Max=%.2fdeg"),
			*Report.ComponentName,
			*Report.GeometryCacheName,
			Report.bPassed ? TEXT("PASS") : *Report.FailureCode,
			Report.bUsedExactVertexIndexMatch ? TEXT("Exact1to1") : TEXT("SpatialNearest"),
			Report.ComparedVertexCount,
			Report.RmseMm,
			Report.MeanErrorMm,
			Report.P95ErrorMm,
			Report.MaxErrorMm,
			Report.MeanNormalErrorDeg,
			Report.MaxNormalErrorDeg);

		return Report;
	}
#endif // ADO_WITH_GEOMETRY_CACHE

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

		TUniquePtr<FPreviewScene> BaseScene, DefScene;
		UPrimitiveComponent* BaseComp = nullptr;
		UPrimitiveComponent* DefComp = nullptr;
		if (!DeformationDiffInternal::ResolveComponentForAssetOrComp(BaselineMeshOrComponent, BaseScene, BaseComp) ||
			!DeformationDiffInternal::ResolveComponentForAssetOrComp(DeformedMeshOrComponent, DefScene, DefComp))
		{
			Report.FailureCode = TEXT("DEFORM_INVALID_INPUT");
			Report.SummaryLog = TEXT("[AgentDataOptics — DeformationDiff] Failed: Targets must be UPrimitiveComponent, USkeletalMesh, or UStaticMesh.");
			return Report;
		}

		const int32 SafeRes = FMath::Clamp(Resolution, 128, 1024);
		FCaptureSession BaseSession(BaseComp->GetWorld(), SafeRes);
		FCaptureSession DefSession(DefComp->GetWorld(), SafeRes);
		Report.bUsedHardwareRhi = DefSession.HasHardwareRhi();
		Report.bFallbackMaterialDetected = CheckComponentHasFallbackOrInvalidMaterial(DefComp);

		BaseSession.PrepareFrameForComponents({ BaseComp });
		DefSession.PrepareFrameForComponents({ DefComp });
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

		// Precompute per-vertex incident triangle area (cm^2) on deformed mesh for accurate volume integral
		TArray<double> PerVertAreaCm2;
		PerVertAreaCm2.Init(0.0, NumDefV);
		for (int32 t = 0; t + 2 < DefGeom->Indices.Num(); t += 3)
		{
			const int32 I0 = static_cast<int32>(DefGeom->Indices[t]);
			const int32 I1 = static_cast<int32>(DefGeom->Indices[t + 1]);
			const int32 I2 = static_cast<int32>(DefGeom->Indices[t + 2]);
			if (!DefGeom->WorldPositions.IsValidIndex(I0) || !DefGeom->WorldPositions.IsValidIndex(I1) || !DefGeom->WorldPositions.IsValidIndex(I2)) continue;
			const FVector& P0 = DefGeom->WorldPositions[I0];
			const FVector& P1 = DefGeom->WorldPositions[I1];
			const FVector& P2 = DefGeom->WorldPositions[I2];
			const FVector RawCross = FVector::CrossProduct(P2 - P0, P1 - P0);
			const double TwiceArea = RawCross.Size();
			if (TwiceArea < 1.0e-7)
			{
				++Report.FoldedOrDegenerateTriangleCount;
				continue;
			}
			const FVector FaceN = RawCross / TwiceArea;
			const FVector AvgVN = (DefGeom->WorldNormals[I0] + DefGeom->WorldNormals[I1] + DefGeom->WorldNormals[I2]).GetSafeNormal();
			if (!AvgVN.IsNearlyZero() && FVector::DotProduct(FaceN, AvgVN) < -0.25)
			{
				++Report.FoldedOrDegenerateTriangleCount;
			}
			const double ThirdArea = TwiceArea / 6.0;
			PerVertAreaCm2[I0] += ThirdArea;
			PerVertAreaCm2[I1] += ThirdArea;
			PerVertAreaCm2[I2] += ThirdArea;
		}

		const bool bExactMatch = (NumBaseV == NumDefV);
		DeformationDiffInternal::FSpatialPointCloud BaseCloud;
		if (!bExactMatch)
		{
			FBox BaseBox(ForceInit);
			for (const FVector& BP : BaseGeom->WorldPositions) BaseBox += BP;
			BaseCloud.Build(BaseGeom->WorldPositions, BaseGeom->WorldNormals, FMath::Clamp(BaseBox.GetSize().GetMax() / 40.0, 0.8, 5.0));
		}

		const bool bCheckPinnedBorder = (!OptionalFocusCenterWorld.IsNearlyZero() && PinnedBorderOutsideRadiusCm > 0.1f);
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
			Bounds += DP;

			FVector BP = DP;
			FVector BN = DefGeom->WorldNormals.IsValidIndex(v) ? DefGeom->WorldNormals[v] : FVector::UpVector;
			double DispCm = 0.0;
			if (bExactMatch)
			{
				BP = BaseGeom->WorldPositions[v];
				BN = BaseGeom->WorldNormals.IsValidIndex(v) ? BaseGeom->WorldNormals[v] : BN;
				DispCm = FVector::Distance(BP, DP);
			}
			else
			{
				const int32 NearB = BaseCloud.QueryNearestIndex(DP, DispCm);
				if (NearB == INDEX_NONE) continue;
				BP = BaseCloud.Points[NearB];
				if (BaseCloud.Normals.IsValidIndex(NearB)) BN = BaseCloud.Normals[NearB];
			}

			const float DispMm = static_cast<float>(DispCm * 10.0);
			PerVertDispMm[v] = DispMm;
			AllDispMm.Add(DispMm);
			DispSumMm += static_cast<double>(DispMm);

			const bool bIsPinned = bCheckPinnedBorder && (FVector::DistSquared(BP, OptionalFocusCenterWorld) > PinnedRadSq);
			if (bIsPinned)
			{
				++Report.PinnedBorderVertexCount;
				Report.PinnedBorderMaxDriftMm = FMath::Max(Report.PinnedBorderMaxDriftMm, DispMm);
			}
			else if (DispMm > 0.1f)
			{
				++Report.DisplacedVertexCount;
				VolSumCm3 += DispCm * PerVertAreaCm2[v];
				if (DispMm > Report.PeakDisplacementMm)
				{
					Report.PeakDisplacementMm = DispMm;
					Report.WorstDisplacementWorldLocation = DP;
				}
				if (DefGeom->WorldNormals.IsValidIndex(v))
				{
					const FVector DN = DefGeom->WorldNormals[v].GetSafeNormal();
					const FVector BNN = BN.GetSafeNormal();
					if (!DN.IsNearlyZero() && !BNN.IsNearlyZero())
					{
						const float TiltDeg = static_cast<float>(FMath::RadiansToDegrees(FMath::Acos(FMath::Clamp(FVector::DotProduct(BNN, DN), -1.0, 1.0))));
						Report.RimNormalTiltGainDeg = FMath::Max(Report.RimNormalTiltGainDeg, TiltDeg);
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

		if (Report.bFallbackMaterialDetected) Report.FailureCode = TEXT("WORLD_GRID_FALLBACK_MATERIAL");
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
