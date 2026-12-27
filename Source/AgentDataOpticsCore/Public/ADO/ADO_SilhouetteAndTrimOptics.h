// Copyright 2026 Solarian Industries LLC. All Rights Reserved.
// Pure-C++ Vertical Silhouette Continuity & Garment Trim / Hem / Fold-Rim Fidelity Optics Lens
// (ZERO UHT macros, vendor-safe via ADO_NS / ADO_API).

#pragma once

#include "CoreMinimal.h"
#include "ADO/ADO_Config.h"

#ifndef ADO_WITH_SILHOUETTE_TRIM_OPTICS
	#define ADO_WITH_SILHOUETTE_TRIM_OPTICS 1
#endif

#if ADO_WITH_SILHOUETTE_TRIM_OPTICS

class UObject;

namespace ADO_NS
{
	struct FSilhouetteAndTrimConfig
	{
		/** Mesh LOD index to extract geometry from (default 0). */
		int32 ActiveLOD = 0;

		/** Maximum allowed abrupt horizontal shelf / slope-reversal ledge step (mm) over <= 2 vertical Z bands before flagging SILHOUETTE_SLOPE_REVERSAL_SHELF. */
		float MaxAllowedShelfStepMm = 18.0f;

		/** Minimum peak-to-trough amplitude (mm) for a vertical oscillation extremum to count toward SILHOUETTE_LIMB_RIPPLE_OSCILLATION. */
		float MinRippleAmplitudeMm = 8.0f;

		/** Minimum sustained alternating slope reversals (>= MinRippleAmplitudeMm) along a profile curve to flag SILHOUETTE_LIMB_RIPPLE_OSCILLATION. */
		int32 MinRippleAlternations = 3;

		/** Maximum allowed neckline/V-neck opening width drift fraction (0.25 = 25%) relative to OptionalReferenceUnalteredMesh before flagging TRIM_OPENING_WIDTH_DRIFT_OR_CROSSOVER. */
		float MaxAllowedNecklineWidthDriftRatio = 0.25f;

		/** Maximum allowed localized hem snag arch / levelness pull-up (mm) above the median hem Z before flagging HEM_LEVELNESS_OR_SNAG_ARCH. */
		float MaxAllowedHemSnagArchMm = 35.0f;

		/** Maximum allowed sustained hem back-roll / S-fold curl angle (deg) before flagging HEM_LEVELNESS_OR_SNAG_ARCH. */
		float MaxAllowedHemBackRollCurlDeg = 135.0f;

		/** Optional output path for a pure-C++ 4-panel orthographic diagnostic strip PNG (Front Silhouette / Side Silhouette / Trim & Hem Loops / Profile Curves). */
		FString OptionalDiagnosticStripPngPath;

		/** Per-panel square pixel resolution for the diagnostic strip PNG (default 384). */
		int32 StripResolution = 384;
	};

	struct FSilhouetteBandSample
	{
		float HeightZCm = 0.0f;
		float NormalizedHeight = 0.0f;
		float LeftExtentCm = 0.0f;
		float RightExtentCm = 0.0f;
		float FrontExtentCm = 0.0f;
		float BackExtentCm = 0.0f;
		float BilateralExtentDiffMm = 0.0f;
	};

	struct FTrimRimLoopSummary
	{
		/** Neckline, Hem, Armhole_L, Armhole_R, Cuff_L, Cuff_R, or Opening. */
		FString LoopRole;
		/** OpenBoundary (single-wall 1-manifold) or WatertightFoldRim (double-wall bevel / >=155 deg fold). */
		FString RimKind;
		int32 EdgeCount = 0;
		bool bIsClosedLoop = false;
		float MeanHeightZCm = 0.0f;
		float OpeningWidthCm = 0.0f;
		float OpeningDepthCm = 0.0f;
		float HeightSpanCm = 0.0f;
		float LocalizedSnagArchMm = 0.0f;
		int32 MidlineCrossoverCount = 0;
		float MaxBackRollCurlDeg = 0.0f;
		float MaxRimSawtoothStepMm = 0.0f;
		int32 SawtoothNotchVertexCount = 0;
	};

	struct FSilhouetteAndTrimReport
	{
		bool bPassed = false;
		bool bUsedHardwareRhi = false;
		FString TargetName;
		FString ReferenceName;
		/** Primary failure code (or NONE): SILHOUETTE_INVALID_TARGET, SILHOUETTE_UNREADABLE_MESH, SILHOUETTE_UNREADABLE_REFERENCE, SILHOUETTE_SLOPE_REVERSAL_SHELF, SILHOUETTE_LIMB_RIPPLE_OSCILLATION, TRIM_OPENING_WIDTH_DRIFT_OR_CROSSOVER, HEM_LEVELNESS_OR_SNAG_ARCH. */
		FString FailureCode = TEXT("NONE");
		TArray<FString> FailureCodes;

		int32 EvaluatedLod = 0;
		int32 OuterVertexCount = 0;
		int32 EvaluatedBandCount = 0;
		bool bIsDoubleWalledMesh = false;
		int32 DetectedRimLoopCount = 0;

		/** Worst abrupt horizontal shelf / slope-reversal step (mm) across R_left(Z), R_right(Z), Y_front(Z), Y_back(Z). */
		float WorstShelfStepMm = 0.0f;
		FString WorstShelfProfileName;
		float WorstShelfHeightZCm = 0.0f;
		int32 ShelfDefectCount = 0;

		/** Worst sustained vertical ripple oscillation count and peak-to-trough amplitude (mm). */
		int32 WorstRippleAlternationCount = 0;
		float WorstRippleAmplitudeMm = 0.0f;
		FString WorstRippleProfileName;

		/** Neckline / V-neck metrics (width in cm, drift ratio vs optional stature-normalized reference, and apex bowtie crossovers). */
		bool bDetectedNecklineLoop = false;
		float NecklineOpeningWidthCm = 0.0f;
		float ReferenceNecklineWidthCm = 0.0f;
		float NecklineWidthDriftRatio = 0.0f;
		int32 NecklineCrossoverCount = 0;

		/** Lower hem metrics (localized snag arch mm above median/stride-plane hem Z, total hem height drop mm, S-fold / back-roll curl deg, and detached sleeve-band exclusion count). */
		bool bDetectedHemLoop = false;
		float HemLocalizedSnagArchMm = 0.0f;
		float HemTotalLevelDropMm = 0.0f;
		float HemMaxBackRollCurlDeg = 0.0f;
		int32 DetachedLimbContourExcludedBandCount = 0;

		/** Asymmetric one-sided lateral wing/spike outlier (mm) on |LeftExtent(Z) - RightExtent(Z)| relative to smooth bilateral pose trend, plus 1D rim sawtooth/V-notch jaggedness (mm). */
		float MaxBilateralWingOutlierMm = 0.0f;
		int32 BilateralWingOutlierBandCount = 0;
		float MaxRimSawtoothStepMm = 0.0f;

		TArray<FSilhouetteBandSample> ProfileBands;
		TArray<FTrimRimLoopSummary> RimLoops;
		FString DiagnosticStripPngPath;
		FString SummaryJson;
		FString SummaryLog;
	};

	/**
	 * Audits a garment or character mesh/component's vertical outer silhouette continuity (R_left(Z), R_right(Z),
	 * Y_front(Z), Y_back(Z)) and opening/trim/hem rim loops across BOTH single-walled open borders AND watertight
	 * double-walled 155..180 deg fold rims. Catches horizontal hip/sub-gluteal shelves, high-frequency shin/skirt
	 * ripples, V-neck width drift or apex bowtie crossovers (optionally vs a stature-normalized reference mesh),
	 * and localized hem snag arches or rolled-back hem curls. Works in both Live GPU and -NullRHI.
	 */
	ADO_API FSilhouetteAndTrimReport AuditSilhouetteAndTrimFidelity(
		UObject* TargetMeshOrComponent,
		UObject* OptionalReferenceUnalteredMeshOrComponent = nullptr,
		const FSilhouetteAndTrimConfig& Config = FSilhouetteAndTrimConfig());
}

#endif // ADO_WITH_SILHOUETTE_TRIM_OPTICS
