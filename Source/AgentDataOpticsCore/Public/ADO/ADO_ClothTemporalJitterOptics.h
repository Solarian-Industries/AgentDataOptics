// Copyright 2026 Solarian Industries LLC. All Rights Reserved.
// Pure-C++ Consecutive Rendered-Frame Cloth Temporal Jitter, Shading-Normal Flicker &
// CPU-Solver vs. GPU-Deformer Attribution Optics Lens
// (ZERO UHT macros, ZERO ChaosCloth plugin link dependency, vendor-safe via ADO_NS / ADO_API).

#pragma once

#include "CoreMinimal.h"
#include "ADO/ADO_Config.h"
#include "ADO/ADO_OpticsShared.h"
#include "ADO/ADO_Types.h"

#ifndef ADO_WITH_CLOTH_TEMPORAL_JITTER
	#define ADO_WITH_CLOTH_TEMPORAL_JITTER 1
#endif

#if ADO_WITH_CLOTH_TEMPORAL_JITTER

class UAnimSequenceBase;
class UObject;
class USkeletalMeshComponent;

namespace ADO_NS
{
	struct FClothTemporalJitterConfig
	{
		/** SkeletalMesh LOD index to audit (default 0). */
		int32 ActiveLOD = 0;

		/** Initial settle duration (sec) before recording consecutive frames so initial gravity drop does not register as jitter (default 0.35s). */
		float WarmupSettleSec = 0.35f;

		/** Number of consecutive rendered frames to capture and differentiate (6..120, default 30). */
		int32 MeasuredFrameCount = 30;

		/** Target frame rate (Hz) for consecutive frame stepping (default 45.0 FPS matching heavy live PIE; set 60/120 for smoother profiles). */
		float TargetFps = 45.0f;

		/**
		 * When the body and garment are in a running Play world, step the whole game instead of only those two components
		 * (default true). Then the garment runs with the game's own tick order, cloth settings, colliders and floor.
		 */
		bool bStepRealPlay = true;

		/** Simulation/animation time dilation multiplier (default 1.0 = real-time; set 0.40 / 0.20 / 0.08 to audit slow-motion breast/cloth jitter matching Showcase [T] slow-mo). */
		float TimeDilation = 1.0f;

		/** When true, injects periodic 1.75x frame-time hitch pulses (every 10 frames) to surface PIE variable-dt jitter (default true). */
		bool bEnablePieHitchSpikes = true;

		/** When true, preserves UE 5.9's default p.ChaosCloth.UseTimeStepSmoothing=1 during variable-dt stepping; when false, forces 0 for fixed-dt determinism (default true). */
		bool bPreserveTimeStepSmoothing = true;

		/** Minimum single-frame local vertex step (mm) required to count toward sign-reversing chatter rate (default 0.35 mm). */
		float MinJitterStepMm = 0.35f;

		/** Maximum allowed RMS 2nd-difference acceleration jitter (mm) in the anterior bust/chest ROI before failing (default 1.25 mm). */
		float MaxAllowedBustRmsJitterMm = 1.25f;

		/** Maximum allowed peak single-frame non-smooth snap (mm) in the bust ROI before failing (default 3.50 mm). */
		float MaxAllowedPeakFrameSnapMm = 3.50f;

		/** Decoupled maximum allowed whole-garment global RMS jitter (mm) across skirt/hem/sleeves (default 2.50 mm; <= 0 disables). */
		float MaxAllowedGlobalRmsJitterMm = 2.50f;

		/** Decoupled maximum allowed whole-garment global peak single-frame snap (mm) paired with MaxAllowedGlobalP95ForPeakGateMm (default 7.00 mm; <= 0 disables). */
		float MaxAllowedGlobalPeakSnapMm = 7.00f;

		/** Decoupled minimum global P95 RMS jitter (mm) required alongside MaxAllowedGlobalPeakSnapMm before failing on an isolated global snap (default 1.875 mm; <= 0 disables P95 floor). */
		float MaxAllowedGlobalP95ForPeakGateMm = 1.875f;

		/** Maximum allowed P95 frame-to-frame shading-normal angular jitter (deg) before flagging CLOTH_SHADING_NORMAL_FLICKER_JITTER (default 12.0 deg; <= 0 disables). */
		float MaxAllowedNormalFlickerP95Deg = 12.0f;

		/** When true, enforces a tighter NPC conversation-distance close-up bust jitter gate (catching ~1.0-1.2 mm chatter visible at dialogue framing; default true). */
		bool bEnableConversationDistanceGate = true;

		/** Reference NPC conversation camera distance (cm) for projected screen-space pixel shimmer (default 100.0 cm = 1.0 m). */
		float ConversationCameraDistanceCm = 100.0f;

		/** Reference camera vertical FOV (deg) for conversation-distance pixel shimmer projection (default 55.0 deg). */
		float ConversationCameraFovDeg = 55.0f;

		/** Reference viewport height (px) for conversation-distance pixel shimmer projection (default 1080 px). */
		int32 ConversationViewportHeightPx = 1080;

		/** Maximum allowed true-bust RMS jitter (mm) at NPC conversation distance before flagging CLOTH_CONVERSATION_DISTANCE_BUST_JITTER (default 0.60 mm; <= 0 disables). */
		float MaxAllowedConversationBustRmsMm = 0.60f;

		/** Maximum allowed projected bust P95 pixel shimmer (px) at NPC conversation distance before flagging CLOTH_CONVERSATION_DISTANCE_BUST_JITTER (default 1.80 px; <= 0 disables). */
		float MaxAllowedConversationPixelShimmerPx = 1.80f;

		/**
		 * When true, captures LowFreqWindowSec of extra frames after the jitter frames and measures slow (~0.5-4 Hz)
		 * cloth-vs-skin wobble over the whole garment (default true). 2nd-difference jitter barely sees this motion.
		 */
		bool bEnableLowFreqWobble = true;

		/** Simulated seconds captured for the slow-wobble measurement (default 2.0 s; capped at 120 extra frames, so slow-mo runs see less). */
		float LowFreqWindowSec = 2.0f;

		/** Maximum allowed slow wobble (mm peak-to-peak, worst-patch median) of cloth toward/away from the skin before flagging CLOTH_LOW_FREQ_WOBBLE_NORMAL (default 2.0 mm; <= 0 disables). */
		float MaxAllowedLowFreqNormalWobbleMm = 2.0f;

		/** Maximum allowed slow wobble (mm peak-to-peak, worst-patch median) of cloth sliding along the skin before flagging CLOTH_LOW_FREQ_WOBBLE_TANGENTIAL (default 3.0 mm; <= 0 disables). */
		float MaxAllowedLowFreqTangentialWobbleMm = 3.0f;

		/** Cloth within this distance (mm) of the skin counts as body-supported and is gated; farther cloth hangs free and is only reported (default 25.0 mm). */
		float LowFreqContactGapMm = 25.0f;

		/** The slow-wobble gates apply only while the body is near-idle: P95 skin travel (mm peak-to-peak, world space) must stay under this (default 60.0 mm; <= 0 always gates). */
		float MaxIdleBodyTravelMm = 60.0f;

		/** Whether to restore animation and cloth simulation states on exit (default true). */
		bool bRestoreStateOnExit = true;

		/** Optional output path for a pure-C++ 4-panel diagnostic strip PNG (Front Jitter Heatmap / Side Jitter Heatmap / CPU vs GPU Attribution / Frame-by-Frame Bust Waveform). */
		FString OptionalDiagnosticStripPngPath;

		/** Per-panel square pixel resolution for the diagnostic strip PNG (default 384). */
		int32 StripResolution = 384;

		/** Optional external IKRetarget / CopyPoseFromMesh source driver USkeletalMeshComponent to scrub instead of overwriting Body's AnimationMode (auto-discovered via reflection when null). */
		USkeletalMeshComponent* OptionalAnimationDriverComponent = nullptr;
	};

	/**
	 * Slow cloth-vs-skin wobble over the whole garment. Every cloth vertex is tied to the skin triangle nearest to it at
	 * the start of the window and measured in that triangle's own moving frame, so body motion is already subtracted.
	 */
	struct FClothLowFreqWobbleStats
	{
		bool bEvaluated = false;
		/** Why the wobble was not evaluated or not gated (empty when it was). */
		FString Note;
		/** True when the body was near-idle, so the gates were applied. */
		bool bGateApplied = false;
		float WindowSec = 0.0f;
		int32 SupportedVertexCount = 0;
		int32 HangingVertexCount = 0;
		/** Peak-to-peak mm. Worst = highest patch median (gated); P95 = over all supported vertices. */
		float WorstNormalWobbleMm = 0.0f;
		float WorstTangentialWobbleMm = 0.0f;
		float P95NormalWobbleMm = 0.0f;
		float P95TangentialWobbleMm = 0.0f;
		/** Same worst patches measured on pre-deformer CPU cloth (-1 when unavailable). */
		float CpuNormalWobbleMm = -1.0f;
		float CpuTangentialWobbleMm = -1.0f;
		/** One-way creep over the window (mm, P95). Reported separately and not gated: cloth still settling looks like this. */
		float P95DriftMm = 0.0f;
		/** World-space skin travel (mm peak-to-peak, P95) used for the near-idle test. */
		float P95BodyTravelMm = 0.0f;
		/** None, CpuClothSolver, GpuDeformer, BothCpuAndGpu, or Unknown (no CPU baseline). */
		FString Source = TEXT("None");
		/** Location only, never a gate input: nearest bone to the worst patch. */
		FString WorstLocationBone;
		int32 WorstVertexIndex = INDEX_NONE;
		FVector WorstLocationCm = FVector::ZeroVector;
		TArray<FString> FailureCodes;
	};

	struct FClothTemporalJitterReport
	{
		bool bPassed = false;
		bool bUsedHardwareRhi = false;
		bool bSteppedLiveClothSimulation = false;
		bool bReadPostDeformerGpuVram = false;
		FString BodyTargetName;
		FString GarmentTargetName;
		FString AnimationName;

		/**
		 * Primary failure code (or NONE):
		 * JITTER_INVALID_INPUT,
		 * JITTER_UNREADABLE_GEOMETRY,
		 * CLOTH_GPU_DEFORMER_TEMPORAL_JITTER,
		 * CLOTH_CPU_SOLVER_TEMPORAL_JITTER,
		 * CLOTH_BODY_TISSUE_DRIVEN_JITTER,
		 * CLOTH_UNATTRIBUTED_TEMPORAL_JITTER,
		 * CLOTH_CONVERSATION_DISTANCE_BUST_JITTER,
		 * CLOTH_SHADING_NORMAL_FLICKER_JITTER,
		 * CLOTH_LOW_FREQ_WOBBLE_NORMAL,
		 * CLOTH_LOW_FREQ_WOBBLE_TANGENTIAL,
		 * PLAY_STOPPED_EARLY,
		 * PLAY_MOTION_OVERRIDDEN.
		 */
		FString FailureCode = TEXT("NONE");
		TArray<FString> FailureCodes;

		int32 EvaluatedFrameCount = 0;
		int32 AuditedVertexCount = 0;
		int32 BustRoiVertexCount = 0;
		float AppliedTimeDilation = 1.0f;

		/** Global bone-zone-local 2nd-difference temporal jitter metrics across all garment vertices (mm). */
		float GlobalRmsJitterMm = 0.0f;
		float GlobalP95JitterMm = 0.0f;
		float GlobalPeakSnapMm = 0.0f;

		/** Anterior bust/chest ROI 2nd-difference temporal jitter metrics (mm) & sign-reversal chatter rate (0..1). */
		float BustRmsJitterMm = 0.0f;
		float BustP95JitterMm = 0.0f;
		float BustPeakSnapMm = 0.0f;
		float BustSignFlipChatterRate = 0.0f;

		/** Simultaneous bare-body bust ROI temporal jitter metrics (mm & sign-flip rate) separating underlying SBP tissue oscillation ("BodyDriven") from Chaos Cloth / GPU deformer jitter. */
		float BodyBustRmsJitterMm = 0.0f;
		float BodyBustP95JitterMm = 0.0f;
		float BodyBustPeakSnapMm = 0.0f;
		float BodyBustSignFlipChatterRate = 0.0f;

		/** Projected screen-space P95 pixel shimmer (px) in the bust ROI at NPC conversation distance & GPU contact binary-toggle frame count. */
		float ConversationBustPixelShimmerPx = 0.0f;
		int32 BustGpuContactToggleCount = 0;

		/** CPU pre-deformer vs GPU post-deformer bust jitter attribution (mm). */
		float PreDeformerBustRmsJitterMm = 0.0f;
		float PreDeformerBustPeakSnapMm = 0.0f;
		float PostDeformerBustRmsJitterMm = 0.0f;
		float PostDeformerBustPeakSnapMm = 0.0f;
		float GpuDeformerAddedJitterMm = 0.0f;

		/** Attribution label: None, GpuDeformer, CpuClothSolver, BodyDriven, BodyAndGpu, BothCpuAndGpu, ShadingNormals, or Unknown (when pre-deformer CPU baseline was unavailable). */
		FString PrimaryJitterSource = TEXT("None");

		/** Bust-ROI-only attribution label (isolated from unrelated hem/wrist spikes). */
		FString BustPrimaryJitterSource = TEXT("None");

		/** Frame-to-frame shading normal angular jitter in the bust/chest ROI (deg) & global peak (deg). */
		float BustNormalFlickerP95Deg = 0.0f;
		float BustPeakNormalFlickerDeg = 0.0f;
		float PeakNormalFlickerDeg = 0.0f;

		/** How real Play was stepped, if it was. */
		FPlayStepStats Play;

		/** Slow (~0.5-4 Hz) cloth-vs-skin wobble over the whole garment. */
		FClothLowFreqWobbleStats LowFreqWobble;

		/** Region with peak temporal jitter: Bust, Shoulders, Waist, Skirt, Sleeves, Garment, or None. */
		FString WorstJitterRegion = TEXT("None");

		/** Per-frame peak bust snap waveform (mm) for rendered GPU (or active) vertices and pre-deformer CPU baseline. */
		TArray<float> FrameBustSnapTraceMm;
		TArray<float> FramePreDeformerBustSnapTraceMm;

		/** Ranked worst offending vertices with exact vertex index, frame index, world location (cm), region, and pre/post snap (mm). */
		TArray<FOpticsVertexOffender> TopOffenders;

		FString DiagnosticStripPngPath;
		FString SummaryJson;
		FString SummaryLog;
	};

	/**
	 * Steps a live character + garment across N consecutive rendered frames (incrementing GFrameCounter & Scene frame
	 * number on every frame and dispatching Body + companion Face strictly BEFORE Garment so GPU UMeshDeformer and
	 * FSceneViewExtension passes execute live on every frame) while simultaneously capturing pre-deformer CPU Chaos
	 * Cloth positions. Computes torso-local (rigid-motion-invariant) 2nd-difference temporal acceleration jitter,
	 * sign-reversal chatter rate, and shading-normal flicker to deterministically separate CPU Chaos Cloth / collider
	 * teleport jitter from GPU deformer snapping. Works in both Live GPU and -NullRHI.
	 */
	ADO_API FClothTemporalJitterReport RunClothTemporalJitterOptics(
		UObject* BodyMeshOrComponent,
		UObject* GarmentMeshOrComponent,
		UAnimSequenceBase* OptionalAnimationAsset = nullptr,
		const FClothTemporalJitterConfig& Config = FClothTemporalJitterConfig());

	/**
	 * Deterministic pure-math temporal jitter evaluator over pre-recorded consecutive frame vertex/normal sequences
	 * (in torso-local or component space, with optional per-frame reference transforms subtracted for rigid-motion
	 * invariance). Used both internally by RunClothTemporalJitterOptics and for analytical calibration tests.
	 */
	ADO_API FClothTemporalJitterReport EvaluateClothTemporalJitterFromFrames(
		const TArray<TArray<FVector>>& RenderedFramePositions,
		const TArray<TArray<FVector>>* OptionalRenderedFrameNormals,
		const TArray<TArray<FVector>>* OptionalPreDeformerCpuPositions,
		const TArray<FTransform>* OptionalFrameReferenceTransforms,
		const TBitArray<>* OptionalBustRoiMask,
		const FClothTemporalJitterConfig& Config = FClothTemporalJitterConfig(),
		const TArray<double>* OptionalFrameTimesSec = nullptr,
		const TArray<TArray<FVector>>* OptionalBodyBustPositions = nullptr,
		const TBitArray<>* OptionalBodyBustMask = nullptr);

	/**
	 * Deterministic slow-wobble evaluator over recorded world-space frames (garment, optional pre-deformer CPU garment,
	 * and full body with its triangle indices). Frames before StartFrame are ignored. Uses no anatomical region.
	 * OptionalLoopWrapFrames marks frames where the animation looped; if the skin jumps there, the jump and the settling after
	 * it are left out of the measurement.
	 */
	ADO_API FClothLowFreqWobbleStats EvaluateClothLowFreqWobbleFromFrames(
		const TArray<TArray<FVector>>& RenderedFramePositions,
		const TArray<TArray<FVector>>* OptionalPreDeformerCpuPositions,
		const TArray<TArray<FVector>>& BodyFramePositions,
		const TArray<uint32>& BodyIndices,
		const TArray<double>& FrameTimesSec,
		const FClothTemporalJitterConfig& Config = FClothTemporalJitterConfig(),
		const TBitArray<>* OptionalGarmentValidMask = nullptr,
		const TBitArray<>* OptionalBodyValidMask = nullptr,
		int32 StartFrame = 0,
		const TBitArray<>* OptionalLoopWrapFrames = nullptr);
}

#endif // ADO_WITH_CLOTH_TEMPORAL_JITTER
