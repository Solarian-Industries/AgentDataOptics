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

		float MedianGameThreadMs = 0.0f;
		float MedianRenderThreadMs = 0.0f;
		float MedianRhiThreadMs = 0.0f;
		float MedianGpuMs = 0.0f;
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
		bool bRegressed = false;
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
}

#endif // ADO_WITH_PERF_OPTICS
