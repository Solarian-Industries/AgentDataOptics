// Copyright 2026 Solarian Industries LLC. All Rights Reserved.
// Pure-C++ UPhysicsAsset Collider-vs-Skin & Motion Envelope Optics Lens
// (ZERO UHT macros, vendor-safe via ADO_NS / ADO_API).

#pragma once

#include "CoreMinimal.h"
#include "ADO/ADO_Config.h"

#ifndef ADO_WITH_PHYSICS_ASSET_OPTICS
	#define ADO_WITH_PHYSICS_ASSET_OPTICS 1
#endif

#if ADO_WITH_PHYSICS_ASSET_OPTICS

class UAnimSequenceBase;
class UObject;
class UPhysicsAsset;

namespace ADO_NS
{
	struct FPhysicsAssetOpticsConfig
	{
		/** SkeletalMesh LOD index to extract skinned skin surface from (default 0). */
		int32 ActiveLOD = 0;

		/** Number of animation frames sampled across [0..PlayLength] when OptionalAnimationAsset is supplied (2..24). */
		int32 SampleFrameCount = 5;

		/** Max allowed collider protrusion outside the real skinned surface (mm) before flagging COLLIDER_SKIN_OVERSHOOT_BULGE. */
		float MaxAllowedProtrusionMm = 15.0f;

		/** Max allowed real skinned surface distance outside all colliders on covered bones (mm) before flagging COLLIDER_UNCOVERED_LIMB_GAP. */
		float MaxAllowedUncoveredSkinMm = 20.0f;

		/** Max allowed skin-referenced longitudinal collider step cliff (mm) across stacked primitives on a multi-primitive bone before flagging COLLIDER_LONGITUDINAL_STEP_CLIFF. */
		float MaxAllowedStepCliffMm = 18.0f;

		/** Max allowed animated collider surface distance from nearest posed skin (mm) before flagging COLLIDER_MIDAIR_PROTRUSION_IN_MOTION. */
		float MaxAllowedMotionMidAirMm = 35.0f;

		/** Optional Chaos Cloth collision thickness (cm; <= 0 auto-reflects from garment UClothingAssetCommon or defaults to 0.5 cm) used for cross-bone pinch trap checks. */
		float ClothCollisionThicknessCm = 0.0f;

		/** Max allowed protrusion (mm) of an anterior-medial sternum/chest concavity-bridge collider above the garment's actual 3D anterior neckline aperture before flagging COLLIDER_STERNUM_BRIDGE_EXPOSED_ABOVE_APERTURE (<= 0 disables, default 5.0 mm). */
		float MaxAllowedSternumBridgeAboveApertureMm = 5.0f;

		/** Optional output path for a 4-panel pure-C++ orthographic diagnostic strip PNG (Front / Side / Back / Motion-or-Top). */
		FString OptionalDiagnosticStripPngPath;

		/** Per-panel square pixel resolution for the diagnostic strip PNG (default 384). */
		int32 StripResolution = 384;
	};

	struct FPhysicsAssetColliderOffender
	{
		FString BoneName;
		/** Sphere, Sphyl, TaperedCapsule, Box, or Convex. */
		FString PrimitiveType;
		int32 PrimitiveIndex = 0;
		FString SourceAssetName;
		/** SKIN_OVERSHOOT, UNCOVERED_SKIN, STEP_CLIFF, DUPLICATE_OVERLAP, or MIDAIR_IN_MOTION. */
		FString IssueType;
		/** Magnitude of protrusion, uncovered skin gap, longitudinal step cliff, or motion mid-air gap (mm). */
		float SeverityMm = 0.0f;
		float WorstTimeSec = 0.0f;
		/** Component-local 3D location (cm) of the worst defect point. */
		FVector LocationCm = FVector::ZeroVector;
		FString Detail;
	};

	struct FPhysicsAssetOpticsReport
	{
		bool bPassed = false;
		FString TargetName;
		FString PhysicsAssetName;
		FString CompanionPhysicsAssetName;
		/** Primary failure code (or NONE): PHYSICS_ASSET_INVALID_TARGET, PHYSICS_ASSET_MISSING, PHYSICS_ASSET_EMPTY, PHYSICS_ASSET_UNREADABLE_MESH, PHYSICS_ASSET_UNREADABLE_ANIMATION, COLLIDER_TAPERED_CAPSULE_GUILLOTINE_TRUNCATION, COLLIDER_CENTER_OUTSIDE_REST_GARMENT_NORMAL_FLIP, COLLIDER_CROSS_BONE_PINCH_TRAP, COLLIDER_TRAPPED_INSIDE_GARMENT_AT_FRAME0, COLLIDER_STERNUM_BRIDGE_EXPOSED_ABOVE_APERTURE, COLLIDER_SKIN_OVERSHOOT_BULGE, COLLIDER_UNCOVERED_LIMB_GAP, COLLIDER_LONGITUDINAL_STEP_CLIFF, COLLIDER_DUPLICATE_OVERLAP, COLLIDER_MIDAIR_PROTRUSION_IN_MOTION. */
		FString FailureCode = TEXT("NONE");
		TArray<FString> FailureCodes;
		bool bUsedHardwareRhi = false;
		bool bAppliedActiveMorphTargets = false;
		FString GarmentTargetName;
		int32 EvaluatedLod = 0;
		int32 AuditedBodySetupCount = 0;
		int32 AuditedPrimitiveCount = 0;
		int32 CompanionPrimitiveCount = 0;
		int32 EvaluatedFrameCount = 1;

		/** Maximum signed protrusion (mm) of any collider surface outside the real skinned surface in rest pose (> 0 = overshoot bulge). */
		float WorstColliderSkinProtrusionMm = 0.0f;
		float P95ColliderSkinProtrusionMm = 0.0f;
		int32 OvershootPrimitiveCount = 0;
		FString WorstOvershootBoneName;

		/** Maximum distance (mm) real skin on collider-covered bones extends outside all colliders (> MaxAllowedUncoveredSkinMm = poke risk). */
		float WorstUncoveredSkinMm = 0.0f;
		int32 UncoveredSkinVertexCount = 0;
		FString WorstUncoveredBoneName;

		/** Maximum skin-referenced longitudinal step discontinuity (mm) across stacked/adjacent primitives on a multi-primitive bone. */
		float WorstLongitudinalStepCliffMm = 0.0f;
		int32 StepCliffCount = 0;
		FString WorstStepCliffBoneName;

		/** Count of stacked duplicate or heavily overlapping (>=80% symmetric containment) primitive pairs within the PA or across Primary + Companion PA. */
		int32 DuplicateColliderPairCount = 0;

		/** Count of FKTaperedCapsuleElem primitives with 0 < Length < 1.15 * |Radius0 - Radius1| (truncated/guillotined in UE 5.9 FTaperedCapsule::PhiWithNormal). */
		int32 GuillotineTruncatedTaperedCapsuleCount = 0;

		/** Count of collider primitives whose axis/center sits outside the rest-pose garment shell (180-deg inward Chaos Cloth push-normal flip). */
		int32 CenterOutsideGarmentPrimitiveCount = 0;

		/** Count of cross-bone collider pairs separated by < 2 * ClothCollisionThicknessCm where rest garment fabric passes through the valley. */
		int32 CrossBonePinchPairCount = 0;

		/** Count of distal arm/hand collider primitives trapped inside a closed torso/skirt garment cone at Frame 0. */
		int32 TrappedInsideGarmentPrimitiveCount = 0;

		/** Count of garment-scoped concavity-bridge collider samples (groin/inter-thigh/sternum valleys inside local convex body hull) and out-of-garment skin vertices excluded when OptionalGarmentMeshOrComponent is supplied. */
		int32 ConcavityBridgeExemptSampleCount = 0;
		int32 OutOfGarmentExcludedSkinVertexCount = 0;

		/** True when OptionalGarmentMeshOrComponent has a detected anterior neckline aperture below its upper shoulder top. */
		bool bDetectedAnteriorNecklineAperture = false;
		/** Detected component-space elevation along character UpAxis (cm) of the garment's anterior-medial neckline rim. */
		float DetectedAnteriorNecklineApertureZCm = 0.0f;
		/** Peak vertical exposure (mm) of an anterior-medial sternum/chest concavity-bridge collider protruding above the garment's open anterior neckline aperture (propping a low-cut collar off the chest). */
		float SternumBridgeExposedAboveApertureMm = 0.0f;
		/** Count of collider primitives with anterior-medial bridge samples exposed above the garment's open neckline aperture. */
		int32 SternumBridgeExposedPrimitiveCount = 0;

		/** Maximum distance (mm) any collider surface sweeps into mid-air away from live posed skin during animation or live component pose. */
		float WorstMotionMidAirGapMm = 0.0f;
		float WorstMotionFrameTimeSec = 0.0f;
		int32 MotionMidAirPrimitiveCount = 0;
		FString WorstMotionBoneName;

		TArray<FPhysicsAssetColliderOffender> TopOffenders;
		FString DiagnosticStripPngPath;
		FString SummaryJson;
		FString SummaryLog;
	};

	/**
	 * Audits a USkeletalMesh or USkeletalMeshComponent's UPhysicsAsset (plus an optional companion/follower UPhysicsAsset)
	 * against the real skinned surface in rest pose AND across an optional animation or live pose.
	 * Catches oversized/protruding capsules (e.g. forefoot scoop capsules, sub-gluteal shelves), uncovered skin gaps,
	 * longitudinal multi-capsule stair-steps, stacked duplicate colliders across Base+Follower PAs, and mid-air
	 * capsules protruding away from skin during wide strides. Works identically in Live GPU and -NullRHI.
	 */
	ADO_API FPhysicsAssetOpticsReport AuditPhysicsAssetColliders(
		UObject* TargetMeshOrComponent,
		UPhysicsAsset* OptionalPhysicsAssetOverride = nullptr,
		UPhysicsAsset* OptionalCompanionPhysicsAsset = nullptr,
		UAnimSequenceBase* OptionalAnimationAsset = nullptr,
		const FPhysicsAssetOpticsConfig& Config = FPhysicsAssetOpticsConfig(),
		UObject* OptionalGarmentMeshOrComponent = nullptr);
}

#endif // ADO_WITH_PHYSICS_ASSET_OPTICS
