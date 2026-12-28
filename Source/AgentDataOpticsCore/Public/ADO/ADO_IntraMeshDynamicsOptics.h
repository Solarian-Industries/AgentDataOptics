// Copyright 2026 Solarian Industries LLC. All Rights Reserved.
// Pure-C++ Single-Mesh Intra-Component Self-Collision, Live Double-Wall Bleed,
// 120 Hz Soft-Tissue Temporal Dynamics & PIE Lifecycle / Package Sync Readiness Optics Lens
// (ZERO UHT macros, ZERO extra UE plugin dependencies, vendor-safe via ADO_NS / ADO_API).

#pragma once

#include "CoreMinimal.h"
#include "ADO/ADO_Config.h"
#include "ADO/ADO_Types.h"

#ifndef ADO_WITH_INTRAMESH_DYNAMICS_OPTICS
	#define ADO_WITH_INTRAMESH_DYNAMICS_OPTICS 1
#endif

#if ADO_WITH_INTRAMESH_DYNAMICS_OPTICS

class AActor;
class UAnimSequenceBase;
class UObject;

namespace ADO_NS
{
	struct FIntraMeshDynamicsConfig
	{
		/** SkeletalMesh LOD index to partition and audit (default 0). */
		int32 ActiveLOD = 0;

		/** Number of 120 Hz substeps to evaluate when OptionalAnimationAsset is supplied or live physics is stepped (default 48 == 0.40s; 0 skips temporal sweep). */
		int32 TemporalSubsteps = 48;

		/** Minimum inward penetration depth (mm) inside the Core Body Hull before flagging auxiliary bone-chain or embedded-cloth stabs (default 2.5 mm). */
		float MinPenetrationAlertMm = 2.5f;

		/** Maximum allowed ratio of peak parent-local soft-tissue excursion to local anatomical rest relief before flagging TISSUE_EXCURSION_EXCEEDS_ANATOMICAL_RELIEF (default 0.85). */
		float MaxAllowedExcursionToReliefRatio = 0.85f;

		/** Minimum allowed post-impulse oscillation damping ratio zeta before flagging TISSUE_UNDERDAMPED_OSCILLATION_JIGGLE when >= 3 ring cycles occur (default 0.18). */
		float MinAllowedDampingRatioZeta = 0.18f;

		/** Maximum allowed peripheral-vs-core angular blister shear (deg) before flagging TISSUE_BLISTER_SHEAR_CORE_DECOHESION (default 42.0 deg). */
		float MaxAllowedPeripheralBlisterShearDeg = 42.0f;

		/** Maximum allowed outward dynamic flap separation (mm) of flush single-mesh garment panels from the underlying body region (default 18.0 mm). */
		float MaxAllowedFlushPanelFlapMm = 18.0f;

		/** Optional output path for a pure-C++ 4-panel intra-mesh partition & 120 Hz tissue dynamics PNG. */
		FString OptionalDiagnosticStripPngPath;

		/** Per-panel square pixel resolution for the diagnostic strip PNG (default 384). */
		int32 StripResolution = 384;
	};

	struct FIntraMeshDynamicsReport
	{
		bool bPassed = false;
		bool bUsedHardwareRhi = false;
		FString TargetName;
		int32 EvaluatedLod = 0;

		/** Primary failure code (or NONE): INTRAMESH_INVALID_TARGET, INTRAMESH_UNREADABLE_MESH, INTRAMESH_AUX_CHAIN_BODY_PENETRATION, INTRAMESH_EMBEDDED_CLOTH_BODY_PENETRATION, INTRAMESH_DOUBLE_WALL_INNER_LINING_BLEED, TISSUE_EXCURSION_EXCEEDS_ANATOMICAL_RELIEF, TISSUE_UNDERDAMPED_OSCILLATION_JIGGLE, TISSUE_BLISTER_SHEAR_CORE_DECOHESION, TISSUE_FLUSH_PANEL_FLAPPING. */
		FString FailureCode = TEXT("NONE");
		TArray<FString> FailureCodes;

		int32 CoreBodyVertexCount = 0;
		int32 AuxiliaryChainVertexCount = 0;
		int32 AuxiliaryChainBoneCount = 0;
		TArray<FString> DetectedAuxiliaryRootBones;
		int32 EmbeddedClothSectionCount = 0;
		int32 PairedDoubleWallVertexCount = 0;

		/** Auxiliary dangling bone-chain (ribbon/sash/tassel/tail/holster) penetration into Core Body Hull. */
		int32 AuxChainPenetratingVertexCount = 0;
		float MaxAuxChainPenetrationMm = 0.0f;
		FString WorstAuxChainBoneName;

		/** Single-mesh embedded Chaos Cloth section clipping into non-cloth Core Body sections on the same component. */
		int32 EmbeddedClothPenetratingVertexCount = 0;
		float MaxEmbeddedClothPenetrationMm = 0.0f;

		/** Live deformed inner-lining vertices bleeding outward through paired outer-shell triangles on double-walled sections. */
		int32 DoubleWallBleedVertexCount = 0;
		float MaxDoubleWallBleedMm = 0.0f;

		/** 120 Hz temporal soft-tissue realism metrics (populated when TemporalSubsteps > 1 and dynamic motion occurs). */
		int32 EvaluatedTemporalFrames = 0;
		float PeakParentLocalExcursionMm = 0.0f;
		float MeasuredAnatomicalRestReliefMm = 0.0f;
		float ExcursionToRestReliefRatio = 0.0f;
		int32 PostImpulseRingCycles = 0;
		float EstimatedDampingRatioZeta = 1.0f;
		float IdleRespiratoryFrequencyHz = 0.0f;
		float IdleHeaveAmplitudeMm = 0.0f;
		float CoreToPeripheryCohesionRatio = 1.0f;
		float MaxPeripheralBlisterShearDeg = 0.0f;
		float MaxFlushGarmentPanelFlapMm = 0.0f;

		TArray<FOpticsVertexOffender> TopOffenders;
		FString DiagnosticStripPngPath;
		FString SummaryJson;
		FString SummaryLog;
	};

	struct FPieLifecycleReadinessReport
	{
		bool bPassed = false;
		FString TargetScopeName;

		/** Primary failure code (or NONE): PIE_SYNC_INVALID_WORLD_OR_TARGET, PIE_DIRTY_UNSAVED_GAME_PACKAGES, PIE_STALE_VERIFICATION_ARTIFACTS, PIE_NON_IDEMPOTENT_DUPLICATE_RIG_ARTIFACTS, PIE_FOLLOWER_MISSING_LEADER_POSE_SYNC, PIE_CONTROLLER_INPUT_LOCK_LEAK. */
		FString FailureCode = TEXT("NONE");
		TArray<FString> FailureCodes;

		int32 InspectedActorCount = 0;
		int32 InspectedGamePackageCount = 0;

		int32 DirtyUnsavedPackageCount = 0;
		TArray<FString> DirtyUnsavedPackageNames;

		int32 StaleVerificationFileCount = 0;
		TArray<FString> StaleVerificationFiles;

		int32 DuplicateRigArtifactCount = 0;
		TArray<FString> DuplicateRigArtifacts;

		int32 UnsyncedFollowerComponentCount = 0;
		TArray<FString> UnsyncedFollowerComponents;

		int32 LockedInputControllerCount = 0;
		TArray<FString> ControllerInputWarnings;

		FString SummaryJson;
		FString SummaryLog;
	};

	/**
	 * Partitions a single monolithic USkinnedMeshComponent / USkeletalMesh (e.g. Paragon characters with ribbons,
	 * embedded cloth skirts, and double-walled linings in one component) into Core Body Hull, Auxiliary Dangling
	 * Bone-Chains, Embedded Cloth Sections, and Double-Wall Shells to catch intra-component stabs & inner-lining bleed,
	 * plus runs an optional 120 Hz temporal tissue-dynamics sweep measuring excursion-to-relief, damping ratio zeta,
	 * respiratory heave, core-vs-periphery blister shear, and flush panel flapping.
	 */
	ADO_API FIntraMeshDynamicsReport AuditIntraMeshCollisionAndTissueDynamicsOptics(
		UObject* TargetMeshOrComponent,
		UAnimSequenceBase* OptionalAnimationAsset = nullptr,
		const FIntraMeshDynamicsConfig& Config = FIntraMeshDynamicsConfig());

	/**
	 * Audits an AActor or UWorld before/during PIE or headless verification for dirty unsaved /Game/ packages,
	 * cached PNG/JSON verification files older than modified .uasset timestamps, non-idempotent double-rigging
	 * accumulation (duplicate pp_* procedural bones / morphs / components), modular follower LeaderPoseComponent
	 * or tick-order severing, and AController IgnoreLookInput / IgnoreMoveInput uint8 counter leaks.
	 */
	ADO_API FPieLifecycleReadinessReport AuditPieLifecycleAndPackageSyncOptics(
		AActor* OptionalTargetActor = nullptr,
		const FString& OptionalVerificationArtifactDir = TEXT(""),
		bool bFailOnDirtyReferencedPackages = true,
		UObject* OptionalWorldContext = nullptr);
}

#endif // ADO_WITH_INTRAMESH_DYNAMICS_OPTICS
