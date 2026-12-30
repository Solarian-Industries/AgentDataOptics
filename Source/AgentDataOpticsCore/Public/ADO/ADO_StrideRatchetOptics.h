// Copyright 2026 Solarian Industries LLC. All Rights Reserved.
// Pure-C++ Multi-Stride Continuous Walk Hem Ratchet, Floor-Sag Step-Over, Lower-Leg Wrap & Dorsal-Instep Tunneling Optics Lens
// (ZERO UHT macros, ZERO ChaosCloth plugin link dependency, vendor-safe via ADO_NS / ADO_API).

#pragma once

#include "CoreMinimal.h"
#include "ADO/ADO_Config.h"
#include "ADO/ADO_OpticsShared.h"
#include "ADO/ADO_Types.h"

#ifndef ADO_WITH_STRIDE_RATCHET_OPTICS
	#define ADO_WITH_STRIDE_RATCHET_OPTICS 1
#endif

#if ADO_WITH_STRIDE_RATCHET_OPTICS

class UAnimSequenceBase;
class UObject;
class USkeletalMeshComponent;

namespace ADO_NS
{
	struct FStrideRatchetOpticsConfig
	{
		/** SkeletalMesh LOD index to audit (default 0). */
		int32 ActiveLOD = 0;

		/** Initial standing/frame-0 warmup duration (sec) before multi-stride walk checkpoints start so baseline hem height & bell width reflect gravity-settled rest length (default 0.65s). */
		float InitialSettleSec = 0.65f;

		/** When true, extends t=0 gravity warmup in 0.15s bursts up to 1.50s until |dHemZ/dt| < 8 mm/s so baselines are never snapped mid-drop (default true). */
		bool bWaitForGravityEquilibrium = true;

		/** Total continuous locomotion walk duration (sec) stepped without cloth resets so multi-stride hem ratcheting manifests (<= 0 auto-selects 3 full animation loops clamped to [4.8, 16.0]s; default 4.8s). */
		float TotalWalkDurationSec = 4.80f;

		/** Physics sub-stepping frequency in Hz across the entire continuous walk (default 120.0 Hz; ignored in favor of TargetPieFps when bEnablePieHitchStressProfile is true). */
		float SubstepHz = 120.0f;

		/**
		 * When the body and garment are in a running Play world, step the whole game instead of only those two components
		 * (default true). Then the garment runs with the game's own tick order, cloth settings, colliders and floor.
		 */
		bool bStepRealPlay = true;

		/** Fixed frame rate (Hz) used while stepping real Play, in place of SubstepHz (default 60.0; TargetPieFps applies instead when bEnablePieHitchStressProfile is true). */
		float PlayFps = 60.0f;

		/** When true, simulates realistic variable-dt PIE frame stepping at TargetPieFps with periodic hitch spikes (1.85x dt) AND preserves UE 5.9's default p.ChaosCloth.UseTimeStepSmoothing=1 so low-FPS leg catching reproduces headless (default false). */
		bool bEnablePieHitchStressProfile = false;

		/** Target PIE frame rate (Hz) used when bEnablePieHitchStressProfile is true (default 45.0 FPS). */
		float TargetPieFps = 45.0f;

		/** When true on Hardware RHI, reads post-deformer GPU FGPUSkinCache VRAM (with Body+Face dispatched before Garment) at every checkpoint so active Body MorphTargets and SceneViewExtension/MeshDeformer clearances are captured (default true). */
		bool bUseGpuVramReadback = true;

		/** Number of evenly-spaced multi-stride measurement checkpoints across [0 .. TotalWalkDurationSec] (4..24, default 8). */
		int32 CheckpointCount = 8;

		/** Optional vertical offset (cm) added to the auto-detected lowest foot/sole floor plane (default 0.0 cm). */
		float FloorElevationOffsetCm = 0.0f;

		/** Max allowed irreversible upward ratchet rise (mm) of pelvis-normalized late-walk cycle hem trough/mean above settled baseline before flagging GARMENT_STRIDE_HEM_RIDEUP_RATCHET (default 45.0 mm). */
		float MaxAllowedNetHemRiseMm = 45.0f;

		/** Max allowed localized anterior-sector upward hem ratchet rise (mm) so front knee-snag catch cannot hide inside a 360-deg hem mean (default 55.0 mm; <= 0 disables). */
		float MaxAllowedAnteriorHemRiseMm = 55.0f;

		/** Max allowed downward hem sag (mm) below the detected sole/floor plane (foot step-over ratchet hazard) before flagging GARMENT_HEM_FLOOR_SAG_STEP_OVER (default 18.0 mm). */
		float MaxAllowedFloorSubmergenceMm = 18.0f;

		/** Minimum allowed ratio (0..1) of late-walk lower-skirt bell lateral width to settled baseline width before flagging GARMENT_LOWER_LEG_WRAP_COLLAPSE (default 0.62). */
		float MinAllowedBellWidthRetentionRatio = 0.62f;

		/** Maximum allowed fraction (0..1) of 12 azimuthal sectors around a lower leg (calf/shin) wrapped tightly (< 15 mm) simultaneously by collapsed skirt fabric (default 0.68). */
		float MaxAllowedShinWrapArcFraction = 0.68f;

		/** Minimum allowed ratio of closed-skirt hem circumference to peak locomotion stride envelope (2 * PeakLegSep + 20 cm) on full-length skirts before flagging GARMENT_HEM_GIRTH_TOO_NARROW_FOR_STRIDE (default 0.85; <= 0 disables). */
		float MinAllowedHemGirthToStrideRatio = 0.85f;

		/** Maximum allowed walking anterior waist-pouch outward bulge (mm, body-abdomen-subtracted, strictly below underbust) before flagging CLOTH_BUCKLED_OR_FOLDED (default 16.0 mm; <= 0 disables). */
		float MaxAllowedWalkWaistPouchMm = 16.0f;

		/** Whether to restore component animation & cloth states on exit (default true). */
		bool bRestoreStateOnExit = true;

		/** Optional output path for a pure-C++ 4-panel diagnostic strip PNG (Early Stride / Mid Walk / Late Walk / Multi-Stride HemZ & Width Trajectory Graph). */
		FString OptionalDiagnosticStripPngPath;

		/** Per-panel square pixel resolution for the diagnostic strip PNG (default 384). */
		int32 StripResolution = 384;

		/** Optional external IKRetarget / CopyPoseFromMesh source driver USkeletalMeshComponent to scrub instead of overwriting Body's AnimationMode (auto-discovered via reflection when null). */
		USkeletalMeshComponent* OptionalAnimationDriverComponent = nullptr;
	};

	struct FStrideRatchetCheckpointSample
	{
		float TimeSec = 0.0f;
		/** Pelvis-bob-compensated hem mean elevation above detected floor plane (cm). */
		float PelvisCompensatedHemMeanZCm = 0.0f;
		/** Pelvis-bob-compensated anterior-sector (Fwd > 0) hem elevation above detected floor plane (cm). */
		float PelvisCompensatedAnteriorHemZCm = 0.0f;
		/** Peak outward anterior waist-pouch bulge observed at this walk checkpoint (mm). */
		float WaistPouchBulgeMm = 0.0f;
		/** Raw 5th-percentile lowest hem elevation above detected floor plane (cm; < 0 = sagged below floor into foot path). */
		float RawHemP05AboveFloorCm = 0.0f;
		/** Lateral opening width of the lower hem loop (cm). */
		float HemLateralWidthCm = 0.0f;
		/** Ratio of current HemLateralWidthCm to settled baseline width. */
		float BellWidthRetentionRatio = 1.0f;
		/** Peak azimuthal wrap fraction (0..1 across 12 sectors) around left or right lower shin. */
		float PeakShinWrapArcFraction = 0.0f;
		/** Count of lower-leg / dorsal-instep body vertices protruding outside the enclosing skirt cone above hem height. */
		int32 LowerLegTunnelingVertexCount = 0;
	};

	struct FStrideRatchetOpticsReport
	{
		bool bPassed = false;
		bool bUsedHardwareRhi = false;
		bool bSteppedLiveClothSimulation = false;
		bool bUsedGpuVramCheckpoints = false;
		bool bUsedPieHitchProfile = false;
		bool bDetectedBifurcatedTrousers = false;
		FString BodyTargetName;
		FString GarmentTargetName;
		FString AnimationName;

		/**
		 * Primary failure code (or NONE):
		 * STRIDE_RATCHET_INVALID_INPUT,
		 * STRIDE_RATCHET_UNREADABLE_GEOMETRY,
		 * GARMENT_HEM_FLOOR_SAG_STEP_OVER,
		 * GARMENT_STRIDE_HEM_RIDEUP_RATCHET,
		 * GARMENT_LOWER_LEG_WRAP_COLLAPSE,
		 * GARMENT_BODY_POKE_THROUGH,
		 * GARMENT_HEM_GIRTH_TOO_NARROW_FOR_STRIDE,
		 * CLOTH_BUCKLED_OR_FOLDED,
		 * PLAY_STOPPED_EARLY,
		 * PLAY_MOTION_OVERRIDDEN.
		 */
		FString FailureCode = TEXT("NONE");
		TArray<FString> FailureCodes;

		int32 EvaluatedCheckpointCount = 0;
		int32 TotalSimulatedSubsteps = 0;
		float DetectedFloorZCm = 0.0f;

		/** Gravity-settled baseline hem mean elevation above floor (cm) and lateral bell width (cm) at t = 0. */
		float BaselineHemMeanAboveFloorCm = 0.0f;
		float BaselineHemLateralWidthCm = 0.0f;

		/** Late-walk cycle trough-to-baseline irreversible upward hem ratchet rise (mm; periodic stride kicks that return to ankle score ~0 mm). */
		float NetHemRatchetRiseMm = 0.0f;

		/** Late-walk anterior-sector (front knee-snag) upward hem ratchet rise (mm). */
		float AnteriorSectorNetHemRiseMm = 0.0f;

		/** Closed-skirt hem loop circumference (cm) vs peak locomotion stride envelope ratio. */
		float MeasuredHemCircumferenceCm = 0.0f;
		float PeakKneeStrideSepCm = 0.0f;
		float PeakAnkleStrideSepCm = 0.0f;
		float HemGirthToStrideEnvelopeRatio = 1.0f;

		/** Peak walking anterior waist-pouch outward bulge across all checkpoints (mm). */
		float PeakWalkWaistPouchBulgeMm = 0.0f;

		/** Checkpoints where the shared pouch check failed (bulge over the limit with a sharp lip or folds, or 5+ folded triangles). */
		int32 WaistPouchBuckledCheckpointCount = 0;

		/** Linear regression upward hem drift slope across the walk (mm/sec). */
		float HemElevationSlopeMmPerSec = 0.0f;

		/** Peak downward hem sag below the detected sole/floor plane across all checkpoints (mm; > 0 = below floor). */
		float WorstFloorSubmergenceMm = 0.0f;

		/** Minimum lower-skirt lateral bell width retention ratio observed in late walk (1.0 = full A-line width retained; < 0.62 = collapsed around legs). */
		float MinLateBellWidthRetentionRatio = 1.0f;

		/** Peak azimuthal wrap fraction (0..1) of skirt fabric hugging a lower shin cylinder across 12 sectors. */
		float PeakShinWrapArcFraction = 0.0f;

		/** Peak count of lower-leg / dorsal-instep body skin vertices spearing outside the enclosing skirt bell above hem height. */
		int32 PeakLowerLegTunnelingVertexCount = 0;

		/** How real Play was stepped, if it was. */
		FPlayStepStats Play;

		TArray<FStrideRatchetCheckpointSample> Checkpoints;
		TArray<FOpticsVertexOffender> TopOffenders;
		FString DiagnosticStripPngPath;
		FString SummaryJson;
		FString SummaryLog;
	};

	/**
	 * Continuously steps a character + garment across multiple full locomotion stride cycles at 120 Hz with ZERO mid-walk
	 * cloth resets to catch multi-stride hysteresis failures that single-frame & single-cycle sweeps miss:
	 * 1) Irreversible cycle-over-cycle upward hem ratcheting (GARMENT_STRIDE_HEM_RIDEUP_RATCHET, cleanly distinguishing
	 *    monotonic knee-bound ride-up from periodic stride kick that returns to ankle level),
	 * 2) Gravity floor-sag below sole level into the swinging foot's step-over path (GARMENT_HEM_FLOOR_SAG_STEP_OVER),
	 * 3) Lower-leg azimuthal skirt wrapping & A-line bell-width collapse (GARMENT_LOWER_LEG_WRAP_COLLAPSE), and
	 * 4) Uncovered shin / dorsal-instep tunneling outside the skirt hem loop (GARMENT_BODY_POKE_THROUGH).
	 * Works in both Live GPU and -NullRHI.
	 */
	ADO_API FStrideRatchetOpticsReport RunMultiStrideGarmentRatchetOptics(
		UObject* BodyMeshOrComponent,
		UObject* GarmentMeshOrComponent,
		UAnimSequenceBase* LocomotionAnimation,
		const FStrideRatchetOpticsConfig& Config = FStrideRatchetOpticsConfig());
}

#endif // ADO_WITH_STRIDE_RATCHET_OPTICS
