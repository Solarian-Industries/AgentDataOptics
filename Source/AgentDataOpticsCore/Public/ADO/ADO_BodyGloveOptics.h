// Copyright 2026 Solarian Industries LLC. All Rights Reserved.
// Pure-C++ Dual-State Transitional Garment / Body-Glove Apex Conformity & "Digital Sheer X-Ray" Optics Lens
// Audits State A (Base/Warm/Relaxed) <-> State B (Target/Cold/Flexed/Morphed) macro GPU VRAM & G-Buffers for
// radial slack-wedge bunching, apex tip air-pockets, medial overhang ledges, bottle-cap crown plateaus,
// <4-edge origami faceting, >75-deg vacuum-button base undercuts, 0-deg unrotated LBS shading normals,
// cross-LOD MorphLODModels survival, pigment-to-3D-sulcus drift, and Panel-4 Digital Sheer X-Ray overlay
// (ZERO UHT macros, ZERO extra UE plugin dependencies, vendor-safe via ADO_NS / ADO_API).

#pragma once

#include "CoreMinimal.h"
#include "ADO/ADO_Config.h"

#ifndef ADO_WITH_BODY_GLOVE_OPTICS
	#define ADO_WITH_BODY_GLOVE_OPTICS 1
#endif

#if ADO_WITH_BODY_GLOVE_OPTICS

class UObject;
class UPrimitiveComponent;

namespace ADO_NS
{
	struct FBodyGloveOpticsConfig
	{
		/** Optional MorphTarget name driving State A (weight 0) -> State B (StateBMorphWeight) on Body and/or Garment (restored on exit). */
		FName OptionalTransitionMorphName = NAME_None;

		/** Morph weight applied in State B when OptionalTransitionMorphName is specified (default 1.0). */
		float StateBMorphWeight = 1.0f;

		/** Optional bone name anchoring FocusCenterWorld (e.g. "clavicle_pec_l", "pp_LeftBreast"); NAME_None uses FocusCenterWorld or auto-locates peak State A->B displacement apex. */
		FName OptionalFocusBoneName = NAME_None;

		/** World-space focus point (or offset from OptionalFocusBoneName when bone is valid); ZeroVector auto-locates peak apex relief/displacement. */
		FVector FocusCenterWorld = FVector::ZeroVector;

		/** Tight macro ROI radius (cm) around the apex landmark (default 8.0 cm). */
		float FocusRadiusCm = 8.0f;

		/** Max allowed circumferential radial slack-wedge oscillation amplitude (mm) when >= 3 circumferential waves exist (default 1.2 mm). */
		float MaxAllowedRadialSlackAmplitudeMm = 1.2f;

		/** Max allowed 3D apex tip air-pocket gap (mm) between outer garment crown and underlying State-B body apex (default 2.2 mm). */
		float MaxAllowedTipAirPocketMm = 2.2f;

		/** Max allowed BaseColor pigment-ring to 3D curvature-sulcus radial drift (mm; <= 0 disables fail gate while still measuring). */
		float MaxAllowedPigmentToSulcusDriftMm = 3.0f;

		/** Per-panel square pixel resolution for tight macro AOV capture and 4-panel Digital Sheer X-Ray PNG (default 384). */
		int32 Resolution = 384;

		/** Optional output path for a pure-C++ 4-panel diagnostic PNG (Panel 4 = Digital Sheer X-Ray garment-over-body cutaway even on 100% opaque fabric). */
		FString OptionalDiagnosticStripPngPath;
	};

	struct FBodyGloveOpticsReport
	{
		bool bPassed = false;
		bool bUsedHardwareRhi = false;
		FString BodyTargetName;
		FString GarmentTargetName;
		FVector EvaluatedApexWorld = FVector::ZeroVector;
		float DetectedApexRadiusCm = 0.0f;

		/** Primary failure code (or NONE): CONFORM_INVALID_INPUT, CONFORM_RADIAL_SLACK_WEDGE_BUNCHING, CONFORM_APEX_TIP_AIR_POCKET_OR_LEDGE, CONFORM_BOTTLE_CAP_CROWN_PLATEAU, CONFORM_COARSE_ORIGAMI_APEX_FACETING, CONFORM_VACUUM_BUTTON_BASE_UNDERCUT, CONFORM_UNROTATED_SHADING_NORMALS, CONFORM_MORPH_LOD_REMAP_COLLAPSE, CONFORM_PIGMENT_TO_SULCUS_DRIFT. */
		FString FailureCode = TEXT("NONE");
		TArray<FString> FailureCodes;

		/** State A -> State B peak 3D apex relief gain (mm). */
		float StateBApexReliefGainMm = 0.0f;

		/** Number of circumferential radial slack-wedge waves detected around the annular apex skirt. */
		int32 RadialSlackWedgeWaveCount = 0;

		/** Peak radial slack-wedge oscillation amplitude (mm) around the annular apex skirt. */
		float MaxRadialSlackAmplitudeMm = 0.0f;

		/** Signed 3D garment-to-body gap (mm) at the apex tip (> MaxAllowedTipAirPocketMm = floating tent air-pocket; < -0.50 mm = tip poke). */
		float TipAirPocketGapMm = 0.0f;

		/** Medial/underside overhang tenting ledge slope angle (deg from body tangent; > 38 deg with air gap = medial horizontal overhang ledge). */
		float MedialOverhangLedgeSlopeDeg = 0.0f;

		/** Fraction [0..1] of apex-crown triangles flattened within 6 deg of the apex normal (> 0.68 on >= 2.5 mm relief = bottle-cap plateau). */
		float CrownPlateauFlatnessRatio = 0.0f;

		/** Distinct triangle edges spanning across the elevated apex crown (< 4 on >= 3.0 mm relief = coarse origami faceting). */
		int32 ApexSpanningEdgeCount = 0;

		/** Peak inward base undercut turn angle (deg) around the feature sulcus (> 75 deg = vacuum-button undercut). */
		float MaxBaseUndercutAngleDeg = 0.0f;

		/** State A -> State B 3D geometric triangle slope tilt gain (deg) vs GPU/vertex shading-normal tilt gain (deg). */
		float GeometricSlopeGainDeg = 0.0f;
		float ShadingNormalTiltGainDeg = 0.0f;
		float NormalToGeoTiltGainRatio = 1.0f;

		/** Multi-LOD MorphLODModels survival across LOD 0..N-1 (count of higher LODs that lost all deltas or exploded > 3.5x LOD0 peak delta). */
		int32 CollapsedOrExplodedMorphLodCount = 0;

		/** Radial drift (mm) between unlit BaseColor pigment border ring and 3D sulcus curvature ring (-1 when no pigment contrast ring exists). */
		float PigmentToSulcusDriftMm = -1.0f;

		FString DiagnosticStripPngPath;
		FString SummaryLog;
	};

	/**
	 * Evaluates dual-state (State A <-> State B) macro conformity of a skin-tight/knit garment over an underlying body
	 * (or single-mesh anatomical transition when OptionalGarmentComponent is null/same as BodyTarget), including radial
	 * slack-wedge bunching, tip air pockets, bottle-cap plateaus, <4-edge origami faceting, >75-deg button undercuts,
	 * unrotated LBS shading normals, cross-LOD MorphLODModels remap survival, BaseColor pigment-to-sulcus drift, and
	 * a Panel-4 "Digital Sheer X-Ray" overlay showing opaque garments semi-translucently over the body silhouette.
	 */
	ADO_API FBodyGloveOpticsReport RunTransitionalGarmentConformityOptics(
		UObject* BodyMeshOrComponent,
		UObject* OptionalGarmentMeshOrComponent = nullptr,
		UObject* OptionalStateBGarmentOverride = nullptr,
		const FBodyGloveOpticsConfig& Config = FBodyGloveOpticsConfig());
}

#endif // ADO_WITH_BODY_GLOVE_OPTICS
