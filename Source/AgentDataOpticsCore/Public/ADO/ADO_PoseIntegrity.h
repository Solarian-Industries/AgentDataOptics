// Copyright 2026 Solarian Industries LLC. All Rights Reserved.
// Pure-C++ Skeletal Pose Integrity, MetaHuman Whole-Rig Head/Body Drift, UAF Editor Pose,
// and Limb/Bone Stretch Metrology + Stock-UE-5.9 AutoFix slice (ZERO UHT macros, ZERO extra plugin deps).
// Covers UE 5.9 Known Issues:
//   - Known Issue #2: UAF MetaHuman Face Deformation on Editor Drop
//   - Known Issue #3: Whole-Rig Head Pose Driven by Unmatched Body CopyPoseFromMesh
//   - Known Issue #4: ControlRig / Preview Stretched Limbs & Bone Proportions

#pragma once

#include "CoreMinimal.h"
#include "ADO/ADO_Config.h"
#include "ADO/ADO_Types.h"

#ifndef ADO_WITH_POSE_INTEGRITY
	#define ADO_WITH_POSE_INTEGRITY 1
#endif

#if ADO_WITH_POSE_INTEGRITY

class AActor;
class USkeletalMeshComponent;

namespace ADO_NS
{
	struct FMetaHumanFaceBodyPoseDriftReport
	{
		FString BodyName;
		FString FaceName;
		bool bPassed = false;
		bool bUsedHardwareRhi = false;
		bool bFaceAttachedToBody = false;
		bool bFaceRunsCopyPoseFromParent = false;
		bool bFaceRunsRigLogic = false;
		int32 SharedStructuralBoneCount = 0;
		float RefSkeletonHeadDeltaMm = 0.0f;
		float RefSkeletonHeadRotDeltaDeg = 0.0f;
		float MaxSharedRefBoneDeltaMm = 0.0f;
		FString WorstSharedRefBoneName;
		float MaxRbfDriverNeutralRotDeltaDeg = 0.0f;
		float LiveHeadShiftFromDnaRefMm = 0.0f;
		float LiveHeadRotShiftFromDnaRefDeg = 0.0f;
		float LiveHeadMatchToBodyMm = 0.0f;
		float LiveNeckShearMm = 0.0f;
		TArray<FString> FailureCodes;
		FString DiagnosticStripPngPath;
		FString SummaryLog;
	};

	struct FMetaHumanWholeRigHeadPoseFixReport
	{
		bool bSuccess = false;
		bool bDetachedFaceFromBody = false;
		bool bClearedCopyPoseMainAnimBp = false;
		bool bReinitializedFaceAnim = false;
		float BeforeHeadShiftMm = 0.0f;
		float AfterHeadShiftMm = 0.0f;
		float BeforeNeckShearMm = 0.0f;
		float AfterNeckShearMm = 0.0f;
		FString SummaryLog;
	};

	struct FUafMetaHumanEditorPoseReport
	{
		FString ActorName;
		FString BodyComponentName;
		FString FaceComponentName;
		FString UafComponentName;
		bool bPassed = false;
		bool bUsedHardwareRhi = false;
		bool bHasUafComponent = false;
		bool bFaceEnableAnimation = false;
		bool bFaceHasLegacyPostProcessAnimBp = false;
		bool bFaceHasUafPostProcessUserData = false;
		bool bFaceHasValidBoneTransform = false;
		bool bBodyHasValidBoneTransform = false;
		float FaceNeutralMaxDriftMm = 0.0f;
		float HeadNeckDesyncMm = 0.0f;
		bool bHasUnboundEditorMeshVars = false;
		bool bHasStaleOverrideVariablesPath = false;
		bool bHasMissingControlRigRefPoseSync = false;
		TArray<FString> DiagnosticNotes;
		TArray<FString> FailureCodes;
		FString SummaryLog;
	};

	struct FUafMetaHumanEditorPoseFixReport
	{
		bool bSuccess = false;
		bool bFinalizedFaceBoneTransforms = false;
		bool bFinalizedBodyBoneTransforms = false;
		bool bAlignedFaceStructuralBones = false;
		bool bBoundUafVariables = false;
		float BeforeFaceNeutralMaxDriftMm = 0.0f;
		float AfterFaceNeutralMaxDriftMm = 0.0f;
		float BeforeHeadNeckDesyncMm = 0.0f;
		float AfterHeadNeckDesyncMm = 0.0f;
		FString SummaryLog;
	};

	struct FSkeletalBoneStretchReport
	{
		FString ComponentName;
		FString MeshName;
		bool bPassed = false;
		int32 EvaluatedBoneCount = 0;
		float MaxBoneStretchRatio = 1.0f;
		float MinBoneCompressionRatio = 1.0f;
		FString WorstBoneName;
		float WorstRestLengthCm = 0.0f;
		float WorstEvaluatedLengthCm = 0.0f;
		TArray<FString> StretchedBoneSummaries;
		FString FailureCode;
		FString SummaryLog;
	};

	/**
	 * Audits MetaHuman Body vs. Face RefSkeleton & live evaluated pose drift (UE 5.9 Known Issue #3:
	 * Whole-Rig Head Pose Driven by Unmatched Body via CopyPoseFromMesh).
	 * Units: mm (head/bone shifts & neck shear), deg (rotation drift).
	 * Failure codes: HEAD_POSE_INVALID_COMPONENTS, METAHUMAN_WHOLE_RIG_HEAD_DRIVEN_BY_UNMATCHED_BODY,
	 * METAHUMAN_HEAD_BODY_REFSKELETON_MISMATCH, METAHUMAN_FACE_NECK_STRETCH_FROM_BODY_COPY,
	 * METAHUMAN_FACE_SPURIOUS_RBF_DRIVER_OFFSET.
	 */
	ADO_API FMetaHumanFaceBodyPoseDriftReport AuditMetaHumanFaceBodyPoseDrift(
		USkeletalMeshComponent* BodyComponent,
		USkeletalMeshComponent* FaceComponent,
		float MaxAllowedHeadShiftMm = 1.0f,
		float MaxAllowedHeadRotDriftDeg = 1.0f,
		const FString& OptionalDiagnosticStripPngPath = TEXT(""),
		int32 Resolution = 384);

	/**
	 * Stock-UE-5.9 native C++ AutoFix for Whole-Rig MetaHuman Head Pose Driven by Unmatched Body:
	 * detaches/re-parents FaceComponent off BodyComponent (including intermediate attach ancestors)
	 * to BodyComponent->GetAttachParent() preserving BodyComponent->GetAttachSocketName() and
	 * keeping child Grooms attached to FaceComponent, clears CopyPoseFromMesh main AnimClass
	 * targeting Body when requested, re-initializes Face animation, and re-measures before/after drift (mm).
	 */
	ADO_API FMetaHumanWholeRigHeadPoseFixReport AutoFixMetaHumanWholeRigHeadPose(
		USkeletalMeshComponent* BodyComponent,
		USkeletalMeshComponent* FaceComponent,
		bool bClearCopyPoseMainAnimBp = true,
		bool bReinitFaceAnimation = true);

	/**
	 * Zero-link reflection audit for UE 5.9 UAF / AnimNext MetaHuman Face deformation on Editor drop
	 * (Known Issue #2). Checks bEnableAnimation, PostProcessAnimBP vs UAF UAssetUserData,
	 * bHasValidBoneTransform, neutral FACIAL_* drift (mm), Body<->Face head/neck desync (mm),
	 * unbound editor mesh vars, stale /MetaHumanCharacter/Animation/UAF/ override paths, and
	 * ControlRig RefPose sync flags.
	 * Failure codes: UAF_METAHUMAN_INVALID_ACTOR, UAF_FACE_INVALID_BONE_TRANSFORM_FLAG,
	 * UAF_METAHUMAN_FACE_EDITOR_POSE_DEFORMED, UAF_METAHUMAN_BODY_FACE_NECK_DESYNC,
	 * UAF_METAHUMAN_UNBOUND_EDITOR_MESH_VARS, UAF_METAHUMAN_STALE_OVERRIDE_VARIABLES_PATH,
	 * UAF_CONTROLRIG_MISSING_REFPOSE_SYNC.
	 */
	ADO_API FUafMetaHumanEditorPoseReport AuditUafMetaHumanEditorPose(
		AActor* TargetActor,
		float MaxAllowedFaceDriftMm = 1.5f,
		float MaxAllowedHeadNeckDesyncMm = 1.5f);

	/**
	 * Stock-UE-5.9 native C++ AutoFix for UAF MetaHuman Editor pose deformation:
	 * finalizes Face & Body bone transforms (fixing bHasValidBoneTransform=false), aligns Face
	 * structural bones to Body while preserving neutral Face DNA FACIAL_* joints, and safely
	 * binds any unbound UAF mesh properties when discoverable via reflection.
	 */
	ADO_API FUafMetaHumanEditorPoseFixReport AutoFixUafMetaHumanEditorPose(
		AActor* TargetActor,
		bool bAlignFaceStructuralBonesToBody = true,
		bool bTryBindUafMeshVariables = true);

	/**
	 * Compares live evaluated component-space bone-to-parent segment lengths (resolving LeaderPoseComponent
	 * followers automatically) against RefSkeleton bind lengths to catch ControlRig / Preview stretched
	 * or compressed limbs (UE 5.9 Known Issue #4).
	 * Units: ratio (1.0 = exact rest length), cm (lengths). Skips virtual bones, root, pelvis, and
	 * ik_/vb_/VB /target helper bones by default.
	 * Failure codes: SKELETAL_BONE_STRETCH_INVALID_COMPONENT, SKELETAL_POSE_BONE_STRETCH_DETECTED,
	 * SKELETAL_POSE_BONE_COMPRESSION_DETECTED.
	 */
	ADO_API FSkeletalBoneStretchReport AuditSkeletalBoneStretchAndProportions(
		USkeletalMeshComponent* TargetComponent,
		float MaxAllowedStretchRatio = 1.05f,
		float MinAllowedCompressionRatio = 0.95f,
		float MinBoneLengthCm = 1.0f,
		const TArray<FName>& OptionalIgnoreBoneSubstrings = TArray<FName>());
}

#endif // ADO_WITH_POSE_INTEGRITY
