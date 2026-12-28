// Copyright 2026 Solarian Industries LLC. All Rights Reserved.

#include "ADO/ADO_TopologyAudit.h"

#if ADO_WITH_TOPOLOGY_AUDIT

#include "ADO/ADO_OpticsShared.h"
#include "ADO/ADO_OptionalBackends.h"
#include "ADO/ADO_PngStrip.h"
#include "ADO/ADO_RhiGuards.h"

#include "Animation/Skeleton.h"
#include "AnimationRuntime.h"
#include "Misc/PackageName.h"
#include "SkeletalMeshReductionSettings.h"
#include "Components/DynamicMeshComponent.h"
#include "Components/PrimitiveComponent.h"
#include "Components/SkeletalMeshComponent.h"
#include "Components/SkinnedMeshComponent.h"
#include "Components/StaticMeshComponent.h"
#include "Dom/JsonObject.h"
#include "Engine/SkeletalMesh.h"
#include "Engine/SkinnedAsset.h"
#include "Engine/SkinnedAssetCommon.h"
#include "Engine/StaticMesh.h"
#include "GameFramework/Actor.h"
#include "HAL/FileManager.h"
#include "Materials/Material.h"
#include "Materials/MaterialInterface.h"
#include "MeshDescription.h"
#include "Misc/EngineVersion.h"
#include "Misc/Paths.h"
#include "ObjectTools.h"
#include "PreviewScene.h"
#include "Rendering/SkeletalMeshLODRenderData.h"
#include "Rendering/SkeletalMeshRenderData.h"
#include "Serialization/JsonSerializer.h"
#include "Serialization/JsonWriter.h"
#include "StaticMeshAttributes.h"
#include "StaticMeshResources.h"
#include "UObject/GCObjectScopeGuard.h"

#if ADO_WITH_GROOM
	#include "GroomAsset.h"
	#include "HairDescription.h"
#endif

#if ADO_WITH_GEOMETRY_COLLECTION
	#include "GeometryCollection/GeometryCollection.h"
	#include "GeometryCollection/GeometryCollectionComponent.h"
	#include "GeometryCollection/GeometryCollectionObject.h"
#endif

namespace ADO_NS
{
	namespace TopologyAuditInternal
	{
		static bool IsIsmPoolManagedComponent(const UPrimitiveComponent* Prim)
		{
			if (!Prim) return false;
			static const FName NameIsmPoolComp(TEXT("ISMPoolComponent"));
			static const FName NameGcIsmPoolComp(TEXT("GeometryCollectionISMPoolComponent"));
			static const FName NameGcIsmPoolRenderer(TEXT("GeometryCollectionISMPoolRenderer"));
			for (const UObject* CurOuter = Prim->GetOuter(); CurOuter != nullptr; CurOuter = CurOuter->GetOuter())
			{
				for (const UStruct* Cls = CurOuter->GetClass(); Cls != nullptr; Cls = Cls->GetSuperStruct())
				{
					const FName ClsName = Cls->GetFName();
					if (ClsName == NameIsmPoolComp || ClsName == NameGcIsmPoolComp || ClsName == NameGcIsmPoolRenderer)
					{
						return true;
					}
				}
			}
			return false;
		}

		static FIntVector Quantize3DCell(const FVector3f& P, float CellSizeCm)
		{
			if (P.ContainsNaN()) return FIntVector::ZeroValue;
			const float Inv = 1.0f / FMath::Max(CellSizeCm, 1.0e-4f);
			return FIntVector(
				FMath::FloorToInt32(P.X * Inv),
				FMath::FloorToInt32(P.Y * Inv),
				FMath::FloorToInt32(P.Z * Inv));
		}

		static void BuildPositionWeldedVertexEquivalence(
			const FMeshDescription& MD,
			float WeldToleranceCm,
			TArray<int32>& OutCanon,
			TMap<int32, TArray<int32>>& OutCanonGroups,
			const FVector3f& PositionScale = FVector3f::OneVector)
		{
			const int32 MaxVID = MD.Vertices().GetArraySize();
			OutCanon.Init(INDEX_NONE, MaxVID);
			OutCanonGroups.Reset();

			const TVertexAttributesConstRef<FVector3f> Pos = MD.GetVertexPositions();
			const float SafeTol = FMath::Max(WeldToleranceCm, 0.005f);
			const float TolSq = SafeTol * SafeTol;

			// Restrict position welding & unwelded-seam counting to vertices on topological open borders
			// (< 2 incident triangles/polygons; using triangles avoids internal quad diagonals counting as open borders)
			// and cap weld radius by 35% of the shortest incident edge length so fine open-border corners
			// (e.g., 0.3 mm grid/hem corners whose diagonal is 0.424 mm < 0.45 mm) are never falsely welded.
			TBitArray<> IsOpenBorderVert(false, MaxVID);
			TArray<float> MinIncidentEdgeLenSq;
			MinIncidentEdgeLenSq.Init(FLT_MAX, MaxVID);
			for (const FEdgeID EID : MD.Edges().GetElementIDs())
			{
				const TArrayView<const FVertexID> EdgeVerts = MD.GetEdgeVertices(EID);
				if (EdgeVerts.Num() >= 2)
				{
					const int32 V0Idx = EdgeVerts[0].GetValue();
					const int32 V1Idx = EdgeVerts[1].GetValue();
					const FVector3f P0 = Pos[EdgeVerts[0]] * PositionScale;
					const FVector3f P1 = Pos[EdgeVerts[1]] * PositionScale;
					if (!P0.ContainsNaN() && !P1.ContainsNaN())
					{
						const float EdgeLenSq = FVector3f::DistSquared(P0, P1);
						if (EdgeLenSq > 1.0e-10f)
						{
							if (MinIncidentEdgeLenSq.IsValidIndex(V0Idx))
							{
								MinIncidentEdgeLenSq[V0Idx] = FMath::Min(MinIncidentEdgeLenSq[V0Idx], EdgeLenSq);
							}
							if (MinIncidentEdgeLenSq.IsValidIndex(V1Idx))
							{
								MinIncidentEdgeLenSq[V1Idx] = FMath::Min(MinIncidentEdgeLenSq[V1Idx], EdgeLenSq);
							}
						}
					}
				}
				if (MD.GetNumEdgeConnectedTriangles(EID) < 2)
				{
					for (const FVertexID EV : EdgeVerts)
					{
						const int32 EVIdx = EV.GetValue();
						if (IsOpenBorderVert.IsValidIndex(EVIdx))
						{
							IsOpenBorderVert[EVIdx] = true;
						}
					}
				}
			}

			TMap<FIntVector, TArray<int32>> BorderGrid;
			TArray<FVector3f> CanonPos;
			for (const FVertexID VID : MD.Vertices().GetElementIDs())
			{
				const int32 VIdx = VID.GetValue();
				const FVector3f P = Pos[VID] * PositionScale;
				if (P.ContainsNaN())
				{
					continue;
				}

				int32 FoundCanon = INDEX_NONE;
				const bool bIsBorder = IsOpenBorderVert.IsValidIndex(VIdx) && IsOpenBorderVert[VIdx];
				if (bIsBorder)
				{
					const FIntVector BaseCell = Quantize3DCell(P, SafeTol);
					for (int32 dx = -1; dx <= 1 && FoundCanon == INDEX_NONE; ++dx)
					{
						for (int32 dy = -1; dy <= 1 && FoundCanon == INDEX_NONE; ++dy)
						{
							for (int32 dz = -1; dz <= 1 && FoundCanon == INDEX_NONE; ++dz)
							{
								if (const TArray<int32>* Bucket = BorderGrid.Find(BaseCell + FIntVector(dx, dy, dz)))
								{
									for (int32 CandCanon : *Bucket)
									{
										const float DistSq = FVector3f::DistSquared(P, CanonPos[CandCanon]);
										if (DistSq > TolSq)
										{
											continue;
										}
										// Never merge two FVertexIDs that already share a mesh edge in MD,
										// nor distinct corner vertices separated by > 35% of their incident edge length.
										bool bRejectMerge = false;
										if (const TArray<int32>* GroupVerts = OutCanonGroups.Find(CandCanon))
										{
											const float VMinEdgeSq = MinIncidentEdgeLenSq.IsValidIndex(VIdx) ? MinIncidentEdgeLenSq[VIdx] : FLT_MAX;
											for (const int32 ExistingVIdx : *GroupVerts)
											{
												if (MD.GetVertexPairEdge(VID, FVertexID(ExistingVIdx)) != INDEX_NONE)
												{
													bRejectMerge = true;
													break;
												}
												const float EMinEdgeSq = MinIncidentEdgeLenSq.IsValidIndex(ExistingVIdx) ? MinIncidentEdgeLenSq[ExistingVIdx] : FLT_MAX;
												const float PairMinEdgeSq = FMath::Min(VMinEdgeSq, EMinEdgeSq);
												if (PairMinEdgeSq < FLT_MAX * 0.5f && DistSq > (0.35f * 0.35f) * PairMinEdgeSq)
												{
													bRejectMerge = true;
													break;
												}
											}
										}
										if (!bRejectMerge)
										{
											FoundCanon = CandCanon;
											break;
										}
									}
								}
							}
						}
					}
				}

				if (FoundCanon == INDEX_NONE)
				{
					FoundCanon = CanonPos.Add(P);
					if (bIsBorder)
					{
						BorderGrid.FindOrAdd(Quantize3DCell(P, SafeTol)).Add(FoundCanon);
					}
				}
				OutCanon[VIdx] = FoundCanon;
				OutCanonGroups.FindOrAdd(FoundCanon).Add(VIdx);
			}
		}

		static bool IsFallbackOrNullMaterial(const UMaterialInterface* Mat)
		{
			if (!Mat) return true;
			const UMaterial* BaseMat = Mat->GetMaterial();
			if (!BaseMat) return true;
			const UMaterial* DefaultSurf = UMaterial::GetDefaultMaterial(MD_Surface);
			if (BaseMat == DefaultSurf) return true;
			const FString Name = BaseMat->GetName();
			return Name.Contains(TEXT("WorldGridMaterial")) || Name.Equals(TEXT("DefaultMaterial"), ESearchCase::IgnoreCase);
		}

		static void RenderAovToSrgbColorBuffer(
			const FAovFrame& Frame,
			const FVector& CamFwd,
			const FVector& CamRight,
			const FVector& CamUp,
			bool bPreferHdrLit,
			TArray<FColor>& OutPixels,
			float MaxValidDepthCm = 65000.0f)
		{
			const int32 W = Frame.Width;
			const int32 H = Frame.Height;
			const int32 Total = W * H;
			OutPixels.Init(FColor(28, 30, 36, 255), Total);
			if (Total <= 0 || Frame.DepthPixels.Num() != Total) return;

			const float DepthCeiling = Frame.bOrthographic
				? FMath::Max(MaxValidDepthCm, 65000.0f)
				: FMath::Max(MaxValidDepthCm, 5.0e5f);
			double MinD = 1.0e12;
			for (int32 i = 0; i < Total; ++i)
			{
				const float D = Frame.DepthPixels[i].R;
				if (FMath::IsFinite(D) && D > 0.5f && D < DepthCeiling)
				{
					MinD = FMath::Min(MinD, static_cast<double>(D));
				}
			}
			const double MaxFgD = (MinD < 1.0e11)
				? FMath::Max(MinD + 1.0e4, static_cast<double>(MaxValidDepthCm))
				: static_cast<double>(MaxValidDepthCm);

			bool bUseHdr = bPreferHdrLit && (Frame.HdrColorPixels.Num() == Total);
			if (bUseHdr)
			{
				int32 NonDarkFg = 0;
				for (int32 i = 0; i < Total; i += 4)
				{
					const float D = Frame.DepthPixels[i].R;
					if (FMath::IsFinite(D) && D > 0.5f && D < MaxFgD)
					{
						if (LinearLuminance(Frame.HdrColorPixels[i]) > 0.004f)
						{
							++NonDarkFg;
						}
					}
				}
				if (NonDarkFg < 8)
				{
					bUseHdr = false;
				}
			}

			for (int32 i = 0; i < Total; ++i)
			{
				const float D = Frame.DepthPixels[i].R;
				if (!FMath::IsFinite(D) || D <= 0.5f || D >= MaxFgD)
				{
					continue;
				}
				if (bUseHdr)
				{
					OutPixels[i] = TonemapAcesToSrgb(Frame.HdrColorPixels[i]);
				}
				else if (Frame.NormalPixels.Num() == Total)
				{
					const FLinearColor& NC = Frame.NormalPixels[i];
					const FVector WN = FVector(NC.R, NC.G, NC.B).GetSafeNormal();
					OutPixels[i] = ShadeClayNormal(WN.IsNearlyZero() ? -CamFwd : WN, CamFwd, CamRight, CamUp);
				}
				else
				{
					OutPixels[i] = FColor(168, 174, 184, 255);
				}
			}
		}
	}

	FMeshTopologyAuditReport AuditMeshOrGarmentTopology(
		UObject* TargetAsset,
		USkeletalMesh* OptionalReferenceBodyMesh,
		USkeletalMesh* OptionalCompanionHeadOrBodyMesh)
	{
		FMeshTopologyAuditReport Report;
		if (!TargetAsset)
		{
			Report.OverallGrade = TEXT("Invalid");
			Report.FailureCode = TEXT("TOPO_INVALID_TARGET");
			Report.Findings.Add(TEXT("TargetAsset is null."));
			Report.SummaryLog = TEXT("[AgentDataOptics — TopologyAudit] Failed: TargetAsset is null.");
			return Report;
		}

		USkeletalMesh* SkelMesh = Cast<USkeletalMesh>(TargetAsset);
		UStaticMesh* StaticMesh = Cast<UStaticMesh>(TargetAsset);
		USkinnedAsset* SkinnedOnlyAsset = (!SkelMesh && !StaticMesh) ? Cast<USkinnedAsset>(TargetAsset) : nullptr;
		const FMeshDescription* MD = nullptr;

		auto CheckSkinnedLodBoundsAndDuplicateSlots = [&Report](USkinnedAsset* InSkinned)
		{
			if (!InSkinned) return;
			TSet<FName> SeenSlotNames;
			for (const FSkeletalMaterial& SM : InSkinned->GetMaterials())
			{
				if (!SM.MaterialSlotName.IsNone())
				{
					if (SeenSlotNames.Contains(SM.MaterialSlotName))
					{
						Report.bHasChaosClothLodSlotOrBoundsDesync = true;
						Report.Findings.Add(FString::Printf(TEXT("Duplicate material slot name '%s' detected on USkinnedAsset materials."), *SM.MaterialSlotName.ToString()));
						break;
					}
					SeenSlotNames.Add(SM.MaterialSlotName);
				}
			}
			const FSkeletalMeshRenderData* RD = InSkinned->GetResourceForRendering();
			if (RD && RD->LODRenderData.Num() >= 2)
			{
				auto ComputeLodBox = [](const FSkeletalMeshLODRenderData& LRD) -> FBox
				{
					FBox B(ForceInit);
					const FPositionVertexBuffer& PVB = LRD.StaticVertexBuffers.PositionVertexBuffer;
					const bool bCpuOk = !FPlatformProperties::RequiresCookedData() || IsRunningCommandlet() || PVB.GetAllowCPUAccess();
					if (bCpuOk && PVB.GetNumVertices() > 0 && PVB.GetVertexData() != nullptr)
					{
						const uint32 Step = FMath::Max<uint32>(1u, PVB.GetNumVertices() / 4096u);
						for (uint32 v = 0; v < PVB.GetNumVertices(); v += Step)
						{
							const FVector P(PVB.VertexPosition(v));
							if (!P.ContainsNaN()) B += P;
						}
					}
					return B;
				};
				const FBox B0 = ComputeLodBox(RD->LODRenderData[0]);
				if (B0.IsValid && B0.GetSize().GetMax() > 5.0)
				{
					const double Span0 = B0.GetSize().GetMax();
					for (int32 l = 1; l < RD->LODRenderData.Num(); ++l)
					{
						const FBox BL = ComputeLodBox(RD->LODRenderData[l]);
						if (!BL.IsValid) continue;
						const double CenterDrift = FVector::Distance(B0.GetCenter(), BL.GetCenter());
						const double SizeRatio = BL.GetSize().GetMax() / FMath::Max(Span0, 1.0e-3);
						if (CenterDrift > FMath::Max(8.0, Span0 * 0.18) || SizeRatio < 0.72 || SizeRatio > 1.38)
						{
							Report.bHasChaosClothLodSlotOrBoundsDesync = true;
							Report.Findings.Add(FString::Printf(TEXT("Multi-LOD bounds divergence detected on LOD%d vs LOD0 (center drift %.1f cm, size ratio %.2fx)."), l, CenterDrift, SizeRatio));
							break;
						}
					}
				}
			}
		};

		if (SkelMesh)
		{
			if (SkelMesh->IsValidLODIndex(0) && SkelMesh->HasMeshDescription(0))
			{
				MD = SkelMesh->GetMeshDescription(0);
			}
			Report.LodCount = SkelMesh->GetLODNum();
			Report.bNaniteEnabled = SkelMesh->IsNaniteEnabled();
			if (const FSkeletalMeshLODInfo* LI0 = SkelMesh->GetLODInfo(0))
			{
				Report.Lod0PercentTriangles = LI0->ReductionSettings.NumOfTrianglesPercentage;
				const bool bPctReduced =
					(LI0->ReductionSettings.TerminationCriterion != SMTC_AbsNumOfTriangles &&
					 LI0->ReductionSettings.TerminationCriterion != SMTC_AbsNumOfVerts &&
					 LI0->ReductionSettings.TerminationCriterion != SMTC_AbsTriangleOrVert &&
					 (LI0->ReductionSettings.NumOfTrianglesPercentage < 0.999f || LI0->ReductionSettings.NumOfVertPercentage < 0.999f));
#if WITH_EDITOR
				if (SkelMesh->IsReductionActive(0) || bPctReduced)
#else
				if (bPctReduced)
#endif
				{
					Report.bHasAccidentalLod0Reduction = true;
				}
			}
			if (const USkeleton* SkelAsset = SkelMesh->GetSkeleton())
			{
				const FReferenceSkeleton& MeshRefSkel = SkelMesh->GetRefSkeleton();
				const FReferenceSkeleton& AssetRefSkel = SkelAsset->GetReferenceSkeleton();
				for (int32 b = 0; b < MeshRefSkel.GetRawBoneNum(); ++b)
				{
					if (AssetRefSkel.FindBoneIndex(MeshRefSkel.GetBoneName(b)) == INDEX_NONE)
					{
						++Report.MissingSkeletonBoneCount;
					}
				}
				if (Report.MissingSkeletonBoneCount > 0)
				{
					const UPackage* SkelPkg = SkelAsset->GetOutermost();
					const FString SkelPkgName = SkelPkg ? SkelPkg->GetName() : FString();
					bool bIsReadOnlyMount = SkelPkgName.StartsWith(TEXT("/Engine/")) || SkelPkgName.StartsWith(TEXT("/MetaHumanCharacter/"));
					if (!bIsReadOnlyMount && !SkelPkgName.IsEmpty())
					{
						FString SkelFile;
						if (FPackageName::TryConvertLongPackageNameToFilename(SkelPkgName, SkelFile, FPackageName::GetAssetPackageExtension()))
						{
							if (FPaths::IsUnderDirectory(FPaths::ConvertRelativePathToFull(SkelFile), FPaths::ConvertRelativePathToFull(FPaths::EngineDir())))
							{
								bIsReadOnlyMount = true;
							}
						}
					}
					Report.bHasReadOnlySkeletonBoneDesync = bIsReadOnlyMount || (Report.MissingSkeletonBoneCount > 0);
				}
			}
			CheckSkinnedLodBoundsAndDuplicateSlots(SkelMesh);
			for (int32 LodI = 1; LodI < SkelMesh->GetLODNum(); ++LodI)
			{
				if (const FSkeletalMeshLODInfo* LI = SkelMesh->GetLODInfo(LodI))
				{
					if (LI->ScreenSize.Default > 0.35f)
					{
						Report.bHasAggressiveHigherLodScreenSize = true;
						break;
					}
				}
			}
		}
		else if (StaticMesh)
		{
			MD = StaticMesh->GetMeshDescription(0);
			Report.LodCount = StaticMesh->GetNumLODs();
			Report.bNaniteEnabled = StaticMesh->IsNaniteEnabled();
			if (StaticMesh->GetNumSourceModels() > 0)
			{
				Report.Lod0PercentTriangles = StaticMesh->GetSourceModel(0).ReductionSettings.PercentTriangles;
				if (StaticMesh->IsReductionActive(0) && Report.Lod0PercentTriangles < 0.999f)
				{
					Report.bHasAccidentalLod0Reduction = true;
				}
			}
			const bool bAutoScreenSize = StaticMesh->IsLODScreenSizeAutoComputed();
			const FStaticMeshRenderData* RenderData = bAutoScreenSize ? StaticMesh->GetRenderData() : nullptr;
			const int32 NumLodsToCheck = (bAutoScreenSize && RenderData)
				? FMath::Min(StaticMesh->GetNumLODs(), MAX_STATIC_MESH_LODS)
				: StaticMesh->GetNumSourceModels();
			for (int32 LodI = 1; LodI < NumLodsToCheck; ++LodI)
			{
				const float LodScreenSize = (bAutoScreenSize && RenderData)
					? RenderData->ScreenSize[LodI].Default
					: StaticMesh->GetSourceModel(LodI).ScreenSize.Default;
				if (LodScreenSize > 0.35f)
				{
					Report.bHasAggressiveHigherLodScreenSize = true;
					break;
				}
			}
		}
		else if (SkinnedOnlyAsset)
		{
			// Direct Stage-0 audit for UChaosClothAsset / non-USkeletalMesh USkinnedAsset via FSkeletalMeshRenderData.
			Report.bSuccess = true;
			Report.AssetPath = TargetAsset->GetPathName();
			CheckSkinnedLodBoundsAndDuplicateSlots(SkinnedOnlyAsset);
			if (const FSkeletalMeshRenderData* RD = SkinnedOnlyAsset->GetResourceForRendering(); RD && RD->LODRenderData.Num() > 0)
			{
				Report.LodCount = RD->LODRenderData.Num();
				Report.TotalVertices = static_cast<int32>(RD->LODRenderData[0].StaticVertexBuffers.PositionVertexBuffer.GetNumVertices());
				Report.TotalTriangles = static_cast<int32>(RD->LODRenderData[0].GetTotalFaces());
			}
			Report.FailureCode = Report.bHasChaosClothLodSlotOrBoundsDesync ? TEXT("TOPO_CHAOS_CLOTH_LOD_PARITY_DESYNC") : TEXT("NONE");
			Report.OverallGrade = Report.bHasChaosClothLodSlotOrBoundsDesync ? TEXT("NeedsRepair") : TEXT("Clean");
			Report.bPassed = !Report.bHasChaosClothLodSlotOrBoundsDesync;
			Report.SummaryLog = FString::Printf(
				TEXT("[AgentDataOptics — TopologyAudit] %s (USkinnedAsset) | Grade=%s (%s) | LODs=%d Verts=%d Tris=%d"),
				*TargetAsset->GetName(), *Report.OverallGrade, *Report.FailureCode, Report.LodCount, Report.TotalVertices, Report.TotalTriangles);
			return Report;
		}

		if (!MD || MD->IsEmpty() || MD->Triangles().Num() == 0)
		{
			Report.OverallGrade = TEXT("Invalid");
			Report.FailureCode = TEXT("TOPO_MISSING_MESH_DESCRIPTION");
			Report.Findings.Add(TEXT("TargetAsset is neither a USkeletalMesh nor UStaticMesh with a populated LOD0 FMeshDescription containing triangles."));
			Report.SummaryLog = FString::Printf(TEXT("[AgentDataOptics — TopologyAudit] %s: Missing or empty LOD0 FMeshDescription."), *TargetAsset->GetName());
			return Report;
		}

		Report.bSuccess = true;
		Report.AssetPath = TargetAsset->GetPathName();
		Report.TotalVertices = MD->Vertices().Num();
		Report.TotalTriangles = MD->Triangles().Num();
		Report.bHasCompanionHeadMesh = (OptionalCompanionHeadOrBodyMesh != nullptr &&
			OptionalCompanionHeadOrBodyMesh != SkelMesh &&
			OptionalCompanionHeadOrBodyMesh != OptionalReferenceBodyMesh);

		const FVector3f BuildScale = (StaticMesh && StaticMesh->GetNumSourceModels() > 0)
			? FVector3f(StaticMesh->GetSourceModel(0).BuildSettings.BuildScale3D)
			: FVector3f::OneVector;
		const FVector3f InvSafeBuildScale(
			FMath::Abs(BuildScale.X) > 1.0e-5f ? (1.0f / BuildScale.X) : 1.0f,
			FMath::Abs(BuildScale.Y) > 1.0e-5f ? (1.0f / BuildScale.Y) : 1.0f,
			FMath::Abs(BuildScale.Z) > 1.0e-5f ? (1.0f / BuildScale.Z) : 1.0f);
		const FStaticMeshConstAttributes ConstAttrs(*MD);
		const TVertexAttributesConstRef<FVector3f> ReadPos = MD->GetVertexPositions();
		auto GetScaledPos = [&ReadPos, &BuildScale](FVertexID VID) -> FVector3f
		{
			return ReadPos[VID] * BuildScale;
		};
		const TVertexInstanceAttributesConstRef<FVector3f> InstNorm = ConstAttrs.GetVertexInstanceNormals();
		const TVertexInstanceAttributesConstRef<FVector2f> InstUV0 = ConstAttrs.GetVertexInstanceUVs();

		// 1. UV0 morph-remap / lightmap / texture readiness check (explicitly catching NaN/Inf UVs)
		int32 NonFiniteUV0Count = 0;
		if (MD->Triangles().Num() > 0 && (!InstUV0.IsValid() || InstUV0.GetNumChannels() < 1))
		{
			Report.bHasConstantOrCollapsedUV0 = true;
		}
		else if (InstUV0.IsValid() && InstUV0.GetNumChannels() >= 1 && MD->Triangles().Num() > 0)
		{
			int32 FiniteUVCount = 0;
			FVector2f MinUV(1.0e9f, 1.0e9f), MaxUV(-1.0e9f, -1.0e9f);
			for (const FVertexInstanceID VIID : MD->VertexInstances().GetElementIDs())
			{
				const FVector2f UV = InstUV0.Get(VIID, 0);
				if (UV.ContainsNaN())
				{
					++NonFiniteUV0Count;
					continue;
				}
				++FiniteUVCount;
				MinUV = MinUV.ComponentMin(UV);
				MaxUV = MaxUV.ComponentMax(UV);
			}
			if (NonFiniteUV0Count > 0 || FiniteUVCount == 0 || ((MaxUV.X - MinUV.X) < 1.0e-4f && (MaxUV.Y - MinUV.Y) < 1.0e-4f))
			{
				Report.bHasConstantOrCollapsedUV0 = true;
			}
			else
			{
				int32 ZeroAreaUV = 0, Sampled = 0;
				const int32 Step = FMath::Max(1, MD->Triangles().Num() / 512);
				int32 Counter = 0;
				for (const FTriangleID TID : MD->Triangles().GetElementIDs())
				{
					if ((Counter++ % Step) != 0) continue;
					const TArrayView<const FVertexInstanceID> TI = MD->GetTriangleVertexInstances(TID);
					if (TI.Num() < 3) continue;
					const FVector2f UV0 = InstUV0.Get(TI[0], 0);
					const FVector2f UV1 = InstUV0.Get(TI[1], 0);
					const FVector2f UV2 = InstUV0.Get(TI[2], 0);
					if (UV0.ContainsNaN() || UV1.ContainsNaN() || UV2.ContainsNaN())
					{
						++ZeroAreaUV;
						++Sampled;
						continue;
					}
					const FVector2f A = UV1 - UV0;
					const FVector2f B = UV2 - UV0;
					if (FMath::Abs(A.X * B.Y - A.Y * B.X) < 1.0e-9f) ++ZeroAreaUV;
					++Sampled;
				}
				if (Sampled > 0 && ZeroAreaUV * 5 >= Sampled)
				{
					Report.bHasConstantOrCollapsedUV0 = true;
				}
			}
		}

		// 2. Position-welded canonical equivalence & unwelded sewing-panel seam vertex count
		const int32 MaxVID = MD->Vertices().GetArraySize();
		TArray<int32> Canon;
		TMap<int32, TArray<int32>> CanonGroups;
		TopologyAuditInternal::BuildPositionWeldedVertexEquivalence(*MD, /*WeldToleranceCm=*/0.045f, Canon, CanonGroups, BuildScale);
		for (const auto& GKV : CanonGroups)
		{
			if (GKV.Value.Num() > 1)
			{
				Report.UnweldedPanelSeamVertCount += (GKV.Value.Num() - 1);
			}
		}

		// Compute smooth per-vertex normals & local bounds (falling back to area-weighted geometric face normals when VertexInstanceNormals are absent/zero)
		const float BuildScaleDet = BuildScale.X * BuildScale.Y * BuildScale.Z;
		TArray<FVector3f> VertNorms;
		VertNorms.Init(FVector3f::ZeroVector, MaxVID);
		FBox3f MeshBounds(ForceInit);
		int32 PopulatedVertNorms = 0;
		int32 NonFiniteVertCount = 0;
		for (const FVertexID VID : MD->Vertices().GetElementIDs())
		{
			const int32 VIdx = VID.GetValue();
			const FVector3f P = GetScaledPos(VID);
			if (P.ContainsNaN())
			{
				++NonFiniteVertCount;
				continue;
			}
			MeshBounds += P;
			if (InstNorm.IsValid())
			{
				FVector3f N = FVector3f::ZeroVector;
				for (const FVertexInstanceID VIID : MD->GetVertexVertexInstanceIDs(VID))
				{
					const FVector3f INorm = InstNorm[VIID] * InvSafeBuildScale;
					if (!INorm.ContainsNaN())
					{
						N += INorm;
					}
				}
				if (N.Normalize())
				{
					VertNorms[VIdx] = N;
					++PopulatedVertNorms;
				}
			}
		}
		if (PopulatedVertNorms == 0)
		{
			TArray<FVector3f> GeomNormSums;
			GeomNormSums.Init(FVector3f::ZeroVector, MaxVID);
			for (const FTriangleID TID : MD->Triangles().GetElementIDs())
			{
				const TArrayView<const FVertexInstanceID> TI = MD->GetTriangleVertexInstances(TID);
				if (TI.Num() < 3) continue;
				const int32 V0 = MD->GetVertexInstanceVertex(TI[0]).GetValue();
				const int32 V1 = MD->GetVertexInstanceVertex(TI[1]).GetValue();
				const int32 V2 = MD->GetVertexInstanceVertex(TI[2]).GetValue();
				const FVector3f P0 = GetScaledPos(FVertexID(V0));
				const FVector3f P1 = GetScaledPos(FVertexID(V1));
				const FVector3f P2 = GetScaledPos(FVertexID(V2));
				if (P0.ContainsNaN() || P1.ContainsNaN() || P2.ContainsNaN()) continue;
				FVector3f AreaN = FVector3f::CrossProduct(P2 - P0, P1 - P0);
				if (BuildScaleDet < 0.0f) AreaN = -AreaN;
				if (AreaN.ContainsNaN()) continue;
				if (GeomNormSums.IsValidIndex(V0)) GeomNormSums[V0] += AreaN;
				if (GeomNormSums.IsValidIndex(V1)) GeomNormSums[V1] += AreaN;
				if (GeomNormSums.IsValidIndex(V2)) GeomNormSums[V2] += AreaN;
			}
			for (int32 vi = 0; vi < MaxVID; ++vi)
			{
				if (GeomNormSums[vi].Normalize())
				{
					VertNorms[vi] = GeomNormSums[vi];
				}
			}
		}

		// Determine anatomical Up & Lateral axes from skeleton if available, else mesh bounds
		FVector SpineOrigin = MeshBounds.IsValid ? FVector(MeshBounds.GetCenter()) : FVector::ZeroVector;
		FVector UpAx = FVector::UpVector;
		FVector LatAx = FVector(1.0, 0.0, 0.0);
		USkeletalMesh* RefSkelMesh = OptionalReferenceBodyMesh ? OptionalReferenceBodyMesh : SkelMesh;
		if (RefSkelMesh && RefSkelMesh->GetRefSkeleton().GetRawBoneNum() > 0)
		{
			const FReferenceSkeleton& RefSkel = RefSkelMesh->GetRefSkeleton();
			FVector PelvisP = FVector::ZeroVector, SpineTopP = FVector::ZeroVector, ArmL = FVector::ZeroVector, ArmR = FVector::ZeroVector;
			bool bHasPelvis = false, bHasSpineTop = false, bHasArmL = false, bHasArmR = false;
			int32 SpineTopPriority = 0;
			for (int32 BI = 0; BI < RefSkel.GetRawBoneNum(); ++BI)
			{
				const FString BL = RefSkel.GetBoneName(BI).ToString().ToLower();
				if (BL.StartsWith(TEXT("pp_")) || BL.Contains(TEXT("twist")) ||
					BL.Contains(TEXT("facial")) || BL.Contains(TEXT("corr")) || BL.Contains(TEXT("drv")))
				{
					continue;
				}
				if (!bHasPelvis && (BL == TEXT("pelvis") || BL == TEXT("hips")))
				{
					PelvisP = FAnimationRuntime::GetComponentSpaceTransformRefPose(RefSkel, BI).GetLocation();
					bHasPelvis = true;
				}
				else if (!BL.EndsWith(TEXT("_l")) && !BL.EndsWith(TEXT("_r")) &&
					!BL.Contains(TEXT("left")) && !BL.Contains(TEXT("right")))
				{
					int32 CandPrio = 0;
					if (BL == TEXT("neck_01") || BL == TEXT("neck")) CandPrio = 4;
					else if (BL == TEXT("spine_05") || BL == TEXT("spine_04")) CandPrio = 3;
					else if (BL == TEXT("spine_03") || BL == TEXT("chest")) CandPrio = 2;
					else if (BL.Contains(TEXT("neck"))) CandPrio = 1;
					if (CandPrio > SpineTopPriority)
					{
						SpineTopP = FAnimationRuntime::GetComponentSpaceTransformRefPose(RefSkel, BI).GetLocation();
						bHasSpineTop = true;
						SpineTopPriority = CandPrio;
					}
				}
				if (BL.Contains(TEXT("upperarm")))
				{
					if ((BL.EndsWith(TEXT("_l")) || BL.Contains(TEXT("left"))) && !bHasArmL)
					{
						ArmL = FAnimationRuntime::GetComponentSpaceTransformRefPose(RefSkel, BI).GetLocation();
						bHasArmL = true;
					}
					else if ((BL.EndsWith(TEXT("_r")) || BL.Contains(TEXT("right"))) && !bHasArmR)
					{
						ArmR = FAnimationRuntime::GetComponentSpaceTransformRefPose(RefSkel, BI).GetLocation();
						bHasArmR = true;
					}
				}
			}
			if (bHasPelvis) SpineOrigin = PelvisP;
			if (bHasPelvis && bHasSpineTop && FVector::DistSquared(SpineTopP, PelvisP) > 25.0)
			{
				UpAx = (SpineTopP - PelvisP).GetSafeNormal();
			}
			if (bHasArmL && bHasArmR)
			{
				const FVector LatDiff = (ArmL - ArmR) - UpAx * FVector::DotProduct(ArmL - ArmR, UpAx);
				if (!LatDiff.IsNearlyZero()) LatAx = LatDiff.GetSafeNormal();
			}
		}

		// 2b. Single-sided inverted winding check (catches inside-out meshes whose front wall culls on D3D12 while rendering two-sided in naive tools)
		{
			auto IsMaterialSlotTwoSided = [&](const FName SlotName, int32 PolyGroupOrd) -> bool
			{
				UMaterialInterface* Mat = nullptr;
				if (SkelMesh)
				{
					const TArray<FSkeletalMaterial>& Mats = SkelMesh->GetMaterials();
					for (const FSkeletalMaterial& SM : Mats)
					{
						if (!SlotName.IsNone() && (SM.MaterialSlotName == SlotName || SM.ImportedMaterialSlotName == SlotName))
						{
							Mat = SM.MaterialInterface;
							break;
						}
					}
					if (!Mat && Mats.IsValidIndex(PolyGroupOrd))
					{
						Mat = Mats[PolyGroupOrd].MaterialInterface;
					}
				}
				else if (StaticMesh)
				{
					const TArray<FStaticMaterial>& Mats = StaticMesh->GetStaticMaterials();
					for (const FStaticMaterial& SM : Mats)
					{
						if (!SlotName.IsNone() && (SM.MaterialSlotName == SlotName || SM.ImportedMaterialSlotName == SlotName))
						{
							Mat = SM.MaterialInterface;
							break;
						}
					}
					if (!Mat && Mats.IsValidIndex(PolyGroupOrd))
					{
						Mat = Mats[PolyGroupOrd].MaterialInterface;
					}
				}
				return (Mat != nullptr && Mat->IsTwoSided());
			};

			const TPolygonGroupAttributesConstRef<FName> PgSlots = ConstAttrs.GetPolygonGroupMaterialSlotNames();
			TMap<FPolygonGroupID, bool> PgIsTwoSided;
			int32 PgOrd = 0;
			bool bHasAnySingleSidedGroup = false;
			for (const FPolygonGroupID PGID : MD->PolygonGroups().GetElementIDs())
			{
				const FName SName = PgSlots.IsValid() ? PgSlots[PGID] : NAME_None;
				const bool bTwo = IsMaterialSlotTwoSided(SName, PgOrd++);
				PgIsTwoSided.Add(PGID, bTwo);
				if (!bTwo) bHasAnySingleSidedGroup = true;
			}

			if (bHasAnySingleSidedGroup && MeshBounds.IsValid)
			{
				const FVector3f BoundsCenter = MeshBounds.GetCenter();
				const FVector3f BoundsSize = MeshBounds.GetSize();
				const float MaxExtentAxis = BoundsSize.GetMax();
				const float MinExtentAxis = BoundsSize.GetMin();
				bool bIsIntentionalInteriorShell = false;
				if (SkelMesh == nullptr)
				{
					const FString RawAssetName = TargetAsset->GetName();
					FString CurTok;
					auto IsInteriorToken = [](const FString& Tok) -> bool
					{
						return Tok.Equals(TEXT("sky"), ESearchCase::IgnoreCase) ||
							Tok.Equals(TEXT("skydome"), ESearchCase::IgnoreCase) ||
							Tok.Equals(TEXT("skysphere"), ESearchCase::IgnoreCase) ||
							Tok.Equals(TEXT("skybox"), ESearchCase::IgnoreCase) ||
							Tok.Equals(TEXT("room"), ESearchCase::IgnoreCase) ||
							Tok.Equals(TEXT("interior"), ESearchCase::IgnoreCase) ||
							Tok.Equals(TEXT("cave"), ESearchCase::IgnoreCase);
					};
					for (int32 ci = 0; ci <= RawAssetName.Len(); ++ci)
					{
						const TCHAR Ch = (ci < RawAssetName.Len()) ? RawAssetName[ci] : TEXT('\0');
						if (FChar::IsAlpha(Ch))
						{
							CurTok.AppendChar(Ch);
						}
						else if (!CurTok.IsEmpty())
						{
							if (IsInteriorToken(CurTok))
							{
								bIsIntentionalInteriorShell = true;
								break;
							}
							CurTok.Reset();
						}
					}
				}

				int32 SingleSidedTriTotal = 0;
				int32 InvertedVsAuthoredTris = 0;
				int32 InwardRadialTris = 0;
				double OutwardDivergenceFlux = 0.0;
				FVector3d NetAreaNormalSum = FVector3d::Zero();
				double TotalAreaCrossMag = 0.0;

				for (const FTriangleID TID : MD->Triangles().GetElementIDs())
				{
					const FPolygonGroupID PGID = MD->GetTrianglePolygonGroup(TID);
					if (PgIsTwoSided.FindRef(PGID)) continue;
					const TArrayView<const FVertexInstanceID> TI = MD->GetTriangleVertexInstances(TID);
					if (TI.Num() < 3) continue;
					const FVector3f P0 = GetScaledPos(MD->GetVertexInstanceVertex(TI[0]));
					const FVector3f P1 = GetScaledPos(MD->GetVertexInstanceVertex(TI[1]));
					const FVector3f P2 = GetScaledPos(MD->GetVertexInstanceVertex(TI[2]));
					if (P0.ContainsNaN() || P1.ContainsNaN() || P2.ContainsNaN()) continue;
					// UE 5.9 front-face geometric normal (MeshUtilities.cpp:283): (P2 - P0) x (P1 - P0)
					FVector3f AreaCross = FVector3f::CrossProduct(P2 - P0, P1 - P0);
					if (BuildScaleDet < 0.0f) AreaCross = -AreaCross;
					const float AreaLen = AreaCross.Size();
					if (!FMath::IsFinite(AreaLen) || AreaLen <= 1.0e-6f) continue;
					const FVector3f GeoUnitN = AreaCross / AreaLen;
					++SingleSidedTriTotal;
					NetAreaNormalSum += FVector3d(AreaCross);
					TotalAreaCrossMag += static_cast<double>(AreaLen);

					if (PopulatedVertNorms > 0 && InstNorm.IsValid())
					{
						const FVector3f AuthAvg = (
							InstNorm[TI[0]] * InvSafeBuildScale +
							InstNorm[TI[1]] * InvSafeBuildScale +
							InstNorm[TI[2]] * InvSafeBuildScale).GetSafeNormal();
						if (!AuthAvg.IsNearlyZero() && FVector3f::DotProduct(GeoUnitN, AuthAvg) < -0.25f)
						{
							++InvertedVsAuthoredTris;
						}
					}

					const FVector3f TriCent = (P0 + P1 + P2) * (1.0f / 3.0f);
					const FVector3f RelCent = TriCent - BoundsCenter;
					OutwardDivergenceFlux += 0.5 * static_cast<double>(FVector3f::DotProduct(RelCent, AreaCross));
					const FVector3f RadialDir = RelCent.GetSafeNormal();
					if (!RadialDir.IsNearlyZero() && FVector3f::DotProduct(GeoUnitN, RadialDir) < -0.15f)
					{
						++InwardRadialTris;
					}
				}

				if (SingleSidedTriTotal >= 4)
				{
					const bool bInvertedAgainstAuthored =
						(PopulatedVertNorms > 0) &&
						(InvertedVsAuthoredTris >= 4) &&
						(InvertedVsAuthoredTris * 2 > SingleSidedTriTotal);
					const bool bIsNonPlanar3DVolume = (MaxExtentAxis > 1.0f && MinExtentAxis > 0.06f * MaxExtentAxis);
					// Closed volumes and 360-deg tubular shells cancel out |sum(n dA)| / sum(dA) < 0.35, whereas open one-sided
					// concave sheets (cyclorama backdrops, curved alcoves, hoods, shields) have |sum(n dA)| / sum(dA) >= 0.60.
					const bool bClosedOrFullWrapFluxCancellation =
						(TotalAreaCrossMag > 1.0e-6) &&
						(NetAreaNormalSum.Size() < 0.35 * TotalAreaCrossMag);
					const bool bInsideOutClosedOrTubularShell =
						!bIsIntentionalInteriorShell &&
						bIsNonPlanar3DVolume &&
						bClosedOrFullWrapFluxCancellation &&
						(OutwardDivergenceFlux < -1.0) &&
						(InwardRadialTris * 100 >= SingleSidedTriTotal * 70);

					if (bInvertedAgainstAuthored || bInsideOutClosedOrTubularShell)
					{
						Report.bHasInvertedSingleSidedWinding = true;
						Report.InvertedWindingTriCount = bInvertedAgainstAuthored ? InvertedVsAuthoredTris : InwardRadialTris;
					}
				}
			}
		}

		// 3. Detect double-walled inner lining + estimate median wall thickness
		constexpr float AuditWallCell = 0.50f;
		TMap<FIntVector, TArray<int32>> WallGrid;
		for (const FVertexID VID : MD->Vertices().GetElementIDs())
		{
			const int32 VIdx = VID.GetValue();
			const FVector3f P = GetScaledPos(VID);
			if (!P.ContainsNaN() && !VertNorms[VIdx].IsNearlyZero())
			{
				WallGrid.FindOrAdd(TopologyAuditInternal::Quantize3DCell(P, AuditWallCell)).Add(VIdx);
			}
		}
		TMap<int32, int32> InnerToOuterVid;
		TArray<float> WallThicknessSamples;
		for (const FVertexID VID : MD->Vertices().GetElementIDs())
		{
			const int32 VIdx = VID.GetValue();
			const FVector3f NIn = VertNorms[VIdx];
			if (NIn.IsNearlyZero()) continue;
			const FVector3f PIn = GetScaledPos(VID);
			if (PIn.ContainsNaN()) continue;
			const FVector RelS = FVector(PIn) - SpineOrigin;
			const FVector3f RadialOut((RelS - UpAx * FVector::DotProduct(RelS, UpAx)).GetSafeNormal());
			const float InRadialDot = !RadialOut.IsNearlyZero() ? FVector3f::DotProduct(NIn, RadialOut) : -1.0f;
			if (!RadialOut.IsNearlyZero() && InRadialDot >= 0.16f) continue;

			const FVector3f OutDir = -NIn;
			const FIntVector WC = TopologyAuditInternal::Quantize3DCell(PIn, AuditWallCell);
			int32 BestOut = INDEX_NONE;
			float BestScore = 1.0e9f;
			float BestAlong = 0.0f;
			for (int32 dx = -1; dx <= 1; ++dx)
			{
				for (int32 dy = -1; dy <= 1; ++dy)
				{
					for (int32 dz = -1; dz <= 1; ++dz)
					{
						if (const TArray<int32>* Bucket = WallGrid.Find(WC + FIntVector(dx, dy, dz)))
						{
							for (const int32 Cand : *Bucket)
							{
								if (Cand == VIdx) continue;
								if (!RadialOut.IsNearlyZero())
								{
									const float CandDot = FVector3f::DotProduct(VertNorms[Cand], RadialOut);
									if (CandDot <= 0.20f || CandDot < InRadialDot + 0.22f) continue;
								}
								const FVector3f PCand = GetScaledPos(FVertexID(Cand));
								if (PCand.ContainsNaN()) continue;
								const FVector3f Delta = PCand - PIn;
								const bool bAntiPar = (InRadialDot <= -0.15f) && (FVector3f::DotProduct(VertNorms[Cand], OutDir) >= 0.55f);
								const FVector3f Axis = (bAntiPar || RadialOut.IsNearlyZero()) ? OutDir : RadialOut;
								const float Along = FVector3f::DotProduct(Delta, Axis);
								if (Along < 0.012f || Along > 0.45f) continue;
								const float TangSq = (Delta - Axis * Along).SizeSquared();
								if (TangSq > (0.24f * 0.24f)) continue;
								const float Score = TangSq + Along * Along * 0.25f;
								if (Score < BestScore)
								{
									BestScore = Score;
									BestOut = Cand;
									BestAlong = Along;
								}
							}
						}
					}
				}
			}
			if (BestOut != INDEX_NONE)
			{
				InnerToOuterVid.Add(VIdx, BestOut);
				WallThicknessSamples.Add(BestAlong);
			}
		}
		Report.DoubleWallInnerVertCount = InnerToOuterVid.Num();
		Report.bIsDoubleWalledMesh = (Report.DoubleWallInnerVertCount >= FMath::Max(16, Report.TotalVertices / 20));
		if (!Report.bIsDoubleWalledMesh)
		{
			// Never strip inner-lining candidate triangles or report fake wall thickness on single-walled meshes (prevents fake holes at tight pleats/creases!)
			InnerToOuterVid.Reset();
			Report.DoubleWallInnerVertCount = 0;
			WallThicknessSamples.Reset();
		}
		if (Report.bHasInvertedSingleSidedWinding)
		{
			// An inside-out single-walled shell is not a legitimate double-walled lining
			Report.bIsDoubleWalledMesh = false;
			InnerToOuterVid.Reset();
			Report.DoubleWallInnerVertCount = 0;
			WallThicknessSamples.Reset();
		}
		if (WallThicknessSamples.Num() > 0)
		{
			WallThicknessSamples.Sort();
			Report.EstimatedWallThicknessCm = WallThicknessSamples[WallThicknessSamples.Num() / 2];
		}

		// 4. Outer-shell welded graph, watertight double-wall fold-rim classification, edge lengths, sliver/degenerate triangles, bilateral asymmetry, dihedral creases & spikes
		auto MakeEKey = [](int32 A, int32 B) -> uint64
		{
			const uint32 Lo = static_cast<uint32>(FMath::Min(A, B));
			const uint32 Hi = static_cast<uint32>(FMath::Max(A, B));
			return (static_cast<uint64>(Hi) << 32) | static_cast<uint64>(Lo);
		};

		// Full raw welded edge incidence & face normals across ALL triangles (outer + inner lining) to distinguish
		// raw 1-manifold open boundaries from watertight double-wall 155..180 deg fold rims (e.g. Marvelous Designer hems/V-necks).
		// On thin double-walled garments (0.12..0.45 mm), standard 0.45 mm welding collapses outer and inner wall copies across
		// the thickness gap (even for inner vertices not matched by InnerToOuterVid). Build a normal-aware 27-neighbor weld:
		// truly coincident copies (<= 0.05 mm, e.g. knife-edge rims) always weld, while 0.05..0.45 mm pairs weld only when
		// their smooth vertex normals agree (Dot >= 0), keeping opposite-facing thin walls separated cleanly!
		TArray<int32> WallCanon;
		if (Report.bIsDoubleWalledMesh)
		{
			WallCanon.Init(INDEX_NONE, MaxVID);
			constexpr float WeldTolCm = 0.045f;
			constexpr float WeldTolSq = WeldTolCm * WeldTolCm;
			constexpr float CoincidentTolSq = 0.005f * 0.005f; // 0.05 mm coincident knife-edge rim threshold
			TMap<FIntVector, TArray<int32>> WallWeldGrid;
			TArray<FVector3f> WallCanonP;
			TArray<FVector3f> WallCanonN;
			for (const FVertexID VID : MD->Vertices().GetElementIDs())
			{
				const int32 VIdx = VID.GetValue();
				if (VIdx < 0 || VIdx >= MaxVID) continue;
				const FVector3f P = GetScaledPos(VID);
				if (P.ContainsNaN()) continue;
				const FVector3f N = VertNorms.IsValidIndex(VIdx) ? VertNorms[VIdx] : FVector3f::ZeroVector;
				const FIntVector C = TopologyAuditInternal::Quantize3DCell(P, WeldTolCm);
				int32 Found = INDEX_NONE;
				for (int32 dx = -1; dx <= 1 && Found == INDEX_NONE; ++dx)
				{
					for (int32 dy = -1; dy <= 1 && Found == INDEX_NONE; ++dy)
					{
						for (int32 dz = -1; dz <= 1 && Found == INDEX_NONE; ++dz)
						{
							if (const TArray<int32>* Bucket = WallWeldGrid.Find(C + FIntVector(dx, dy, dz)))
							{
								for (const int32 Cand : *Bucket)
								{
									const float D2 = FVector3f::DistSquared(P, WallCanonP[Cand]);
									if (D2 > WeldTolSq) continue;
									if (D2 <= CoincidentTolSq)
									{
										Found = Cand;
										break;
									}
									const FVector3f& CandN = WallCanonN[Cand];
									// Require non-zero normals agreeing within ~36 deg (Dot >= 0.80) so zero-cancelled
									// knife-edge rim normals and 45..90 deg bevel normals never bridge opposite thin walls.
									if (!N.IsNearlyZero() && !CandN.IsNearlyZero() && FVector3f::DotProduct(N, CandN) >= 0.80f)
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
					Found = WallCanonP.Add(P);
					WallCanonN.Add(N);
					WallWeldGrid.FindOrAdd(C).Add(Found);
				}
				WallCanon[VIdx] = Found;
			}
		}
		else
		{
			WallCanon = Canon;
		}

		TMap<uint64, int32> RawEdgeTopoIncidence;
		TMap<uint64, TArray<FVector3f, TInlineAllocator<2>>> RawEdgeTriNormals;
		TSet<uint64> RawInnerTouchingEdges;
		TSet<uint64> RawOuterOnlyTouchingEdges;
		for (const FTriangleID TID : MD->Triangles().GetElementIDs())
		{
			const TArrayView<const FVertexInstanceID> TI = MD->GetTriangleVertexInstances(TID);
			if (TI.Num() < 3) continue;
			const int32 V0 = MD->GetVertexInstanceVertex(TI[0]).GetValue();
			const int32 V1 = MD->GetVertexInstanceVertex(TI[1]).GetValue();
			const int32 V2 = MD->GetVertexInstanceVertex(TI[2]).GetValue();
			if (!WallCanon.IsValidIndex(V0) || !WallCanon.IsValidIndex(V1) || !WallCanon.IsValidIndex(V2)) continue;
			const int32 C0 = WallCanon[V0], C1 = WallCanon[V1], C2 = WallCanon[V2];
			if (C0 == INDEX_NONE || C1 == INDEX_NONE || C2 == INDEX_NONE) continue;
			const FVector3f P0 = GetScaledPos(FVertexID(V0));
			const FVector3f P1 = GetScaledPos(FVertexID(V1));
			const FVector3f P2 = GetScaledPos(FVertexID(V2));
			FVector3f RawTriN = FVector3f::ZeroVector;
			if (!P0.ContainsNaN() && !P1.ContainsNaN() && !P2.ContainsNaN())
			{
				FVector3f RawCross = FVector3f::CrossProduct(P2 - P0, P1 - P0);
				if (BuildScaleDet < 0.0f) RawCross = -RawCross;
				RawTriN = RawCross.GetSafeNormal();
			}
			const bool bTriTouchesInner = InnerToOuterVid.Contains(V0) || InnerToOuterVid.Contains(V1) || InnerToOuterVid.Contains(V2);
			const int32 Pairs[3][2] = { { C0, C1 }, { C1, C2 }, { C2, C0 } };
			for (int32 p = 0; p < 3; ++p)
			{
				const int32 A = Pairs[p][0], B = Pairs[p][1];
				if (A == B) continue;
				const uint64 EKey = MakeEKey(A, B);
				++RawEdgeTopoIncidence.FindOrAdd(EKey);
				if (bTriTouchesInner)
				{
					RawInnerTouchingEdges.Add(EKey);
				}
				else
				{
					RawOuterOnlyTouchingEdges.Add(EKey);
				}
				if (!RawTriN.IsNearlyZero() && !RawTriN.ContainsNaN())
				{
					RawEdgeTriNormals.FindOrAdd(EKey).Add(RawTriN);
				}
			}
		}
		for (const auto& RKV : RawEdgeTopoIncidence)
		{
			if (RKV.Value == 1)
			{
				++Report.RawOpenBoundaryEdgeCount;
			}
		}
		Report.OuterShellVertexRatio = (Report.TotalVertices > 0)
			? FMath::Clamp(1.0f - static_cast<float>(Report.DoubleWallInnerVertCount) / static_cast<float>(Report.TotalVertices), 0.0f, 1.0f)
			: 1.0f;

		TMap<int32, TArray<int32>> OuterAdj;
		TMap<int32, FVector3f> CanonPos;
		TMap<int32, FVector3f> CanonOutwardNormalSum;
		TMap<uint64, int32> EdgeTopoIncidence;
		TMap<uint64, TArray<FVector3f, TInlineAllocator<2>>> EdgeTriNormals;
		TArray<float> OuterEdgeLengths;
		OuterEdgeLengths.Reserve(Report.TotalTriangles * 3);
		TMap<FIntVector, int32> MicroTri2Cm3Grid;
		constexpr float TwoCm3CubeEdgeCm = 1.259921f; // 2^(1/3) cm -> exact 2.000 cm^3 voxel volume

		// Exact UE 5.9 ClothingAssetFactory.cpp:492-493 pre-flight check across ALL LOD0 triangles (both outer and inner walls):
		// ClothingAssetFactory aborts clothing asset creation whenever ((B - A) ^ (C - A)).SizeSquared() <= SMALL_NUMBER (1e-8).
		for (const FTriangleID TID : MD->Triangles().GetElementIDs())
		{
			const TArrayView<const FVertexInstanceID> TI = MD->GetTriangleVertexInstances(TID);
			if (TI.Num() < 3) continue;
			const FVector A(GetScaledPos(MD->GetVertexInstanceVertex(TI[0])));
			const FVector B(GetScaledPos(MD->GetVertexInstanceVertex(TI[1])));
			const FVector C(GetScaledPos(MD->GetVertexInstanceVertex(TI[2])));
			if (A.ContainsNaN() || B.ContainsNaN() || C.ContainsNaN())
			{
				++Report.ClothFactoryRejectTriCount;
				continue;
			}
			const FVector TriNormal = FVector::CrossProduct(B - A, C - A);
			if (TriNormal.SizeSquared() <= SMALL_NUMBER)
			{
				++Report.ClothFactoryRejectTriCount;
			}
		}

		for (const FTriangleID TID : MD->Triangles().GetElementIDs())
		{
			const TArrayView<const FVertexInstanceID> TI = MD->GetTriangleVertexInstances(TID);
			if (TI.Num() < 3) continue;
			const int32 V0 = MD->GetVertexInstanceVertex(TI[0]).GetValue();
			const int32 V1 = MD->GetVertexInstanceVertex(TI[1]).GetValue();
			const int32 V2 = MD->GetVertexInstanceVertex(TI[2]).GetValue();
			if (InnerToOuterVid.Contains(V0) || InnerToOuterVid.Contains(V1) || InnerToOuterVid.Contains(V2)) continue;
			if (!WallCanon.IsValidIndex(V0) || !WallCanon.IsValidIndex(V1) || !WallCanon.IsValidIndex(V2)) continue;

			const FVector3f P0 = GetScaledPos(FVertexID(V0));
			const FVector3f P1 = GetScaledPos(FVertexID(V1));
			const FVector3f P2 = GetScaledPos(FVertexID(V2));
			const int32 C0 = WallCanon[V0], C1 = WallCanon[V1], C2 = WallCanon[V2];
			if (P0.ContainsNaN() || P1.ContainsNaN() || P2.ContainsNaN() || C0 == INDEX_NONE || C1 == INDEX_NONE || C2 == INDEX_NONE)
			{
				++Report.DegenerateOrSliverTriCount;
				continue;
			}
			CanonPos.FindOrAdd(C0) = P0;
			CanonPos.FindOrAdd(C1) = P1;
			CanonPos.FindOrAdd(C2) = P2;

			const float E01 = FVector3f::Dist(P0, P1);
			const float E12 = FVector3f::Dist(P1, P2);
			const float E20 = FVector3f::Dist(P2, P0);
			const float MaxE = FMath::Max3(E01, E12, E20);
			// True UE outward geometric normal (respects winding so 180-deg inverted-winding folds remain exposed!)
			FVector3f Cross = FVector3f::CrossProduct(P2 - P0, P1 - P0);
			if (BuildScaleDet < 0.0f) Cross = -Cross;
			const float TwiceArea = Cross.Size();
			const float Altitude = (MaxE > 1.0e-5f) ? (TwiceArea / MaxE) : 0.0f;
			if (!FMath::IsFinite(TwiceArea) || TwiceArea < 1.0e-4f || MaxE > 25.0f * Altitude)
			{
				++Report.DegenerateOrSliverTriCount;
			}
			// Post-subdivision / seam-transition needle slivers (> 8:1 aspect ratio touching a split panel/UV seam vertex).
			const bool bTouchesUnweldedSeam =
				(CanonGroups.Contains(Canon[V0]) && CanonGroups[Canon[V0]].Num() > 1) ||
				(CanonGroups.Contains(Canon[V1]) && CanonGroups[Canon[V1]].Num() > 1) ||
				(CanonGroups.Contains(Canon[V2]) && CanonGroups[Canon[V2]].Num() > 1);
			if (bTouchesUnweldedSeam && Altitude > 0.0f && MaxE > 8.0f * Altitude)
			{
				++Report.SeamTransitionSliverTriCount;
			}
			// Track sub-1.5 mm micro-triangle hotspot density per 2 cm^3 voxel cell.
			if (FMath::IsFinite(MaxE) && MaxE <= 0.15f)
			{
				const FVector3f Cent = (P0 + P1 + P2) * (1.0f / 3.0f);
				const int32 CellCnt = ++MicroTri2Cm3Grid.FindOrAdd(TopologyAuditInternal::Quantize3DCell(Cent, TwoCm3CubeEdgeCm));
				Report.MaxMicroTrisPer2Cm3Cell = FMath::Max(Report.MaxMicroTrisPer2Cm3Cell, CellCnt);
			}
			if (FMath::IsFinite(E01) && E01 > 1.0e-4f) OuterEdgeLengths.Add(E01);
			if (FMath::IsFinite(E12) && E12 > 1.0e-4f) OuterEdgeLengths.Add(E12);
			if (FMath::IsFinite(E20) && E20 > 1.0e-4f) OuterEdgeLengths.Add(E20);

			const FVector3f TriN = Cross.GetSafeNormal();
			if (!TriN.IsNearlyZero() && !TriN.ContainsNaN())
			{
				CanonOutwardNormalSum.FindOrAdd(C0) += TriN;
				CanonOutwardNormalSum.FindOrAdd(C1) += TriN;
				CanonOutwardNormalSum.FindOrAdd(C2) += TriN;
			}

			const int32 Pairs[3][2] = { { C0, C1 }, { C1, C2 }, { C2, C0 } };
			for (int32 p = 0; p < 3; ++p)
			{
				const int32 A = Pairs[p][0], B = Pairs[p][1];
				if (A == B) continue;
				OuterAdj.FindOrAdd(A).AddUnique(B);
				OuterAdj.FindOrAdd(B).AddUnique(A);
				const uint64 EKey = MakeEKey(A, B);
				// Always increment topological incidence even for degenerate tris so adjacent interior edges aren't fabricated as open borders
				++EdgeTopoIncidence.FindOrAdd(EKey);
				if (!TriN.IsNearlyZero() && !TriN.ContainsNaN())
				{
					EdgeTriNormals.FindOrAdd(EKey).Add(TriN);
				}
			}
		}
		if (NonFiniteVertCount > 0 && Report.DegenerateOrSliverTriCount == 0)
		{
			Report.DegenerateOrSliverTriCount = NonFiniteVertCount;
		}

		if (OuterEdgeLengths.Num() > 0)
		{
			OuterEdgeLengths.Sort();
			Report.OuterMedianEdgeLengthCm = OuterEdgeLengths[OuterEdgeLengths.Num() / 2];
			const int32 P95Idx = FMath::Clamp(
				static_cast<int32>((static_cast<int64>(OuterEdgeLengths.Num()) * 95) / 100),
				0,
				OuterEdgeLengths.Num() - 1);
			Report.OuterP95EdgeLengthCm = OuterEdgeLengths[P95Idx];
			Report.OuterMaxEdgeLengthCm = OuterEdgeLengths.Last();
		}

		TSet<int32> OpenBorderCanon;
		TSet<uint64> FoldRimEdges;
		for (const auto& EKV : EdgeTopoIncidence)
		{
			if (EKV.Value < 2)
			{
				OpenBorderCanon.Add(static_cast<int32>(EKV.Key & 0xFFFFFFFFull));
				OpenBorderCanon.Add(static_cast<int32>(EKV.Key >> 32));
				// Outer-shell open border that is watertight (>= 2 tris) in the full double-walled mesh AND bridged by an
				// inner-touching bevel/rim triangle -> folded/beveled rim!
				if (Report.bIsDoubleWalledMesh &&
					RawEdgeTopoIncidence.FindRef(EKV.Key) >= 2 &&
					RawInnerTouchingEdges.Contains(EKV.Key))
				{
					FoldRimEdges.Add(EKV.Key);
				}
			}
		}
		if (Report.bIsDoubleWalledMesh)
		{
			// Also capture knife-edge >= 155 deg back-fold edges bridging an outer-only triangle directly to an inner-touching triangle
			// (ignoring inner-lining-only pleats or darts!).
			for (const auto& RNKV : RawEdgeTriNormals)
			{
				if (FoldRimEdges.Contains(RNKV.Key) ||
					!RawOuterOnlyTouchingEdges.Contains(RNKV.Key) ||
					!RawInnerTouchingEdges.Contains(RNKV.Key) ||
					RawEdgeTopoIncidence.FindRef(RNKV.Key) != 2)
				{
					continue;
				}
				const auto& Normals = RNKV.Value;
				if (Normals.Num() < 2) continue;
				const int32 MaxPairN = FMath::Min(Normals.Num(), 16);
				bool bIsBackFold = false;
				for (int32 ni = 0; ni < MaxPairN && !bIsBackFold; ++ni)
				{
					for (int32 nj = ni + 1; nj < MaxPairN; ++nj)
					{
						if (FVector3f::DotProduct(Normals[ni], Normals[nj]) <= -0.9063f) // >= 155 deg fold-back
						{
							bIsBackFold = true;
							break;
						}
					}
				}
				if (bIsBackFold)
				{
					FoldRimEdges.Add(RNKV.Key);
				}
			}
			Report.WatertightFoldRimEdgeCount = FoldRimEdges.Num();
			Report.bHasWatertightFoldedRims = (Report.WatertightFoldRimEdgeCount >= 4);
			if (FoldRimEdges.Num() >= 3)
			{
				TMap<int32, TArray<int32>> FoldAdj;
				for (const uint64 FK : FoldRimEdges)
				{
					const int32 FA = static_cast<int32>(FK & 0xFFFFFFFFull);
					const int32 FB = static_cast<int32>(FK >> 32);
					FoldAdj.FindOrAdd(FA).AddUnique(FB);
					FoldAdj.FindOrAdd(FB).AddUnique(FA);
				}
				TSet<int32> VisitedFold;
				TArray<int32> Queue;
				for (const auto& FAdjKV : FoldAdj)
				{
					if (VisitedFold.Contains(FAdjKV.Key)) continue;
					Queue.Reset();
					Queue.Add(FAdjKV.Key);
					VisitedFold.Add(FAdjKV.Key);
					int32 CompEdgeHalfCount = 0;
					for (int32 qi = 0; qi < Queue.Num(); ++qi)
					{
						const int32 Cur = Queue[qi];
						if (const TArray<int32>* Nbrs = FoldAdj.Find(Cur))
						{
							CompEdgeHalfCount += Nbrs->Num();
							for (const int32 N : *Nbrs)
							{
								if (!VisitedFold.Contains(N))
								{
									VisitedFold.Add(N);
									Queue.Add(N);
								}
							}
						}
					}
					// Connected component contains a true closed loop iff CompEdges >= Queue.Num() (an open chain/tree always has E == V - 1).
					const int32 CompEdges = CompEdgeHalfCount / 2;
					if (CompEdges >= 3 && CompEdges >= Queue.Num())
					{
						++Report.WatertightFoldRimLoopCount;
					}
				}
			}
		}

		int32 LeftOuterCount = 0, RightOuterCount = 0;
		int32 InteriorCount = 0, NonRegularValenceCount = 0;
		for (const auto& CKV : CanonPos)
		{
			if (CKV.Value.ContainsNaN()) continue;
			const double Lat = FVector::DotProduct(FVector(CKV.Value) - SpineOrigin, LatAx);
			if (Lat > 0.5) ++LeftOuterCount;
			else if (Lat < -0.5) ++RightOuterCount;

			if (!OpenBorderCanon.Contains(CKV.Key))
			{
				if (const TArray<int32>* Nbrs = OuterAdj.Find(CKV.Key))
				{
					++InteriorCount;
					// Structured triangulated quad grids exhibit valence 6 (uniform diagonal) or {4, 8}
					// (alternating/checkerboard diagonal); unstructured Delaunay meshes are dominated by 5 & 7.
					if (Nbrs->Num() != 6 && Nbrs->Num() != 4 && Nbrs->Num() != 8)
					{
						++NonRegularValenceCount;
					}
				}
			}
		}
		const float AvgSideCount = 0.5f * static_cast<float>(LeftOuterCount + RightOuterCount);
		Report.BilateralAsymmetryRatio = (AvgSideCount >= 10.0f)
			? (FMath::Abs(static_cast<float>(LeftOuterCount - RightOuterCount)) / AvgSideCount)
			: 0.0f;
		const float NonRegularRatio = (InteriorCount >= 16) ? (static_cast<float>(NonRegularValenceCount) / static_cast<float>(InteriorCount)) : 0.0f;
		Report.bIsUnstructuredDelaunay = (Report.BilateralAsymmetryRatio > 0.06f || NonRegularRatio > 0.35f);

		TMap<int32, float> VertMaxDihedralDeg;
		for (const auto& EKV : EdgeTriNormals)
		{
			const auto& Normals = EKV.Value;
			if (Normals.Num() < 2) continue;
			const int32 EA = static_cast<int32>(EKV.Key & 0xFFFFFFFFull);
			const int32 EB = static_cast<int32>(EKV.Key >> 32);
			// Evaluate worst pairwise dihedral across all incident normals (catches 2-face creases,
			// non-manifold >= 3-face edges, and 180-deg back-to-back duplicate inverted-winding folds).
			float WorstDeg = 0.0f;
			const int32 MaxPairN = FMath::Min(Normals.Num(), 16);
			for (int32 ni = 0; ni < MaxPairN; ++ni)
			{
				for (int32 nj = ni + 1; nj < MaxPairN; ++nj)
				{
					const float DotN = FMath::Clamp(FVector3f::DotProduct(Normals[ni], Normals[nj]), -1.0f, 1.0f);
					const float PairDeg = FMath::RadiansToDegrees(FMath::Acos(DotN));
					WorstDeg = FMath::Max(WorstDeg, PairDeg);
				}
			}
			Report.MaxOuterDihedralDeg = FMath::Max(Report.MaxOuterDihedralDeg, WorstDeg);
			VertMaxDihedralDeg.FindOrAdd(EA) = FMath::Max(VertMaxDihedralDeg.FindRef(EA), WorstDeg);
			VertMaxDihedralDeg.FindOrAdd(EB) = FMath::Max(VertMaxDihedralDeg.FindRef(EB), WorstDeg);
			if (WorstDeg > 48.0f)
			{
				++Report.SharpOuterCreaseEdgeCount;
			}
		}
		Report.bHasBoxyAuthoredCreases = (Report.SharpOuterCreaseEdgeCount >= 4 && Report.MaxOuterDihedralDeg > 52.0f);

		const float SpikeDistFloor = FMath::Max(0.45f, Report.OuterMedianEdgeLengthCm * 2.5f);
		const float SpikeEdgeFloor = FMath::Max(0.45f, Report.OuterMedianEdgeLengthCm * 2.2f);
		for (const auto& CKV : CanonPos)
		{
			const int32 CK = CKV.Key;
			if (OpenBorderCanon.Contains(CK)) continue;
			if (const TArray<int32>* Nbrs = OuterAdj.Find(CK))
			{
				if (Nbrs->Num() < 3) continue;
				FVector3f AvgP = FVector3f::ZeroVector;
				float MaxIncidentEdge = 0.0f;
				float SumIncidentEdge = 0.0f;
				for (const int32 NC : *Nbrs)
				{
					const FVector3f NP = CanonPos.FindRef(NC);
					AvgP += NP;
					const float EdgeLen = FVector3f::Dist(CKV.Value, NP);
					MaxIncidentEdge = FMath::Max(MaxIncidentEdge, EdgeLen);
					SumIncidentEdge += EdgeLen;
				}
				AvgP /= static_cast<float>(Nbrs->Num());
				const float DistToAvg = FVector3f::Dist(CKV.Value, AvgP);
				const float MeanIncidentEdge = SumIncidentEdge / static_cast<float>(Nbrs->Num());
				const float PeakRatio = DistToAvg / FMath::Max(MeanIncidentEdge, 1.0e-4f);
				const float VertDihed = VertMaxDihedralDeg.FindRef(CK);

				// Classic sharp-dihedral spike OR true 3D outward-protruding radial needle/cone spike
				// (on a valence-6+ cone, lateral dihedrals are mathematically bounded < 60 deg even for an arbitrarily tall needle;
				// requiring VertDihed >= 20 deg, MinNeighborConeDot > 0.45, AND outward protrusion along the surrounding
				// 1-ring surface normal prevents false flags on flat coplanar graded-density quads and concave pits/dimples!).
				const bool bSharpDihedralSpike = (VertDihed >= 70.0f) && (DistToAvg > SpikeDistFloor);
				bool bRadialConeSpike = false;
				if (!bSharpDihedralSpike && VertDihed >= 20.0f && DistToAvg > SpikeDistFloor && MaxIncidentEdge > SpikeEdgeFloor && PeakRatio > 0.65f)
				{
					const FVector3f ConeAxis = (CKV.Value - AvgP) / DistToAvg;
					float MinNeighborConeDot = 1.0f;
					FVector3f AvgNbrNormal = FVector3f::ZeroVector;
					for (const int32 NC : *Nbrs)
					{
						const FVector3f EdgeFromNbr = (CKV.Value - CanonPos.FindRef(NC)).GetSafeNormal();
						MinNeighborConeDot = FMath::Min(MinNeighborConeDot, FVector3f::DotProduct(EdgeFromNbr, ConeAxis));
						AvgNbrNormal += CanonOutwardNormalSum.FindRef(NC);
					}
					const bool bProtrudesOutward = AvgNbrNormal.IsNearlyZero() ||
						(FVector3f::DotProduct(ConeAxis, AvgNbrNormal.GetSafeNormal()) > 0.20f);
					bRadialConeSpike = (MinNeighborConeDot > 0.45f) && bProtrudesOutward;
				}
				if (bSharpDihedralSpike || bRadialConeSpike)
				{
					++Report.IsolatedSpikeVertCount;
				}
			}
		}

		// 5. Optional body-relative checks (apex density, initial penetration, split-body open-collar void exposure)
		if (OptionalReferenceBodyMesh && OptionalReferenceBodyMesh->IsValidLODIndex(0) && OptionalReferenceBodyMesh->HasMeshDescription(0))
		{
			if (const FMeshDescription* BodyMD = OptionalReferenceBodyMesh->GetMeshDescription(0); BodyMD && !BodyMD->IsEmpty())
			{
				// Build a triangle spatial grid on BodyMD (instead of nearest-vertex tangent planes) so convex curved
				// limbs/necks/wrists never false-fail TOPO_INITIAL_PENETRATION from vertex-plane sagitta!
				struct FAuditBodyTri
				{
					FVector P0, P1, P2;
					FVector N0, N1, N2;
					FVector FaceNorm;
				};
				TArray<FAuditBodyTri> BodyTris;
				TMap<FIntVector, TArray<int32>> BodyTriGrid;
				TArray<int32> OversizedBodyTris;
				constexpr float AuditBodyCell = 2.0f;

				const FStaticMeshConstAttributes BAttrs(*BodyMD);
				const TVertexAttributesConstRef<FVector3f> BPos = BodyMD->GetVertexPositions();
				const TVertexInstanceAttributesConstRef<FVector3f> BInstN = BAttrs.GetVertexInstanceNormals();
				const int32 MaxBVID = BodyMD->Vertices().GetArraySize();
				TArray<FVector3f> BNorm;
				BNorm.Init(FVector3f::ZeroVector, MaxBVID);

				TArray<int32> BCanon;
				TMap<int32, TArray<int32>> BGroups;
				TopologyAuditInternal::BuildPositionWeldedVertexEquivalence(*BodyMD, /*WeldToleranceCm=*/0.045f, BCanon, BGroups);
				TMap<uint64, TArray<FVector3f, TInlineAllocator<2>>> BEdgeMidOpp;
				TMap<uint64, int32> BEdgeCnt;
				TMap<uint64, TPair<FVector3f, FVector3f>> BEdgeEndPts;

				for (const FTriangleID BTID : BodyMD->Triangles().GetElementIDs())
				{
					const TArrayView<const FVertexInstanceID> BTI = BodyMD->GetTriangleVertexInstances(BTID);
					if (BTI.Num() < 3) continue;
					const int32 B0 = BodyMD->GetVertexInstanceVertex(BTI[0]).GetValue();
					const int32 B1 = BodyMD->GetVertexInstanceVertex(BTI[1]).GetValue();
					const int32 B2 = BodyMD->GetVertexInstanceVertex(BTI[2]).GetValue();
					if (!BCanon.IsValidIndex(B0) || !BCanon.IsValidIndex(B1) || !BCanon.IsValidIndex(B2)) continue;
					const FVector3f P0 = BPos[FVertexID(B0)], P1 = BPos[FVertexID(B1)], P2 = BPos[FVertexID(B2)];
					if (P0.ContainsNaN() || P1.ContainsNaN() || P2.ContainsNaN()) continue;

					const int32 C0 = BCanon[B0], C1 = BCanon[B1], C2 = BCanon[B2];
					if (C0 == INDEX_NONE || C1 == INDEX_NONE || C2 == INDEX_NONE) continue;
					const int32 Pairs[3][2] = { { C0, C1 }, { C1, C2 }, { C2, C0 } };
					const FVector3f Pts[3][3] = { { P0, P1, P2 }, { P1, P2, P0 }, { P2, P0, P1 } };
					for (int32 p = 0; p < 3; ++p)
					{
						if (Pairs[p][0] == Pairs[p][1]) continue;
						const uint64 EK = MakeEKey(Pairs[p][0], Pairs[p][1]);
						++BEdgeCnt.FindOrAdd(EK);
						BEdgeEndPts.FindOrAdd(EK) = TPair<FVector3f, FVector3f>(Pts[p][0], Pts[p][1]);
						BEdgeMidOpp.FindOrAdd(EK).Add(Pts[p][2]);
					}
				}
				int32 PopulatedBNorms = 0;
				for (const FVertexID BVID : BodyMD->Vertices().GetElementIDs())
				{
					const int32 BIdx = BVID.GetValue();
					if (BPos[BVID].ContainsNaN()) continue;
					if (BInstN.IsValid())
					{
						FVector3f N = FVector3f::ZeroVector;
						for (const FVertexInstanceID BI : BodyMD->GetVertexVertexInstanceIDs(BVID))
						{
							if (!BInstN[BI].ContainsNaN()) N += BInstN[BI];
						}
						if (N.Normalize())
						{
							BNorm[BIdx] = N;
							++PopulatedBNorms;
						}
					}
				}
				if (PopulatedBNorms == 0)
				{
					TArray<FVector3f> BGeomSums;
					BGeomSums.Init(FVector3f::ZeroVector, MaxBVID);
					for (const FTriangleID BTID : BodyMD->Triangles().GetElementIDs())
					{
						const TArrayView<const FVertexInstanceID> BTI = BodyMD->GetTriangleVertexInstances(BTID);
						if (BTI.Num() < 3) continue;
						const int32 B0 = BodyMD->GetVertexInstanceVertex(BTI[0]).GetValue();
						const int32 B1 = BodyMD->GetVertexInstanceVertex(BTI[1]).GetValue();
						const int32 B2 = BodyMD->GetVertexInstanceVertex(BTI[2]).GetValue();
						const FVector3f BP0 = BPos[FVertexID(B0)], BP1 = BPos[FVertexID(B1)], BP2 = BPos[FVertexID(B2)];
						if (BP0.ContainsNaN() || BP1.ContainsNaN() || BP2.ContainsNaN()) continue;
						const FVector3f AreaN = FVector3f::CrossProduct(BP2 - BP0, BP1 - BP0);
						if (AreaN.ContainsNaN()) continue;
						if (BGeomSums.IsValidIndex(B0)) BGeomSums[B0] += AreaN;
						if (BGeomSums.IsValidIndex(B1)) BGeomSums[B1] += AreaN;
						if (BGeomSums.IsValidIndex(B2)) BGeomSums[B2] += AreaN;
					}
					for (int32 bi = 0; bi < MaxBVID; ++bi)
					{
						if (BGeomSums[bi].Normalize()) BNorm[bi] = BGeomSums[bi];
					}
				}
				BodyTris.Reserve(BodyMD->Triangles().Num());
				for (const FTriangleID BTID : BodyMD->Triangles().GetElementIDs())
				{
					const TArrayView<const FVertexInstanceID> BTI = BodyMD->GetTriangleVertexInstances(BTID);
					if (BTI.Num() < 3) continue;
					const int32 B0 = BodyMD->GetVertexInstanceVertex(BTI[0]).GetValue();
					const int32 B1 = BodyMD->GetVertexInstanceVertex(BTI[1]).GetValue();
					const int32 B2 = BodyMD->GetVertexInstanceVertex(BTI[2]).GetValue();
					if (!BNorm.IsValidIndex(B0) || !BNorm.IsValidIndex(B1) || !BNorm.IsValidIndex(B2)) continue;
					const FVector3f P0f = BPos[FVertexID(B0)], P1f = BPos[FVertexID(B1)], P2f = BPos[FVertexID(B2)];
					if (P0f.ContainsNaN() || P1f.ContainsNaN() || P2f.ContainsNaN()) continue;
					const FVector P0(P0f), P1(P1f), P2(P2f);
					FVector FaceN = FVector::CrossProduct(P2 - P0, P1 - P0);
					if (!FaceN.Normalize()) continue;
					const FVector N0 = BNorm[B0].IsNearlyZero() ? FaceN : FVector(BNorm[B0]).GetSafeNormal();
					const FVector N1 = BNorm[B1].IsNearlyZero() ? FaceN : FVector(BNorm[B1]).GetSafeNormal();
					const FVector N2 = BNorm[B2].IsNearlyZero() ? FaceN : FVector(BNorm[B2]).GetSafeNormal();
					const FVector AvgVN = N0 + N1 + N2;
					if (!AvgVN.IsNearlyZero() && FVector::DotProduct(FaceN, AvgVN) < 0.0)
					{
						FaceN = -FaceN;
					}
					const int32 TIdx = BodyTris.Add({ P0, P1, P2, N0, N1, N2, FaceN });
					const FVector3f MinP(FMath::Min3(P0f.X, P1f.X, P2f.X), FMath::Min3(P0f.Y, P1f.Y, P2f.Y), FMath::Min3(P0f.Z, P1f.Z, P2f.Z));
					const FVector3f MaxP(FMath::Max3(P0f.X, P1f.X, P2f.X), FMath::Max3(P0f.Y, P1f.Y, P2f.Y), FMath::Max3(P0f.Z, P1f.Z, P2f.Z));
					const FIntVector CMin = TopologyAuditInternal::Quantize3DCell(MinP, AuditBodyCell);
					const FIntVector CMax = TopologyAuditInternal::Quantize3DCell(MaxP, AuditBodyCell);
					const int64 SpanX = static_cast<int64>(CMax.X) - static_cast<int64>(CMin.X) + 1;
					const int64 SpanY = static_cast<int64>(CMax.Y) - static_cast<int64>(CMin.Y) + 1;
					const int64 SpanZ = static_cast<int64>(CMax.Z) - static_cast<int64>(CMin.Z) + 1;
					if (SpanX <= 0 || SpanY <= 0 || SpanZ <= 0 || SpanX > 64 || SpanY > 64 || SpanZ > 64 || (SpanX * SpanY * SpanZ) > 64)
					{
						OversizedBodyTris.Add(TIdx);
					}
					else
					{
						for (int32 gx = CMin.X; gx <= CMax.X; ++gx)
						{
							for (int32 gy = CMin.Y; gy <= CMax.Y; ++gy)
							{
								for (int32 gz = CMin.Z; gz <= CMax.Z; ++gz)
								{
									BodyTriGrid.FindOrAdd(FIntVector(gx, gy, gz)).Add(TIdx);
								}
							}
						}
					}
				}

				// Apex zone density check if chest/breast landmarks exist on reference skeleton
				TArray<FVector3f> ApexSites;
				const FReferenceSkeleton& BodyRefSkel = OptionalReferenceBodyMesh->GetRefSkeleton();
				for (int32 BI = 0; BI < BodyRefSkel.GetRawBoneNum(); ++BI)
				{
					const FString BL = BodyRefSkel.GetBoneName(BI).ToString().ToLower();
					if (BL.Contains(TEXT("breast")) || BL.Contains(TEXT("pectoral")) || BL.Contains(TEXT("nipple")))
					{
						const FVector3f Loc(FAnimationRuntime::GetComponentSpaceTransformRefPose(BodyRefSkel, BI).GetLocation());
						if (!Loc.ContainsNaN()) ApexSites.Add(Loc);
					}
				}
				if (ApexSites.Num() > 0)
				{
					for (const FTriangleID TID : MD->Triangles().GetElementIDs())
					{
						const TArrayView<const FVertexInstanceID> TI = MD->GetTriangleVertexInstances(TID);
						if (TI.Num() < 3) continue;
						const int32 V0 = MD->GetVertexInstanceVertex(TI[0]).GetValue();
						const int32 V1 = MD->GetVertexInstanceVertex(TI[1]).GetValue();
						const int32 V2 = MD->GetVertexInstanceVertex(TI[2]).GetValue();
						if (InnerToOuterVid.Contains(V0) || InnerToOuterVid.Contains(V1) || InnerToOuterVid.Contains(V2)) continue;
						const FVector3f P0 = GetScaledPos(FVertexID(V0)), P1 = GetScaledPos(FVertexID(V1)), P2 = GetScaledPos(FVertexID(V2));
						if (P0.ContainsNaN() || P1.ContainsNaN() || P2.ContainsNaN()) continue;
						const FVector3f Cent = (P0 + P1 + P2) * (1.0f / 3.0f);
						bool bNearApex = false;
						for (const FVector3f& AS : ApexSites)
						{
							if (FVector3f::DistSquared(Cent, AS) <= (4.5f * 4.5f)) { bNearApex = true; break; }
						}
						if (bNearApex)
						{
							Report.ApexZoneMaxEdgeCm = FMath::Max(Report.ApexZoneMaxEdgeCm, FMath::Max3(FVector3f::Dist(P0, P1), FVector3f::Dist(P1, P2), FVector3f::Dist(P2, P0)));
						}
					}
					Report.bCoarseBustOrApexMesh = (Report.ApexZoneMaxEdgeCm > 0.55f);
				}

				// Open-split border exposure check (when no companion head mesh was supplied)
				struct FAuditOpenEdge { FVector3f Mid; FVector3f HoleDir; };
				TArray<FAuditOpenEdge> OpenBodyEdges;
				TMap<FIntVector, TArray<int32>> OpenBodyEdgeGrid;
				constexpr float OpenEdgeCell = 2.0f;
				if (!Report.bHasCompanionHeadMesh)
				{
					for (const auto& EKV : BEdgeCnt)
					{
						if (EKV.Value != 1) continue;
						const TPair<FVector3f, FVector3f>* Ends = BEdgeEndPts.Find(EKV.Key);
						const TArray<FVector3f, TInlineAllocator<2>>* Opps = BEdgeMidOpp.Find(EKV.Key);
						if (!Ends || !Opps || Opps->Num() == 0) continue;
						const FVector3f Mid = 0.5f * (Ends->Key + Ends->Value);
						if (Mid.ContainsNaN()) continue;
						const FVector3f EDir = (Ends->Value - Ends->Key).GetSafeNormal();
						FVector3f OutHole = (Mid - (*Opps)[0]) - EDir * FVector3f::DotProduct(Mid - (*Opps)[0], EDir);
						if (OutHole.Normalize())
						{
							const int32 OEIdx = OpenBodyEdges.Add({ Mid, OutHole });
							OpenBodyEdgeGrid.FindOrAdd(TopologyAuditInternal::Quantize3DCell(Mid, OpenEdgeCell)).Add(OEIdx);
						}
					}
				}

				TArray<uint32> TriVisitStamp;
				TriVisitStamp.Init(0u, BodyTris.Num());
				uint32 CurVisitStamp = 0u;

				for (const auto& CKV : CanonPos)
				{
					const FVector3f P = CKV.Value;
					if (P.ContainsNaN()) continue;
					bool bExposedToOpenSplit = false;
					if (OpenBodyEdges.Num() > 0)
					{
						const FIntVector OC = TopologyAuditInternal::Quantize3DCell(P, OpenEdgeCell);
						float BestED2 = 4.5f * 4.5f;
						int32 BestOE = INDEX_NONE;
						for (int32 r = 0; r <= 3; ++r)
						{
							for (int32 dx = -r; dx <= r; ++dx)
							{
								for (int32 dy = -r; dy <= r; ++dy)
								{
									for (int32 dz = -r; dz <= r; ++dz)
									{
										if (r > 0 && FMath::Abs(dx) != r && FMath::Abs(dy) != r && FMath::Abs(dz) != r) continue;
										if (const TArray<int32>* OB = OpenBodyEdgeGrid.Find(OC + FIntVector(dx, dy, dz)))
										{
											for (const int32 OE : *OB)
											{
												const float D2 = FVector3f::DistSquared(P, OpenBodyEdges[OE].Mid);
												if (D2 < BestED2) { BestED2 = D2; BestOE = OE; }
											}
										}
									}
								}
							}
							const float ShellBound = static_cast<float>(r) * OpenEdgeCell;
							if (BestOE != INDEX_NONE && BestED2 <= ShellBound * ShellBound)
							{
								break;
							}
						}
						if (BestOE != INDEX_NONE && FVector3f::DotProduct(P - OpenBodyEdges[BestOE].Mid, OpenBodyEdges[BestOE].HoleDir) >= 0.15f)
						{
							bExposedToOpenSplit = true;
							++Report.OpenSplitExposedVertCount;
						}
					}
					if (bExposedToOpenSplit) continue;

					++CurVisitStamp;
					if (CurVisitStamp == 0u)
					{
						if (TriVisitStamp.Num() > 0)
						{
							FMemory::Memzero(TriVisitStamp.GetData(), static_cast<SIZE_T>(TriVisitStamp.Num()) * sizeof(uint32));
						}
						CurVisitStamp = 1u;
					}

					const FVector Pd(P);
					const FIntVector BC = TopologyAuditInternal::Quantize3DCell(P, AuditBodyCell);
					double BestD2 = 4.5 * 4.5;
					int32 BestTriIdx = INDEX_NONE;
					FVector BestClosest = FVector::ZeroVector;
					auto TestBodyTri = [&](int32 TIdx)
					{
						if (TriVisitStamp[TIdx] == CurVisitStamp) return;
						TriVisitStamp[TIdx] = CurVisitStamp;
						const FAuditBodyTri& T = BodyTris[TIdx];
						const FVector C = FMath::ClosestPointOnTriangleToPoint(Pd, T.P0, T.P1, T.P2);
						const double D2 = FVector::DistSquared(Pd, C);
						if (D2 < BestD2)
						{
							BestD2 = D2;
							BestTriIdx = TIdx;
							BestClosest = C;
						}
					};

					for (int32 r = 0; r <= 3; ++r)
					{
						for (int32 dx = -r; dx <= r; ++dx)
						{
							for (int32 dy = -r; dy <= r; ++dy)
							{
								for (int32 dz = -r; dz <= r; ++dz)
								{
									if (r > 0 && FMath::Abs(dx) != r && FMath::Abs(dy) != r && FMath::Abs(dz) != r) continue;
									if (const TArray<int32>* BB = BodyTriGrid.Find(BC + FIntVector(dx, dy, dz)))
									{
										for (const int32 TIdx : *BB)
										{
											TestBodyTri(TIdx);
										}
									}
								}
							}
						}
						const double ShellBound = static_cast<double>(r) * static_cast<double>(AuditBodyCell);
						if (BestTriIdx != INDEX_NONE && BestD2 <= ShellBound * ShellBound)
						{
							break;
						}
					}
					for (const int32 TIdx : OversizedBodyTris)
					{
						TestBodyTri(TIdx);
					}
					if (BestTriIdx != INDEX_NONE)
					{
						const FAuditBodyTri& T = BodyTris[BestTriIdx];
						// Silent Christer Ericson barycentrics (avoids UE 5.9 FMath::ComputeBaryCentric2D LogUnrealMath warning spam on sliver tris)
						const FVector V0 = T.P1 - T.P0;
						const FVector V1 = T.P2 - T.P0;
						const FVector V2 = BestClosest - T.P0;
						const double D00 = FVector::DotProduct(V0, V0);
						const double D01 = FVector::DotProduct(V0, V1);
						const double D11 = FVector::DotProduct(V1, V1);
						const double D20 = FVector::DotProduct(V2, V0);
						const double D21 = FVector::DotProduct(V2, V1);
						const double Denom = D00 * D11 - D01 * D01;
						FVector SurfN = T.FaceNorm;
						if (FMath::Abs(Denom) > 1.0e-12)
						{
							const double InvDenom = 1.0 / Denom;
							const double BaryV = (D11 * D20 - D01 * D21) * InvDenom;
							const double BaryW = (D00 * D21 - D01 * D20) * InvDenom;
							const double BaryU = 1.0 - BaryV - BaryW;
							const bool bStrictInterior = (BaryU > 1.0e-3 && BaryV > 1.0e-3 && BaryW > 1.0e-3);
							if (!bStrictInterior)
							{
								const FVector SmoothN = (T.N0 * FMath::Clamp(BaryU, 0.0, 1.0) +
									T.N1 * FMath::Clamp(BaryV, 0.0, 1.0) +
									T.N2 * FMath::Clamp(BaryW, 0.0, 1.0)).GetSafeNormal();
								if (!SmoothN.IsNearlyZero())
								{
									SurfN = SmoothN;
								}
							}
						}
						const double SGap = FVector::DotProduct(Pd - BestClosest, SurfN);
						if (SGap < -0.05)
						{
							++Report.InitialPenetrationVertCount;
							Report.WorstInitialPenetrationMm = FMath::Max(Report.WorstInitialPenetrationMm, static_cast<float>(-SGap * 10.0));
						}
					}
				}
				Report.bCrossesOpenBodySplitBoundary = (Report.OpenSplitExposedVertCount >= 6);
			}
		}

		// 6. Populate Findings, FailureCode, and OverallGrade
		if (Report.bHasBoxyAuthoredCreases)
		{
			Report.Findings.Add(FString::Printf(TEXT("Boxy/sharp authored outer creases detected (%d interior edges > 48 deg, peak %.1f deg)."), Report.SharpOuterCreaseEdgeCount, Report.MaxOuterDihedralDeg));
		}
		if (Report.IsolatedSpikeVertCount > 0)
		{
			Report.Findings.Add(FString::Printf(TEXT("Isolated outer mesh spikes detected (%d vertices > 2.5x median edge forming sharp dihedral or radial cone needles)."), Report.IsolatedSpikeVertCount));
		}
		if (Report.bIsDoubleWalledMesh)
		{
			Report.Findings.Add(FString::Printf(TEXT("Double-walled mesh/garment detected (%d inner-lining verts, outer ratio %.0f%%, median thickness %.2f mm)."), Report.DoubleWallInnerVertCount, Report.OuterShellVertexRatio * 100.0f, Report.EstimatedWallThicknessCm * 10.0f));
		}
		if (Report.bHasWatertightFoldedRims)
		{
			Report.Findings.Add(FString::Printf(TEXT("Watertight double-wall fold rims detected (%d edges across %d loop(s), raw open edges=%d); treat fold rims rather than raw TriCount<2 edges as garment openings (collar/V-neck/cuffs/hem)."), Report.WatertightFoldRimEdgeCount, Report.WatertightFoldRimLoopCount, Report.RawOpenBoundaryEdgeCount));
		}
		if (Report.UnweldedPanelSeamVertCount > 0)
		{
			Report.Findings.Add(FString::Printf(TEXT("Unwelded sewing-panel seam vertices detected (%d split verts <= 0.45 mm)."), Report.UnweldedPanelSeamVertCount));
		}
		if (Report.bIsUnstructuredDelaunay)
		{
			Report.Findings.Add(FString::Printf(TEXT("Unstructured / asymmetric triangulation detected (L/R asymmetry %.1f%%, median edge %.2f cm, P95 %.2f cm)."), Report.BilateralAsymmetryRatio * 100.0f, Report.OuterMedianEdgeLengthCm, Report.OuterP95EdgeLengthCm));
		}
		if (Report.DegenerateOrSliverTriCount > 0)
		{
			Report.Findings.Add(FString::Printf(TEXT("%d sliver, near-zero-area, or non-finite outer triangles (aspect ratio > 25:1)."), Report.DegenerateOrSliverTriCount));
		}
		if (NonFiniteVertCount > 0)
		{
			Report.Findings.Add(FString::Printf(TEXT("%d non-finite (NaN/Inf) vertex positions detected in LOD0 FMeshDescription."), NonFiniteVertCount));
		}
		if (Report.bCoarseBustOrApexMesh)
		{
			Report.Findings.Add(FString::Printf(TEXT("Coarse apex-zone triangles (max edge %.2f cm > 0.55 cm)."), Report.ApexZoneMaxEdgeCm));
		}
		if (Report.bCrossesOpenBodySplitBoundary)
		{
			Report.Findings.Add(FString::Printf(TEXT("%d outer vertices cross an unmated open split on ReferenceBodyMesh (e.g. MetaHuman Body collarbone cut)."), Report.OpenSplitExposedVertCount));
		}
		if (Report.InitialPenetrationVertCount > 0)
		{
			Report.Findings.Add(FString::Printf(TEXT("%d outer vertices start inside ReferenceBodyMesh (worst %.2f mm)."), Report.InitialPenetrationVertCount, Report.WorstInitialPenetrationMm));
		}
		if (Report.bHasInvertedSingleSidedWinding)
		{
			Report.Findings.Add(FString::Printf(TEXT("Inverted single-sided triangle winding detected (%d triangles face inward / opposite authored normals without a TwoSided material; front wall will cull invisible on D3D12/Metal)."), Report.InvertedWindingTriCount));
		}
		if (Report.bHasConstantOrCollapsedUV0)
		{
			if (NonFiniteUV0Count > 0)
			{
				Report.Findings.Add(FString::Printf(TEXT("Non-finite (NaN/Inf) UV0 detected on %d vertex instances; UE reduced-LOD morph remapping and lightmaps require valid unwrapped UV0."), NonFiniteUV0Count));
			}
			else
			{
				Report.Findings.Add(TEXT("Constant or >=20% zero-area UV0 detected; UE reduced-LOD morph remapping and lightmaps require unwrapped UV0."));
			}
		}
		if (Report.bNaniteEnabled && SkelMesh != nullptr)
		{
			Report.Findings.Add(TEXT("Nanite is enabled on USkeletalMesh; thin morph-driven or masked garments typically require Nanite disabled on UE 5.9."));
		}
		if (Report.bHasAggressiveHigherLodScreenSize)
		{
			Report.Findings.Add(TEXT("Higher LOD ScreenSize > 0.35 detected; close-range viewing may drop off LOD0 prematurely."));
		}
		if (Report.bHasReadOnlySkeletonBoneDesync)
		{
			Report.Findings.Add(FString::Printf(TEXT("USkeleton bone desync detected: %d bone(s) in SkelMesh->GetRefSkeleton() are missing from the shared USkeleton asset (e.g. read-only /MetaHumanCharacter/ or /Engine/ mount)."), Report.MissingSkeletonBoneCount));
		}
		if (Report.ClothFactoryRejectTriCount > 0)
		{
			Report.Findings.Add(FString::Printf(TEXT("%d degenerate/collinear triangles fail UE 5.9 ClothingAssetFactory.cpp:493 (((B-A)^(C-A)).SizeSquared() <= SMALL_NUMBER) and will abort Chaos Cloth creation."), Report.ClothFactoryRejectTriCount));
		}
		if (Report.bHasAccidentalLod0Reduction)
		{
			Report.Findings.Add(FString::Printf(TEXT("Accidental LOD0 mesh reduction active (PercentTriangles=%.3f < 1.0); LOD0 base topology is being decimated."), Report.Lod0PercentTriangles));
		}
		if (Report.MaxMicroTrisPer2Cm3Cell > 500)
		{
			Report.Findings.Add(FString::Printf(TEXT("Extreme micro-triangle cluster hotspot (%d <=1.5mm triangles packed inside a single 2 cm^3 voxel cell > 500)."), Report.MaxMicroTrisPer2Cm3Cell));
		}
		if (Report.SeamTransitionSliverTriCount > 0)
		{
			Report.Findings.Add(FString::Printf(TEXT("%d seam-transition needle sliver triangles (> 8:1 aspect ratio touching split panel/UV seams)."), Report.SeamTransitionSliverTriCount));
		}

		if (Report.bHasConstantOrCollapsedUV0) Report.FailureCode = TEXT("TOPO_COLLAPSED_UV0");
		else if (Report.bHasInvertedSingleSidedWinding) Report.FailureCode = TEXT("TOPO_INVERTED_SINGLE_SIDED_WINDING");
		else if (Report.bHasReadOnlySkeletonBoneDesync) Report.FailureCode = TEXT("TOPO_READONLY_SKELETON_BONE_DESYNC");
		else if (Report.ClothFactoryRejectTriCount > 0 && SkelMesh != nullptr) Report.FailureCode = TEXT("TOPO_CLOTH_FACTORY_REJECT_DEGENERATE_TRIS");
		else if (Report.bHasAccidentalLod0Reduction) Report.FailureCode = TEXT("TOPO_ACCIDENTAL_LOD0_REDUCTION");
		else if (Report.MaxMicroTrisPer2Cm3Cell > 500) Report.FailureCode = TEXT("TOPO_EXTREME_MICRO_TRIANGLE_CLUSTER");
		else if (Report.bHasChaosClothLodSlotOrBoundsDesync) Report.FailureCode = TEXT("TOPO_CHAOS_CLOTH_LOD_PARITY_DESYNC");
		else if (Report.IsolatedSpikeVertCount > 0) Report.FailureCode = TEXT("TOPO_ISOLATED_SPIKES");
		else if (Report.bHasBoxyAuthoredCreases) Report.FailureCode = TEXT("TOPO_BOXY_CREASES");
		else if (Report.bCrossesOpenBodySplitBoundary) Report.FailureCode = TEXT("TOPO_OPEN_BODY_SPLIT_VOID");
		else if (Report.InitialPenetrationVertCount > 0) Report.FailureCode = TEXT("TOPO_INITIAL_PENETRATION");
		else if (Report.DegenerateOrSliverTriCount > 0) Report.FailureCode = TEXT("TOPO_SLIVER_TRIANGLES");
		else if (Report.bNaniteEnabled && SkelMesh != nullptr) Report.FailureCode = TEXT("TOPO_NANITE_ENABLED_ON_SKELMESH");
		else if (Report.UnweldedPanelSeamVertCount > 0) Report.FailureCode = TEXT("TOPO_UNWELDED_SEAMS");
		else if (Report.bIsDoubleWalledMesh) Report.FailureCode = TEXT("TOPO_DOUBLE_WALLED");
		else if (Report.bIsUnstructuredDelaunay) Report.FailureCode = TEXT("TOPO_UNSTRUCTURED_DELAUNAY");
		else if (Report.bCoarseBustOrApexMesh) Report.FailureCode = TEXT("TOPO_COARSE_APEX_MESH");
		else if (Report.bHasAggressiveHigherLodScreenSize) Report.FailureCode = TEXT("TOPO_AGGRESSIVE_LOD_SCREENSIZE");
		else Report.FailureCode = TEXT("NONE");

		const bool bNeedsRepair = (Report.bHasBoxyAuthoredCreases || Report.IsolatedSpikeVertCount > 0 || Report.bHasConstantOrCollapsedUV0 || Report.bHasInvertedSingleSidedWinding || Report.bHasReadOnlySkeletonBoneDesync || (Report.ClothFactoryRejectTriCount > 0 && SkelMesh != nullptr) || Report.bHasAccidentalLod0Reduction || Report.MaxMicroTrisPer2Cm3Cell > 500 || Report.bHasChaosClothLodSlotOrBoundsDesync || Report.bCrossesOpenBodySplitBoundary || NonFiniteVertCount > 0);
		Report.OverallGrade = bNeedsRepair ? TEXT("NeedsRepair") : (Report.Findings.Num() > 0 ? TEXT("AuditWarnings") : TEXT("Clean"));
		Report.bPassed = (Report.OverallGrade == TEXT("Clean"));

		TSharedRef<FJsonObject> Root = MakeShared<FJsonObject>();
		Root->SetStringField(TEXT("assetPath"), Report.AssetPath);
		Root->SetStringField(TEXT("overallGrade"), Report.OverallGrade);
		Root->SetStringField(TEXT("failureCode"), Report.FailureCode);
		Root->SetBoolField(TEXT("passed"), Report.bPassed);
		Root->SetBoolField(TEXT("hasReadOnlySkeletonBoneDesync"), Report.bHasReadOnlySkeletonBoneDesync);
		Root->SetNumberField(TEXT("missingSkeletonBoneCount"), Report.MissingSkeletonBoneCount);
		Root->SetNumberField(TEXT("clothFactoryRejectTriCount"), Report.ClothFactoryRejectTriCount);
		Root->SetBoolField(TEXT("hasAccidentalLod0Reduction"), Report.bHasAccidentalLod0Reduction);
		Root->SetNumberField(TEXT("lod0PercentTriangles"), Report.Lod0PercentTriangles);
		Root->SetNumberField(TEXT("maxMicroTrisPer2Cm3Cell"), Report.MaxMicroTrisPer2Cm3Cell);
		Root->SetNumberField(TEXT("seamTransitionSliverTriCount"), Report.SeamTransitionSliverTriCount);
		Root->SetBoolField(TEXT("hasChaosClothLodSlotOrBoundsDesync"), Report.bHasChaosClothLodSlotOrBoundsDesync);
		Root->SetNumberField(TEXT("totalVertices"), Report.TotalVertices);
		Root->SetNumberField(TEXT("totalTriangles"), Report.TotalTriangles);
		Root->SetNumberField(TEXT("lodCount"), Report.LodCount);
		Root->SetBoolField(TEXT("isDoubleWalledMesh"), Report.bIsDoubleWalledMesh);
		Root->SetNumberField(TEXT("doubleWallInnerVertCount"), Report.DoubleWallInnerVertCount);
		Root->SetNumberField(TEXT("estimatedWallThicknessCm"), Report.EstimatedWallThicknessCm);
		Root->SetNumberField(TEXT("rawOpenBoundaryEdgeCount"), Report.RawOpenBoundaryEdgeCount);
		Root->SetNumberField(TEXT("watertightFoldRimEdgeCount"), Report.WatertightFoldRimEdgeCount);
		Root->SetNumberField(TEXT("watertightFoldRimLoopCount"), Report.WatertightFoldRimLoopCount);
		Root->SetBoolField(TEXT("hasWatertightFoldedRims"), Report.bHasWatertightFoldedRims);
		Root->SetNumberField(TEXT("outerShellVertexRatio"), Report.OuterShellVertexRatio);
		Root->SetNumberField(TEXT("unweldedPanelSeamVertCount"), Report.UnweldedPanelSeamVertCount);
		Root->SetNumberField(TEXT("degenerateOrSliverTriCount"), Report.DegenerateOrSliverTriCount);
		Root->SetNumberField(TEXT("outerMedianEdgeLengthCm"), Report.OuterMedianEdgeLengthCm);
		Root->SetNumberField(TEXT("outerP95EdgeLengthCm"), Report.OuterP95EdgeLengthCm);
		Root->SetNumberField(TEXT("bilateralAsymmetryRatio"), Report.BilateralAsymmetryRatio);
		Root->SetBoolField(TEXT("isUnstructuredDelaunay"), Report.bIsUnstructuredDelaunay);
		Root->SetNumberField(TEXT("sharpOuterCreaseEdgeCount"), Report.SharpOuterCreaseEdgeCount);
		Root->SetNumberField(TEXT("maxOuterDihedralDeg"), Report.MaxOuterDihedralDeg);
		Root->SetNumberField(TEXT("isolatedSpikeVertCount"), Report.IsolatedSpikeVertCount);
		Root->SetNumberField(TEXT("initialPenetrationVertCount"), Report.InitialPenetrationVertCount);
		Root->SetNumberField(TEXT("worstInitialPenetrationMm"), Report.WorstInitialPenetrationMm);
		Root->SetBoolField(TEXT("hasConstantOrCollapsedUV0"), Report.bHasConstantOrCollapsedUV0);
		Root->SetBoolField(TEXT("hasInvertedSingleSidedWinding"), Report.bHasInvertedSingleSidedWinding);
		Root->SetNumberField(TEXT("invertedWindingTriCount"), Report.InvertedWindingTriCount);
		Root->SetBoolField(TEXT("naniteEnabled"), Report.bNaniteEnabled);
		TArray<TSharedPtr<FJsonValue>> FindingsJson;
		for (const FString& F : Report.Findings) FindingsJson.Add(MakeShared<FJsonValueString>(F));
		Root->SetArrayField(TEXT("findings"), FindingsJson);
		TSharedRef<TJsonWriter<>> Writer = TJsonWriterFactory<>::Create(&Report.SummaryJson);
		FJsonSerializer::Serialize(Root, Writer);

		Report.SummaryLog = FString::Printf(
			TEXT("[AgentDataOptics — TopologyAudit] %s | Grade=%s (%s) | Verts=%d Tris=%d LODs=%d | DoubleWall=%s(%d) Unwelded=%d Slivers=%d Creases=%d(Max=%.1fdeg) Spikes=%d UV0Bad=%s InitPoke=%d Findings=%d"),
			*TargetAsset->GetName(),
			*Report.OverallGrade,
			*Report.FailureCode,
			Report.TotalVertices,
			Report.TotalTriangles,
			Report.LodCount,
			Report.bIsDoubleWalledMesh ? TEXT("YES") : TEXT("NO"),
			Report.DoubleWallInnerVertCount,
			Report.UnweldedPanelSeamVertCount,
			Report.DegenerateOrSliverTriCount,
			Report.SharpOuterCreaseEdgeCount,
			Report.MaxOuterDihedralDeg,
			Report.IsolatedSpikeVertCount,
			Report.bHasConstantOrCollapsedUV0 ? TEXT("YES") : TEXT("NO"),
			Report.InitialPenetrationVertCount,
			Report.Findings.Num());

		return Report;
	}

	FAssetTopologyInspection InspectAssetTopology(UObject* TargetAsset)
	{
		FAssetTopologyInspection Out;
		if (!TargetAsset)
		{
			Out.SummaryLog = TEXT("[AgentDataOptics — AssetInspect] Failed: TargetAsset is null.");
			return Out;
		}

		Out.AssetPath = TargetAsset->GetPathName();
		Out.AssetClass = TargetAsset->GetClass()->GetName();
		Out.EngineVersion = FString::Printf(TEXT("%d.%d.%d"), ENGINE_MAJOR_VERSION, ENGINE_MINOR_VERSION, ENGINE_PATCH_VERSION);

		if (USkeletalMesh* SkelMesh = Cast<USkeletalMesh>(TargetAsset))
		{
			Out.bValid = true;
			Out.LodCount = SkelMesh->GetLODNum();
			Out.bNaniteEnabled = SkelMesh->IsNaniteEnabled();
			Out.bHasPostProcessAnimBP = (SkelMesh->GetPostProcessAnimBlueprint() != nullptr);
			Out.BoundClothingAssetCount = SkelMesh->GetMeshClothingAssets().Num();
			Out.LocalBoundsCm = SkelMesh->GetImportedBounds().GetBox();

			const FMeshDescription* SkelMD = (SkelMesh->IsValidLODIndex(0) && SkelMesh->HasMeshDescription(0))
				? SkelMesh->GetMeshDescription(0)
				: nullptr;
			if (SkelMD && !SkelMD->IsEmpty())
			{
				Out.VertexCount = SkelMD->Vertices().Num();
				Out.TriangleCount = SkelMD->Triangles().Num();
				FBox ComputedBox(ForceInit);
				const TVertexAttributesConstRef<FVector3f> Pos = SkelMD->GetVertexPositions();
				for (const FVertexID VID : SkelMD->Vertices().GetElementIDs())
				{
					const FVector3f P = Pos[VID];
					if (!P.ContainsNaN()) ComputedBox += FVector(P);
				}
				if (ComputedBox.IsValid) Out.LocalBoundsCm = ComputedBox;
			}
			else if (const FSkeletalMeshRenderData* RD = SkelMesh->GetResourceForRendering(); RD && RD->LODRenderData.Num() > 0)
			{
				Out.VertexCount = static_cast<int32>(RD->LODRenderData[0].GetNumVertices());
				Out.TriangleCount = static_cast<int32>(RD->LODRenderData[0].GetTotalFaces());
			}

			const FReferenceSkeleton& RefSkel = SkelMesh->GetRefSkeleton();
			for (int32 b = 0; b < RefSkel.GetNum(); ++b) Out.BoneNames.Add(RefSkel.GetBoneName(b));
			for (const FSkeletalMaterial& Mat : SkelMesh->GetMaterials())
			{
				Out.MaterialSlotNames.Add(Mat.MaterialSlotName);
				if (TopologyAuditInternal::IsFallbackOrNullMaterial(Mat.MaterialInterface))
				{
					Out.FallbackMaterialSlotNames.Add(Mat.MaterialSlotName.ToString());
				}
			}
		}
		else if (UStaticMesh* StaticMesh = Cast<UStaticMesh>(TargetAsset))
		{
			Out.bValid = true;
			Out.LodCount = StaticMesh->GetNumLODs();
			Out.bNaniteEnabled = StaticMesh->IsNaniteEnabled();
			Out.LocalBoundsCm = StaticMesh->GetBoundingBox();

			if (const FMeshDescription* MD = StaticMesh->GetMeshDescription(0); MD && !MD->IsEmpty())
			{
				Out.VertexCount = MD->Vertices().Num();
				Out.TriangleCount = MD->Triangles().Num();
				const FVector3f BuildScale3f = (StaticMesh->GetNumSourceModels() > 0)
					? FVector3f(StaticMesh->GetSourceModel(0).BuildSettings.BuildScale3D)
					: FVector3f::OneVector;
				FBox ComputedBox(ForceInit);
				const TVertexAttributesConstRef<FVector3f> Pos = MD->GetVertexPositions();
				for (const FVertexID VID : MD->Vertices().GetElementIDs())
				{
					const FVector3f P = Pos[VID] * BuildScale3f;
					if (!P.ContainsNaN()) ComputedBox += FVector(P);
				}
				if (ComputedBox.IsValid) Out.LocalBoundsCm = ComputedBox;
			}
			else if (const FStaticMeshRenderData* RD = StaticMesh->GetRenderData(); RD && RD->LODResources.Num() > 0)
			{
				Out.VertexCount = RD->LODResources[0].GetNumVertices();
				Out.TriangleCount = RD->LODResources[0].GetNumTriangles();
			}

			for (const FStaticMaterial& Mat : StaticMesh->GetStaticMaterials())
			{
				Out.MaterialSlotNames.Add(Mat.MaterialSlotName);
				if (TopologyAuditInternal::IsFallbackOrNullMaterial(Mat.MaterialInterface))
				{
					Out.FallbackMaterialSlotNames.Add(Mat.MaterialSlotName.ToString());
				}
			}
		}
#if ADO_WITH_GROOM
		else if (UGroomAsset* Groom = Cast<UGroomAsset>(TargetAsset))
		{
			Out.bValid = true;
			if (Groom->CanRebuildFromDescription())
			{
				const FHairDescription& Desc = Groom->GetHairDescription();
				Out.StrandCount = Desc.GetNumStrands();
				Out.VertexCount = Desc.GetNumVertices();
			}
			if (Out.StrandCount == 0 && Out.VertexCount == 0)
			{
				for (const FHairGroupInfo& Info : Groom->GetHairGroupsInfo())
				{
					Out.StrandCount += Info.NumCurves;
					Out.VertexCount += Info.NumCurveVertices;
				}
			}
			Out.MaterialSlotNames = Groom->GetMaterialSlotNames();
			for (int32 m = 0; m < Groom->GetHairGroupsMaterials().Num(); ++m)
			{
				const FHairGroupsMaterial& GM = Groom->GetHairGroupsMaterials()[m];
				if (TopologyAuditInternal::IsFallbackOrNullMaterial(GM.Material))
				{
					Out.FallbackMaterialSlotNames.Add(GM.SlotName.ToString());
				}
			}
		}
#else
		else if (TargetAsset->GetClass()->GetName().Equals(TEXT("GroomAsset")))
		{
			FGroomBackendHooks GroomHooks;
			if (TryGetGroomBackend(GroomHooks) && GroomHooks.InspectGroomAsset)
			{
				Out.bValid = GroomHooks.InspectGroomAsset(
					TargetAsset,
					Out.StrandCount,
					Out.VertexCount,
					Out.MaterialSlotNames,
					Out.FallbackMaterialSlotNames);
			}
		}
#endif
#if ADO_WITH_GEOMETRY_COLLECTION
		else if (UGeometryCollection* GC = Cast<UGeometryCollection>(TargetAsset))
		{
			Out.bValid = true;
			if (const TSharedPtr<FGeometryCollection, ESPMode::ThreadSafe>& Col = GC->GetGeometryCollection(); Col.IsValid())
			{
				Out.VertexCount = Col->NumElements(FGeometryCollection::VerticesGroup);
				Out.TriangleCount = Col->NumElements(FGeometryCollection::FacesGroup);
				const FBoxSphereBounds GCBounds = Col->GetBoundingBox();
				if (Col->NumElements(FGeometryCollection::GeometryGroup) > 0 &&
					GCBounds.SphereRadius > UE_SMALL_NUMBER &&
					!GCBounds.ContainsNaN())
				{
					Out.LocalBoundsCm = GCBounds.GetBox();
				}
				else
				{
					FBox RawBox(ForceInit);
					for (int32 i = 0; i < Col->Vertex.Num(); ++i)
					{
						if (!Col->Vertex[i].ContainsNaN()) RawBox += FVector(Col->Vertex[i]);
					}
					if (RawBox.IsValid) Out.LocalBoundsCm = RawBox;
				}
			}
			for (int32 m = 0; m < GC->Materials.Num(); ++m)
			{
				const FName SlotN = GC->Materials[m] ? GC->Materials[m]->GetFName() : FName(*FString::Printf(TEXT("Material_%d"), m));
				Out.MaterialSlotNames.Add(SlotN);
				if (TopologyAuditInternal::IsFallbackOrNullMaterial(GC->Materials[m]))
				{
					Out.FallbackMaterialSlotNames.Add(SlotN.ToString());
				}
			}
		}
#endif
		else if (USkinnedAsset* SkinnedAsset = Cast<USkinnedAsset>(TargetAsset))
		{
			// Handles UChaosClothAssetBase / UChaosOutfitAsset and any other USkinnedAsset without linking ChaosClothAssetEngine
			Out.bValid = true;
			Out.LocalBoundsCm = SkinnedAsset->GetBounds().GetBox();
			if (const FSkeletalMeshRenderData* RD = SkinnedAsset->GetResourceForRendering())
			{
				Out.LodCount = RD->LODRenderData.Num();
				if (RD->LODRenderData.Num() > 0)
				{
					const FSkeletalMeshLODRenderData& LOD0 = RD->LODRenderData[0];
					Out.VertexCount = static_cast<int32>(LOD0.GetNumVertices());
					int32 TriSum = 0;
					for (const FSkelMeshRenderSection& Sec : LOD0.RenderSections) TriSum += static_cast<int32>(Sec.NumTriangles);
					Out.TriangleCount = TriSum;
				}
			}
			if (TargetAsset->GetClass()->GetName().Contains(TEXT("Cloth")) || TargetAsset->GetClass()->GetName().Contains(TEXT("Outfit")))
			{
				Out.BoundClothingAssetCount = 1;
			}
			const FReferenceSkeleton& RefSkel = SkinnedAsset->GetRefSkeleton();
			for (int32 b = 0; b < RefSkel.GetNum(); ++b) Out.BoneNames.Add(RefSkel.GetBoneName(b));
			for (const FSkeletalMaterial& Mat : SkinnedAsset->GetMaterials())
			{
				Out.MaterialSlotNames.Add(Mat.MaterialSlotName);
				if (TopologyAuditInternal::IsFallbackOrNullMaterial(Mat.MaterialInterface))
				{
					Out.FallbackMaterialSlotNames.Add(Mat.MaterialSlotName.ToString());
				}
			}
		}

		TSharedRef<FJsonObject> Root = MakeShared<FJsonObject>();
		Root->SetBoolField(TEXT("valid"), Out.bValid);
		Root->SetStringField(TEXT("engineVersion"), Out.EngineVersion);
		Root->SetStringField(TEXT("assetPath"), Out.AssetPath);
		Root->SetStringField(TEXT("assetClass"), Out.AssetClass);
		Root->SetNumberField(TEXT("vertexCount"), Out.VertexCount);
		Root->SetNumberField(TEXT("triangleCount"), Out.TriangleCount);
		Root->SetNumberField(TEXT("lodCount"), Out.LodCount);
		Root->SetNumberField(TEXT("strandCount"), Out.StrandCount);
		Root->SetNumberField(TEXT("boneCount"), Out.BoneNames.Num());
		Root->SetNumberField(TEXT("materialSlotCount"), Out.MaterialSlotNames.Num());
		Root->SetNumberField(TEXT("fallbackMaterialSlotCount"), Out.FallbackMaterialSlotNames.Num());
		Root->SetBoolField(TEXT("hasPostProcessAnimBP"), Out.bHasPostProcessAnimBP);
		Root->SetNumberField(TEXT("boundClothingAssetCount"), Out.BoundClothingAssetCount);
		Root->SetBoolField(TEXT("naniteEnabled"), Out.bNaniteEnabled);
		if (Out.LocalBoundsCm.IsValid)
		{
			const FVector Sz = Out.LocalBoundsCm.GetSize();
			Root->SetStringField(TEXT("sizeCm"), FString::Printf(TEXT("%.1f x %.1f x %.1f"), Sz.X, Sz.Y, Sz.Z));
		}
		TSharedRef<TJsonWriter<>> Writer = TJsonWriterFactory<>::Create(&Out.SummaryJson);
		FJsonSerializer::Serialize(Root, Writer);

		Out.SummaryLog = FString::Printf(
			TEXT("[AgentDataOptics — AssetInspect] %s (%s) | Valid=%s Verts=%d Tris=%d LODs=%d Strands=%d Bones=%d MatSlots=%d FallbackSlots=%d Nanite=%s"),
			*TargetAsset->GetName(),
			*Out.AssetClass,
			Out.bValid ? TEXT("YES") : TEXT("NO"),
			Out.VertexCount,
			Out.TriangleCount,
			Out.LodCount,
			Out.StrandCount,
			Out.BoneNames.Num(),
			Out.MaterialSlotNames.Num(),
			Out.FallbackMaterialSlotNames.Num(),
			Out.bNaniteEnabled ? TEXT("YES") : TEXT("NO"));

		return Out;
	}

	FDiagnosticViewsReport RenderAssetDiagnosticViews(
		UObject* TargetAssetOrActor,
		const FString& OutputDirectory,
		int32 Resolution)
	{
		FDiagnosticViewsReport Result;
		if (!TargetAssetOrActor)
		{
			Result.SummaryLog = TEXT("[AgentDataOptics — DiagnosticViews] Failed: TargetAssetOrActor is null.");
			return Result;
		}

		const int32 ClampedRes = FMath::Clamp(Resolution, 128, 1024);
		FGCObjectScopeGuard TargetGuard(TargetAssetOrActor);

		TUniquePtr<FPreviewScene> TransientScene;
		TArray<UPrimitiveComponent*> Comps;
		UWorld* EvalWorld = nullptr;

		if (AActor* Actor = Cast<AActor>(TargetAssetOrActor))
		{
			EvalWorld = Actor->GetWorld();
			TInlineComponentArray<UPrimitiveComponent*> AllPrims(Actor);
			for (UPrimitiveComponent* Prim : AllPrims)
			{
				if (!Prim || !Prim->IsRegistered() || !static_cast<const USceneComponent*>(Prim)->IsVisible()) continue;
				if (Prim->bHiddenInSceneCapture || !Prim->bRenderInMainPass) continue;
				if (Prim->ComponentHasTag(TEXT("ADO_Ignore")) || Prim->ComponentHasTag(TEXT("PP_Internal_IKRetargetSource"))) continue;
				if (TopologyAuditInternal::IsIsmPoolManagedComponent(Prim)) continue;
				bool bSupported = false;
				if (const USkinnedMeshComponent* Sk = Cast<USkinnedMeshComponent>(Prim)) bSupported = (Sk->GetSkinnedAsset() != nullptr);
				else if (const UStaticMeshComponent* SM = Cast<UStaticMeshComponent>(Prim)) bSupported = (SM->GetStaticMesh() != nullptr);
				else if (const UDynamicMeshComponent* DM = Cast<UDynamicMeshComponent>(Prim)) bSupported = (DM->GetMesh() != nullptr && DM->GetMesh()->TriangleCount() > 0);
#if ADO_WITH_GEOMETRY_COLLECTION
				else if (const UGeometryCollectionComponent* GC = Cast<UGeometryCollectionComponent>(Prim)) bSupported = (GC->GetRestCollection() != nullptr);
#endif
				if (bSupported) Comps.Add(Prim);
			}
		}
		else if (UPrimitiveComponent* Prim = Cast<UPrimitiveComponent>(TargetAssetOrActor))
		{
			EvalWorld = Prim->GetWorld();
			Comps.Add(Prim);
		}
		else if (USkeletalMesh* SkelMesh = Cast<USkeletalMesh>(TargetAssetOrActor))
		{
			FPreviewScene::ConstructionValues CV; CV.SetTransactional(false); CV.SetCreatePhysicsScene(false);
			TransientScene = MakeUnique<FPreviewScene>(CV);
			EvalWorld = TransientScene->GetWorld();
			USkeletalMeshComponent* Comp = NewObject<USkeletalMeshComponent>(GetTransientPackage(), NAME_None, RF_Transient);
			Comp->SetSkeletalMesh(SkelMesh);
			TransientScene->AddComponent(Comp, FTransform::Identity);
			Comp->InitAnim(true);
			Comp->RefreshBoneTransforms();
			Comps.Add(Comp);
		}
		else if (UStaticMesh* StaticMesh = Cast<UStaticMesh>(TargetAssetOrActor))
		{
			FPreviewScene::ConstructionValues CV; CV.SetTransactional(false); CV.SetCreatePhysicsScene(false);
			TransientScene = MakeUnique<FPreviewScene>(CV);
			EvalWorld = TransientScene->GetWorld();
			UStaticMeshComponent* Comp = NewObject<UStaticMeshComponent>(GetTransientPackage(), NAME_None, RF_Transient);
			Comp->SetStaticMesh(StaticMesh);
			TransientScene->AddComponent(Comp, FTransform::Identity);
			Comps.Add(Comp);
		}
		else if (USkinnedAsset* SkinnedCloth = Cast<USkinnedAsset>(TargetAssetOrActor))
		{
			FPreviewScene::ConstructionValues CV; CV.SetTransactional(false); CV.SetCreatePhysicsScene(false);
			TransientScene = MakeUnique<FPreviewScene>(CV);
			EvalWorld = TransientScene->GetWorld();
			if (USkinnedMeshComponent* Comp = SpawnTransientChaosClothComponent(SkinnedCloth, *TransientScene))
			{
				Comps.Add(Comp);
			}
		}
#if ADO_WITH_GEOMETRY_COLLECTION
		else if (UGeometryCollection* GCAsset = Cast<UGeometryCollection>(TargetAssetOrActor))
		{
			FPreviewScene::ConstructionValues CV; CV.SetTransactional(false); CV.SetCreatePhysicsScene(false);
			TransientScene = MakeUnique<FPreviewScene>(CV);
			EvalWorld = TransientScene->GetWorld();
			if (AActor* Host = EvalWorld ? EvalWorld->SpawnActor<AActor>() : nullptr)
			{
				UGeometryCollectionComponent* Comp = NewObject<UGeometryCollectionComponent>(Host);
				Comp->SetRestCollection(GCAsset);
				Host->SetRootComponent(Comp);
				Comp->RegisterComponent();
				Comps.Add(Comp);
			}
		}
#endif

		if (Comps.Num() == 0)
		{
			Result.SummaryLog = FString::Printf(TEXT("[AgentDataOptics — DiagnosticViews] %s: No renderable mesh components found."), *TargetAssetOrActor->GetName());
			return Result;
		}

		SortComponentsBodyFaceFirst(Comps);
		FCaptureSession Session(EvalWorld, ClampedRes);
		Result.bUsedHardwareRhi = Session.HasHardwareRhi();
		Session.PrepareFrameForComponents(Comps);

		TArray<const FActualGpuMeshReadbackData*> Geoms;
		FBox Bounds(ForceInit);
		for (UPrimitiveComponent* C : Comps)
		{
			const FActualGpuMeshReadbackData* G = Session.GetOrReadGeometry(C);
			Geoms.Add(G);
			if (G)
			{
				for (int32 i = 0; i < G->WorldPositions.Num(); ++i)
				{
					if ((!G->ValidSectionVertexMask.IsValidIndex(i) || G->ValidSectionVertexMask[i]) && !G->WorldPositions[i].ContainsNaN())
					{
						Bounds += G->WorldPositions[i];
					}
				}
			}
			else if (C->Bounds.SphereRadius > UE_SMALL_NUMBER && !C->Bounds.ContainsNaN())
			{
				Bounds += C->Bounds.GetBox();
			}
		}
		if (!Bounds.IsValid)
		{
			Result.SummaryLog = TEXT("[AgentDataOptics — DiagnosticViews] Invalid mesh bounds.");
			return Result;
		}

		FVector UpAxis = FVector::UpVector;
		FVector LateralAxis = FVector::ForwardVector;
		FVector ForwardAxis = FVector::RightVector;
		FIntrinsicCharacterFrame CharFrame;
		bool bHasIntrinsicFrame = false;
		if (const AActor* TargetAct = Cast<AActor>(TargetAssetOrActor))
		{
			CharFrame = DeriveActorLookdevFrame(TargetAct);
			bHasIntrinsicFrame = true;
		}
		for (UPrimitiveComponent* C : Comps)
		{
			if (const USkinnedMeshComponent* SkelC = Cast<USkinnedMeshComponent>(C); IsValid(SkelC) && SkelC->GetSkinnedAsset())
			{
				const FIntrinsicCharacterFrame Cand = DeriveIntrinsicCharacterFrame(SkelC, /*bAllowRefPoseFallback=*/true);
				if (Cand.bDerivedFromSkeleton && (!bHasIntrinsicFrame || !CharFrame.bDerivedFromSkeleton || (Cand.bPolarityVerified && !CharFrame.bPolarityVerified)))
				{
					CharFrame = Cand;
					bHasIntrinsicFrame = true;
				}
			}
		}
		if (bHasIntrinsicFrame)
		{
			UpAxis = CharFrame.UpAxis;
			LateralAxis = CharFrame.LeftAxis;
			ForwardAxis = CharFrame.FwdAxis;
		}
		else
		{
			const FTransform BaseXf = Comps[0]->GetComponentTransform();
			const double DetSign = (BaseXf.GetDeterminant() < 0.0) ? -1.0 : 1.0;
			const double UpSign = (BaseXf.TransformVector(FVector::UpVector).Z < 0.0) ? -1.0 : 1.0;
			const double Handedness = DetSign * UpSign;
			FVector Lat = BaseXf.TransformVector(FVector::ForwardVector);
			Lat.Z = 0.0;
			if (!Lat.Normalize())
			{
				FVector Fwd = BaseXf.TransformVector(FVector::RightVector);
				Fwd.Z = 0.0;
				Lat = Fwd.Normalize() ? (FVector::CrossProduct(Fwd, UpAxis) * Handedness).GetSafeNormal() : FVector::ForwardVector;
			}
			LateralAxis = Lat;
			ForwardAxis = (FVector::CrossProduct(UpAxis, LateralAxis) * Handedness).GetSafeNormal();
			if (ForwardAxis.IsNearlyZero()) ForwardAxis = FVector::RightVector;
		}

		TArray<const FActualGpuMeshReadbackData*> PureTranslucentGeoms;
		TArray<const FActualGpuMeshReadbackData*> MixedTranslucentGeoms;
		for (int32 gi = 0; gi < Comps.Num() && gi < Geoms.Num(); ++gi)
		{
			if (IsValid(Comps[gi]) && Geoms[gi] && Geoms[gi]->Indices.Num() >= 3 && DoesComponentUseAnyTranslucentMaterial(Comps[gi]))
			{
				(IsComponentPurelyTranslucentMaterial(Comps[gi]) ? PureTranslucentGeoms : MixedTranslucentGeoms).Add(Geoms[gi]);
			}
		}

		const FVector Center = Bounds.GetCenter();
		const FVector Size = Bounds.GetSize();
		const float MaxSpan = static_cast<float>(FMath::Max3(Size.X, Size.Y, Size.Z));
		const float OrthoWidth = FMath::Max(MaxSpan * 1.18f, 20.0f);
		const float CamDist = FMath::Max(MaxSpan * 2.5f, 120.0f);

		const FString CleanAssetName = ObjectTools::SanitizeObjectName(TargetAssetOrActor->GetName());
		const FString BaseDir = OutputDirectory.IsEmpty()
			? (FPaths::ProjectSavedDir() / TEXT("AgentDataOptics/DiagnosticViews") / CleanAssetName)
			: FPaths::ConvertRelativePathToFull(OutputDirectory);
		IFileManager::Get().MakeDirectory(*BaseDir, true);

		struct FViewDef
		{
			const TCHAR* Name;
			FVector OutDir;
			FString* OutPath;
		};
		const FViewDef Views[4] = {
			{ TEXT("Front"),        ForwardAxis,                                                         &Result.FrontPngPath },
			{ TEXT("Right"),        -LateralAxis,                                                        &Result.RightPngPath },
			{ TEXT("Back"),         -ForwardAxis,                                                        &Result.BackPngPath },
			{ TEXT("ThreeQuarter"), (ForwardAxis * 0.7071 + LateralAxis * 0.5736 + UpAxis * 0.2588).GetSafeNormal(), &Result.ThreeQuarterPngPath }
		};

		const int32 EffectiveRes = Session.HasHardwareRhi() ? Session.GetResolution() : ClampedRes;
		TSharedRef<FJsonObject> MetaJson = MakeShared<FJsonObject>();
		MetaJson->SetNumberField(TEXT("resolution"), EffectiveRes);
		MetaJson->SetBoolField(TEXT("usedHardwareRhi"), Result.bUsedHardwareRhi);

		bool bAllSaved = true;
		for (const FViewDef& V : Views)
		{
			const FVector CamLoc = Center + V.OutDir * CamDist;
			const FRotator CamRot = FRotationMatrix::MakeFromXZ(-V.OutDir, UpAxis).Rotator();

			FAovFrame Frame;
			bool bUsedGpuForView = false;
			bool bCapturedFrame = false;
			const float ViewMaxValidDepth = CamDist + MaxSpan * 2.0f;
			if (Session.HasHardwareRhi())
			{
				bCapturedFrame = Session.CaptureAovFrame(Comps, CamLoc, CamRot, /*bOrtho=*/true, OrthoWidth, /*bBase=*/true, /*bHdr=*/true, Frame);
				bUsedGpuForView = bCapturedFrame;
				if (bCapturedFrame && PureTranslucentGeoms.Num() > 0)
				{
					MergeSoftwareTranslucentIntoAovFrame(Frame, PureTranslucentGeoms, CamLoc, CamRot, /*bOrthographic=*/true, OrthoWidth, EffectiveRes, ViewMaxValidDepth, /*bPreserveExistingHdr=*/true, nullptr, 0.0f);
				}
				if (bCapturedFrame && MixedTranslucentGeoms.Num() > 0)
				{
					MergeSoftwareTranslucentIntoAovFrame(Frame, MixedTranslucentGeoms, CamLoc, CamRot, /*bOrthographic=*/true, OrthoWidth, EffectiveRes, ViewMaxValidDepth, /*bPreserveExistingHdr=*/true, nullptr, 0.25f);
				}
				if (bCapturedFrame && Geoms.Num() > 0)
				{
					bool bAnyFg = false;
					for (const FLinearColor& D : Frame.DepthPixels)
					{
						if (FMath::IsFinite(D.R) && D.R > 0.5f && D.R < ViewMaxValidDepth)
						{
							bAnyFg = true;
							break;
						}
					}
					if (!bAnyFg)
					{
						FCaptureSession::SoftwareRasterizeAovFrame(Geoms, CamLoc, CamRot, /*bOrtho=*/true, OrthoWidth, EffectiveRes, Frame);
						bUsedGpuForView = false;
					}
				}
			}
			if (!bCapturedFrame)
			{
				FCaptureSession::SoftwareRasterizeAovFrame(Geoms, CamLoc, CamRot, /*bOrtho=*/true, OrthoWidth, EffectiveRes, Frame);
				bCapturedFrame = (Frame.Width > 0 && Frame.Height > 0 && Frame.DepthPixels.Num() == Frame.Width * Frame.Height);
				bUsedGpuForView = false;
			}

			const FRotationMatrix Basis(CamRot);
			TArray<FColor> Pixels;
			TopologyAuditInternal::RenderAovToSrgbColorBuffer(
				Frame,
				Basis.GetScaledAxis(EAxis::X),
				Basis.GetScaledAxis(EAxis::Y),
				Basis.GetScaledAxis(EAxis::Z),
				bUsedGpuForView,
				Pixels,
				CamDist + MaxSpan * 2.0f);

			const FString FilePath = FPaths::ConvertRelativePathToFull(FPaths::Combine(BaseDir, FString::Printf(TEXT("%s.png"), V.Name)));
			if (bCapturedFrame && Frame.Width > 0 && Frame.Height > 0 && SaveColorBufferToPng(FilePath, Frame.Width, Frame.Height, Pixels))
			{
				*V.OutPath = FilePath;
			}
			else
			{
				bAllSaved = false;
			}

			TSharedRef<FJsonObject> ViewObj = MakeShared<FJsonObject>();
			ViewObj->SetStringField(TEXT("file"), FilePath);
			ViewObj->SetNumberField(TEXT("orthoWidthCm"), OrthoWidth);
			MetaJson->SetObjectField(V.Name, ViewObj);
		}

		TSharedRef<TJsonWriter<>> Writer = TJsonWriterFactory<>::Create(&Result.CameraMetadataJson);
		FJsonSerializer::Serialize(MetaJson, Writer);

		Result.bSuccess = bAllSaved;
		Result.SummaryLog = FString::Printf(
			TEXT("[AgentDataOptics — DiagnosticViews] %s (%s, RHI=%s, %dx%d) -> %s"),
			*TargetAssetOrActor->GetName(),
			Result.bSuccess ? TEXT("OK") : TEXT("FAIL"),
			Result.bUsedHardwareRhi ? TEXT("GPU") : TEXT("CPU"),
			ClampedRes, ClampedRes,
			*BaseDir);
		return Result;
	}
}

#endif // ADO_WITH_TOPOLOGY_AUDIT
