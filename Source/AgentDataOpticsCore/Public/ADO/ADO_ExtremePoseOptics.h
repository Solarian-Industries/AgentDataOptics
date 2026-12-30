// Copyright 2026 Solarian Industries LLC. All Rights Reserved.
// Pure-C++ Extreme-Pose, Gravity-Inverted Cloth Tenting ("On All Fours"), 90-deg Hip-Flexion Skirt Physics
// ("Velma" Honest-Physics vs Solver-Bug Separation), Kneeling-in-Prayer Floor Pooling & Stand-Up Recovery Optics Lens
// (ZERO UHT macros, ZERO ChaosCloth plugin link dependency, vendor-safe via ADO_NS / ADO_API).

#pragma once

#include "CoreMinimal.h"
#include "ADO/ADO_Config.h"
#include "ADO/ADO_OpticsShared.h"
#include "ADO/ADO_Types.h"

#ifndef ADO_WITH_EXTREME_POSE_OPTICS
	#define ADO_WITH_EXTREME_POSE_OPTICS 1
#endif

#if ADO_WITH_EXTREME_POSE_OPTICS

class UAnimSequenceBase;
class UObject;
class USkeletalMeshComponent;

namespace ADO_NS
{
	struct FExtremePoseOpticsConfig
	{
		/** SkeletalMesh LOD index to audit (default 0). */
		int32 ActiveLOD = 0;

		/** Garment style hint: "fitted" disables loose-bodice downward gravity-tenting failure; "tunic", "robe", or "loose" enforces gravity tenting (default "tunic"). */
		FString GarmentStyle = TEXT("tunic");

		/** Gravity settle warmup duration (sec) at t = 0 before stepping the extreme-pose trajectory (default 0.45s). */
		float InitialSettleSec = 0.45f;

		/** Physics sub-stepping frequency (Hz) across the entire continuous trajectory with zero mid-clip cloth resets (default 120.0 Hz). */
		float SubstepHz = 120.0f;

		/**
		 * When the body and garment are in a running Play world, step the whole game instead of only those two components
		 * (default true). Then the garment runs with the game's own tick order, cloth settings, colliders and floor.
		 */
		bool bStepRealPlay = true;

		/** Fixed frame rate (Hz) used while stepping real Play, in place of SubstepHz (default 60.0). */
		float PlayFps = 60.0f;

		/** Number of evenly-spaced checkpoints across [0 .. ClipLen] (6..32, default 12). */
		int32 CheckpointCount = 12;

		/** When true on Hardware RHI, reads post-deformer GPU FGPUSkinCache VRAM at every checkpoint (default true). */
		bool bUseGpuVramReadback = true;

		/** Optional vertical offset (cm) added to the auto-detected lowest foot/sole floor plane (default 0.0 cm). */
		float FloorElevationOffsetCm = 0.0f;

		/** Minimum torso pitch from vertical upright (deg) required to enforce loose-bodice gravity tenting (default 55.0 deg). */
		float MinTorsoPitchForGravityTentDeg = 55.0f;

		/** Minimum expected downward (-WorldZ) loose-bodice gravity tenting sag (mm) above upright anterior standoff when torso pitches >= MinTorsoPitchForGravityTentDeg before flagging BODICE_GRAVITY_TENTING_FROZEN_BY_ANIMDRIVE (default 6.0 mm; <= 0 disables). */
		float MinExpectedLooseGravityTentMm = 6.0f;

		/** Minimum expected downward (-WorldZ) rear-hem drape drop angle (deg below horizontal) behind pitched hips (>= 45 deg torso pitch or >= 70 deg hip flexion) before flagging SKIRT_STIFF_BOARD_GRAVITY_DEFY (default 22.0 deg; <= 0 disables). */
		float MinExpectedRearHemDropDeg = 22.0f;

		/** Maximum allowed anterior groin/pelvis-fold cloth standoff balloon delta (mm) at >= 70 deg hip flexion vs upright baseline before flagging EXTREME_POSE_PELVIS_COLLIDER_BALLOON (default 35.0 mm; <= 0 disables). Separated from gravity-aligned downward drape on loose tunics/robes. */
		float MaxAllowedPelvisBalloonDeltaMm = 35.0f;

		/** Maximum allowed horizontal posterior rear-glute shelf overhang delta (mm) in the upper glute/hip band above the floor pool before flagging EXTREME_POSE_REAR_PELVIS_SHELF_OVERHANG (catches rigid "phantom second butt" horizontal jut on all-fours; default 55.0 mm; <= 0 disables). */
		float MaxAllowedPosteriorPelvisShelfMm = 55.0f;

		/**
		 * Maximum allowed loft (mm) of cloth above skin that faces up, before flagging EXTREME_POSE_UPWARD_SURFACE_GRAVITY_LOFT
		 * (default 20.0 mm; <= 0 disables). Gravity should lay cloth onto any skin facing up, in any pose and on any body part.
		 * Hollows that cloth can honestly bridge are subtracted first, and the loft must persist over 2 consecutive checkpoints.
		 */
		float MaxAllowedUpwardSurfaceLoftMm = 20.0f;

		/** Minimum Dot(BodyWorldNormal, +WorldZ) for skin to count as facing up (default 0.45). */
		float MinUpwardNormalDot = 0.45f;

		/** A cloth simulation point counts as inside the body when it is deeper than this under the skin (default 1.0 mm). */
		float RawInsideToleranceMm = 1.0f;

		/**
		 * Maximum allowed share (percent) of free cloth simulation points inside the body before flagging CLOTH_SOLVER_INSIDE_BODY
		 * (default 1.0; <= 0 disables). Measured before any GPU clean-up pass, so it also catches cloth that such a pass hides.
		 * Must hold over 2 consecutive checkpoints.
		 */
		float MaxAllowedRawInsidePct = 1.0f;

		/** Maximum allowed downward hem submergence (mm) below FloorZ during kneeling/all-fours before flagging GARMENT_FLOOR_POOL_TUNNELING (default 15.0 mm; <= 0 disables). */
		float MaxAllowedFloorSubmergenceMm = 15.0f;

		/** Maximum allowed stand-up transition peak vertex snap/snag jump (mm) during kneel-to-stand recovery before flagging GARMENT_STANDUP_HEM_SNAG_EXPLOSION (default 45.0 mm; <= 0 disables). */
		float MaxAllowedStandUpSnapMm = 45.0f;

		/** Maximum allowed post-standup residual upward hem rise (mm) above upright baseline after returning to standing before flagging GARMENT_STANDUP_HEM_SNAG_EXPLOSION (default 60.0 mm; <= 0 disables). */
		float MaxAllowedPostStandUpResidualRiseMm = 60.0f;

		/** Maximum allowed quadruped/all-fours palm-to-floor hovering gap (mm) when hands are lowered into floor support before flagging EXTREME_POSE_FLOATING_HANDS_GAP (default 20.0 mm; <= 0 disables). */
		float MaxAllowedQuadrupedHandFloorGapMm = 20.0f;

		/** Maximum allowed downward thumb protrusion (mm) below palm/finger lowest plane during quadruped floor support (catches vertical thumb kickstands; default 12.0 mm; <= 0 disables). */
		float MaxAllowedQuadrupedThumbBelowPalmMm = 12.0f;

		/** Maximum allowed floor-pooled hem border edges piercing non-adjacent upper skirt triangles before flagging EXTREME_POSE_FLOOR_HEM_SELF_INTERSECTION (default 6; <= 0 disables). */
		int32 MaxAllowedFloorHemSelfIntersectionCount = 6;

		/** Whether to restore animation and cloth simulation states on exit (default true). */
		bool bRestoreStateOnExit = true;

		/** Optional output path for a pure-C++ 4-panel diagnostic strip PNG (Peak Pitch Side / Floor-Pool Kneel Side / Stand-Up Recovery / Multi-Phase Pose & Defect Graph). */
		FString OptionalDiagnosticStripPngPath;

		/** Per-panel square pixel resolution for the diagnostic strip PNG (default 384). */
		int32 StripResolution = 384;

		/** Optional external IKRetarget / CopyPoseFromMesh animation driver USkeletalMeshComponent (auto-discovered when null). */
		USkeletalMeshComponent* OptionalAnimationDriverComponent = nullptr;
	};

	/** Loft of cloth above upward-facing skin in one pose. Contains no anatomical region logic. */
	struct FUpwardSurfaceLoftResult
	{
		/** Upward-facing skin vertices with cloth over them. 0 means nothing was measurable. */
		int32 SampleCount = 0;
		/** Highest patch-median clearance (mm) after subtracting honest bridging. This is the gated value. */
		float WorstPatchLoftMm = 0.0f;
		/** Unadjusted clearance (mm) of that same patch. */
		float WorstPatchRawGapMm = 0.0f;
		/** 90th-percentile bridge-adjusted clearance (mm) over all samples. */
		float LoftP90Mm = 0.0f;
		int32 WorstBodyVertexIndex = INDEX_NONE;
		FVector WorstLocationCm = FVector::ZeroVector;
	};

	/** How far the cloth solver let the cloth into the body in one frame. Contains no anatomical region logic. */
	struct FRawClothDepthResult
	{
		bool bEvaluated = false;
		/** Why it was not evaluated (empty when it was). */
		FString Note;
		/** Simulation points that are free to move. Points pinned to the body are left out. */
		int32 FreePointCount = 0;
		int32 InsidePointCount = 0;
		float InsidePct = 0.0f;
		float DeepestMm = 0.0f;
		/** The same test on the drawn garment, after any GPU clean-up. Deep raw cloth with a clean drawn garment means the clean-up hides it. */
		int32 RenderedInsideVertexCount = 0;
		float RenderedDeepestMm = 0.0f;
		FVector DeepestLocationCm = FVector::ZeroVector;
		/** Location only, never a gate input. */
		FString NearestBone;
	};

	struct FExtremePoseCheckpointSample
	{
		float TimeSec = 0.0f;
		float TorsoPitchFromUpDeg = 0.0f;
		/** True when anterior torso normal faces downward toward world -Z (Dot(TorsoFwd, -WorldZ) > 0.35), distinguishing forward bow/all-fours from backward arch. */
		bool bTorsoFacingDown = true;
		float MaxHipFlexionDeg = 0.0f;
		float MaxKneeFlexionDeg = 0.0f;
		float PelvisHeightAboveFloorCm = 0.0f;
		/** Downward (-WorldZ) loose bodice gravity tent drop (mm) relative to upright anterior chest standoff. */
		float BodiceGravityTentDropMm = 0.0f;
		/** Downward angle (deg below horizontal) of the rear skirt hem behind pitched hips. */
		float RearHemGravityDropDeg = 90.0f;
		/** Informational telemetry only: smooth rear-hem ride-up / exposure rise along upper thighs at high hip flexion (mm; NOT a failure on honest short-skirt physics). */
		float RearSkirtExposureRiseMm = 0.0f;
		/** Anterior groin/pelvis-fold cloth standoff delta vs upright baseline (mm). */
		float PelvisFoldBalloonDeltaMm = 0.0f;
		/** Informational downward (-WorldZ) gravity drape at pelvis/belly on gravity-inverted loose tunics/robes (mm; separated from collider ballooning). */
		float PelvisGravityDrapeDropMm = 0.0f;
		/** Horizontal posterior rear-glute/hip shelf overhang delta (mm) above the floor pool along HorizBackDir (catches "phantom second butt" shelf on all-fours). */
		float PosteriorPelvisShelfOverhangMm = 0.0f;
		/** Lowest hem P05 submergence below FloorZ (mm; > 0 = below floor). */
		float FloorSubmergenceMm = 0.0f;
		/** Horizontal floor-pool spread radius (cm) of hem vertices resting within 0..4 cm above FloorZ. */
		float FloorPoolSpreadCm = 0.0f;
		/** Pelvis-normalized hem elevation above FloorZ (cm). */
		float HemMeanAboveFloorCm = 0.0f;
		/** Glute/thigh/pelvis vertices poking through the skirt seat wall at this checkpoint. */
		int32 SeatOrThighPokeVertCount = 0;
		/** Upper-torso/chest/axilla vertices poking through the bodice/sleeve wall at this checkpoint (separated from SeatOrThigh). */
		int32 UpperTorsoOrAxillaPokeVertCount = 0;
		/** Knee/shin vertices poking through the anterior skirt wall at this checkpoint. */
		int32 KneeOrShinPokeVertCount = 0;
		/** Single-step peak hem vertex snap jump (mm) since the previous checkpoint during stand-up recovery. */
		float HemTransitionSnapMm = 0.0f;
		/** True when both hands are lowered into floor-support quadruped stance (distinguishing All-Fours from raised-hand KneelPrayer). */
		bool bQuadrupedHandsLowered = false;
		/** Worst left/right lowest palm-to-floor vertical gap (mm) during quadruped hand support. */
		float QuadrupedHandFloorGapMm = 0.0f;
		/** Worst left/right thumb-below-palm vertical drop (mm) during quadruped hand support (catches downward thumb kickstands). */
		float QuadrupedThumbBelowPalmMm = 0.0f;
		/** Number of floor-pooled bottom-hem border edges piercing non-adjacent upper-skirt triangles at this checkpoint. */
		int32 FloorHemSelfIntersectionCount = 0;
		/** Loft of cloth above upward-facing skin at this checkpoint. */
		FUpwardSurfaceLoftResult UpwardLoft;
		/** Location only, never a gate input: bone nearest to the worst loft patch. */
		FString UpwardLoftNearestBone;
		/** Cloth inside the body at this checkpoint, before any GPU clean-up. */
		FRawClothDepthResult RawDepth;
	};

	struct FExtremePoseOpticsReport
	{
		bool bPassed = false;
		bool bUsedHardwareRhi = false;
		bool bSteppedLiveClothSimulation = false;
		bool bUsedGpuVramCheckpoints = false;
		FString BodyTargetName;
		FString GarmentTargetName;
		FString AnimationName;
		FString AppliedGarmentStyle = TEXT("tunic");

		/**
		 * Primary failure code (or NONE):
		 * EXTREME_POSE_INVALID_INPUT,
		 * EXTREME_POSE_UNREADABLE_GEOMETRY,
		 * BODICE_GRAVITY_TENTING_FROZEN_BY_ANIMDRIVE,
		 * SKIRT_STIFF_BOARD_GRAVITY_DEFY,
		 * EXTREME_POSE_REAR_PELVIS_SHELF_OVERHANG,
		 * EXTREME_POSE_UPWARD_SURFACE_GRAVITY_LOFT,
		 * EXTREME_POSE_SEAT_OR_THIGH_POKE_THROUGH,
		 * EXTREME_POSE_UPPER_TORSO_OR_AXILLA_POKE_THROUGH,
		 * EXTREME_POSE_PELVIS_COLLIDER_BALLOON,
		 * GARMENT_FLOOR_POOL_TUNNELING,
		 * EXTREME_POSE_FLOOR_HEM_SELF_INTERSECTION,
		 * EXTREME_POSE_FLOATING_HANDS_GAP,
		 * EXTREME_POSE_KNEE_OR_SHIN_TUNNELING,
		 * GARMENT_STANDUP_HEM_SNAG_EXPLOSION,
		 * CLOTH_SOLVER_INSIDE_BODY,
		 * PLAY_STOPPED_EARLY,
		 * PLAY_MOTION_OVERRIDDEN.
		 */
		FString FailureCode = TEXT("NONE");
		TArray<FString> FailureCodes;

		/** How real Play was stepped, if it was. */
		FPlayStepStats Play;

		int32 EvaluatedCheckpointCount = 0;
		int32 TotalSimulatedSubsteps = 0;
		float DetectedFloorZCm = 0.0f;
		float BaselinePelvisHeightCm = 0.0f;
		float BaselineHemAboveFloorCm = 0.0f;

		/** Auto-detected pose phases reached during the animation clip. */
		float PeakTorsoPitchFromUpDeg = 0.0f;
		float PeakHipFlexionDeg = 0.0f;
		float PeakKneeFlexionDeg = 0.0f;
		bool bReachedGravityInvertedPhase = false;
		bool bReachedFloorContactKneelPhase = false;
		bool bReachedQuadrupedHandSupportPhase = false;
		bool bReachedStandUpRecoveryPhase = false;

		/** Gravity-inverted bodice tenting, rear-skirt board-hover, & rear-glute horizontal shelf metrics. */
		float PeakBodiceGravityTentDropMm = 0.0f;
		float MinRearHemGravityDropDeg = 90.0f;
		/** Informational telemetry only: honest smooth rear-hem ride-up along thighs under 90-deg hip flexion (mm). */
		float PeakInformationalRearSkirtExposureMm = 0.0f;
		float PeakPelvisFoldBalloonDeltaMm = 0.0f;
		/** Peak horizontal rear-glute/hip shelf overhang delta above floor pool (mm; > 55 mm catches "phantom second butt" jut on all-fours). */
		float PeakPosteriorPelvisShelfMm = 0.0f;

		/** Cloth loft above upward-facing skin (mm). Sustained = held over 2 consecutive checkpoints (gated); Peak = any single checkpoint. */
		float SustainedUpwardSurfaceLoftMm = 0.0f;
		float PeakUpwardSurfaceLoftMm = 0.0f;
		float PeakUpwardSurfaceLoftP90Mm = 0.0f;
		/** Where and when the sustained loft was worst: nearest bone and checkpoint index (-1 when none). */
		FString WorstUpwardLoftNearestBone;
		int32 WorstUpwardLoftCheckpoint = -1;

		/** Cloth inside the body before any GPU clean-up. Sustained = held over 2 consecutive checkpoints (gated); Peak = any single checkpoint. */
		bool bRawClothDepthEvaluated = false;
		FString RawClothDepthNote;
		float SustainedRawInsidePct = 0.0f;
		int32 PeakRawInsidePointCount = 0;
		float PeakRawInsideDepthMm = 0.0f;
		/** Deepest the drawn garment gets after the clean-up (mm). */
		float PeakRenderedInsideDepthMm = 0.0f;
		/** Where and when the raw cloth was deepest: nearest bone and checkpoint index (-1 when none). */
		FString DeepestRawNearestBone;
		int32 DeepestRawCheckpoint = -1;

		/** Kneeling / floor-contact & stand-up recovery metrics. */
		float WorstFloorSubmergenceMm = 0.0f;
		float PeakFloorPoolSpreadCm = 0.0f;
		int32 PeakSeatOrThighPokeVertCount = 0;
		int32 PeakUpperTorsoOrAxillaPokeVertCount = 0;
		int32 PeakKneeOrShinPokeVertCount = 0;
		float StandUpPeakHemSnapMm = 0.0f;
		float PostStandUpResidualHemRiseMm = 0.0f;
		/** Quadruped hand grounding & floor-pooled cloth-on-cloth self-intersection metrics. */
		float PeakQuadrupedHandFloorGapMm = 0.0f;
		float PeakQuadrupedThumbBelowPalmMm = 0.0f;
		int32 PeakFloorHemSelfIntersectionCount = 0;

		TArray<FExtremePoseCheckpointSample> Checkpoints;
		TArray<FOpticsVertexOffender> TopOffenders;
		FString DiagnosticStripPngPath;
		FString SummaryJson;
		FString SummaryLog;
	};

	/**
	 * Continuously steps a character + garment across an extreme-pose animation trajectory (e.g. All-Fours
	 * stand -> kneel -> hands-and-knees -> stand-up, or Kneeling in Prayer stand -> kneel -> sit-on-heels -> stand-up)
	 * with zero mid-clip cloth resets, auto-detecting gravity-inverted torso pitch, 90+ deg hip flexion, 100+ deg knee
	 * floor contact, and stand-up recovery phases directly from skeleton geometry. Separates physically honest short-skirt
	 * ride-up from genuine solver errors (AnimDrive gravity-tenting freeze, stiff rear-hem board hover, seat/thigh/knee
	 * poke-through, groin collider ballooning, floor-pool tunneling, and stand-up hem snag explosions).
	 */
	ADO_API FExtremePoseOpticsReport RunExtremePoseClothAndFloorOptics(
		UObject* BodyMeshOrComponent,
		UObject* GarmentMeshOrComponent,
		UAnimSequenceBase* ExtremePoseAnimation,
		const FExtremePoseOpticsConfig& Config = FExtremePoseOpticsConfig());

	/**
	 * Measures how far cloth floats above skin that faces up in one posed frame. Clearance is taken along the skin normal
	 * to the innermost roughly-horizontal cloth layer above each vertex. Where nearby covered skin stands higher on both
	 * sides, taut cloth spans the hollow, so that bridging height is subtracted rather than reported as loft.
	 * Skin under cloth that hangs from OptionalPinnedPoints (world cm, where cloth is fixed to the body) is not scored.
	 */
	ADO_API FUpwardSurfaceLoftResult EvaluateUpwardSurfaceGravityLoft(
		const FActualGpuMeshReadbackData& Body,
		const FActualGpuMeshReadbackData& Garment,
		const FExtremePoseOpticsConfig& Config = FExtremePoseOpticsConfig(),
		const TArray<FVector>* OptionalPinnedPoints = nullptr);

	/**
	 * Measures cloth simulation points (world space, cm) inside a posed body. Inside is decided by the body's winding number,
	 * so openings such as a neck or wrist, split UV seams and points nearest a shared edge do not flip the answer.
	 */
	ADO_API FRawClothDepthResult EvaluateRawClothInsideBody(
		const FActualGpuMeshReadbackData& Body,
		const TArray<FVector>& ClothPoints,
		const TBitArray<>* OptionalFreeMask = nullptr,
		const FActualGpuMeshReadbackData* OptionalRenderedGarment = nullptr,
		float ToleranceMm = 1.0f);

	/**
	 * Deterministic pure-math evaluator over pre-recorded checkpoint summaries (used both internally and for
	 * analytical unit-test calibration of every extreme-pose failure mode).
	 */
	ADO_API FExtremePoseOpticsReport EvaluateExtremePoseFromCheckpoints(
		const TArray<FExtremePoseCheckpointSample>& Checkpoints,
		float BaselinePelvisHeightCm,
		float BaselineHemAboveFloorCm,
		bool bHasRearSkirtExtensionAtPitch,
		const FExtremePoseOpticsConfig& Config = FExtremePoseOpticsConfig());

	// =========================================================================
	// Loose Low-Cut Top + Asymmetric Forward-Lean Open-Neckline & Rim-Glide Optics
	// (Dishwashing / Folding Laundry 30-60 deg Forward Lean + Twist + Stand-Up Recovery)
	// =========================================================================

	struct FOpenNecklineOpticsConfig
	{
		/** SkeletalMesh LOD index to audit (default 0). */
		int32 ActiveLOD = 0;

		/** Initial upright gravity settle warmup duration (sec) at t = 0 before stepping the clip (default 0.40s). */
		float InitialSettleSec = 0.40f;

		/** Physics sub-stepping frequency (Hz) across the continuous trajectory with zero mid-clip cloth resets (default 120.0 Hz). */
		float SubstepHz = 120.0f;

		/** Number of evenly-spaced checkpoints across [0 .. ClipLen] (6..32, default 14). */
		int32 CheckpointCount = 14;

		/** When true on Hardware RHI, reads post-deformer GPU FGPUSkinCache VRAM at every checkpoint (default true). */
		bool bUseGpuVramReadback = true;

		/** Minimum forward torso pitch (deg) required to activate free anterior neckline gape checks (default 28.0 deg — covers 30-60 deg household forward leans). */
		float MinTorsoPitchForGapeDeg = 28.0f;

		/** Maximum allowed 90th-percentile shoulder-saddle anchor clearance above body shoulders (mm) before flagging NECKLINE_SHOULDER_SADDLE_FLOATING (default 16.0 mm; <= 0 disables). */
		float MaxAllowedShoulderSaddleGapMm = 16.0f;

		/** Minimum expected gravity-driven outward/downward separation (mm) of the free anterior neckline rim during forward lean before flagging NECKLINE_ANTERIOR_GAPE_FROZEN_BY_PINNING (default 8.0 mm; <= 0 disables for snug fitted tops). */
		float MinExpectedAnteriorGapeMm = 8.0f;

		/** Maximum allowed single-step torso-local 1D neckline-rim displacement jump near the chest/apex (mm) before flagging NECKLINE_RIM_DEFORMER_TELEPORT_SNAP (default 18.0 mm; <= 0 disables). */
		float MaxAllowedRimSingleStepSnapMm = 18.0f;

		/** Maximum allowed sharp 1D neckline-rim discrete bend angle (deg) around a live breast apex before flagging NECKLINE_RIM_APEX_VHOOK_SNAG (default 72.0 deg; <= 0 disables). */
		float MaxAllowedRimSnagKinkDeg = 72.0f;

		/** Maximum allowed 1D anterior neckline border edge segments piercing straight through interior breast/chest triangles before flagging NECKLINE_RIM_BREAST_PHASE_THROUGH (default 0; < 0 disables). */
		int32 MaxAllowedRimEdgePierceCount = 0;

		/** Whether to restore animation and cloth simulation states on exit (default true). */
		bool bRestoreStateOnExit = true;

		/** Optional output path for a pure-C++ 4-panel orthographic diagnostic strip PNG. */
		FString OptionalDiagnosticStripPngPath;

		/** Per-panel square pixel resolution for the diagnostic strip PNG (default 384). */
		int32 StripResolution = 384;

		/** Optional external IKRetarget / CopyPoseFromMesh animation driver USkeletalMeshComponent (auto-discovered when null). */
		USkeletalMeshComponent* OptionalAnimationDriverComponent = nullptr;
	};

	struct FOpenNecklineCheckpointSample
	{
		float TimeSec = 0.0f;
		float TorsoPitchFromUpDeg = 0.0f;
		/** True when anterior torso normal tilts downward toward -WorldZ (distinguishing forward lean from backward arch). */
		bool bTorsoFacingDown = true;
		/** Asymmetric torso/shoulder axial twist angle (deg) relative to upright baseline. */
		float TorsoAxialTwistDeg = 0.0f;
		/** 90th-percentile 3D clearance of shoulder-saddle neckline rim vertices over body shoulders (mm). */
		float ShoulderSaddleGapP90Mm = 0.0f;
		/** Gravity-driven outward/downward separation of the free anterior neckline rim from anterior chest wall vs upright baseline (mm). */
		float AnteriorNecklineGapeMm = 0.0f;
		/** Signed margin (mm) of closest 1D anterior neckline rim vertex relative to live Left SBP breast apex (> 0 = covered superiorly/medially, ~0 = grazing, < 0 = slipped past apex laterally/inferiorly). */
		float LeftRimToApexMarginMm = 0.0f;
		/** Signed margin (mm) of closest 1D anterior neckline rim vertex relative to live Right SBP breast apex (> 0 = covered, ~0 = grazing, < 0 = slipped past). */
		float RightRimToApexMarginMm = 0.0f;
		/** Peak single-step torso-local displacement jump (mm) of anterior neckline rim vertices near chest/apex (catches GPU deformer teleport-snaps). */
		float RimSingleStepSnapMm = 0.0f;
		/** Peak discrete 1D polyline bend angle (deg) along the anterior neckline rim within 8 cm of either live breast apex (catches V-hook snags). */
		float RimApexSnagKinkDeg = 0.0f;
		/** Count of 1D anterior neckline border edge segments piercing straight through interior body breast/chest triangles (catches chord sawing through apex even when endpoints sit outside). */
		int32 RimEdgeBreastPierceCount = 0;
		/** Deepest 1D rim-edge penetration behind the body chest/breast surface normal (mm). */
		float WorstRimEdgePierceDepthMm = 0.0f;
		bool bAnySideGrazingApex = false;
		bool bAnySideSlippedPastApex = false;
	};

	struct FOpenNecklineOpticsReport
	{
		bool bPassed = false;
		bool bUsedHardwareRhi = false;
		bool bSteppedLiveClothSimulation = false;
		bool bUsedGpuVramCheckpoints = false;
		FString BodyTargetName;
		FString GarmentTargetName;
		FString AnimationName;

		/**
		 * Primary failure code (or NONE):
		 * OPEN_NECKLINE_INVALID_INPUT,
		 * OPEN_NECKLINE_UNREADABLE_GEOMETRY,
		 * OPEN_NECKLINE_NO_RIM_LOOP_FOUND,
		 * NECKLINE_SHOULDER_SADDLE_FLOATING,
		 * NECKLINE_ANTERIOR_GAPE_FROZEN_BY_PINNING,
		 * NECKLINE_RIM_DEFORMER_TELEPORT_SNAP,
		 * NECKLINE_RIM_APEX_VHOOK_SNAG,
		 * NECKLINE_RIM_BREAST_PHASE_THROUGH,
		 * NECKLINE_RIM_STANDUP_PHASE_THROUGH.
		 */
		FString FailureCode = TEXT("NONE");
		TArray<FString> FailureCodes;

		int32 EvaluatedCheckpointCount = 0;
		int32 TotalSimulatedSubsteps = 0;
		int32 DetectedNecklineRimVertexCount = 0;
		int32 AnteriorRimVertexCount = 0;
		int32 ShoulderSaddleVertexCount = 0;

		float PeakTorsoPitchFromUpDeg = 0.0f;
		float PeakTorsoAxialTwistDeg = 0.0f;
		bool bReachedForwardLeanPhase = false;
		bool bReachedStandUpRecoveryPhase = false;

		float PeakShoulderSaddleGapP90Mm = 0.0f;
		float PeakAnteriorNecklineGapeMm = 0.0f;
		/** Informational: lowest signed margin of the anterior neckline rim relative to live SBP apices (mm; negative = slipped past apex). */
		float MinRimToApexMarginMm = 0.0f;
		float PeakRimSingleStepSnapMm = 0.0f;
		float PeakRimApexSnagKinkDeg = 0.0f;
		int32 PeakRimEdgeBreastPierceCount = 0;
		float WorstRimEdgePierceDepthMm = 0.0f;

		/** Informational "Low-Cut Top Velma Rule" behavioral flags (physically honest drape/slip/catch are NEVER failures by themselves). */
		bool bDetectedApexGrazing = false;
		bool bDetectedRimSlippedPastApex = false;
		bool bRecoveredCleanlyOnStandUp = false;
		bool bHonestlyCaughtUnderBustOnStandUp = false;

		TArray<FOpenNecklineCheckpointSample> Checkpoints;
		TArray<FOpticsVertexOffender> TopOffenders;
		FString DiagnosticStripPngPath;
		FString SummaryJson;
		FString SummaryLog;
	};

	/**
	 * Deterministic pure-math evaluator over pre-recorded open-neckline lean/twist/stand-up checkpoints
	 * (used internally by RunOpenNecklineLeanAndRimGlideOptics and for analytical unit-test calibration).
	 */
	ADO_API FOpenNecklineOpticsReport EvaluateOpenNecklineFromCheckpoints(
		const TArray<FOpenNecklineCheckpointSample>& Checkpoints,
		const FOpenNecklineOpticsConfig& Config = FOpenNecklineOpticsConfig());

	/**
	 * Continuously steps a loose low-cut top (scoop neck / deep V / oversized tee) + live SBP character across
	 * asymmetric 30-60 deg forward-lean tasks (dishwashing, folding laundry, leaning + twisting) and stand-up recovery.
	 * Splits the 1D neckline rim into seated Shoulder Saddles vs free Anterior Neckline Gape, tracks rim trajectory
	 * against live moving SBP breast apices (catching GPU deformer teleport-snaps & V-hook snags), tests 1D neckline
	 * border edge segments against live body triangles for chord phase-through, and separates physically honest
	 * slip/catch-under-bust from illegal stand-up phase-through tunneling.
	 */
	ADO_API FOpenNecklineOpticsReport RunOpenNecklineLeanAndRimGlideOptics(
		UObject* BodyMeshOrComponent,
		UObject* GarmentMeshOrComponent,
		UAnimSequenceBase* LeanTaskAnimation,
		const FOpenNecklineOpticsConfig& Config = FOpenNecklineOpticsConfig());
}

#endif // ADO_WITH_EXTREME_POSE_OPTICS
