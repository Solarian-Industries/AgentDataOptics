// Copyright 2026 Solarian Industries LLC. All Rights Reserved.
// Pure-C++ Stage-0 Mesh & Garment Topology Onboarding Audit, Raw Asset Topology Inspector,
// and 4-View Orthographic Asset Diagnostic Renderer (ZERO UHT macros, vendor-safe).

#pragma once

#include "CoreMinimal.h"
#include "ADO/ADO_Config.h"
#include "ADO/ADO_Types.h"

#ifndef ADO_WITH_TOPOLOGY_AUDIT
	#define ADO_WITH_TOPOLOGY_AUDIT 1
#endif

#if ADO_WITH_TOPOLOGY_AUDIT

class UObject;
class USkeletalMesh;

namespace ADO_NS
{
	/**
	 * Read-only Stage-0 onboarding topology health report for any USkeletalMesh or UStaticMesh
	 * (optionally checked against a reference body mesh and companion modular head mesh).
	 * Catches double-walled inner linings, unwelded sewing-panel seams, degenerate/sliver triangles,
	 * unstructured Delaunay asymmetry, sharp boxy creases, isolated spike vertices, coarse apex density,
	 * initial body penetration, split-body open-collar voids, collapsed UV0, Nanite flags, and aggressive LODs.
	 */
	struct FMeshTopologyAuditReport
	{
		bool bSuccess = false;
		bool bPassed = false;
		FString AssetPath;
		/** "Clean", "AuditWarnings", "NeedsRepair", or "Invalid". */
		FString OverallGrade;
		FString FailureCode;
		int32 TotalVertices = 0;
		int32 TotalTriangles = 0;
		int32 LodCount = 0;
		bool bIsDoubleWalledMesh = false;
		int32 DoubleWallInnerVertCount = 0;
		float EstimatedWallThicknessCm = 0.0f;
		/** Raw 1-manifold open boundary edges (TriCount == 1) on the full welded LOD0 mesh (0 on watertight double-walled garments). */
		int32 RawOpenBoundaryEdgeCount = 0;
		/** Welded edges forming watertight double-wall 155..180 deg fold rims or beveled outer-to-inner shell transitions (collars, V-necks, cuffs, rolled hems). */
		int32 WatertightFoldRimEdgeCount = 0;
		/** Connected edge-loop count across WatertightFoldRimEdgeCount (e.g. collar + 2 cuffs + bottom hem). */
		int32 WatertightFoldRimLoopCount = 0;
		/** True when a double-walled mesh closes its openings along watertight folded rims rather than raw 1-manifold open edges. */
		bool bHasWatertightFoldedRims = false;
		/** Fraction [0..1] of total mesh vertices belonging to the outer shell (1.0 single-walled; ~0.50 full double-walled). */
		float OuterShellVertexRatio = 1.0f;
		int32 UnweldedPanelSeamVertCount = 0;
		int32 DegenerateOrSliverTriCount = 0;
		float OuterMedianEdgeLengthCm = 0.0f;
		float OuterP95EdgeLengthCm = 0.0f;
		float OuterMaxEdgeLengthCm = 0.0f;
		float BilateralAsymmetryRatio = 0.0f;
		bool bIsUnstructuredDelaunay = false;
		int32 SharpOuterCreaseEdgeCount = 0;
		float MaxOuterDihedralDeg = 0.0f;
		bool bHasBoxyAuthoredCreases = false;
		int32 IsolatedSpikeVertCount = 0;
		float ApexZoneMaxEdgeCm = 0.0f;
		bool bCoarseBustOrApexMesh = false;
		int32 InitialPenetrationVertCount = 0;
		float WorstInitialPenetrationMm = 0.0f;
		bool bCrossesOpenBodySplitBoundary = false;
		int32 OpenSplitExposedVertCount = 0;
		bool bHasCompanionHeadMesh = false;
		bool bHasConstantOrCollapsedUV0 = false;
		bool bHasInvertedSingleSidedWinding = false;
		int32 InvertedWindingTriCount = 0;
		bool bNaniteEnabled = false;
		bool bHasAggressiveHigherLodScreenSize = false;
		bool bHasReadOnlySkeletonBoneDesync = false;
		int32 MissingSkeletonBoneCount = 0;
		int32 ClothFactoryRejectTriCount = 0;
		bool bHasAccidentalLod0Reduction = false;
		float Lod0PercentTriangles = 1.0f;
		int32 MaxMicroTrisPer2Cm3Cell = 0;
		int32 SeamTransitionSliverTriCount = 0;
		bool bHasChaosClothLodSlotOrBoundsDesync = false;
		TArray<FString> Findings;
		FString SummaryJson;
		FString SummaryLog;
	};

	/**
	 * Direct asset-level inspection summary (no level/actor spawn required) for USkeletalMesh,
	 * UStaticMesh, UGroomAsset, UGeometryCollection, or UChaosClothAssetBase.
	 */
	struct FAssetTopologyInspection
	{
		bool bValid = false;
		FString AssetPath;
		FString AssetClass;
		FString EngineVersion;
		int32 VertexCount = 0;
		int32 TriangleCount = 0;
		int32 LodCount = 0;
		int32 StrandCount = 0;
		FBox LocalBoundsCm = FBox(ForceInit);
		TArray<FName> BoneNames;
		TArray<FName> MaterialSlotNames;
		TArray<FString> FallbackMaterialSlotNames;
		bool bHasPostProcessAnimBP = false;
		int32 BoundClothingAssetCount = 0;
		bool bNaniteEnabled = false;
		FString SummaryJson;
		FString SummaryLog;
	};

	/**
	 * 4 canonical orthographic views (Front, Right, Back, ThreeQuarter) rendered directly from a
	 * raw asset, component, or actor (hardware RHI when available, deterministic software clay under -NullRHI).
	 */
	struct FDiagnosticViewsReport
	{
		bool bSuccess = false;
		bool bUsedHardwareRhi = false;
		FString FrontPngPath;
		FString RightPngPath;
		FString BackPngPath;
		FString ThreeQuarterPngPath;
		FString CameraMetadataJson;
		FString SummaryLog;
	};

	ADO_API FMeshTopologyAuditReport AuditMeshOrGarmentTopology(
		UObject* TargetAsset,
		USkeletalMesh* OptionalReferenceBodyMesh = nullptr,
		USkeletalMesh* OptionalCompanionHeadOrBodyMesh = nullptr);

	ADO_API FAssetTopologyInspection InspectAssetTopology(UObject* TargetAsset);

	ADO_API FDiagnosticViewsReport RenderAssetDiagnosticViews(
		UObject* TargetAssetOrActor,
		const FString& OutputDirectory = TEXT(""),
		int32 Resolution = 512);
}

#endif // ADO_WITH_TOPOLOGY_AUDIT
