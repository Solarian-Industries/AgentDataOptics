// Copyright 2026 Solarian Industries LLC. All Rights Reserved.
// Pure-C++ Skeletal Skin-Weight Contamination & 3-Stage Deformation Attribution Data Optics slice
// (ZERO UHT macros, ZERO extra UE plugin dependencies, vendor-safe under ADO_NS).
//
// Isolates mesh deformation defects (armpit bat-wings, wrist cuff spikes, inner-thigh webbing,
// accordion folds, V-neck splits, or cloth/deformer blowups) across three deterministic stages:
//   Stage A (RestPose)              -> baked/refitted bind-pose geometry defects before skinning
//   Stage B (PosedLBS)              -> pure CPU linear-blend skinning under live/anim/synthetic stress poses
//   Stage C (LiveGPU / Sim VRAM)    -> live GPU SkinCache / Chaos Cloth / MeshDeformer / MorphTarget output
// Paired with cross-region skin-weight contamination detection (both co-weighted disjoint bone pairs
// and 3D bone-capsule spatial host mismatches) and a 4-panel pure-C++ orthographic diagnostic strip PNG.

#pragma once

#include "CoreMinimal.h"
#include "ADO/ADO_Config.h"
#include "ADO/ADO_Types.h"

#ifndef ADO_WITH_SKIN_WEIGHT_OPTICS
	#define ADO_WITH_SKIN_WEIGHT_OPTICS 1
#endif

#if ADO_WITH_SKIN_WEIGHT_OPTICS

class UObject;
class UAnimSequenceBase;

namespace ADO_NS
{
	struct FSkinWeightLeakOffender
	{
		FString HostBoneName;
		FString HostRegion;
		FString LeakedBoneName;
		FString LeakedRegion;
		int32 AffectedVertexCount = 0;
		float MaxLeakedWeight = 0.0f;
		float MeanLeakedWeight = 0.0f;
		FVector CentroidCm = FVector::ZeroVector;
		bool bVerifiedByPoseStrain = false;
		float PeakPoseStretchRatio = 1.0f;
	};

	struct FDeformationStageMetrics
	{
		bool bEvaluated = false;
		FString StageLabel;
		int32 EvaluatedVertexCount = 0;
		int32 EvaluatedTriangleCount = 0;
		int32 FoldedOrInvertedTriangleCount = 0;
		float MaxEdgeStretchRatio = 1.0f;
		float P99EdgeStretchRatio = 1.0f;
		float MinEdgeCompressionRatio = 1.0f;
		int32 StretchedEdgeCount = 0;
		float MaxDihedralCreaseDeg = 0.0f;
		int32 SharpCreaseEdgeCount = 0;
		FVector WorstDefectLocationCm = FVector::ZeroVector;
		FString WorstDefectBonePair;
	};

	struct FSkinWeightOpticsConfig
	{
		int32 ActiveLOD = 0;
		bool bRunSyntheticStressPoses = true;
		float SampleTimeSec = 0.0f;
		// Minimum cross-region influence weight (0..1) considered a skin-weight leak.
		float MinLeakWeight = 0.05f;
		// Edge stretch ratio (L_stage / L_rest) above which an edge is flagged as abnormally stretched.
		float MaxAllowedEdgeStretchRatio = 1.65f;
		// UV-seam-safe interior dihedral angle (deg) above which a fold/crease edge is flagged.
		float MaxAllowedDihedralCreaseDeg = 115.0f;
		// Maximum folded/inverted triangles permitted before flagging a stage defect.
		int32 MaxAllowedFoldedTriangles = 0;
		int32 StripResolution = 384;
		FString OptionalDiagnosticStripPngPath;
	};

	struct FSkinWeightOpticsReport
	{
		bool bPassed = false;
		bool bUsedHardwareRhi = false;
		FString TargetName;
		int32 EvaluatedLod = 0;
		/** CLEAN, STAGE_A_REST_POSE, STAGE_B_LBS_SKIN_WEIGHTS, STAGE_C_CLOTH_OR_DEFORMER, or INVALID_INPUT. */
		FString PrimaryDefectStage;
		FString FailureCode;
		TArray<FString> FailureCodes;

		int32 TotalVertexCount = 0;
		int32 TotalTriangleCount = 0;
		int32 BoneCount = 0;
		int32 MaxInfluencesPerVertex = 0;

		int32 ZeroOrUnnormalizedVertexCount = 0;
		int32 CrossRegionLeakVertexCount = 0;
		float MaxLeakedCrossRegionWeight = 0.0f;
		float MaxHelperBoneScaleDivergence = 0.0f;
		int32 HelperBoneScaleBuckleCount = 0;
		FString WorstHelperBoneScalePair;
		TArray<FSkinWeightLeakOffender> TopBonePairOffenders;

		FDeformationStageMetrics StageA_RestPose;
		FDeformationStageMetrics StageB_PosedLbs;
		FDeformationStageMetrics StageC_LiveGpuOrSim;
		TArray<FString> EvaluatedPoseNames;

		FString DiagnosticStripPngPath;
		FString SummaryJson;
		FString SummaryLog;
	};

	/**
	 * Audits skeletal skin-weight contamination and attributes mesh deformation anomalies across
	 * Stage A (RestPose), Stage B (PosedLBS via live pose / animation / skeleton-derived synthetic stress poses),
	 * and Stage C (Live GPU VRAM / Chaos Cloth / MeshDeformer / MorphTarget when a USkinnedMeshComponent is provided).
	 * Runs cleanly in both Live GPU and headless -NullRHI modes.
	 */
	ADO_API FSkinWeightOpticsReport AuditSkeletalSkinWeightsAndDeformationStages(
		UObject* TargetMeshOrComponent,
		UAnimSequenceBase* OptionalAnimationAsset = nullptr,
		const FSkinWeightOpticsConfig& Config = FSkinWeightOpticsConfig());
}

#endif // ADO_WITH_SKIN_WEIGHT_OPTICS
