// Copyright 2026 Solarian Industries LLC. All Rights Reserved.
// Pure-C++ Skeletal LOD Pose Parity & MetaHuman Breast/Pectoral LOD AutoFix slice (ZERO UHT macros).
// Diagnoses and fixes UE 5.9 MetaHuman Known Issue:
//   "Breast Geometry Level Differs Across LODs During Animation" (companion to upstream PR #15585).

#pragma once

#include "CoreMinimal.h"
#include "ADO/ADO_Config.h"
#include "ADO/ADO_Types.h"

#ifndef ADO_WITH_LOD_POSE_PARITY
	#define ADO_WITH_LOD_POSE_PARITY 1
#endif

#if ADO_WITH_LOD_POSE_PARITY

class UAnimSequenceBase;
class USkeletalMeshComponent;

namespace ADO_NS
{
	struct FLodBoneDriftSample
	{
		int32 LodIndex = 0;
		FString BoneName;
		bool bBonePresentInLod = false;
		bool bListedInBonesToRemove = false;
		int32 WeightedVertexCountInLod = 0;
		float DeltaVsLod0Mm = 0.0f;
		float VerticalDeltaVsLod0Mm = 0.0f;
		FVector RelativePosToRefBoneCm = FVector::ZeroVector;
	};

	struct FSkeletalLodPoseParityReport
	{
		FString MeshName;
		FString ReferenceBoneName;
		int32 NumLods = 0;
		bool bPassed = false;
		bool bUsedHardwareRhi = false;
		int32 WorstLodIndex = 0;
		float MaxBoneDriftMm = 0.0f;
		float MaxVerticalDriftMm = 0.0f;
		FString WorstBoneName;
		TArray<FString> StrippedBoneNames;
		TArray<FString> WeightDroppedLodsSummary;
		/** True when LOD 0 has an active GPU UMeshDeformer that drops off at a coarser LOD (MeshDeformerDropOffLod). */
		bool bDetectedMeshDeformerLodDropOff = false;
		/** First LOD index (> 0) where an active LOD-0 GPU UMeshDeformer stops running (-1 if none). */
		int32 MeshDeformerDropOffLod = -1;
		TArray<FString> FailureCodes;
		TArray<FLodBoneDriftSample> Samples;
		FString DiagnosticStripPngPath;
		FString SummaryLog;
	};

	struct FMetaHumanBreastLodFixReport
	{
		bool bSuccess = false;
		bool bClonedLocalLodSettings = false;
		int32 RestoredBonesInLodInfoCount = 0;
		int32 TransferredSkinWeightLodCount = 0;
		int32 TransferredSkinWeightVertexCount = 0;
		bool bPatchedLodSyncMapping = false;
		bool bClampedHigherLodScreenSizes = false;
		int32 RecommendedMaxStockRigLogicLod = 1;
		FString SummaryLog;
	};

	/**
	 * Sweeps LOD 0..N-1 on TargetComponent (optionally evaluating OptionalAnimationAsset at SampleTimeSec)
	 * and measures both runtime bone pose drift (mm, relative to ReferenceBoneName such as spine_04 so rigid
	 * locomotion is factored out) AND offline LOD skin-weight / BonesToRemove parity for corrective joints
	 * (defaults to MetaHuman pectoral/torso correctives: clavicle_pec_l, clavicle_pec_r,
	 * spine_04_latissimus_l, spine_04_latissimus_r).
	 *
	 * Failure codes:
	 *   - LOD_PARITY_INVALID_COMPONENT
	 *   - LOD_PARITY_NO_AUDITED_BONES (no requested or fallback corrective bones exist on the skeleton)
	 *   - METAHUMAN_BREAST_LOD_POSE_DRIFT (clavicle_pec_l/r drift > MaxAllowedDriftMm across LODs)
	 *   - METAHUMAN_BREAST_LOD_WEIGHTS_DROPPED (clavicle_pec_l/r skin weights missing on LOD >= 2)
	 *   - SKELETAL_LOD_BONE_STRIPPED (audited bone present in LOD0 but stripped at a higher LOD)
	 *   - SKELETAL_LOD_CORRECTIVE_DRIFT (non-pectoral audited bone drift > MaxAllowedDriftMm)
	 */
	ADO_API FSkeletalLodPoseParityReport AuditSkeletalMeshLodPoseParity(
		USkeletalMeshComponent* TargetComponent,
		UAnimSequenceBase* OptionalAnimationAsset = nullptr,
		float SampleTimeSec = 0.0f,
		const TArray<FName>& OptionalBonesToAudit = TArray<FName>(),
		FName ReferenceBoneName = FName(TEXT("spine_04")),
		float MaxAllowedDriftMm = 3.0f,
		const FString& OptionalDiagnosticStripPngPath = TEXT(""),
		int32 Resolution = 384);

	/**
	 * Stock-UE-5.9 Native C++ One-Call Workaround for MetaHuman Breast LOD Drift (PR #15585):
	 *   1. Removes clavicle_pec_l, clavicle_pec_r, spine_04_latissimus_l, spine_04_latissimus_r (and any
	 *      extra requested bones) from BonesToRemove across LOD 1..N-1 on a mesh-local clone of LODSettings
	 *      (never mutates shared /MetaHumanCharacter/ engine templates).
	 *   2. Transfers LOD 0 pectoral skin weights onto LOD 2..N-1 vertices via nearest-vertex 3D projection
	 *      on FMeshDescription so LOD 2/3 breasts deform identically under pectoral bone / PhysicsDirector SBP motion.
	 *   3. When bClampStockRigLogicLodSyncToLod1 = true, patches any ULODSyncComponent on TargetComponent's
	 *      owner (via reflection, zero plugin dependency) so global MetaHuman LOD 0..7 maps Body to LOD 0..1
	 *      (avoiding stock UE 5.9 RigLogic's LOD 2+ variable-joint drop) and optionally adjusts higher-LOD
	 *      ScreenSize thresholds on standalone body meshes without a LODSyncComponent.
	 * Only saves modified packages to disk when bSaveModifiedAssets = true.
	 */
	ADO_API FMetaHumanBreastLodFixReport AutoFixMetaHumanBreastLodParity(
		USkeletalMeshComponent* TargetComponent,
		bool bRestorePectoralBonesInLodSettings = true,
		bool bTransferLod0PectoralSkinWeights = true,
		bool bClampStockRigLogicLodSyncToLod1 = true,
		float MaxSkinWeightTransferRadiusCm = 2.0f,
		bool bSaveModifiedAssets = false);
}

#endif // ADO_WITH_LOD_POSE_PARITY
