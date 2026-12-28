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
	};

	struct FMorphologyOpticsReport
	{
		bool bPassed = false;
		bool bUsedHardwareRhi = false;
		FString TargetName;
		int32 EvaluatedLod = 0;

		/** Primary failure code (or NONE): MORPH_OPTICS_INVALID_TARGET, MORPH_OPTICS_NO_TORSO_CONTOUR, MORPH_EXCESSIVE_LATERAL_APEX_SPLAY, MORPH_FLAT_HORIZONTAL_UNDERSIDE_PLANK, MORPH_UPPER_PECTORAL_C1_SLOPE_KINK, MORPH_SAGITTAL_SKI_RAMP_BEAK, MORPH_INTRA_MOUND_CONCAVE_SADDLE_DENT, MORPH_PERIPHERAL_SIDE_CURVE_DEFLATION, MORPH_TORPEDO_FLAT_SIDE_WALLS, MORPH_CONTINUUM_VOLUME_NON_MONOTONIC. */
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

		/** Enclosed 3D anterior mound prism volume above the ribcage chest-wall baseline (mL == cm^3). */
		float TotalMoundVolumeMl = 0.0f;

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
	 * MorphTarget continuum in one FCaptureSession (restoring curve weights on exit) to verify mL volume monotonicity.
	 */
	ADO_API FMorphologyOpticsReport AuditAnatomicalCrossSectionsAndContinuumOptics(
		UObject* TargetMeshOrComponent,
		const FMorphologyOpticsConfig& Config = FMorphologyOpticsConfig());
}

#endif // ADO_WITH_MORPHOLOGY_OPTICS
