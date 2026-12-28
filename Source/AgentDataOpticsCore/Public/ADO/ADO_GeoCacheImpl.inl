// Copyright 2026 Solarian Industries LLC. All Rights Reserved.
// Shared Ground-Truth UGeometryCache Surface RMSE implementation.
// Compiled either inline in ADO_DeformationDiff.cpp (when ADO_WITH_GEOMETRY_CACHE=1, e.g., vendored builds)
// or inside the optional LoadingPhase=None AgentDataOpticsGeoCache adapter module.

#pragma once

#include "ADO/ADO_DeformationDiff.h"
#include "ADO/ADO_OpticsShared.h"
#include "ADO/ADO_PngStrip.h"
#include "ADO/ADO_RhiGuards.h"

#include "Components/PrimitiveComponent.h"
#include "Components/SkeletalMeshComponent.h"
#include "Engine/SkeletalMesh.h"
#include "GeometryCache.h"
#include "GeometryCacheMeshData.h"
#include "GeometryCacheTrack.h"
#include "GeometryCacheTrackStreamable.h"
#include "Misc/Paths.h"
#include "Rendering/SkeletalMeshLODModel.h"
#include "Rendering/SkeletalMeshModel.h"
#include "SkeletalMeshAttributes.h"
#include "UObject/GCObjectScopeGuard.h"

namespace ADO_NS
{
	namespace GeoCacheImpl
	{
		inline float QuantileSorted(const TArray<float>& Sorted, float Q)
		{
			if (Sorted.Num() == 0) return 0.0f;
			const int32 Idx = FMath::Clamp(FMath::FloorToInt(Q * static_cast<float>(Sorted.Num() - 1)), 0, Sorted.Num() - 1);
			return Sorted[Idx];
		}

		inline FGeometryCacheRmseReport CompareMeshToGeometryCacheImpl(
			UPrimitiveComponent* TargetComponent,
			UObject* InGroundTruthCache,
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

			UGeometryCache* GroundTruthCache = Cast<UGeometryCache>(InGroundTruthCache);
			if (!TargetComponent || !GroundTruthCache)
			{
				Report.FailureCode = TEXT("GEOCACHE_INVALID_OR_EMPTY");
				Report.SummaryLog = TEXT("[AgentDataOptics — GeometryCacheRMSE] Failed: TargetComponent or GroundTruthCache (UGeometryCache) is null/invalid.");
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
			if (SampleIndex < 0 && !FMath::IsFinite(SampleTimeSec))
			{
				Report.FailureCode = TEXT("GEOCACHE_INVALID_OR_EMPTY");
				Report.SummaryLog = FString::Printf(
					TEXT("[AgentDataOptics — GeometryCacheRMSE] %s vs %s: Non-finite SampleTimeSec with SampleIndex=%d."),
					*Report.ComponentName, *Report.GeometryCacheName, SampleIndex);
				return Report;
			}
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
			USkinnedMeshComponent* PreBody = FindCompanionBodySkinnedComponent(TargetComponent);
			USkinnedMeshComponent* PreFace = PreBody ? FindCompanionFaceSkinnedComponent(PreBody) : nullptr;
			TArray<UPrimitiveComponent*> Comps;
			if (IsValid(PreBody) && PreBody != TargetComponent) Comps.AddUnique(PreBody);
			if (IsValid(PreFace) && PreFace != TargetComponent) Comps.AddUnique(PreFace);
			Comps.AddUnique(TargetComponent);
			SortComponentsBodyFaceFirst(Comps);
			Session.PrepareFrameForComponents(Comps);
			if (Session.HasHardwareRhi())
			{
				for (UPrimitiveComponent* PreC : Comps)
				{
					if (IsValid(PreC) && PreC != TargetComponent)
					{
						(void)Session.GetOrReadGeometry(PreC);
					}
				}
			}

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
			FMatrix TrackMatrix = FMatrix::Identity;
			{
				// Safely query UGeometryCacheTrack::MatrixSamples only when populated (UpdateMatrixData indexes MatrixSamples unchecked when empty!)
				FResourceSizeEx MatrixResSize(EResourceSizeMode::Exclusive);
				Track->UGeometryCacheTrack::GetResourceSizeEx(MatrixResSize);
				if (MatrixResSize.GetDedicatedSystemMemoryBytes() >= static_cast<SIZE_T>(sizeof(FMatrix)))
				{
					float MatrixQueryTime = FMath::IsFinite(SampleTimeSec) ? SampleTimeSec : 0.0f;
					if (SampleIndex >= 0)
					{
						bool bResolvedFromStreamable = false;
						if (const UGeometryCacheTrackStreamable* StreamableTrack = Cast<UGeometryCacheTrackStreamable>(Track))
						{
							const FGeometryCacheTrackStreamableSampleInfo& Info = StreamableTrack->GetSampleInfo(SampleIndex);
							if (FMath::IsFinite(Info.SampleTime))
							{
								MatrixQueryTime = Info.SampleTime;
								bResolvedFromStreamable = true;
							}
						}
						if (!bResolvedFromStreamable)
						{
							const int32 StartF = GroundTruthCache->GetStartFrame();
							const int32 EndF = GroundTruthCache->GetEndFrame();
							const float Dur = Track->GetDuration();
							if (EndF > StartF && Dur > 0.0f)
							{
								MatrixQueryTime = Dur * static_cast<float>(SampleIndex) / static_cast<float>(EndF - StartF);
							}
							else
							{
								MatrixQueryTime = 0.0f;
							}
						}
					}
					int32 MatrixSampleIdx = INDEX_NONE;
					Track->UpdateMatrixData(MatrixQueryTime, /*bLooping=*/false, MatrixSampleIdx, TrackMatrix);
				}
			}
			const FMatrix TrackToWorld = TrackMatrix * (bCachePositionsInComponentSpace ? CompXf.ToMatrixWithScale() : FMatrix::Identity);
			const FMatrix TrackToWorldNormal = TrackToWorld.Inverse().GetTransposed();

			const int32 NumTargetV = TargetGeom->WorldPositions.Num();
			const int32 NumCacheV = CacheData.Positions.Num();
			Report.TargetVertexCount = NumTargetV;
			Report.CacheVertexCount = NumCacheV;
			Report.bVertexCountMismatch = (NumTargetV != NumCacheV);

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
				CacheWorldPos[i] = TrackToWorld.TransformPosition(RawP);
				if (bHasCacheNormals)
				{
					const FVector RawN = FVector(CacheData.TangentsZ[i].ToFVector3f()).GetSafeNormal();
					CacheWorldNorm[i] = TrackToWorldNormal.TransformVector(RawN).GetSafeNormal();
				}
			}

			// Map through LOD 0 ImportedVertexNumbers ONLY when the target is at LOD 0 and supplies a verified
			// render-to-DCC import vertex map (SkeletalMesh LODModels[0].MeshToImportVertexMap) matching the
			// track's source geometry part offset & imported vertex count (mirroring UE 5.9 MLDeformerGeomCacheHelpers.cpp:146-248).
			// LOD > 0 builds MeshToImportVertexMap in its own reduced vertex ID space (SkeletalMeshReductionPlugin.cpp:1730-1760),
			// and multi-track Alembic caches store per-track 0-based ImportedVertexNumbers while MeshToImportVertexMap is global.
			// Store all split copies per DCC vertex ID so hard-edge / UV-split vertices match their best normal!
			TArray<TArray<int32, TInlineAllocator<4>>> TargetToCacheCandidates;
			bool bUseIndexedMapping = false;
#if WITH_EDITORONLY_DATA
			if (TargetGeom->ActiveLOD == 0 && CacheData.ImportedVertexNumbers.Num() == NumCacheV && NumCacheV > 0)
			{
				const USkeletalMesh* SkelMesh = nullptr;
				const TArray<int32>* SkelRenderToImport = nullptr;
				const FMeshDescription* FallbackLod0DescPtr = nullptr;
				TVertexAttributesConstRef<int32> FallbackImportPointIndex;
				bool bDirectMeshDescImportIds = false;
				if (const USkeletalMeshComponent* SkelComp = Cast<USkeletalMeshComponent>(TargetComponent))
				{
					SkelMesh = SkelComp->GetSkeletalMeshAsset();
					if (SkelMesh)
					{
						if (TargetGeom->bVerticesInRenderOrder)
						{
							if (const FSkeletalMeshModel* ImpModel = SkelMesh->GetImportedModel())
							{
								if (ImpModel->LODModels.IsValidIndex(0) &&
									ImpModel->LODModels[0].MeshToImportVertexMap.Num() == NumTargetV)
								{
									SkelRenderToImport = &ImpModel->LODModels[0].MeshToImportVertexMap;
								}
							}
						}
						else if (const FMeshDescription* FallbackLod0Desc = SkelMesh->GetMeshDescription(0);
							FallbackLod0Desc && !FallbackLod0Desc->IsEmpty() &&
							FallbackLod0Desc->Vertices().GetArraySize() == NumTargetV)
						{
							// FMeshDescription fallback stores vertices in FVertexID order; mirror UE 5.9
							// SkeletalMeshLODImporterData.cpp:2784,2839-2846 by honoring MeshAttribute::Vertex::ImportPointIndex when present.
							FallbackLod0DescPtr = FallbackLod0Desc;
							FallbackImportPointIndex = FallbackLod0Desc->VertexAttributes().GetAttributesRef<int32>(MeshAttribute::Vertex::ImportPointIndex);
							bDirectMeshDescImportIds = true;
						}
					}
				}

				if (SkelMesh != nullptr && (SkelRenderToImport != nullptr || bDirectMeshDescImportIds))
				{
					auto ResolveTargetGlobalImportId = [SkelRenderToImport, bDirectMeshDescImportIds, FallbackLod0DescPtr, FallbackImportPointIndex](int32 v) -> int32
					{
						if (!bDirectMeshDescImportIds)
						{
							return (*SkelRenderToImport)[v];
						}
						const FVertexID VID(v);
						if (FallbackImportPointIndex.IsValid() && FallbackLod0DescPtr && FallbackLod0DescPtr->Vertices().IsValid(VID))
						{
							const int32 RawIdx = FallbackImportPointIndex[VID];
							if (RawIdx != INDEX_NONE)
							{
								return RawIdx;
							}
						}
						return v;
					};
					uint64 MaxCacheImportId = 0;
					for (int32 ci = 0; ci < NumCacheV; ++ci)
					{
						MaxCacheImportId = FMath::Max<uint64>(MaxCacheImportId, static_cast<uint64>(CacheData.ImportedVertexNumbers[ci]));
					}
					const uint64 NumGeomMeshVerts = MaxCacheImportId + 1ULL;

					bool bPartMatched = false;
					int32 PartStartImportVertex = 0;
					int32 PartNumImportVerts = 0;
					bool bHasSourceGeoParts = false;

					if (const FMeshDescription* Lod0Desc = SkelMesh->GetMeshDescription(0); Lod0Desc && !Lod0Desc->IsEmpty())
					{
						FSkeletalMeshConstAttributes MeshAttrs(*Lod0Desc);
						if (MeshAttrs.HasSourceGeometryParts() && MeshAttrs.GetNumSourceGeometryParts() > 0)
						{
							bHasSourceGeoParts = true;
							const int32 NumParts = MeshAttrs.GetNumSourceGeometryParts();
							const auto PartNames = MeshAttrs.GetSourceGeometryPartNames();
							const auto PartOffsetsAndCounts = MeshAttrs.GetSourceGeometryPartVertexOffsetAndCounts();
							if (PartNames.IsValid() && PartOffsetsAndCounts.IsValid())
							{
								const FString TrackName = Track->GetName();
								const bool bIsSolo = (GroundTruthCache->Tracks.Num() == 1 && NumParts == 1);

								const FSourceGeometryPartID InvalidPartID(INDEX_NONE);
								FSourceGeometryPartID BestPartID = InvalidPartID;
								int32 BestMatchRank = 0; // 3 = exact name, 2 = substring/solo, 1 = unique count match
								int32 BestRankMatchCount = 0;
								int32 CountOnlyMatches = 0;
								FSourceGeometryPartID UniqueCountPartID = InvalidPartID;

								for (const FSourceGeometryPartID PartID : MeshAttrs.SourceGeometryParts().GetElementIDs())
								{
									TArrayView<const int32> PartInfo = PartOffsetsAndCounts.Get(PartID);
									if (PartInfo.Num() < 2 || PartInfo[0] < 0 || PartInfo[1] <= 0) continue;
									if (static_cast<uint64>(PartInfo[1]) != NumGeomMeshVerts) continue;

									++CountOnlyMatches;
									UniqueCountPartID = PartID;

									const FString PartName = PartNames[PartID].ToString();
									int32 Rank = 0;
									if (TrackName.Equals(PartName, ESearchCase::IgnoreCase))
									{
										Rank = 3;
									}
									else if (bIsSolo ||
										(!PartName.IsEmpty() && (TrackName.Contains(PartName, ESearchCase::IgnoreCase) || PartName.Contains(TrackName, ESearchCase::IgnoreCase))))
									{
										Rank = 2;
									}
									if (Rank > BestMatchRank)
									{
										BestMatchRank = Rank;
										BestPartID = PartID;
										BestRankMatchCount = 1;
									}
									else if (Rank > 0 && Rank == BestMatchRank)
									{
										++BestRankMatchCount;
									}
								}
								if (BestRankMatchCount > 1)
								{
									// Ambiguous part-name tie (e.g. Track "Shoe" matching both "Shoe_L" and "Shoe_R"):
									// fall back to FSpatialPointCloud rather than silently pairing Part 0.
									BestPartID = InvalidPartID;
								}
								else if (BestPartID == InvalidPartID && CountOnlyMatches == 1)
								{
									BestPartID = UniqueCountPartID;
								}
								if (BestPartID != InvalidPartID)
								{
									TArrayView<const int32> PartInfo = PartOffsetsAndCounts.Get(BestPartID);
									PartStartImportVertex = PartInfo[0];
									PartNumImportVerts = PartInfo[1];
									bPartMatched = true;
								}
							}
						}
					}

					if (!bHasSourceGeoParts && GroundTruthCache->Tracks.Num() == 1)
					{
						int32 MaxActiveImportId = -1;
						for (int32 v = 0; v < NumTargetV; ++v)
						{
							if (TargetGeom->ValidSectionVertexMask.IsValidIndex(v) && !TargetGeom->ValidSectionVertexMask[v]) continue;
							MaxActiveImportId = FMath::Max(MaxActiveImportId, ResolveTargetGlobalImportId(v));
						}
						if (MaxActiveImportId >= 0 && (static_cast<uint64>(MaxActiveImportId) + 1ULL) == NumGeomMeshVerts)
						{
							PartStartImportVertex = 0;
							PartNumImportVerts = MaxActiveImportId + 1;
							bPartMatched = true;
						}
					}

					if (bPartMatched && PartNumImportVerts > 0)
					{
						TMap<uint32, TArray<int32, TInlineAllocator<4>>> ImportNumToCacheIndices;
						ImportNumToCacheIndices.Reserve(NumCacheV);
						for (int32 ci = 0; ci < NumCacheV; ++ci)
						{
							ImportNumToCacheIndices.FindOrAdd(CacheData.ImportedVertexNumbers[ci]).Add(ci);
						}

						int32 ActiveVertsInPart = 0;
						int32 SkelMappedMatches = 0;
						for (int32 v = 0; v < NumTargetV; ++v)
						{
							if (TargetGeom->ValidSectionVertexMask.IsValidIndex(v) && !TargetGeom->ValidSectionVertexMask[v]) continue;
							const int32 GlobalImpId = ResolveTargetGlobalImportId(v);
							if (GlobalImpId < PartStartImportVertex || GlobalImpId >= PartStartImportVertex + PartNumImportVerts) continue;
							++ActiveVertsInPart;
							const uint32 LocalImpId = static_cast<uint32>(GlobalImpId - PartStartImportVertex);
							if (ImportNumToCacheIndices.Contains(LocalImpId))
							{
								++SkelMappedMatches;
							}
						}

						if (ActiveVertsInPart > 0 && SkelMappedMatches >= FMath::Max(1, (ActiveVertsInPart * 3) / 4))
						{
							TargetToCacheCandidates.SetNum(NumTargetV);
							for (int32 v = 0; v < NumTargetV; ++v)
							{
								if (TargetGeom->ValidSectionVertexMask.IsValidIndex(v) && !TargetGeom->ValidSectionVertexMask[v]) continue;
								const int32 GlobalImpId = ResolveTargetGlobalImportId(v);
								if (GlobalImpId < PartStartImportVertex || GlobalImpId >= PartStartImportVertex + PartNumImportVerts) continue;
								const uint32 LocalImpId = static_cast<uint32>(GlobalImpId - PartStartImportVertex);
								if (const auto* Found = ImportNumToCacheIndices.Find(LocalImpId))
								{
									TargetToCacheCandidates[v] = *Found;
								}
							}
							bUseIndexedMapping = true;
						}
					}
				}
			}
#endif // WITH_EDITORONLY_DATA
			// Never assume raw 1:1 render index correspondence when ImportedVertexNumbers is absent:
			// UE 5.9 defaults bStoreImportedVertexNumbers=false while FOptimizeGeometryCachePreprocessor
			// always reorders vertices in face-encounter order; fall back to FSpatialPointCloud instead.
			Report.bUsedExactVertexIndexMatch = bUseIndexedMapping;

			TArray<float> PerVertErrMm;
			PerVertErrMm.Init(0.0f, NumTargetV);
			TArray<float> ErrSamplesMm;
			ErrSamplesMm.Reserve(NumTargetV);
			double SqSumMm = 0.0;
			double SumMm = 0.0;
			double NormErrSumDeg = 0.0;
			int32 NormErrCount = 0;
			int32 NonFiniteVertexCount = 0;
			FBox Bounds(ForceInit);

			auto IsFiniteVec = [](const FVector& V) -> bool
			{
				return !V.ContainsNaN() && FMath::IsFinite(V.X) && FMath::IsFinite(V.Y) && FMath::IsFinite(V.Z);
			};

			if (bUseIndexedMapping)
			{
				for (int32 v = 0; v < NumTargetV; ++v)
				{
					if (TargetGeom->ValidSectionVertexMask.IsValidIndex(v) && !TargetGeom->ValidSectionVertexMask[v]) continue;
					const auto& Cands = TargetToCacheCandidates[v];
					if (Cands.Num() == 0) continue;
					const FVector& TP = TargetGeom->WorldPositions[v];
					if (!IsFiniteVec(TP))
					{
						++NonFiniteVertexCount;
						continue;
					}
					Bounds += TP;

					const FVector RawTN = (bHasCacheNormals && TargetGeom->WorldNormals.IsValidIndex(v))
						? TargetGeom->WorldNormals[v]
						: FVector::ZeroVector;
					const FVector TN = IsFiniteVec(RawTN) ? RawTN.GetSafeNormal() : FVector::ZeroVector;
					int32 BestCacheIdx = INDEX_NONE;
					double BestDistSq = DBL_MAX;
					double BestNormDot = -2.0;
					bool bAnyCandFinite = false;
					for (int32 CandIdx : Cands)
					{
						if (!CacheWorldPos.IsValidIndex(CandIdx)) continue;
						if (!IsFiniteVec(CacheWorldPos[CandIdx])) continue;
						bAnyCandFinite = true;
						const double D2 = FVector::DistSquared(TP, CacheWorldPos[CandIdx]);
						if (!FMath::IsFinite(D2)) continue;
						const bool bCandNormValid = bHasCacheNormals && CacheWorldNorm.IsValidIndex(CandIdx) && IsFiniteVec(CacheWorldNorm[CandIdx]);
						const double NDot = (!TN.IsNearlyZero() && bCandNormValid) ? FVector::DotProduct(TN, CacheWorldNorm[CandIdx]) : 0.0;
						if (BestCacheIdx == INDEX_NONE || D2 < BestDistSq - 1.0e-6 || (FMath::Abs(D2 - BestDistSq) <= 1.0e-6 && NDot > BestNormDot))
						{
							BestCacheIdx = CandIdx;
							BestDistSq = D2;
							BestNormDot = NDot;
						}
					}
					if (!bAnyCandFinite)
					{
						++NonFiniteVertexCount;
						continue;
					}
					if (BestCacheIdx == INDEX_NONE) continue;
					const float ErrMm = static_cast<float>(FMath::Sqrt(BestDistSq) * 10.0);
					if (!FMath::IsFinite(ErrMm))
					{
						++NonFiniteVertexCount;
						continue;
					}
					PerVertErrMm[v] = ErrMm;
					ErrSamplesMm.Add(ErrMm);
					SqSumMm += static_cast<double>(ErrMm) * static_cast<double>(ErrMm);
					SumMm += static_cast<double>(ErrMm);
					if (ErrMm > Report.MaxErrorMm)
					{
						Report.MaxErrorMm = ErrMm;
						Report.WorstErrorWorldLocation = TP;
					}
					if (bHasCacheNormals && !TN.IsNearlyZero() && CacheWorldNorm.IsValidIndex(BestCacheIdx))
					{
						const FVector& CN = CacheWorldNorm[BestCacheIdx];
						if (IsFiniteVec(CN) && !CN.IsNearlyZero())
						{
							const float Ang = static_cast<float>(FMath::RadiansToDegrees(FMath::Acos(FMath::Clamp(FVector::DotProduct(TN, CN), -1.0, 1.0))));
							if (FMath::IsFinite(Ang))
							{
								NormErrSumDeg += Ang;
								++NormErrCount;
								Report.MaxNormalErrorDeg = FMath::Max(Report.MaxNormalErrorDeg, Ang);
							}
						}
					}
				}
			}
			else
			{
				TArray<FVector> FiniteCachePos;
				TArray<FVector> FiniteCacheNorm;
				FiniteCachePos.Reserve(NumCacheV);
				if (bHasCacheNormals) FiniteCacheNorm.Reserve(NumCacheV);
				FBox CacheBox(ForceInit);
				for (int32 ci = 0; ci < NumCacheV; ++ci)
				{
					if (!IsFiniteVec(CacheWorldPos[ci]))
					{
						++NonFiniteVertexCount;
						continue;
					}
					FiniteCachePos.Add(CacheWorldPos[ci]);
					if (bHasCacheNormals) FiniteCacheNorm.Add(CacheWorldNorm[ci]);
					CacheBox += CacheWorldPos[ci];
				}
				const double CellCm = CacheBox.IsValid ? FMath::Clamp(CacheBox.GetSize().GetMax() / 40.0, 0.8, 5.0) : 2.0;
				FNormalGatedPointCloud Cloud;
				Cloud.Build(FiniteCachePos, FiniteCacheNorm, CellCm);

				bool bTargetNormalsNonUniform = false;
				if (bHasCacheNormals && TargetGeom->WorldNormals.Num() == NumTargetV && NumTargetV > 1)
				{
					bool bHaveFirstN = false;
					FVector FirstN = FVector::ZeroVector;
					for (int32 vi = 0; vi < NumTargetV; ++vi)
					{
						if (TargetGeom->ValidSectionVertexMask.IsValidIndex(vi) && !TargetGeom->ValidSectionVertexMask[vi]) continue;
						const FVector& RawN = TargetGeom->WorldNormals[vi];
						if (!IsFiniteVec(RawN)) continue;
						const FVector N = RawN.GetSafeNormal();
						if (N.IsNearlyZero()) continue;
						if (!bHaveFirstN) { FirstN = N; bHaveFirstN = true; }
						else if (FVector::DotProduct(FirstN, N) < 0.999) { bTargetNormalsNonUniform = true; break; }
					}
				}
				const ENearestNormalPolicy CacheQueryPolicy = (bHasCacheNormals && bTargetNormalsNonUniform)
					? ENearestNormalPolicy::SameHemispherePreferred
					: ENearestNormalPolicy::CollinearCoLocatedTieBreak;

				for (int32 v = 0; v < NumTargetV; ++v)
				{
					if (TargetGeom->ValidSectionVertexMask.IsValidIndex(v) && !TargetGeom->ValidSectionVertexMask[v]) continue;
					const FVector& TP = TargetGeom->WorldPositions[v];
					if (!IsFiniteVec(TP))
					{
						++NonFiniteVertexCount;
						continue;
					}
					Bounds += TP;
					const FVector QueryRawTN = (bHasCacheNormals && TargetGeom->WorldNormals.IsValidIndex(v))
						? TargetGeom->WorldNormals[v]
						: FVector::ZeroVector;
					const FVector QueryTN = IsFiniteVec(QueryRawTN) ? QueryRawTN.GetSafeNormal() : FVector::ZeroVector;
					double DistCm = 0.0;
					const int32 NearIdx = Cloud.QueryNearestIndex(
						TP,
						DistCm,
						4,
						!QueryTN.IsNearlyZero() ? &QueryTN : nullptr,
						CacheQueryPolicy,
						-0.25);
					if (NearIdx == INDEX_NONE) continue;
					const float ErrMm = static_cast<float>(DistCm * 10.0);
					if (!FMath::IsFinite(ErrMm))
					{
						++NonFiniteVertexCount;
						continue;
					}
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
						const FVector RawTN = TargetGeom->WorldNormals[v];
						const FVector& CN = Cloud.Normals[NearIdx];
						if (IsFiniteVec(RawTN) && IsFiniteVec(CN))
						{
							const FVector TN = RawTN.GetSafeNormal();
							if (!TN.IsNearlyZero() && !CN.IsNearlyZero())
							{
								const float Ang = static_cast<float>(FMath::RadiansToDegrees(FMath::Acos(FMath::Clamp(FVector::DotProduct(TN, CN), -1.0, 1.0))));
								if (FMath::IsFinite(Ang))
								{
									NormErrSumDeg += Ang;
									++NormErrCount;
									Report.MaxNormalErrorDeg = FMath::Max(Report.MaxNormalErrorDeg, Ang);
								}
							}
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
				Report.P95ErrorMm = QuantileSorted(ErrSamplesMm, 0.95f);
			}
			if (NormErrCount > 0)
			{
				Report.MeanNormalErrorDeg = static_cast<float>(NormErrSumDeg / static_cast<double>(NormErrCount));
			}

			if (NonFiniteVertexCount > 0 || !FMath::IsFinite(Report.RmseMm) || !FMath::IsFinite(Report.MaxErrorMm))
			{
				Report.FailureCode = TEXT("GEOCACHE_NON_FINITE_VERTICES");
			}
			else if (Report.ComparedVertexCount == 0) Report.FailureCode = TEXT("GEOCACHE_INVALID_OR_EMPTY");
			else if (MaxAllowedRmseMm > 0.0f && Report.RmseMm > MaxAllowedRmseMm) Report.FailureCode = TEXT("GEOCACHE_RMSE_EXCEEDED");
			else if (MaxAllowedErrorMm > 0.0f && Report.MaxErrorMm > MaxAllowedErrorMm) Report.FailureCode = TEXT("GEOCACHE_MAX_ERROR_EXCEEDED");
			else Report.FailureCode = TEXT("NONE");

			Report.bPassed = (NonFiniteVertexCount == 0 && Report.ComparedVertexCount > 0 && Report.FailureCode == TEXT("NONE"));

			{
				const float OffenderFloorMm = (MaxAllowedErrorMm > 0.0f) ? FMath::Min(MaxAllowedErrorMm * 0.5f, 1.0f) : 0.5f;
				for (int32 v = 0; v < PerVertErrMm.Num() && v < TargetGeom->WorldPositions.Num(); ++v)
				{
					const float EMm = PerVertErrMm[v];
					if (FMath::IsFinite(EMm) && EMm > OffenderFloorMm)
					{
						FOpticsVertexOffender Off;
						Off.VertexIndex = v;
						Off.IssueType = (MaxAllowedErrorMm > 0.0f && EMm > MaxAllowedErrorMm)
							? TEXT("GEOCACHE_MAX_ERROR_EXCEEDED")
							: TEXT("GEOCACHE_SURFACE_DEVIATION");
						Off.RegionName = TEXT("Surface");
						Off.LocationCm = TargetGeom->WorldPositions[v];
						Off.SeverityMm = EMm;
						Off.SecondaryMetricMm = Report.RmseMm;
						Off.Detail = FString::Printf(TEXT("Vertex %d deviates %.2f mm from ground-truth GeometryCache."), v, EMm);
						Report.TopOffenders.Add(MoveTemp(Off));
					}
				}
				FinalizeTopOpticsOffenders(Report.TopOffenders, 16);
				TArray<FString> GeoCodes;
				if (!Report.FailureCode.IsEmpty() && Report.FailureCode != TEXT("NONE")) GeoCodes.Add(Report.FailureCode);
				const FOpticsJsonMetric Metrics[] = {
					FOpticsJsonMetric::Str(TEXT("componentName"), Report.ComponentName),
					FOpticsJsonMetric::Str(TEXT("geometryCacheName"), Report.GeometryCacheName),
					FOpticsJsonMetric::Bool(TEXT("usedHardwareRhi"), Report.bUsedHardwareRhi),
					FOpticsJsonMetric::Bool(TEXT("usedExactVertexIndexMatch"), Report.bUsedExactVertexIndexMatch),
					FOpticsJsonMetric::Number(TEXT("comparedVertexCount"), Report.ComparedVertexCount),
					FOpticsJsonMetric::Number(TEXT("rmseMm"), Report.RmseMm),
					FOpticsJsonMetric::Number(TEXT("meanErrorMm"), Report.MeanErrorMm),
					FOpticsJsonMetric::Number(TEXT("p95ErrorMm"), Report.P95ErrorMm),
					FOpticsJsonMetric::Number(TEXT("maxErrorMm"), Report.MaxErrorMm),
					FOpticsJsonMetric::Number(TEXT("meanNormalErrorDeg"), Report.MeanNormalErrorDeg),
					FOpticsJsonMetric::Number(TEXT("maxNormalErrorDeg"), Report.MaxNormalErrorDeg)
				};
				Report.SummaryJson = BuildOpticsSummaryJson(
					TEXT("CompareMeshToGeometryCacheOptics"),
					Report.bPassed,
					Report.FailureCode.IsEmpty() ? TEXT("NONE") : Report.FailureCode,
					GeoCodes,
					Metrics,
					Report.TopOffenders,
					16);
			}

			if (!OptionalDiagnosticStripPngPath.IsEmpty() && Bounds.IsValid)
			{
				const FVector Center = Bounds.GetCenter();
				const float Span = FMath::Max(static_cast<float>(Bounds.GetSize().GetMax()), 20.0f);
				FIntrinsicCharacterFrame CamFrame;
				bool bHasCamFrame = false;
				if (const USkinnedMeshComponent* SkComp = Cast<USkinnedMeshComponent>(TargetComponent))
				{
					CamFrame = DeriveIntrinsicCharacterFrame(SkComp, /*bAllowRefPoseFallback=*/true);
					bHasCamFrame = true;
				}
				else if (TargetComponent->GetOwner())
				{
					CamFrame = DeriveActorLookdevFrame(TargetComponent->GetOwner());
					bHasCamFrame = true;
				}
				const FVector CamDir = (bHasCamFrame && !CamFrame.FwdAxis.IsNearlyZero())
					? CamFrame.FwdAxis
					: TargetComponent->GetComponentQuat().RotateVector(FVector::RightVector).GetSafeNormal();
				const FVector CamUp = (bHasCamFrame && !CamFrame.UpAxis.IsNearlyZero()) ? CamFrame.UpAxis : FVector::UpVector;
				const float CamDist = FMath::Max(Span * 2.4f, 90.0f);
				const FVector CamLoc = Center + CamDir * CamDist;
				const FRotator CamRot = FRotationMatrix::MakeFromXZ((Center - CamLoc).GetSafeNormal(), CamUp).Rotator();
				FAovFrame Aov;
				if (Session.HasHardwareRhi())
				{
					Session.CaptureAovFrame(Comps, CamLoc, CamRot, /*bOrtho=*/true, Span * 1.25f, /*bBase=*/true, /*bHdr=*/true, Aov);
					if (TargetGeom && TargetGeom->Indices.Num() >= 3 && DoesComponentUseAnyTranslucentMaterial(TargetComponent))
					{
						const float GeoTransBias = IsComponentPurelyTranslucentMaterial(TargetComponent) ? 0.0f : 0.25f;
						MergeSoftwareTranslucentIntoAovFrame(Aov, { TargetGeom }, CamLoc, CamRot, /*bOrthographic=*/true, Span * 1.25f, SafeRes, CamDist + Span * 2.0f, /*bPreserveExistingHdr=*/true, nullptr, GeoTransBias);
					}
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
	}
}
