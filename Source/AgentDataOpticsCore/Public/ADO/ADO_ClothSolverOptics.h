// Copyright 2026 Solarian Industries LLC. All Rights Reserved.
// Pure-C++ Chaos Cloth Weight-Map / Tether Graph, Self-Fold Gash, Sub-Cloth Slip & Stride Suction Optics Lens
// (ZERO UHT macros, vendor-safe via ADO_NS / ADO_API).

#pragma once

#include "CoreMinimal.h"
#include "ADO/ADO_Config.h"

#ifndef ADO_WITH_CLOTH_SOLVER_OPTICS
	#define ADO_WITH_CLOTH_SOLVER_OPTICS 1
#endif

#if ADO_WITH_CLOTH_SOLVER_OPTICS

class UAnimSequenceBase;
class UObject;
class USkeletalMeshComponent;

namespace ADO_NS
{
	struct FClothSolverOpticsConfig
	{
		/** SkeletalMesh / ClothingAsset LOD index to audit (default 0). */
		int32 ActiveLOD = 0;

		/** Max allowed fraction (0..1) of torso/pelvis/skirt dynamic cloth particles anchored to arm/forearm/hand/calf/foot limbs before flagging CLOTH_TETHER_ANCHORED_TO_LIMB. */
		float MaxAllowedLimbTetherRatio = 0.05f;

		/** Max allowed fraction (0..1) of paired double-wall vertices with mismatched kinematic/dynamic pin states before flagging CLOTH_DOUBLE_WALL_PIN_DESYNC. */
		float MaxAllowedDoubleWallPinDesyncRatio = 0.05f;

		/** Max allowed collider friction coefficient reflected from ChaosClothConfig over dynamic tissue before flagging CLOTH_ZERO_SLACK_OVER_DYNAMIC_TISSUE (UE 5.9 UChaosClothConfig default is 0.80). */
		float MaxAllowedDynamicTissueFriction = 0.90f;

		/** Max allowed welded dihedral crease angle (deg) on dynamic outer cloth triangles before flagging CLOTH_SELF_FOLD_GASH_OR_HEM_CURL. */
		float MaxAllowedSelfFoldCreaseDeg = 135.0f;

		/** Minimum expected tangential slip ratio (0..1) of dynamic cloth relative to moving underlying body skin before flagging CLOTH_SUBCLOTH_SLIP_GLUED. */
		float MinExpectedSubClothSlipRatio = 0.10f;

		/** Base max allowed inter-thigh concavity (mm) behind the thigh-to-thigh chord (automatically scales up with live sagittal thigh split so wide strides never false-fire). */
		float MaxAllowedInterThighSuctionMm = 28.0f;

		/** When true and both a live USkeletalMeshComponent and OptionalAnimationAsset are supplied, steps Chaos Cloth smoothly to mid-clip before reading live FClothSimulData (fixing LiveSim=0 on animated audits; default true). */
		bool bStepLiveClothForAnimation = true;

		/** When true, flags CLOTH_EXTERNAL_COLLIDER_NO_SUBSTEP_INTERP if AddClothCollisionSource attaches external UPhysicsAsset colliders to animated limb/soft-tissue bones (UE 5.9 ExtractCollisions strips BoneIndex=INDEX_NONE, disabling Chaos substep interpolation & CCD; default true). */
		bool bFlagDynamicExternalClothColliders = true;

		/** Low-FPS stress floor (Hz) used to estimate animated limb travel per Chaos Cloth substep against SubdivisionCount (default 30.0 FPS). */
		float LowFpsStressTargetFps = 30.0f;

		/** Max allowed animated limb travel per Chaos Cloth substep (cm) at LowFpsStressTargetFps before flagging CLOTH_FIXED_SUBSTEPS_LOW_FPS_TUNNEL_RISK (default 3.0 cm; <= 0 disables). */
		float MaxAllowedLowFpsSubstepTravelCm = 3.0f;

		/** Optional output path for a pure-C++ 4-panel orthographic diagnostic strip PNG (Pin/Tethers / Live Sim / Self-Fold Heatmap / Inter-Thigh Slice & Slip). */
		FString OptionalDiagnosticStripPngPath;

		/** Per-panel square pixel resolution for the diagnostic strip PNG (default 384). */
		int32 StripResolution = 384;

		/** Optional external IKRetarget / CopyPoseFromMesh source driver USkeletalMeshComponent to scrub instead of overwriting Body's AnimationMode (auto-discovered via reflection when null). */
		USkeletalMeshComponent* OptionalAnimationDriverComponent = nullptr;
	};

	struct FClothSolverOffender
	{
		FString AssetOrSectionName;
		/** LIMB_TETHER, DOUBLE_WALL_PIN_DESYNC, ZERO_SLACK_TISSUE, SELF_FOLD_GASH, SUBCLOTH_SLIP_GLUED, or INTER_THIGH_SUCTION. */
		FString IssueType;
		FString BoneName;
		float SeverityValue = 0.0f;
		FVector LocationCm = FVector::ZeroVector;
		FString Detail;
	};

	struct FClothSolverOpticsReport
	{
		bool bPassed = false;
		bool bUsedHardwareRhi = false;
		bool bReadLiveClothSimData = false;
		FString TargetName;
		FString UnderlyingBodyName;
		/** Primary failure code (or NONE): CLOTH_SOLVER_INVALID_TARGET, CLOTH_SOLVER_NO_CLOTH_DATA, CLOTH_SOLVER_UNREADABLE_ANIMATION, CLOTH_CAUSTIC_MESH_TO_MESH_BARYCENTRICS, CLOTH_MAPPING_INVERTED_SIM_NORMAL_SIGN, CLOTH_POST_BIND_REST_TO_PROXY_DRIFT, CLOTH_MAPPING_UNWELDED_SEAM_TEAR_RISK, CLOTH_MAPPING_ISOLATED_STATIC_PIN_PUCKER, CLOTH_MAPPING_ABRUPT_KINEMATIC_TRANSITION_CLIFF, CLOTH_HIDDEN_COMPONENT_SIMULATING_LEAK, CLOTH_UNPROXIED_HIGH_POLY_SIM_MESH, CLOTH_EXP_STIFFNESS_DEAD_ZONE, CLOTH_ANIM_DRIVE_BONE_SWAY_CONTAMINATION, CLOTH_SELF_COLLISION_DISABLED_ON_FREE_SKIRT, CLOTH_EXTERNAL_COLLIDER_NO_SUBSTEP_INTERP, CLOTH_FIXED_SUBSTEPS_LOW_FPS_TUNNEL_RISK, CLOTH_TETHER_ANCHORED_TO_LIMB, CLOTH_DOUBLE_WALL_PIN_DESYNC, CLOTH_ZERO_SLACK_OVER_DYNAMIC_TISSUE, CLOTH_SELF_FOLD_GASH_OR_HEM_CURL, CLOTH_SUBCLOTH_SLIP_GLUED, CLOTH_STRIDE_INTER_THIGH_SUCTION. */
		FString FailureCode = TEXT("NONE");
		TArray<FString> FailureCodes;

		int32 EvaluatedLod = 0;
		int32 AuditedClothingAssetCount = 0;
		int32 SimVertexCount = 0;
		int32 KinematicVertexCount = 0;
		int32 DynamicVertexCount = 0;

		/** Tether anchor audit (catches torso/skirt dynamic particles anchored to arms/elbows/lower legs). */
		int32 AuditedTorsoSkirtTetherCount = 0;
		int32 LimbAnchoredTetherCount = 0;
		float LimbAnchoredTetherRatio = 0.0f;
		FString WorstLimbAnchorBoneName;

		/** Double-wall kinematic vs dynamic pin desync audit. */
		int32 PairedDoubleWallVertCount = 0;
		int32 DoubleWallPinDesyncCount = 0;
		float DoubleWallPinDesyncRatio = 0.0f;

		/** Reflected Chaos cloth config & zero-slack tissue audit (zero link dependency on ChaosCloth plugin!). */
		bool bReflectedChaosConfig = false;
		float ReflectedFrictionCoefficient = -1.0f;
		float ReflectedCollisionThicknessCm = -1.0f;
		float ReflectedTetherScaleLow = -1.0f;
		float ReflectedTetherStiffnessLow = -1.0f;
		float ReflectedFlatnessRatioLow = -1.0f;
		bool bReflectedUseSelfCollisions = false;
		bool bReflectedUseSelfIntersections = false;
		bool bReflectedUseCCD = false;
		int32 ReflectedSolverIterationCount = -1;
		int32 ReflectedSolverMaxIterationCount = -1;
		int32 ReflectedSolverSubdivisionCount = -1;
		float SimToRenderVertexRatio = 0.0f;
		bool bHiddenComponentSimulatingLeak = false;
		int32 ZeroSlackDynamicTissueVertCount = 0;

		/** UE 5.9 Chaos::Softs::FPBDStiffness (1000^x - 1)/999 effective exponential stiffness audit (catches linear-assumed 0.03..0.35 values collapsing to <1% rubber/dead springs). */
		float ReflectedEffectiveEdgeStiffnessMin = -1.0f;
		float ReflectedEffectiveAreaStiffnessMin = -1.0f;
		float ReflectedEffectiveTetherStiffnessMin = -1.0f;
		float ReflectedEffectiveAnimDriveStiffnessMax = -1.0f;
		int32 ExpStiffnessDeadZoneConstraintCount = 0;

		/** PhysicalMeshData.BoneData soft-body (pp_*, breast, glute, flesh) & pectoral/clavicle RBF helper contamination on dynamic torso particles (drives lateral AnimationPositions sway). */
		int32 SwayContaminatedBoneWeightVertCount = 0;
		float MaxSwayContaminantBoneWeight = 0.0f;
		float InducedAnimDriveSwayMm = 0.0f;
		FString WorstSwayContaminantBoneName;

		/** FMeshToMeshVertData (ClothMappingDataLODs) render-to-sim deformer mapping integrity audit. */
		int32 AuditedMappedRenderVertexCount = 0;
		int32 CausticMappingVertexCount = 0;
		float MaxMappingBarycentricAbs = 0.0f;
		float MaxMappingNormalDistCm = 0.0f;
		int32 UnweldedSeamTearPairCount = 0;
		float MaxSeamMappingDriverJumpCm = 0.0f;
		int32 IsolatedStaticPinVertexCount = 0;
		int32 AbruptKinematicCliffEdgeCount = 0;
		int32 PostBindDriftVertexCount = 0;
		float MaxPostBindRestDriftMm = 0.0f;
		int32 InvertedMappingNormalVertexCount = 0;

		/** Live simulated/VRAM outer-shell self-fold gash & rolled-hem curl audit. */
		float WorstSelfFoldCreaseDeg = 0.0f;
		int32 SelfFoldGashEdgeCount = 0;

		/** Decoupled body-vs-cloth tangential slip ratio (measured when OptionalUnderlyingBodyComponent moves vs rest). */
		bool bMeasuredSubClothSlip = false;
		float MedianBodyTangentialDispCm = 0.0f;
		float SubClothTangentialSlipRatio = 1.0f;

		/** Stride-coplanar inter-thigh concavity/suction audit (attenuated by live sagittal thigh split). */
		bool bMeasuredInterThighSuction = false;
		float LiveSagittalThighSplitCm = 0.0f;
		float AllowedInterThighSuctionMm = 28.0f;
		float WorstInterThighSuctionMm = 0.0f;
		int32 InterThighSuctionVertCount = 0;

		/** UE 5.9 AddClothCollisionSource external-collider zero-substep-interpolation & runtime overshoot audit. */
		int32 ExternalCollisionSourceCount = 0;
		int32 ExternalCollisionPrimitiveCount = 0;
		int32 ExternalDynamicBoneCollisionCount = 0;
		float WorstExternalColliderSkinOvershootMm = 0.0f;
		FString WorstExternalColliderBoneName;

		/** Low-FPS fixed-substeps tunneling risk audit against OptionalAnimationAsset peak limb speed. */
		float PeakAnimatedLimbSpeedCmPerSec = 0.0f;
		float EstimatedLowFpsTravelPerSubstepCm = 0.0f;

		TArray<FClothSolverOffender> TopOffenders;
		FString DiagnosticStripPngPath;
		FString SummaryJson;
		FString SummaryLog;
	};

	/**
	 * Audits compiled UClothingAssetCommon weight maps, Geodesic/Euclidean tether anchor graphs, reflected Chaos Cloth
	 * config parameters (Friction, TetherScale, FlatnessRatio, Backstop/AnimDrive over dynamic tissue), AND live
	 * simulated cloth geometry (USkeletalMeshComponent::GetCurrentClothingData_AnyThread() in verified Component Space
	 * or GPU VRAM fallback) for self-fold gashes/rolled-hem curls, glued sub-cloth tangential slip, and stride-coplanar
	 * inter-thigh vacuum suction. Zero link dependency on the ChaosCloth plugin; runs in both Live GPU and -NullRHI.
	 */
	ADO_API FClothSolverOpticsReport AuditClothSolverAndSubClothSlip(
		UObject* TargetClothMeshOrComponent,
		UObject* OptionalUnderlyingBodyComponent = nullptr,
		UAnimSequenceBase* OptionalAnimationAsset = nullptr,
		const FClothSolverOpticsConfig& Config = FClothSolverOpticsConfig());
}

#endif // ADO_WITH_CLOTH_SOLVER_OPTICS
