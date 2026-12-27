// Copyright 2026 Solarian Industries LLC. All Rights Reserved.
// Pure-C++ AnimBlueprint, Linked PostProcess Pin-Clobber, RBF / UPoseAsset ROM Liveness,
// Retarget-Mode Starvation, Twist-Bone Candy-Wrapper & Shoulder-Girdle Plunge Optics Lens
// (ZERO UHT macros, ZERO AnimGraph / RigLogic / ControlRig link dependencies, vendor-safe via ADO_NS / ADO_API).

#pragma once

#include "CoreMinimal.h"
#include "ADO/ADO_Config.h"

#ifndef ADO_WITH_ANIM_PIPELINE_OPTICS
	#define ADO_WITH_ANIM_PIPELINE_OPTICS 1
#endif

#if ADO_WITH_ANIM_PIPELINE_OPTICS

class UObject;
class UPoseAsset;

namespace ADO_NS
{
	struct FAnimPipelineOpticsConfig
	{
		/** Optional explicit UPoseAsset to include in RBF/corrective ROM liveness & retarget-starvation checks. */
		UPoseAsset* OptionalPoseAsset = nullptr;

		/** When true and a live USkeletalMeshComponent is supplied, runs a non-destructive 140-deg synthetic limb ROM sweep (restored on exit) to test corrective liveness. */
		bool bRunSyntheticRomSweep = true;

		/** Maximum allowed axial counter-rotation twist jump (deg) between a limb bone and its twist helper before flagging ANIM_TWIST_BONE_COUNTER_ROTATION_COLLAPSE (default 105.0 deg). */
		float MaxAllowedTwistBoneCounterRotDeg = 105.0f;

		/** Maximum allowed downward shoulder-girdle / clavicle plunge ratio relative to torso height vs RefSkeleton bind pose before flagging ANIM_SHOULDER_GIRDLE_PLUNGE_OR_PEC_SKEW (default 0.045 == ~4.5% of torso length). */
		float MaxAllowedShoulderPlungeTorsoRatio = 0.045f;

		/** Maximum allowed bilateral pectoral helper asymmetry (mm) in symmetric bind/idle pose before flagging ANIM_SHOULDER_GIRDLE_PLUNGE_OR_PEC_SKEW (default 12.0 mm). */
		float MaxAllowedBilateralPecSkewMm = 12.0f;

		/** Optional output path for a pure-C++ 4-panel skeletal & linked-graph diagnostic PNG. */
		FString OptionalDiagnosticStripPngPath;

		/** Per-panel square pixel resolution for the diagnostic strip PNG (default 384). */
		int32 StripResolution = 384;
	};

	struct FAnimPipelineOpticsReport
	{
		bool bPassed = false;
		FString TargetName;
		FString MainAnimClassName;
		FString PostProcessAnimClassName;

		/** Primary failure code (or NONE): ANIM_PIPELINE_INVALID_TARGET, ANIM_POSTPROCESS_SKELETON_MISMATCH, ANIM_LINKED_GRAPH_CDO_ZERO_PIN_CLOBBER, ANIM_SKELETON_RETARGET_STARVES_CORRECTIVE_TRANSLATION, ANIM_CORRECTIVE_RBF_OR_POSE_DEAD_IN_ROM, ANIM_TWIST_BONE_COUNTER_ROTATION_COLLAPSE, ANIM_SHOULDER_GIRDLE_PLUNGE_OR_PEC_SKEW. */
		FString FailureCode = TEXT("NONE");
		TArray<FString> FailureCodes;

		bool bHasMainAnimInstance = false;
		bool bHasPostProcessAnimBlueprint = false;
		bool bPostProcessInstanceActive = false;
		bool bPostProcessSkeletonMismatch = false;

		int32 InspectedAnimNodeCount = 0;
		int32 InspectedLinkedGraphNodeCount = 0;

		/** Exposed linked-graph pins where UE 5.9 FCustomPropertyOptionalPinManager zeroed a non-zero sub-instance CDO default (e.g. bEnableBodyCorrectives=false). */
		int32 ClobberedLinkedGraphPinCount = 0;
		TArray<FString> ClobberedLinkedGraphPins;

		/** Corrective/helper bones whose USkeleton BoneTree uses EBoneTranslationRetargetingMode::Skeleton while driven by additive/PoseAsset translations. */
		int32 StarvedSkeletonRetargetBoneCount = 0;
		TArray<FString> StarvedSkeletonRetargetBoneNames;

		int32 DiscoveredPoseAssetCount = 0;
		int32 TotalCorrectivePoseCount = 0;
		int32 ActiveCorrectivePoseCountInRom = 0;
		float MaxCorrectiveRomDisplacementMm = 0.0f;

		/** Peak axial twist counter-rotation jump (deg) across upperarm/lowerarm/thigh twist chains. */
		float MaxTwistBoneCounterRotDeg = 0.0f;
		FString WorstTwistBonePair;

		/** Downward clavicle/shoulder-girdle vertical plunge (mm and torso-normalized ratio) relative to neck_01 vs bind RefSkeleton ("giraffe neck" even when neck_01->head length == 1.00x). */
		float ShoulderGirdleVerticalPlungeMm = 0.0f;
		float ShoulderGirdlePlungeTorsoRatio = 0.0f;
		float NeckSegmentLengthRatio = 1.0f;
		float BilateralPecAsymmetryMm = 0.0f;

		FString DiagnosticStripPngPath;
		FString SummaryLog;
	};

	/**
	 * Audits a USkeletalMeshComponent, USkeletalMesh, or AActor's animation & corrective pipeline via zero-link reflection:
	 * traverses AnimScriptInstance, PostProcessAnimInstance, and FAnimNode_CustomProperty / FAnimNode_LinkedAnimGraph nodes
	 * to catch UE 5.9 CDO zero-pin clobbering, PostProcess USkeleton mismatches, EBoneTranslationRetargetingMode::Skeleton
	 * corrective translation starvation, dead RBF/UPoseAsset correctives across a 140-deg synthetic ROM sweep, limb twist
	 * candy-wrapper counter-rotation, and shoulder-girdle clavicle plunge ("giraffe neck" at 1.00x neck bone length).
	 */
	ADO_API FAnimPipelineOpticsReport AuditAnimBlueprintAndCorrectivePipelineOptics(
		UObject* TargetActorMeshOrComponent,
		const FAnimPipelineOpticsConfig& Config = FAnimPipelineOpticsConfig());
}

#endif // ADO_WITH_ANIM_PIPELINE_OPTICS
