// Copyright 2026 Solarian Industries LLC. All Rights Reserved.
// Pure-C++ Frame Performance & Frame-Drop Data Optics slice (ZERO UHT macros, ZERO extra UE plugin deps).
// Captures unclamped Frame/Game/Render/RHI/GPU timings, hierarchical UE 5.9 ProfileGPU inclusive &
// exclusive (self) pass trees + dispatch counts, draw calls/primitives/VRAM/Texture Streaming Pool
// overflow/PSO backlog, Shader Complexity & Quad Overdraw heatmaps, Out-of-Frustum active work inventory,
// opt-in reversible subsystem/actor ablation, 4-panel Perf Optics diagnostic PNG strip, and wave-to-wave diffs.

#pragma once

#include "CoreMinimal.h"
#include "ADO/ADO_Config.h"
#include "ADO/ADO_Types.h"

#ifndef ADO_WITH_PERF_OPTICS
	#define ADO_WITH_PERF_OPTICS 1
#endif

#if ADO_WITH_PERF_OPTICS

class UPrimitiveComponent;
class UWorld;

namespace ADO_NS
{
	struct FPerfGpuPassEntry
	{
		FString EventName;
		FString FullPath;
		FString Queue;
		int32 Depth = 0;
		float InclusiveMs = 0.0f;
		float ExclusiveSelfMs = 0.0f;
		float MaxSingleDispatchMs = 0.0f;
		FString WorstInstanceEventLabel;
		int32 DispatchCount = 1;
		float ShareOfGpuPct = 0.0f;
	};

	struct FPerfSubsystemAblationEntry
	{
		FString BucketName;
		int32 AffectedComponentCount = 0;
		float BaselineMedianFrameMs = 0.0f;
		float AblatedMedianFrameMs = 0.0f;
		float DeltaFrameMs = 0.0f;
		float DeltaGpuMs = 0.0f;
		float DeltaGameThreadMs = 0.0f;
		float CostSharePct = 0.0f;
	};

	struct FPerfPassDeltaEntry
	{
		FString EventName;
		FString FullPath;
		FString Queue;
		float BaselineSelfMs = 0.0f;
		float CurrentSelfMs = 0.0f;
		float DeltaSelfMs = 0.0f;
		float DeltaInclusiveMs = 0.0f;
		int32 BaselineDispatchCount = 0;
		int32 CurrentDispatchCount = 0;
	};

	struct FPerfOpticsConfig
	{
		int32 WarmupFrames = 4;
		int32 SampleFrames = 12;
		// Default 30 FPS hard floor (caller-overridable, e.g. 16.67 ms for 60 FPS).
		float MaxFrameTimeMs = 33.333f;
		// Hardware-invariant structural bounds paired with noise floors so trivial fast scenes do not false-positive.
		float MaxHitchRatio = 2.0f;
		float MinHitchSpikeDeltaMs = 8.0f;
		float MaxSinglePassDominancePct = 40.0f;
		float MinPassMsForDominanceAlert = 8.0f;
		float MaxOffscreenCostFraction = 0.25f;
		float MinOffscreenDeltaMsForAlert = 4.0f;
		// Fraction of foreground pixels >= Unreal's 1/3 red "Bad" shader complexity / >= 6x quad overdraw.
		float MaxShaderComplexityHotspotFraction = 0.20f;
		float MaxQuadOverdrawHotspotFraction = 0.20f;
		float MaxTextureStreamingOverBudgetMb = 0.0f;
		bool bRunSubsystemAblation = false;
		bool bCaptureDiagnosticStrip = true;
		int32 StripResolution = 384;
		bool bOverrideBackgroundThrottleAndVsync = true;
		bool bHasExplicitCamera = false;
		FVector CameraLocation = FVector::ZeroVector;
		FRotator CameraRotation = FRotator::ZeroRotator;
		float CameraFovDeg = 60.0f;
		/** Window size to measure at, restored afterwards. (0, 0) keeps the size the window has now. */
		FIntPoint RequestedResolution = FIntPoint::ZeroValue;
		FString OptionalOutputJsonPath;
		FString OptionalDiagnosticStripPngPath;
	};

	struct FPerfOpticsReport
	{
		bool bPassed = false;
		bool bUsedHardwareRhi = false;
		FString ExecutionMode;
		FString FailureCode;
		TArray<FString> FailureCodes;

		int32 SampledFrameCount = 0;
		float MedianFrameMs = 0.0f;
		float MeanFrameMs = 0.0f;
		float P90FrameMs = 0.0f;
		float P99FrameMs = 0.0f;
		float MaxFrameMs = 0.0f;
		float MedianFps = 0.0f;
		float HitchRatio = 1.0f;

		/** World time (ms) advanced per measured frame. In PIE it follows the frame time; 0 when the world was not stepped. */
		float MedianStepMs = 0.0f;
		float MedianGameThreadMs = 0.0f;
		float MedianRenderThreadMs = 0.0f;
		float MedianRhiThreadMs = 0.0f;
		float MedianGpuMs = 0.0f;
		/** "PerFrame" (each frame's own GPU time), "LastFrameCounter" (fallback: one reading used for all frames), "ProfiledFrame" (fallback: one profiled frame) or "None". Empty in older reports. */
		FString GpuTimeSource;
		FString PrimaryBottleneckThread;

		float TotalProfiledGpuMs = 0.0f;
		FString TopSelfPassName;
		FString TopSelfPassFullPath;
		float TopSelfPassMs = 0.0f;
		float TopSelfPassDominancePct = 0.0f;
		int32 MaxPassDispatchesPerFrame = 0;
		FString MostDispatchedPassName;
		TArray<FPerfGpuPassEntry> TopPasses;
		// Upper bound (ms) on ExclusiveSelfMs of any pass truncated beyond TopPasses (0.0 when untruncated).
		float TruncatedPassFloorMs = 0.0f;

		int32 DrawCalls = 0;
		int32 Primitives = 0;
		float VramUsedMb = 0.0f;
		float VramBudgetMb = 0.0f;
		float TextureStreamingPoolBudgetMb = 0.0f;
		float TextureStreamingRequiredMb = 0.0f;
		float TextureStreamingOverBudgetMb = 0.0f;
		int32 PsoPrecompilesRemaining = 0;

		float ShaderComplexityMeanNormalized = 0.0f;
		float ShaderComplexityHotspotFraction = 0.0f;
		float QuadOverdrawMean = 0.0f;
		float QuadOverdrawHotspotFraction = 0.0f;
		/** False when the debug picture came back empty. The readings above are then unknown, not zero. */
		bool bShaderComplexityMeasured = false;
		bool bQuadOverdrawMeasured = false;
		/** Plain-language notes on readings that should not be taken at face value. They don't fail the report. */
		TArray<FString> Warnings;

		int32 TotalVisibleMeshComponents = 0;
		int32 ActiveMeshDeformerCount = 0;
		int32 ActiveMeshDeformerVertices = 0;
		int32 OffscreenActiveDeformerCount = 0;
		int32 OffscreenActiveDeformerVertices = 0;
		int32 OffscreenActiveClothCount = 0;
		int32 OffscreenActiveGroomCount = 0;
		int32 OffscreenActiveVfxCount = 0;
		int32 OffscreenActiveShadowLightCount = 0;
		TArray<FString> OffscreenActiveActorNames;

		int32 HiddenSimulatingClothCount = 0;
		TArray<FString> HiddenSimulatingActorNames;
		int32 ActiveSceneViewExtensionCount = 0;
		int32 ActiveTickingComponentCount = 0;
		FString TopTickingActorSummary;
		float EmptySkyFrameMs = 0.0f;
		float EmptySkyGpuMs = 0.0f;

		bool bRanSubsystemAblation = false;
		FString TopAblationCulprit;
		float OffscreenAblationDeltaMs = 0.0f;
		float OffscreenCostFraction = 0.0f;
		TArray<FPerfSubsystemAblationEntry> AblationResults;
		TArray<FPerfSubsystemAblationEntry> TopActorCosts;

		FString GpuAdapterName;
		FIntPoint ViewportResolution = FIntPoint::ZeroValue;
		/** What was measured, so two reports can be checked for the same scene. MapName is empty in older reports. */
		FString MapName;
		FVector CameraLocation = FVector::ZeroVector;
		FRotator CameraRotation = FRotator::ZeroRotator;
		float CameraFovDeg = 0.0f;
		float ScreenPercentage = 100.0f;
		bool bHwrtEnabled = false;
		FString ScalabilitySummary;

		FString DiagnosticStripPngPath;
		FString ReportJsonPath;
		FString ReportJson;
		FString SummaryLog;
	};

	struct FPerfOpticsDiffReport
	{
		bool bValid = false;
		/** Worsened past the threshold. Says nothing about why: check bLikeForLike first. */
		bool bRegressed = false;
		/** False when the two reports did not measure the same thing; SceneDifferences says how. */
		bool bLikeForLike = true;
		TArray<FString> SceneDifferences;
		float BaselineMedianFrameMs = 0.0f;
		float CurrentMedianFrameMs = 0.0f;
		float DeltaMedianFrameMs = 0.0f;
		float BaselineMedianGpuMs = 0.0f;
		float CurrentMedianGpuMs = 0.0f;
		float DeltaMedianGpuMs = 0.0f;
		float SpeedupFactor = 1.0f;
		int32 DeltaDrawCalls = 0;
		int32 DeltaPrimitives = 0;
		int32 DeltaActiveMeshDeformerCount = 0;
		float DeltaShaderComplexityHotspotFraction = 0.0f;
		float DeltaQuadOverdrawHotspotFraction = 0.0f;
		TArray<FPerfPassDeltaEntry> TopImprovedPasses;
		TArray<FPerfPassDeltaEntry> TopRegressedPasses;
		FString SummaryLog;
	};

	/**
	 * Parses UE 5.9 ProfileGPU JSON (from UE::RHI::GPUProfiler::SetProfileCaptureCallback) into
	 * inclusive + exclusive (self) GPU pass durations and per-frame dispatch counts sorted by ExclusiveSelfMs.
	 */
	ADO_API bool ParseProfileGpuJsonTree(
		const FString& ProfileGpuJson,
		float& OutTotalGpuMs,
		TArray<FPerfGpuPassEntry>& OutPasses,
		int32 MaxTopPasses = 24,
		float* OutTruncatedPassFloorMs = nullptr);

	ADO_API FString SerializePerfOpticsReportToJson(const FPerfOpticsReport& Report);

	ADO_API bool DeserializePerfOpticsReportFromJson(
		const FString& JsonOrPath,
		FPerfOpticsReport& OutReport);

	/**
	 * Runs deterministic frame performance & frame-drop metrology in Live Editor viewport, active PIE world,
	 * or headless -RenderOffscreen (with clean -NullRHI CPU/inventory fallback).
	 * Core telemetry is read-only; opt-in Config.bRunSubsystemAblation cleanly toggles and restores
	 * OutOfFrustumActors, MeshDeformers, ChaosCloth, Grooms, DynamicLights, and NiagaraVfx via ON_SCOPE_EXIT.
	 */
	ADO_API FPerfOpticsReport RunFramePerformanceDataOptics(
		UWorld* World,
		const FPerfOpticsConfig& Config = FPerfOpticsConfig());

	/**
	 * Compares two FPerfOpticsReport captures (either JSON file paths or inline JSON strings) and emits
	 * per-pass self-time deltas, speedup factor, and regression status for multi-wave optimization loops.
	 */
	ADO_API FPerfOpticsDiffReport CompareFramePerformanceOptics(
		const FString& BaselineJsonPathOrJson,
		const FString& CurrentJsonPathOrJson,
		float RegressionThresholdPct = 10.0f);

	ADO_API FPerfOpticsDiffReport CompareFramePerformanceReports(
		const FPerfOpticsReport& Baseline,
		const FPerfOpticsReport& Current,
		float RegressionThresholdPct = 10.0f);

	struct FComponentPerfDeltaConfig
	{
		int32 WarmupFrames = 3;
		int32 SampleFrames = 10;
		/** Maximum allowed added median frame time (ms) when TargetComponent is visible vs hidden (default 8.0 ms; <= 0 disables). */
		float MaxAllowedAddedFrameMs = 8.0f;
		/** Maximum allowed added median GPU time (ms) when TargetComponent is visible vs hidden (default 6.0 ms; <= 0 disables). */
		float MaxAllowedAddedGpuMs = 6.0f;
		/** Maximum allowed added median GameThread time (ms) when TargetComponent is visible vs hidden (default 4.0 ms; <= 0 disables). */
		float MaxAllowedAddedGameThreadMs = 4.0f;
		/** Minimum acceptable visible FPS floor (default 30.0 FPS; fails only if target contributed >= 2.0 ms and visible FPS < floor; <= 0 disables). */
		float MinVisibleFpsFloor = 30.0f;
		/** When true, also isolates MeshDeformer-only and ChaosCloth-sim-only cost deltas on TargetComponent (default true). */
		bool bIsolateDeformerAndClothSubBuckets = true;
		/** When true, also turns only ray tracing visibility and only shadow casting off on TargetComponent to measure each (default true). */
		bool bIsolateRayTracingAndShadowSubBuckets = true;
		/** When true, also measures equipped vs hidden with the camera turned away from TargetComponent, which exposes cost that ignores visibility (default true). */
		bool bMeasureOffFrustumCost = true;
		/** Maximum added median frame, GPU or GameThread time (ms) TargetComponent may cost while out of view before flagging PERF_COMPONENT_OFFSCREEN_EQUIPPED_COST_LEAK (default 3.0 ms; <= 0 disables). */
		float MaxAllowedOffFrustumAddedMs = 3.0f;
		/**
		 * When true, ticks TargetComponent's animation and cloth each measured frame in worlds that are not playing, where the
		 * world itself does not tick and simulation would otherwise read 0 ms (default true). The cloth task is waited on inline,
		 * so this GameThread number is an upper bound on live PIE. Only TargetComponent is ticked, never the level.
		 */
		bool bStepTargetOutsidePie = true;
		/** Number of ProfileGPU frames to median-aggregate per visibility state (1..5, default 3) so 1-frame transient spikes cannot hijack TopAddedGpuPasses. */
		int32 ProfileGpuPassSamples = 3;
		bool bOverrideBackgroundThrottleAndVsync = true;
		bool bHasExplicitCamera = false;
		FVector CameraLocation = FVector::ZeroVector;
		FRotator CameraRotation = FRotator::ZeroRotator;
		float CameraFovDeg = 60.0f;
	};

	struct FComponentPerfDeltaReport
	{
		bool bPassed = false;
		bool bUsedHardwareRhi = false;
		FString ExecutionMode;
		FString TargetComponentName;
		FString OwnerActorName;
		/**
		 * Primary failure code (or NONE):
		 * PERF_COMPONENT_INVALID_TARGET,
		 * PERF_COMPONENT_FRAME_COST_EXCEEDED,
		 * PERF_COMPONENT_GPU_COST_EXCEEDED,
		 * PERF_COMPONENT_GAMETHREAD_COST_EXCEEDED,
		 * PERF_COMPONENT_FPS_FLOOR_BREACHED,
		 * PERF_COMPONENT_OFFSCREEN_EQUIPPED_COST_LEAK.
		 */
		FString FailureCode = TEXT("NONE");
		TArray<FString> FailureCodes;

		/** State A: TargetComponent visible + active. */
		float VisibleMedianFrameMs = 0.0f;
		float VisibleMedianFps = 0.0f;
		float VisibleMedianGpuMs = 0.0f;
		float VisibleMedianGameThreadMs = 0.0f;
		float VisibleMedianRenderThreadMs = 0.0f;
		/** World time (ms) advanced per measured frame. In PIE it follows the frame time; 0 when nothing was stepped. */
		float VisibleMedianStepMs = 0.0f;
		int32 VisibleDrawCalls = 0;
		int32 VisiblePrimitives = 0;

		/** State B: TargetComponent hidden + cloth suspended. */
		float HiddenMedianFrameMs = 0.0f;
		float HiddenMedianFps = 0.0f;
		float HiddenMedianGpuMs = 0.0f;
		float HiddenMedianGameThreadMs = 0.0f;
		float HiddenMedianRenderThreadMs = 0.0f;
		int32 HiddenDrawCalls = 0;
		int32 HiddenPrimitives = 0;

		/** Visibility cost deltas (Visible - Hidden; positive = cost added by TargetComponent). */
		float AddedFrameMs = 0.0f;
		float AddedGpuMs = 0.0f;
		float AddedGameThreadMs = 0.0f;
		float AddedRenderThreadMs = 0.0f;
		float FpsDropFromHidden = 0.0f;
		int32 AddedDrawCalls = 0;
		int32 AddedPrimitives = 0;

		/** Sub-bucket isolation on TargetComponent (MeshDeformer OFF vs Cloth Sim Suspended). */
		bool bHasMeshDeformer = false;
		bool bHasActiveClothSim = false;
		float DeformerOnlyDeltaFrameMs = 0.0f;
		float DeformerOnlyDeltaGpuMs = 0.0f;
		float ClothSimOnlyDeltaFrameMs = 0.0f;
		float ClothSimOnlyDeltaGameThreadMs = 0.0f;
		float ClothSimOnlyDeltaGpuMs = 0.0f;
		/** Cost removed by turning off only ray tracing visibility / only shadow casting on TargetComponent (in view). */
		bool bMeasuredRayTracingOnly = false;
		float RayTracingOnlyDeltaFrameMs = 0.0f;
		float RayTracingOnlyDeltaGpuMs = 0.0f;
		bool bMeasuredShadowOnly = false;
		float ShadowOnlyDeltaFrameMs = 0.0f;
		float ShadowOnlyDeltaGpuMs = 0.0f;
		/** True when simulation was ticked by this lens because the world is not playing. */
		bool bSteppedTargetOutsidePie = false;

		/**
		 * Off-frustum probe: the camera faces away and equipped is compared with hidden from that same view, so the cost of the
		 * rest of the scene cancels out. Hidden is measured before and after, and the slower run is used, so drift is not reported as cost. Invalid when the camera could not be turned away.
		 */
		bool bOffFrustumProbeValid = false;
		FString OffFrustumNote;
		float OffFrustumEquippedMedianFrameMs = 0.0f;
		float OffFrustumEquippedMedianStepMs = 0.0f;
		float OffFrustumHiddenMedianFrameMs = 0.0f;
		float OffFrustumAddedFrameMs = 0.0f;
		float OffFrustumAddedGpuMs = 0.0f;
		float OffFrustumAddedGameThreadMs = 0.0f;
		/** Off-frustum cost removed by each single switch: cloth suspended, ray tracing off, shadow off. */
		float OffFrustumClothSimDeltaGameThreadMs = 0.0f;
		float OffFrustumClothSimDeltaGpuMs = 0.0f;
		float OffFrustumRayTracingDeltaGpuMs = 0.0f;
		float OffFrustumShadowDeltaGpuMs = 0.0f;
		/** Largest off-frustum cost: ClothSim, RayTracing, Shadow, OtherGameThread, OtherGpu, Negligible, or NotMeasured. */
		FString OffFrustumCostBucket = TEXT("NotMeasured");
		/** Total added GPU self-time (ms) from FSceneViewExtension / SkinCache / ClothSkinContact / Deformer passes (catches non-UMeshDeformer post-cloth GPU compute passes). */
		float AddedSceneExtensionOrSkinCacheGpuMs = 0.0f;
		/** Number of ProfileGPU frames median-aggregated per visibility state. */
		int32 ProfileGpuSampleCount = 0;

		/** Dominant cost bucket: MeshDeformer, ClothGpuOrPostDeformer, RayTracing, Shadow, ChaosClothCpu, ShaderOrGeometry, GameThreadHelper, or Negligible. */
		FString PrimaryCostBucket = TEXT("Negligible");
		/** Top ProfileGPU passes ranked by Visible - Hidden self-time delta (ms). */
		TArray<FPerfPassDeltaEntry> TopAddedGpuPasses;
		FString SummaryJson;
		FString SummaryLog;
	};

	/**
	 * Deterministic helper: aggregates multiple untruncated ProfileGPU pass lists by per-pass median across frames
	 * (zero-filling missing frames so 1-frame transient spikes drop out cleanly).
	 */
	ADO_API void AggregateProfileGpuPassSamplesMedian(
		const TArray<TArray<FPerfGpuPassEntry>>& PerFramePasses,
		TArray<FPerfGpuPassEntry>& OutMedianPasses);

	/**
	 * Deterministic helper: computes untruncated Visible - Hidden pass deltas, sums FSceneViewExtension/SkinCache/Deformer
	 * GPU self-time, and classifies PrimaryCostBucket (separating GPU post-cloth compute from ChaosClothCpu GameThread cost).
	 */
	ADO_API void EvaluateComponentPerfPassDeltasAndBucket(
		const TArray<FPerfGpuPassEntry>& VisiblePasses,
		const TArray<FPerfGpuPassEntry>& HiddenPasses,
		FComponentPerfDeltaReport& InOutReport);

	/**
	 * World step (s) for the next measured PIE frame: the longest of the last frame's thread and GPU times (ms), as in real play.
	 * Clamped to 1/60 s (so a fixed warm-up covers a known world time) and 0.1 s (so a hitch cannot run away).
	 */
	ADO_API float ComputePlayStepSeconds(float GameThreadMs, float RenderThreadMs, float GpuMs, float RhiThreadMs = 0.0f);

	/**
	 * True when the two hidden runs disagree by over 1 ms about whether the cost breaches LimitMs, or equipped reads faster than both by
	 * more than LimitMs. Either means the machine's speed changed during the measurement.
	 */
	ADO_API bool IsOffFrustumMeasurementUnsteady(float EquippedMs, float HiddenBeforeMs, float HiddenAfterMs, float LimitMs);

	/**
	 * Deterministic helper: from the measured off-frustum deltas, sets OffFrustumCostBucket and returns true when the
	 * out-of-view cost breaches MaxAllowedOffFrustumAddedMs.
	 */
	ADO_API bool EvaluateOffFrustumCost(const FComponentPerfDeltaConfig& Config, FComponentPerfDeltaReport& InOutReport);

	/**
	 * Deterministic reversible A/B performance delta gate for a single garment, outfit, or hero component:
	 * compares Visible+Active vs Hidden+ClothSuspended (plus automatic MeshDeformer-only and ChaosCloth-sim-only
	 * sub-bucket isolation and ProfileGPU pass diffs), restoring every visibility/deformer/cloth flag cleanly on exit.
	 */
	ADO_API FComponentPerfDeltaReport RunComponentVisibilityPerformanceDeltaOptics(
		UPrimitiveComponent* TargetComponent,
		const FComponentPerfDeltaConfig& Config = FComponentPerfDeltaConfig());
}

#endif // ADO_WITH_PERF_OPTICS
