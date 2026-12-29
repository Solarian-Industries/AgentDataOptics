// Copyright 2026 Solarian Industries LLC. All Rights Reserved.
// Pure-C++ Exact 3D Triangle-Plane Anatomical Cross-Section (Arm-Free Horizontal Torso Loops +
// Double-Valued Overhang Sagittal Meridian Chains) & Single-Session MorphTarget Volume Continuum Lens
// (ZERO UHT macros, ZERO extra UE plugin dependencies, vendor-safe via ADO_NS / ADO_API).

#pragma once

#include "CoreMinimal.h"
#include "ADO/ADO_Config.h"
#include "ADO/ADO_Types.h"

#ifndef ADO_WITH_MORPHOLOGY_OPTICS
	#define ADO_WITH_MORPHOLOGY_OPTICS 1
#endif

#if ADO_WITH_MORPHOLOGY_OPTICS

class UAnimSequenceBase;
class UObject;

namespace ADO_NS
{
	struct FMorphologyOpticsConfig
	{
		/** SkeletalMesh / StaticMesh LOD index to slice (default 0). */
		int32 ActiveLOD = 0;

		/** Optional explicit torso elevation (cm along character UpAxis — accepts either pelvis/origin-relative offset or world-space elevation) for the horizontal loop; <= -900 auto-locates peak anterior chest/bust apex elevation. */
		float OptionalApexElevationCm = -1000.0f;

		/** Comma-separated ordered MorphTarget continuum spec to sweep in a single session (e.g. "Flat,Small,Medium,Large,ExtraLarge" or "Base:0.0,Bust:0.5,Bust:1.0"). Empty audits current state only. */
		FString OptionalOrderedMorphTiersCsv;

		/** Max allowed outward lateral splay angle (deg) of bilateral mound apices from character ForwardAxis before flagging MORPH_EXCESSIVE_LATERAL_APEX_SPLAY (default 38.0 deg). */
		float MaxAllowedApexSplayDeg = 38.0f;

		/** Max allowed continuous horizontal (<= 5.5 deg slope) underside plank span (mm) on double-valued sagittal meridian chains before flagging MORPH_FLAT_HORIZONTAL_UNDERSIDE_PLANK (default 28.0 mm). */
		float MaxAllowedBottomFlatPlankMm = 28.0f;

		/** Max allowed discrete C1 slope discontinuity (deg) along the upper pectoral entry curve before flagging MORPH_UPPER_PECTORAL_C1_SLOPE_KINK (default 26.0 deg). */
		float MaxAllowedUpperPecKinkDeg = 26.0f;

		/** Minimum allowed interior included angle (deg) at the sagittal mound apex tip before flagging MORPH_SAGITTAL_SKI_RAMP_BEAK (default 72.0 deg). */
		float MinAllowedApexIncludedAngleDeg = 72.0f;

		/** Max allowed inward concave dent (mm) behind an individual mound's anterior horizontal convex arc before flagging MORPH_INTRA_MOUND_CONCAVE_SADDLE_DENT (default 2.5 mm). */
		float MaxAllowedIntraMoundDentMm = 2.5f;

		/** Optional max allowed clinical Upper-Pole sagittal fraction UP/(UP+LP) in [0..1] (natural ~0.45..0.52; implant-shelf > 0.58) before flagging MORPH_UPPER_POLE_IMPLANT_SHELF_RATIO (<= 0 disables, default 0.0). */
		float MaxAllowedUpperPoleFraction = 0.0f;

		/** Optional max allowed upper-pole sagittal shelf bulge (mm) protruding anteriorly past the upper-entry-to-apex straight chord before flagging MORPH_UPPER_POLE_IMPLANT_SHELF_RATIO (<= 0 disables, default 0.0; clinical shelf > 14.0 mm). */
		float MaxAllowedUpperPoleShelfBulgeMm = 0.0f;

		/** Optional output path for a pure-C++ 4-panel scientific cross-section & continuum overlay PNG. */
		FString OptionalDiagnosticStripPngPath;

		/** Per-panel square pixel resolution for the diagnostic strip PNG (default 384). */
		int32 StripResolution = 384;
	};

	struct FMorphContinuumTierSample
	{
		FString TierLabel;
		float AppliedWeight = 1.0f;
		/** Enclosed anterior bilateral mound volume above the ribcage chest-wall baseline (mL == cm^3). */
		float TotalMoundVolumeMl = 0.0f;
		float LeftMoundVolumeMl = 0.0f;
		float RightMoundVolumeMl = 0.0f;
		float BilateralApexSplayAngleDeg = 0.0f;
		float BottomFlatPlankSpanMm = 0.0f;
		float ImfOverhangDropCm = 0.0f;
		float AnteriorProjectionCm = 0.0f;
		/** Clinical upper-pole sagittal fraction UP/(UP+LP) (0..1; natural ~0.45..0.52 vs artificial implant-shelf > 0.58). */
		float UpperPoleFraction = 0.0f;
		/** Peak perpendicular outward bulge (mm) of the upper-pole sagittal contour above the upper-entry-to-apex chord. */
		float UpperPoleShelfBulgeMm = 0.0f;
		/** Horizontal caliper base footprint width of each mound from medial to lateral root (cm, averaged L/R). */
		float BaseFootprintWidthCm = 0.0f;
		/** Ratio of lateral mound root distance to ribcage flank half-width (|LatRoot.X| / RibHalfLat; measures lateral "sidewinder" coverage). */
		float LateralSidewinderReachRatio = 0.0f;
	};

	struct FMorphologyOpticsReport
	{
		bool bPassed = false;
		bool bUsedHardwareRhi = false;
		FString TargetName;
		int32 EvaluatedLod = 0;

		/** Primary failure code (or NONE): MORPH_OPTICS_INVALID_TARGET, MORPH_OPTICS_NO_TORSO_CONTOUR, MORPH_EXCESSIVE_LATERAL_APEX_SPLAY, MORPH_FLAT_HORIZONTAL_UNDERSIDE_PLANK, MORPH_UPPER_PECTORAL_C1_SLOPE_KINK, MORPH_UPPER_POLE_IMPLANT_SHELF_RATIO, MORPH_SAGITTAL_SKI_RAMP_BEAK, MORPH_INTRA_MOUND_CONCAVE_SADDLE_DENT, MORPH_PERIPHERAL_SIDE_CURVE_DEFLATION, MORPH_TORPEDO_FLAT_SIDE_WALLS, MORPH_CONTINUUM_VOLUME_NON_MONOTONIC. */
		FString FailureCode = TEXT("NONE");
		TArray<FString> FailureCodes;

		int32 ArmExcludedTriangleCount = 0;
		int32 HorizontalLoopSegmentCount = 0;
		int32 LeftSagittalSegmentCount = 0;
		int32 RightSagittalSegmentCount = 0;
		float SliceApexElevationCm = 0.0f;

		/** Outward lateral splay angle (deg) of the left/right mound apices relative to character ForwardAxis (0 deg = straight ahead; > 38 deg = wall-eyed lateral splay). */
		float BilateralApexSplayAngleDeg = 0.0f;

		/** Peak inward concave dent depth (mm) inside an individual mound's anterior horizontal arc (> 2.5 mm = crater/saddle dent). */
		float IntraMoundConcaveDentMm = 0.0f;

		/** Count of curvature-sign inflection reversals along the lateral torso-to-mound transition arc (catches deflated side-curve ghost halos). */
		int32 PeripheralGhostHaloInflectionCount = 0;

		/** Fraction [0..1] of the lateral mound wall exhibiting near-zero planar curvature (> 0.72 = flat-sided torpedo wall). */
		float LateralWallFlatnessRatio = 0.0f;

		/** Longest continuous nearly-horizontal (|slope| <= 5.5 deg) bottom shelf span (mm) on the double-valued sagittal underside chain (> 28 mm = flat box underside plank). */
		float BottomFlatPlankSpanMm = 0.0f;

		/** Peak discrete slope kink (deg) along the upper pectoral-to-mound sagittal transition (> 26 deg = C1 pectoral shelf kink). */
		float UpperBoundaryC1KinkDeg = 0.0f;

		/** Minimum sagittal interior included angle (deg) at the mound apex (< 72 deg = pointy ski-ramp beak). */
		float ApexSagittalBeakAngleDeg = 180.0f;

		/** True double-valued vertical overhang drop (cm) from the lowest underside tangent back up to the tucked IMF crease root (0 when non-overhanging). */
		float ImfOverhangDropCm = 0.0f;

		/** Exterior turn angle (deg) at the tucked IMF sulcus root. */
		float InferolateralImfCornerSharpnessDeg = 0.0f;

		/** Enclosed 3D anterior mound prism volume above the ribcage chest-wall baseline (mL == cm^3; Total = Left + Right). */
		float TotalMoundVolumeMl = 0.0f;
		float LeftMoundVolumeMl = 0.0f;
		float RightMoundVolumeMl = 0.0f;
		/** Mean single-mound enclosed volume (mL == cm^3; 0.5 * (Left + Right), directly comparable to clinical per-breast mL tiers). */
		float MeanSingleMoundVolumeMl = 0.0f;

		/** Clinical Upper-Pole sagittal fraction UP/(UP+LP) (0..1; natural ~0.45..0.52 vs artificial implant-shelf > 0.58). */
		float UpperPoleFraction = 0.0f;

		/** Peak perpendicular outward bulge (mm) of the upper-pole sagittal contour above the upper-entry-to-apex straight chord (clinical shelf > 14 mm). */
		float UpperPoleShelfBulgeMm = 0.0f;

		/** Horizontal caliper base footprint width of each mound from medial to lateral root (cm, averaged L/R). */
		float BaseFootprintWidthCm = 0.0f;

		/** Ratio of lateral mound root reach to ribcage flank half-width (|LatRoot.X| / RibHalfLat; ~0.70..0.85 narrow tube vs ~0.95..1.08 anatomical sidewinder wrap). */
		float LateralSidewinderReachRatio = 0.0f;

		bool bContinuumMonotonic = true;
		TArray<FMorphContinuumTierSample> ContinuumTiers;
		TArray<FOpticsVertexOffender> TopOffenders;

		FString DiagnosticStripPngPath;
		FString SummaryJson;
		FString SummaryLog;
	};

	/**
	 * Slices exact 3D mesh triangles (excluding upperarm/forearm/hand skin-weighted & lateral arm-island triangles)
	 * to construct arm-free horizontal torso loops AND double-valued sagittal meridian chains that walk continuously
	 * around tucked under-breast/IMF overhangs where front depth buffers are blind. Optionally sweeps an ordered
	 * MorphTarget continuum in one FCaptureSession (restoring curve weights on exit) to verify mL volume monotonicity,
	 * UP:LP clinical ratio, upper-pole shelf bulge, caliper base footprint width, and lateral sidewinder coverage.
	 */
	ADO_API FMorphologyOpticsReport AuditAnatomicalCrossSectionsAndContinuumOptics(
		UObject* TargetMeshOrComponent,
		const FMorphologyOpticsConfig& Config = FMorphologyOpticsConfig());

	/**
	 * Configuration for same-woman / same-character 1G pose-delta biomechanics (Neutral -> ArmsOverhead or ForwardLean):
	 * supports BOTH two separate scans/meshes (e.g., paired Neutral & ArmsOverhead/ForwardLean 3DScanStore UStaticMesh assets)
	 * AND a single rigged USkeletalMeshComponent / USkeletalMesh evaluated across an animation clip or synthetic arm-raise pose.
	 */
	struct FAnatomicalPoseDeltaConfig
	{
		/** SkeletalMesh / StaticMesh LOD index to slice (default 0). */
		int32 ActiveLOD = 0;

		/** Pose evaluation mode: "Auto" (uses OptionalPosedTarget if provided, else animation peak or SyntheticArmsOverhead), "TwoMesh", "ArmsOverhead", "ForwardLean", or "ExplicitTime". */
		FString PoseEvalMode = TEXT("Auto");

		/** Neutral baseline animation time (sec, default 0.0) when evaluating an animation clip on a single skeletal target. */
		float NeutralTimeSec = 0.0f;

		/** Explicit posed animation time (sec; < 0 auto-discovers peak arm elevation for ArmsOverhead or peak forward torso pitch for ForwardLean). */
		float PosedTimeSec = -1.0f;

		/** Synthetic overhead arm abduction angle (deg, default 140.0) when no second mesh or animation is provided on a skeletal target. */
		float SyntheticArmRaiseDeg = 140.0f;

		/** Minimum expected 3D torso-local apex tissue shift (mm) before flagging POSE_DELTA_FROZEN_RIGID_TISSUE (<= 0 disables, default 0.0). */
		float MinExpectedApexShiftMm = 0.0f;

		/** Maximum allowed 3D torso-local apex tissue shift (mm) before flagging POSE_DELTA_EXCESSIVE_TISSUE_EXPLOSION (<= 0 disables, default 180.0 mm). */
		float MaxAllowedApexShiftMm = 180.0f;

		/** Maximum allowed L/R bilateral apex shift magnitude asymmetry (mm) before flagging POSE_DELTA_BILATERAL_ASYMMETRY (<= 0 disables, default 25.0 mm). */
		float MaxAllowedBilateralAsymmetryMm = 25.0f;

		/** Whether to restore live skeletal component animation/pose state on exit (default true). */
		bool bRestoreStateOnExit = true;

		/** Optional output path for a pure-C++ 4-panel Neutral-vs-Posed overlay & 1G shift vector strip PNG. */
		FString OptionalDiagnosticStripPngPath;

		/** Per-panel square pixel resolution for the diagnostic strip PNG (default 384). */
		int32 StripResolution = 384;
	};

	/** Torso-local anatomical landmarks extracted from one pose state (cm in ribcage-local (Lat, Fwd, Elev) frame). */
	struct FAnatomicalPoseStateLandmarks
	{
		bool bValid = false;
		FVector LeftApexLocalCm = FVector::ZeroVector;
		FVector RightApexLocalCm = FVector::ZeroVector;
		float LeftImfElevCm = 0.0f;
		float RightImfElevCm = 0.0f;
		float MeanUpperPoleArcCm = 0.0f;
		float ArmElevationDeg = 0.0f;
		float TorsoPitchFromUpDeg = 0.0f;
	};

	struct FAnatomicalPoseDeltaReport
	{
		bool bPassed = false;
		bool bUsedHardwareRhi = false;
		FString NeutralTargetName;
		FString PosedTargetName;
		FString AppliedPoseDeltaMode = TEXT("Auto");
		int32 EvaluatedLod = 0;

		/** Primary failure code (or NONE): POSE_DELTA_INVALID_INPUT, POSE_DELTA_UNREADABLE_GEOMETRY, POSE_DELTA_FROZEN_RIGID_TISSUE, POSE_DELTA_EXCESSIVE_TISSUE_EXPLOSION, POSE_DELTA_BILATERAL_ASYMMETRY. */
		FString FailureCode = TEXT("NONE");
		TArray<FString> FailureCodes;

		/** Auto-detected arm elevation delta (deg) and forward torso pitch delta (deg) between Neutral and Posed states. */
		float DetectedArmRaiseDeltaDeg = 0.0f;
		float DetectedTorsoPitchDeltaDeg = 0.0f;
		float EvaluatedPosedTimeSec = 0.0f;

		/** Torso-local vertical apex shift (+ = upward pectoral-fascia lift on ArmsOverhead, - = downward drop; mm). */
		float LeftApexLiftMm = 0.0f;
		float RightApexLiftMm = 0.0f;
		float MeanApexLiftMm = 0.0f;

		/** Torso-local anterior apex pendulation off ribcage (+ = forward gravity hang on ForwardLean; mm). */
		float LeftApexAnteriorPendulationMm = 0.0f;
		float RightApexAnteriorPendulationMm = 0.0f;
		float MeanApexAnteriorPendulationMm = 0.0f;

		/** Torso-local outward lateral apex shift (+ = outward lateral migration; mm). */
		float LeftApexLateralShiftMm = 0.0f;
		float RightApexLateralShiftMm = 0.0f;
		float MeanApexLateralShiftMm = 0.0f;

		/** Mean 3D torso-local apex displacement magnitude between Neutral and Posed (mm). */
		float MeanApexTotalShiftMm = 0.0f;

		/** Mean vertical shift of the tucked IMF crease along torso UpAxis (mm; verifies IMF fascia anchor vs Cooper's ligament mobility). */
		float MeanImfVerticalShiftMm = 0.0f;

		/** Upper-pole sagittal arc stretch ratio (Posed / Neutral; > 1.0 = pectoral fascia / tail-of-Spence stretch). */
		float UpperPoleStretchRatio = 1.0f;

		/** Bilateral L/R asymmetry in 3D apex displacement magnitude (mm). */
		float BilateralApexShiftAsymmetryMm = 0.0f;

		TArray<FOpticsVertexOffender> TopOffenders;
		FString DiagnosticStripPngPath;
		FString SummaryJson;
		FString SummaryLog;
	};

	/**
	 * Deterministic pure-math evaluator over pre-extracted Neutral & Posed ribcage-local anatomical landmarks
	 * (used internally by AuditAnatomicalPoseDeltaOptics and for analytical unit-test calibration).
	 */
	ADO_API FAnatomicalPoseDeltaReport EvaluateAnatomicalPoseDeltaFromLandmarks(
		const FAnatomicalPoseStateLandmarks& Neutral,
		const FAnatomicalPoseStateLandmarks& Posed,
		const FAnatomicalPoseDeltaConfig& Config = FAnatomicalPoseDeltaConfig());

	/**
	 * Same-woman / same-character 1G pose-delta biomechanics ruler (Neutral -> ArmsOverhead or ForwardLean):
	 * aligns both states into an invariant upper-ribcage torso frame (subtracting rigid torso pitch & translation)
	 * and slices exact arm-free 3D triangles to measure torso-local apex lift (mm), anterior gravity pendulation (mm),
	 * IMF vertical shift (mm), upper-pole fascia stretch ratio, and bilateral L/R symmetry.
	 * Works on both paired 3D scans (Neutral + Posed UStaticMesh/USkeletalMesh) and live rigged characters.
	 */
	ADO_API FAnatomicalPoseDeltaReport AuditAnatomicalPoseDeltaOptics(
		UObject* NeutralTargetMeshOrComponent,
		UObject* OptionalPosedTargetMeshOrComponent = nullptr,
		UAnimSequenceBase* OptionalPoseAnimation = nullptr,
		const FAnatomicalPoseDeltaConfig& Config = FAnatomicalPoseDeltaConfig());
}

#endif // ADO_WITH_MORPHOLOGY_OPTICS
