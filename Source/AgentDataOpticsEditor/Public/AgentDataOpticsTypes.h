// Copyright 2026 Solarian Industries LLC. All Rights Reserved.

#pragma once

#include "CoreMinimal.h"
#include "AgentDataOpticsTypes.generated.h"

USTRUCT(BlueprintType)
struct AGENTDATAOPTICSEDITOR_API FADOOpticsVertexOffender
{
	GENERATED_BODY()

	/** Render/simulation vertex index (or INDEX_NONE for zone/checkpoint-level offenders). */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	int32 VertexIndex = INDEX_NONE;

	/** Frame or checkpoint index where the defect peaked (-1 for static single-frame audits). */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	int32 FrameIndex = -1;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	FString IssueType;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	FString RegionName;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	FString BoneName;

	/** World-space or component-space defect location (cm). */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	FVector LocationCm = FVector::ZeroVector;

	/** Primary severity magnitude (mm, >= 0; signed clearance is reported in SecondaryMetricMm). */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	float SeverityMm = 0.0f;

	/** Secondary metric (mm; e.g. post-deformer clearance, pre-deformer snap, or secondary standoff ramp). */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	float SecondaryMetricMm = 0.0f;

	/** True when a GPU deformer displacement was classified as legitimate burial rescue rather than air-gap over-push. */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	bool bIsBurialRescue = false;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	FString Detail;
};

USTRUCT(BlueprintType)
struct AGENTDATAOPTICSEDITOR_API FADOMeshValidationStamp
{
	GENERATED_BODY()

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	bool bReadActualGpuSkinCacheVram = false;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	bool bCapturedGbufferAovs = false;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	int32 ActiveRenderedLOD = 0;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	int32 RenderedVertexCount = 0;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	int32 RenderedTriangleCount = 0;

	/** Number of GPU VRAM vertices inside FocusRadiusCm around WorldFocusPoint. */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	int32 FocusRegionVertexCount = 0;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	FVector GpuApexWorldLocation = FVector::ZeroVector;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	float MaxCpuBoneOnlyVsGpuMm = 0.0f;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	float MaxCpuFullVsGpuMm = 0.0f;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	int32 GpuFoldedOrDegenerateTriangleCount = 0;

	/** Max interior dihedral crease (deg) across position-welded (UV-seam-safe) adjacent GPU triangles inside FocusRadiusCm. */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	float GpuMaxDihedralCreaseDeg = 0.0f;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	float GpuMaxGeometricFaceSlopeDeg = 0.0f;

	/** Peak GPU VRAM vertex shading-normal tilt (deg) relative to surrounding focus normal. */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	float GpuMaxShadingNormalTiltDeg = 0.0f;

	/** Count of triangle corners inside FocusRadiusCm whose GPU vertex shading normal opposes its triangle geometric normal (dot < -0.08; catches 1-corner 180-deg overhang flips). */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	int32 GpuInvertedVertexNormalCount = 0;

	/** 95th-percentile angular divergence (deg) between GPU vertex shading normals and 27-neighbor welded smooth geometric normals inside FocusRadiusCm. */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	float GpuShadingVsSmoothGeoNormalP95Deg = 0.0f;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	float GpuMaxEdgeStretchRatio = 1.0f;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	float GpuMinEdgeCompressionRatio = 1.0f;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	float GpuLocalApexProminenceMm = 0.0f;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	float GpuMinGarmentToBodyClearanceMm = 0.0f;

	/** True when OptionalUnderlyingBodyComponent was supplied and GPU garment-to-body clearance was actually measured. */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	bool bMeasuredGarmentBodyClearance = false;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	int32 GpuPokeThroughVertexCount = 0;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	int32 GbufferTargetForegroundPixelCount = 0;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	int32 GbufferBackgroundPinholePixelCount = 0;

	/** Post-rasterization unprojected 3D G-Buffer surface prominence (mm) above annular baseline (includes WPO/PDO/masked shader relief). */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	float GbufferLocalApexProminenceMm = 0.0f;

	/** Peak post-material G-Buffer WorldNormal tilt (deg) inside focus patch (includes normal maps). */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	float GbufferMaxWorldNormalTiltDeg = 0.0f;

	/** Mean pixel-to-neighbor G-Buffer WorldNormal angular variation (deg) quantifying micro-normal relief vs flat/missing normal maps. */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	float GbufferMicroNormalRoughnessDeg = 0.0f;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	float GbufferMaxAdjacentNormalStepDeg = 0.0f;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	float GbufferBaseColorMeanLuminance = 0.0f;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	float GbufferBaseColorDarkCoalRatio = 0.0f;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	float GbufferBaseColorBlownWhiteRatio = 0.0f;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	float GbufferHdrClippedPixelRatio = 0.0f;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	float GbufferFallbackCheckerboardScore = 0.0f;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	bool bGbufferFallbackMaterialDetected = false;

	/** Peak 2x2 UV0 Jacobian 3D-to-UV0 texel area stretch ratio inside FocusRadiusCm normalized to patch median (P95 > 4.0 without Micro Skin Tiling > 1.05 trips MESH_UV_TEXEL_STRETCH_EXCESSIVE). */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	float MaxUvAreaStretchRatio = 1.0f;

	/** 95th-percentile normalized UV0 texel area stretch ratio inside FocusRadiusCm (> 4.0 without Micro Skin Tiling > 1.05 trips MESH_UV_TEXEL_STRETCH_EXCESSIVE). */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	float P95UvAreaStretchRatio = 1.0f;

	/** Peak 2x2 UV0 Jacobian singular-value anisotropy (sigma_max / sigma_min) inside FocusRadiusCm. */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	float MaxUvAnisotropyRatio = 1.0f;

	/** 95th-percentile 2x2 UV0 Jacobian singular-value anisotropy (sigma_max / sigma_min; > 3.5 trips MESH_UV_ANISOTROPIC_OVAL_WARP). */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	float P95UvAnisotropyRatio = 1.0f;

	/** Detected "Micro Skin Tiling" scalar parameter on the active skin material (0 when absent). */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	float MicroSkinTilingParameter = 0.0f;

	/** Mean linear G-Buffer Roughness [0..1] across foreground ROI pixels on Hardware RHI (-1 when unavailable / -NullRHI). */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	float GbufferRoughnessMean = -1.0f;

	/** 10th-percentile linear G-Buffer Roughness [0..1] across foreground ROI pixels (-1 when unavailable). */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	float GbufferRoughnessP10 = -1.0f;

	/** Differential Subsurface Scattering luminance contribution ratio |L_full - L_noSSS| / L_full across foreground ROI pixels on Hardware RHI. */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	float GbufferSubsurfaceLuminanceRatio = 0.0f;

	/** Open collar/armhole/split-body border vertices inside spherical ROI excluded from false garment-to-body poke counts. */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	int32 OpenBoundaryExcludedPokeCount = 0;

	/** True when target foreground pixels touch the outer 2-px frame border under a tight explicit ROI (trips MESH_ROI_CROPPED_OR_OUT_OF_FRAME). */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	bool bRoiCroppedAtFrameBorder = false;

	/** Top offending vertices/regions sorted by severity (mm). */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	TArray<FADOOpticsVertexOffender> TopOffenders;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	FString DiagnosticStripPngPath;

	/** Machine-readable JSON summary including scalar metrics and topOffenders[]. */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	FString SummaryJson;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	FString SummaryLog;
};

USTRUCT(BlueprintType)
struct AGENTDATAOPTICSEDITOR_API FADOFourAngleMeshReport
{
	GENERATED_BODY()

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	FString ComponentName;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	bool bUsedHardwareRhi = false;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	bool bPassed = false;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	FString FailureCode;

	/** Number of complementary views evaluated (4: Front, Side, Overhead -75 deg, UnderView +60 deg). */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	int32 EvaluatedViewCount = 0;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	int32 WorstFoldedTriangleCount = 0;

	/** Maximum count of inverted per-corner GPU vertex shading normals across all 4 evaluated views. */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	int32 WorstInvertedVertexNormalCount = 0;

	/** Maximum P95 shading-vs-smooth-geometry normal divergence (deg) across all 4 evaluated views. */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	float WorstShadingVsSmoothGeoNormalP95Deg = 0.0f;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	float WorstDihedralCreaseDeg = 0.0f;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	float WorstEdgeStretchRatio = 1.0f;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	float MinEdgeCompressionRatio = 1.0f;

	/** Minimum signed garment-to-body clearance (mm) across all 4 angles when OptionalUnderlyingBodyComponent is supplied (< -0.5 mm = poke-through). */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	float MinGarmentToBodyClearanceMm = 9999.0f;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	int32 TotalPokeThroughVertexCount = 0;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	int32 TotalBackgroundPinholePixels = 0;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	bool bFallbackMaterialDetected = false;

	/** Max 3D vertex drift (mm) in GPU SkinCache VRAM before View 1 vs after View 4 on a paused frame (> 0.75 mm indicates non-idempotent RDG deformer accumulation). */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	float MaxMultiViewStaticDriftMm = 0.0f;

	/** Count of vertices whose tangent-basis binormal handedness sign flipped across static multi-view captures. */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	int32 FlippedTangentHandednessVertexCount = 0;

	/** True when static multi-view GPU SkinCache readback drifted or flipped tangent handedness across views (DEFORMER_NON_IDEMPOTENT_MULTI_VIEW_ACCUMULATION). */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	bool bDetectedNonIdempotentDeformer = false;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	FString WorstViewName;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	FString FrontStripPngPath;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	FString SideStripPngPath;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	FString OverheadStripPngPath;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	FString UnderViewStripPngPath;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	TArray<FADOMeshValidationStamp> ViewStamps;

	/** Top offending vertices/views aggregated across all 4 angles, sorted by severity. */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	TArray<FADOOpticsVertexOffender> TopOffenders;

	/** Machine-readable JSON summary including scalar metrics and topOffenders[]. */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	FString SummaryJson;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	FString SummaryLog;
};

USTRUCT(BlueprintType)
struct AGENTDATAOPTICSEDITOR_API FADOAnimationFrameStamp
{
	GENERATED_BODY()

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	float TimeSec = 0.0f;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	FVector FocusWorldLocation = FVector::ZeroVector;

	/** Peak vertex displacement (mm) measured strictly inside the focus bone/socket's local transform frame (ignores rigid locomotion). */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	float LocalMaxVertexJumpMm = 0.0f;

	/** Peak local focus-frame vertex speed (cm/s) between consecutive sampled frames. */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	float LocalMaxVertexSpeedCmPerSec = 0.0f;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	FADOMeshValidationStamp MeshStamp;
};

USTRUCT(BlueprintType)
struct AGENTDATAOPTICSEDITOR_API FADOAnimationValidationReport
{
	GENERATED_BODY()

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	FString ComponentName;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	FString AnimationAssetName;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	int32 SampledFrameCount = 0;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	int32 TotalFoldedTriangleFrames = 0;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	int32 PeakFoldedTriangleCount = 0;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	float WorstFoldedFrameTimeSec = 0.0f;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	float PeakDihedralCreaseDeg = 0.0f;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	float WorstDihedralFrameTimeSec = 0.0f;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	float PeakEdgeStretchRatio = 1.0f;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	float WorstEdgeStretchFrameTimeSec = 0.0f;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	float MinEdgeCompressionRatio = 1.0f;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	float WorstEdgeCompressionFrameTimeSec = 0.0f;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	float PeakLocalVertexJumpMm = 0.0f;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	float WorstJumpFrameTimeSec = 0.0f;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	int32 TotalPokeThroughFrames = 0;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	TArray<FADOAnimationFrameStamp> FrameStamps;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	TArray<FString> SavedKeyframePaths;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	TArray<FString> SavedDataOpticsStripPaths;

	/** Top offending vertices/frames aggregated across sampled animation frames, sorted by severity. */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	TArray<FADOOpticsVertexOffender> TopOffenders;

	/** Machine-readable JSON summary including scalar metrics and topOffenders[]. */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	FString SummaryJson;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	FString SummaryLog;
};

USTRUCT(BlueprintType)
struct AGENTDATAOPTICSEDITOR_API FADOLayerPairMetric
{
	GENERATED_BODY()

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	FString InnerComponentName;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	FString OuterComponentName;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	int32 OverlappingPixelCount = 0;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	int32 PokeThroughPixelCount = 0;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	int32 CoplanarZFightPixelCount = 0;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	int32 HoveringFloatingPixelCount = 0;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	float MinScreenSpaceClearanceMm = 0.0f;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	float P50ScreenSpaceClearanceMm = 0.0f;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	float P90ScreenSpaceClearanceMm = 0.0f;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	float P95ScreenSpaceClearanceMm = 0.0f;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	float MaxScreenSpaceClearanceMm = 0.0f;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	FVector WorstPokeWorldLocation = FVector::ZeroVector;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	FVector WorstFloatingWorldLocation = FVector::ZeroVector;
};

USTRUCT(BlueprintType)
struct AGENTDATAOPTICSEDITOR_API FADOModularSeamMetric
{
	GENERATED_BODY()

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	FString ComponentA;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	FString ComponentB;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	int32 BoundaryPixelCount = 0;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	int32 BackgroundCrackPixelCount = 0;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	float MaxDepthStepMm = 0.0f;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	float P95DepthStepMm = 0.0f;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	float MaxNormalDiscontinuityDeg = 0.0f;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	float MeanNormalDiscontinuityDeg = 0.0f;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	FVector WorstSeamWorldLocation = FVector::ZeroVector;
};

USTRUCT(BlueprintType)
struct AGENTDATAOPTICSEDITOR_API FADOActorMultiComponentReport
{
	GENERATED_BODY()

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	FString ActorName;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	bool bUsedHardwareRhi = false;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	int32 VisibleComponentCount = 0;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	int32 EvaluatedViewCount = 0;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	int32 TotalPokeThroughPixels = 0;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	int32 TotalCoplanarZFightPixels = 0;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	int32 TotalHoveringFloatingPixels = 0;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	float WorstScreenSpaceClearanceMm = 9999.0f;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	float WorstP95HoverClearanceMm = 0.0f;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	int32 TotalModularSeamCrackPixels = 0;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	float WorstModularSeamStepMm = 0.0f;

	/** Number of visible components on TargetActor with null, invalid, or WorldGridMaterial fallback materials. */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	int32 FallbackMaterialComponentCount = 0;

	/** Names of visible components flagged for WorldGridMaterial or null material slots. */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	TArray<FString> FallbackMaterialComponentNames;

	/** Uncovered distal forearm/wrist/hand pixels resting cleanly in front of an outer garment with zero 3D Body<->Garment triangle intersections (excluded from TotalPokeThroughPixels). */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	int32 IntentionalForegroundLimbPixels = 0;

	/** 3D Body<->Garment triangle-edge intersection count on distal limbs hooking through an outer garment wall (GARMENT_EXTREMITY_HOOK_OR_INTERSECTION). */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	int32 ExtremityHookIntersectionCount = 0;

	/** Interior garment contour pixels exposing unoccluded TwoSided inner back-faces across a depth jump (GARMENT_THROUGH_HOLE_OR_INNER_BACKFACE_SLIT). */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	int32 ThroughHoleBackfaceSlitPixels = 0;

	/** Visible components using BLEND_Masked with DitherOpacityMask / DitheredLODTransition supplemented with continuous VRAM triangle depth. */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	int32 DitheredMaskedComponentCount = 0;

	/** Failure codes detected across the 8-angle multi-component sphere sweep. */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	TArray<FString> FailureCodes;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	TArray<FADOLayerPairMetric> LayerPairMetrics;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	TArray<FADOModularSeamMetric> ModularSeamMetrics;

	/** Name of the sphere angle (Front, FrontLeft45, FrontRight45, Left, Right, Back, Overhead, UnderView) with the worst weighted defect score. */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	FString WorstDefectViewName;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	int32 WorstDefectViewScore = 0;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	FVector WorstDefectWorldLocation = FVector::ZeroVector;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	FString DiagnosticStripPngPath;

	/** Auto-emitted 4-panel strip of WorstDefectViewName whenever a non-Front sphere angle catches a worse defect. */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	FString WorstDefectStripPngPath;

	/** Auto-emitted tight 1:1 orthographic zoom strip centered on WorstDefectWorldLocation whenever any view trips a localized defect. */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	FString WorstDefectZoomPngPath;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	FString SummaryLog;
};

USTRUCT(BlueprintType)
struct AGENTDATAOPTICSEDITOR_API FADOGarmentZoneFitMetric
{
	GENERATED_BODY()

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	FString ZoneName;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	bool bIsSupportZone = false;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	int32 SampleVertexCount = 0;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	float MinClearanceMm = 0.0f;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	float P10ClearanceMm = 0.0f;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	float P50ClearanceMm = 0.0f;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	float P90ClearanceMm = 0.0f;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	float MaxClearanceMm = 0.0f;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	int32 PokeThroughVertexCount = 0;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	int32 HoveringVertexCount = 0;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	float UpperP90ThresholdMm = 0.0f;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	bool bFailedPokeThrough = false;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	bool bFailedHover = false;
};

USTRUCT(BlueprintType)
struct AGENTDATAOPTICSEDITOR_API FADOGarmentFitReport
{
	GENERATED_BODY()

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	FString BodyComponentName;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	FString GarmentComponentName;

	/** Applied garment fit preset ("custom", "fitted", "tunic", "robe", or "cape"). */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	FString AppliedGarmentStyle = TEXT("custom");

	/** Number of support surface components combined into the 3D collision grid (1 = body only; >1 = multi-layer inner garment + body union). */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	int32 SupportSurfaceComponentCount = 1;

	/** True when a companion Face/Head mesh on BodyComponent's actor was auto-included so headless neck seams do not false-fire. */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	bool bAutoIncludedCompanionFace = false;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	bool bUsedHardwareRhi = false;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	bool bPassed = false;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	bool bDetectedFloatingGarment = false;

	/** True when an unbelted tunic/robe hugs the underbust tighter than natural gravity drape (shrink-wrap warning). */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	bool bDetectedUnderbustShrinkWrap = false;

	/** True when the skirt zone balloons rigidly beyond the style's lampshade p90 bound (mm). */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	bool bDetectedSkirtLampshade = false;

	/** True when torso pitches >= 45 deg downward (e.g. All-Fours / deep bow); standing chest-hover gates defer to ExtremePoseOptics on loose styles. */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	bool bDetectedGravityInvertedPose = false;

	/** Measured torso pitch angle from vertical upright (deg; 0 = standing upright, 90 = horizontal tabletop). */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	float DetectedTorsoPitchFromUpDeg = 0.0f;

	/** Failure codes: INVALID_INPUT, GARMENT_NO_EVALUATED_GEOMETRY, GARMENT_FLOATING_AND_POKE_THROUGH, GARMENT_FLOATING_SUPPORT_ZONE, GARMENT_BODY_POKE_THROUGH, GARMENT_TRIANGLE_CHORD_POKE_THROUGH, GARMENT_BUST_APEX_AIR_BUFFER, GARMENT_BUST_AIR_BUBBLE_HALO, GARMENT_UPPER_BUST_TABLETOP_SHELF, CLOTH_BUCKLED_OR_FOLDED, GARMENT_FLAT_MORPH_PHANTOM_CUP_TENTPOLE, GARMENT_SKIRT_LAMPSHADE_BALLOON, or PASS. */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	FString FailureCode;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	float CollarRimGapP90Mm = 0.0f;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	float ShoulderSupportP90Mm = 0.0f;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	float UpperBackP90Mm = 0.0f;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	float UpperChestP90Mm = 0.0f;

	/** Median anterior underbust clearance (mm) used for tunic/robe drape vs. shrink-wrap checks. */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	float UnderbustDrapeP50Mm = 0.0f;

	/** 90th-percentile lower skirt-drape clearance (mm) used for lampshade ballooning detection. */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	float SkirtLampshadeP90Mm = 0.0f;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	int32 TotalPokeThroughVertexCount = 0;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	int32 TotalSupportHoverVertexCount = 0;

	/** Count of 13-point Lipschitz-culled sub-triangle edge/interior samples slicing inside body skin (< PokeThroughFloorMm) even when TotalPokeThroughVertexCount == 0. */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	int32 SubTriangleChordPokeCount = 0;

	/** Most negative signed sub-triangle chord clearance (mm; < PokeThroughFloorMm trips GARMENT_TRIANGLE_CHORD_POKE_THROUGH). */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	float WorstChordPokeMm = 0.0f;

	/** 90th-percentile garment-to-body gap (mm) strictly over convex breast-apex/outer-hemisphere domes (GARMENT_BUST_AIR_BUBBLE_HALO). */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	float BustConvexCrestGapP90Mm = 0.0f;

	/** Median signed garment-to-body gap (mm) strictly over the tight anterior breast-apex contact cap (GARMENT_BUST_APEX_AIR_BUFFER). */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	float BustApexCapGapP50Mm = 0.0f;

	/** 90th-percentile signed garment-to-body gap (mm) strictly over the tight anterior breast-apex contact cap (GARMENT_BUST_APEX_AIR_BUFFER). */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	float BustApexCapGapP90Mm = 0.0f;

	/** Mean upper-bust fabric pitch angle from horizontal (deg; near-flat shelf over steep chest trips GARMENT_UPPER_BUST_TABLETOP_SHELF). */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	float UpperBustSlopeShelfDeg = 0.0f;

	/** Count of exposed inverted anterior underbust garment triangles folded inward/upward (excluding double-wall inner linings; >= 3 trips CLOTH_BUCKLED_OR_FOLDED). */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	int32 UnderbustFoldedFlapCount = 0;

	/** Count of exposed anterior waist/abdomen outward-pouch folded overhang lip triangles (excluding double-wall inner linings; trips CLOTH_BUCKLED_OR_FOLDED at 5, or at 3 with a bulge over 16 mm). */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	int32 WaistFoldedFlapCount = 0;

	/** False when the waist could not be checked for a pouch: open front, or a hip bent past 90 degrees. The readings below are then not a pass. */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	bool bWaistPouchMeasured = false;

	/** How far the waist front bulges out past the body below it (mm). */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	float WaistPouchBulgeMm = 0.0f;

	/** How sharply cloth tucks back under that bulge (deg). */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	float WaistPouchLipDeg = 0.0f;

	/** 90th-percentile lateral hip trochanter crest clearance (mm; GARMENT_FLOATING_SUPPORT_ZONE). */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	float HipTrochanterGapP90Mm = 0.0f;

	/** True when a near-flat underlying chest is covered by a garment retaining rigid dual C-cup tent-poles (GARMENT_FLAT_MORPH_PHANTOM_CUP_TENTPOLE). */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	bool bDetectedFlatMorphPhantomCup = false;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	TArray<FADOGarmentZoneFitMetric> ZoneMetrics;

	/** Ranked top offending vertices (poke-through, bust apex air-buffer, hover) with exact vertex index, region, world location (cm), and clearance (mm). */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	TArray<FADOOpticsVertexOffender> TopOffenders;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	FString CutawayStripPngPath;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	FString SummaryJson;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	FString SummaryLog;
};

USTRUCT(BlueprintType)
struct AGENTDATAOPTICSEDITOR_API FADOClothSettleDeltaReport
{
	GENERATED_BODY()

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	FString ClothComponentName;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	bool bPassed = false;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	bool bDetectedColliderInflationHover = false;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	bool bDetectedFrozenRigidCloth = false;

	/** Failure codes: INVALID_INPUT, COLLIDER_CAPSULE_INFLATION_HOVER, FROZEN_RIGID_CLOTH_SIM, or forwarded PostFit code (GARMENT_NO_EVALUATED_GEOMETRY, GARMENT_FLOATING_SUPPORT_ZONE, GARMENT_BODY_POKE_THROUGH, GARMENT_SKIRT_LAMPSHADE_BALLOON, GARMENT_FLOATING_AND_POKE_THROUGH, PASS). */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	FString FailureCode;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	int32 SimulatedSubsteps = 0;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	float PreSimSupportClearanceP50Mm = 0.0f;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	float PostSimSupportClearanceP50Mm = 0.0f;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	float SupportZoneClearanceDeltaMm = 0.0f;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	float FreeDrapeSagDeltaMm = 0.0f;

	/** Top offending post-settle vertices/zones (including inflation hover and frozen cloth entries). */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	TArray<FADOOpticsVertexOffender> TopOffenders;

	/** Machine-readable JSON summary including scalar metrics and topOffenders[]. */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	FString SummaryJson;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	FString SummaryLog;
};

/** Horizontal Z-slice cross-section contour metrics automating Pass-1 visual sanity checks (peak count, central ridge, flat box shelf). */
USTRUCT(BlueprintType)
struct AGENTDATAOPTICSEDITOR_API FADOContourCrossSectionBand
{
	GENERATED_BODY()

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	FName BandName = NAME_None;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	float NormalizedHeightPct = 0.0f;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	float WorldZCm = 0.0f;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	int32 ValidSampleCount = 0;

	/** Count of local topographic protrusion peaks (>= 2.5 mm prominence) along this horizontal cross-section. */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	int32 DetectedProminentPeakCount = 0;

	/** Depth (mm) of central sagittal valley below flanking L/R peaks (< 0 means center protrudes farther than sides). */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	float CentralValleyDepthMm = 0.0f;

	/** Fraction [0..1] of central band span with near-zero second derivative (detects flat horizontal box shelves). */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	float FlatShelfSpanRatio = 0.0f;

	/** True when chest cross-section exhibits a 3-peak central sternum ridge or protruding midline peak. */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	bool bCentralRidgeAnomaly = false;

	/** True when chest cross-section collapses into a flat horizontal box-shelf plateau. */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	bool bFlatBoxShelfAnomaly = false;
};

USTRUCT(BlueprintType)
struct AGENTDATAOPTICSEDITOR_API FADOContourAndSymmetryReport
{
	GENERATED_BODY()

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	bool bUsedHardwareRhi = false;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	float TotalHeightCm = 0.0f;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	float ShoulderPeakWidthCm = 0.0f;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	float BustPeakDepthCm = 0.0f;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	float WaistMinWidthCm = 0.0f;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	float HipPeakWidthCm = 0.0f;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	float NeckMinWidthCm = 0.0f;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	float BilateralDepthAsymmetryRmsMm = 0.0f;

	/** 95th-percentile 2D front bilateral depth asymmetry (mm); > 5.0 mm flags Pass-1 asymmetry anomaly. */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	float BilateralDepthAsymmetryP95Mm = 0.0f;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	float BilateralDepthMaxAsymmetryMm = 0.0f;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	float BilateralNormalAsymmetryMeanDeg = 0.0f;

	/** 95th-percentile front bilateral WorldNormal angular asymmetry (deg) on depth-matched foreground pixels. */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	float BilateralNormalAsymmetryP95Deg = 0.0f;

	/** Peak localized 8x8 patch mean bilateral WorldNormal asymmetry (deg) on depth-matched front-facing pixels (> 18 deg flags LOCALIZED_SHADING_NORMAL_ASYMMETRY). */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	float MaxLocalizedNormalAsymmetryPatchDeg = 0.0f;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics", meta = (ScriptName = "BilateralSilhouetteOverlapIou;BilateralSilhouetteOverlapIoU"))
	float BilateralSilhouetteOverlapIoU = 0.0f;

	/** Max front-facing interior vertical depth jump (mm); > 12.0 mm flags a single-ring skin-weight cliff. */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	float MaxVerticalWeightCliffStepMm = 0.0f;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	float Surface3DMirrorAsymmetryRmsMm = 0.0f;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	float Surface3DMirrorAsymmetryP95Mm = 0.0f;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	float Face3DMirrorAsymmetryP95Mm = 0.0f;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	float FaceLaplacianRoughnessP90Mm = 0.0f;

	/** True when zero Pass-1 contour/symmetry/weight-cliff anomalies were detected (UE Python: pass1_visual_sanity_clean). */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	bool bPass1VisualSanityClean = false;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	TArray<FString> DetectedSanityAnomalies;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	TArray<FADOContourCrossSectionBand> CrossSectionBands;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	TArray<float> FrontWidthProfileCm;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	TArray<float> SideDepthProfileCm;

	/** Top contour/symmetry/weight-cliff anomaly offenders sorted by severity. */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	TArray<FADOOpticsVertexOffender> TopOffenders;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	FString DiagnosticStripPngPath;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	FString FaceRoiMatcapStripPngPath;

	/** Machine-readable JSON summary including scalar metrics and topOffenders[]. */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	FString SummaryJson;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	FString SummaryLog;
};

USTRUCT(BlueprintType)
struct AGENTDATAOPTICSEDITOR_API FADOGroomValidationReport
{
	GENERATED_BODY()

	/** True when HairStrands is enabled, component/material are valid, zero RDG crash hazards exist, and zero exploded strands or headgear pokes were detected. */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	bool bPassed = false;

	/** Failure codes: GROOM_PLUGIN_NOT_ENABLED, GROOM_INVALID_COMPONENT, GROOM_GLOBAL_INTERP_ZERO_RBF_RDG_CRASH_HAZARD, GROOM_CROSS_MESH_BINDING_REFPOSE_OFFSET, GROOM_STRANDS_LOD_EXCEEDS_COOKED_CLUSTER_MAXLOD, GROOM_BOUND_ZERO_VISIBLE_PIXELS, GROOM_DISTANCE_LOD_BALD_COLLAPSE, GROOM_HAIR_SPECULAR_BLOWOUT, GROOM_HEADGEAR_CARD_LOD_POKE_DESYNC, GROOM_SCALP_ROOT_DETACHMENT, GROOM_INTERIOR_SKULL_OR_EAR_PENETRATION, GROOM_HEADGEAR_STRAP_INTERPENETRATION, HEADGEAR_FLOATING_OR_MISSCALED, HEADGEAR_OCCLUDES_EYES, HEADGEAR_CRANIUM_OR_EAR_CLIP, GROOM_RIM_SHELF_KINK, GROOM_UPDO_MULLET_DIRECTION_INVERSION, WORLD_GRID_FALLBACK_MATERIAL, GROOM_EXPLODED_STRANDS, GROOM_HEADGEAR_POKE_THROUGH. */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	TArray<FString> FailureCodes;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	bool bReadActualGpuStrandVram = false;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	bool bReadDifferentialHairPass = false;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	int32 EvaluatedGroupCount = 0;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	int32 TotalGpuControlPointCount = 0;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	FBox GpuStrandsWorldBounds = FBox(ForceInit);

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	float MaxStrandStepLengthCm = 0.0f;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	int32 ExplodedStrandSegmentCount = 0;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	int32 DifferentialHairPixelCount = 0;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	bool bHairMaterialValid = true;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	int32 HeadgearExteriorPokeThroughPointCount = 0;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	float MaxHeadgearPokeThroughMm = 0.0f;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	float HairCrownCompressionMm = 0.0f;

	/** RefPose head-bone delta (mm) between UGroomBindingAsset::GetSourceSkeletalMesh() and GetTargetSkeletalMesh() (> 15 mm trips GROOM_CROSS_MESH_BINDING_REFPOSE_OFFSET). */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	float CrossMeshBindingRefPoseOffsetMm = 0.0f;

	/** Count of strand root points (p==0) floating detached off the welded bound Head/Face cranium surface (GROOM_SCALP_ROOT_DETACHMENT). */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	int32 DetachedScalpRootCount = 0;

	/** Maximum distance (mm) from any strand root (p==0) to the bound Head/Face surface. */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	float MaxScalpRootDistanceMm = 0.0f;

	/** Count of non-root strand points buried inside the welded bound Head/Face cranium or ear-helix SDF (GROOM_INTERIOR_SKULL_OR_EAR_PENETRATION). */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	int32 InteriorSkullPenetratingPointCount = 0;

	/** Maximum inward cranium/ear penetration depth (mm). */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	float MaxInteriorSkullPenetrationMm = 0.0f;

	/** Count of strand points intersecting secondary disconnected headgear chinstraps, webbing, or buckles (GROOM_HEADGEAR_STRAP_INTERPENETRATION). */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	int32 HeadgearStrapPenetratingPointCount = 0;

	/** Count of strands exhibiting a localized > 78 deg shelf kink near the lower headgear rim (GROOM_RIM_SHELF_KINK). */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	int32 RimShelfKinkStrandCount = 0;

	/** Count of strands whose root-to-tip vector inverted > 120 deg against upward crown flow into a mullet (GROOM_UPDO_MULLET_DIRECTION_INVERSION). */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	int32 InvertedDirectionStrandCount = 0;

	/** Count of visible Strands LOD entries exceeding cooked ClusterBulkData MaxLOD (GROOM_STRANDS_LOD_EXCEEDS_COOKED_CLUSTER_MAXLOD). */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	int32 UncookedStrandsLodMismatchCount = 0;

	/** Count of authored Cards LOD mesh vertices poking outside OptionalHeadgearComponent (GROOM_HEADGEAR_CARD_LOD_POKE_DESYNC). */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	int32 CardLodHeadgearPokeVertexCount = 0;

	/** 3.2x wide-shot differential hair pixel count catching distance LOD baldness collapse (GROOM_DISTANCE_LOD_BALD_COLLAPSE). */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	int32 WideShotHairPixelCount = 0;

	/** Fraction (0..1) of foreground hair-owned pixels exceeding exposure-invariant specular blowout floor max(3.0 linear, 10x median lit head radiance; > 0.15 trips GROOM_HAIR_SPECULAR_BLOWOUT). */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	float BlownSpecularHairPixelFraction = 0.0f;

	/** Peak pre-tonemap linear HDR luminance observed on visible differential hair pixels. */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	float PeakHairLinearLuminance = 0.0f;

	/** Top groom strand/headgear/skull defect offenders sorted by severity. */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	TArray<FADOOpticsVertexOffender> TopOffenders;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	FString DiagnosticStripPngPath;

	/** Machine-readable JSON summary including scalar metrics and topOffenders[]. */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	FString SummaryJson;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	FString SummaryLog;
};

USTRUCT(BlueprintType)
struct AGENTDATAOPTICSEDITOR_API FADODestructibleValidationReport
{
	GENERATED_BODY()

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	bool bSuccess = false;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	bool bUsedHardwareRhi = false;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	int32 IntactRootProxyPinholePixels = 0;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	float RootProxyToCollectionSurfacePopMm = 0.0f;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	bool bInternalFractureFaceFallbackDetected = false;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	bool bFallbackMaterialDetected = false;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	float FracturedShardDispersionSpanCm = 0.0f;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	FString DiagnosticStripPngPath;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	FString SummaryLog;
};

USTRUCT(BlueprintType)
struct AGENTDATAOPTICSEDITOR_API FADOLevelGroundedActorMetric
{
	GENERATED_BODY()

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	FString ActorName;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	bool bHasSupportingSurface = false;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	bool bFloating = false;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	bool bSunk = false;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	float MinGapToSurfaceMm = 0.0f;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	float P50GapToSurfaceMm = 0.0f;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	float MaxGapToSurfaceMm = 0.0f;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	float SurfaceSlopeDeg = 0.0f;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	FVector BottomCenterWorld = FVector::ZeroVector;
};

USTRUCT(BlueprintType)
struct AGENTDATAOPTICSEDITOR_API FADOLevelGroundingReport
{
	GENERATED_BODY()

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	bool bPassed = false;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	int32 AuditedActorCount = 0;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	int32 FloatingActorCount = 0;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	int32 SunkActorCount = 0;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	int32 UnsupportedActorCount = 0;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	float WorstFloatingGapMm = 0.0f;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	float WorstSunkDepthMm = 0.0f;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	FString WorstActorName;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	TArray<FADOLevelGroundedActorMetric> ActorMetrics;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	FString DiagnosticStripPngPath;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	FString SummaryLog;
};

USTRUCT(BlueprintType)
struct AGENTDATAOPTICSEDITOR_API FADOLocomotionPhaseSample
{
	GENERATED_BODY()

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	float TimeSec = 0.0f;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	float MeanVertexDisplacementCm = 0.0f;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	float MaxVertexJumpMm = 0.0f;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	float MinFootZCm = 0.0f;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	float FootHorizontalSlideCmPerSec = 0.0f;
};

USTRUCT(BlueprintType)
struct AGENTDATAOPTICSEDITOR_API FADOLocomotionVatReport
{
	GENERATED_BODY()

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	FString ComponentName;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	bool bPassed = false;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	bool bUsedHardwareRhi = false;

	/** True when left/right foot bones (foot_l/foot_r) were tracked independently to prevent weight-transfer false skate. */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	bool bUsedSkeletalFootBones = false;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	bool bDetectedFrozenMotion = false;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	bool bDetectedSkinningSpike = false;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	bool bDetectedFootSkate = false;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	FString FailureCode;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	int32 EvaluatedPhaseCount = 0;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	float PeakMeanDisplacementCm = 0.0f;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	float PeakVertexJumpMm = 0.0f;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	float PeakFootSlideCmPerSec = 0.0f;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	TArray<FADOLocomotionPhaseSample> PhaseSamples;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	FString DiagnosticStripPngPath;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	FString SummaryLog;
};

/** An unlit plane or backdrop that still affects the scene's lighting. */
USTRUCT(BlueprintType)
struct AGENTDATAOPTICSEDITOR_API FADOLightingBackdrop
{
	GENERATED_BODY()

	/** Name shown in the level's Outliner. */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	FString ActorLabel;

	/** Object name and component, e.g. StaticMeshActor_6.StaticMeshComponent0. */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	FString ComponentPath;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	FString MeshName;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	FString MaterialName;

	/** Why it was taken for a backdrop, e.g. "flat or very thin, with an unlit material". */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	FString Reason;

	/** Cast Shadow is on. */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	bool bCastsShadow = false;

	/** Affect Distance Field Lighting is on and the project builds mesh distance fields. */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	bool bInDistanceFieldLighting = false;
};

USTRUCT(BlueprintType)
struct AGENTDATAOPTICSEDITOR_API FADOLumenLookdevReport
{
	GENERATED_BODY()

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	FString TargetName;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	bool bPassed = false;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	bool bUsedHardwareRhi = false;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	bool bFallbackMaterialDetected = false;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	bool bDetectedCoalAlbedoTrap = false;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	bool bDetectedSnowAlbedoTrap = false;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	bool bDetectedHdrClipping = false;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	bool bDetectedGrazingFresnelGlare = false;

	/** True when any HDR pixel across the 4 orbit views contains NaN or Inf (shader firefly explosion). */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	bool bDetectedNanOrInfFireflies = false;

	/** True when Hardware RHI CrushedBlackRatio exceeds MaxAllowedCrushedBlackRatio (< 1.0). */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	bool bDetectedCrushedShadows = false;

	/** True when interior pixels have shading normal facing away from camera (dot(N, V) < -0.02; triggers UE-350323 GGX NaN black spots). */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	bool bDetectedNegativeNoVReflectionRisk = false;

	/** True when interior non-silhouette dark HDR pixels have mirror reflection vector pointing below depth-reconstructed geometry (UE-350323). */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	bool bDetectedSubGeometricReflectionBlackSpots = false;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	FString FailureCode;

	/** Number of orbit camera views evaluated (4: Front 0 deg, Rim 120 deg, Shadow 240 deg, Overhead -65 deg). */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	int32 EvaluatedViewCount = 0;

	/** Count of NaN/Inf HDR pixels across all evaluated orbit views. */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	int32 NanOrInfPixelCount = 0;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	int32 ForegroundPixelCount = 0;

	/** Count of unlit/image-plane backdrop static meshes casting shadows (UE 5.9 Known Issue #5). */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	int32 ShadowCastingBackdropCount = 0;

	/** Count of unlit/image-plane backdrop static meshes counted in distance field lighting. */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	int32 DistanceFieldBackdropCount = 0;

	/** Each backdrop found, with its label, mesh, material and which lighting it affects. */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	TArray<FADOLightingBackdrop> Backdrops;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	float MeanBaseColorLuminance = 0.0f;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	float DarkCoalRatio = 0.0f;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	float BlownSnowRatio = 0.0f;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	float HdrClippedHighlightRatio = 0.0f;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	float CrushedBlackRatio = 0.0f;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	float GrazingFresnelGlareRatio = 0.0f;

	/** Fraction (0..1) of interior foreground pixels with dot(WorldNormal, V) < -0.02 (UE-350323 GGX NaN black-spot risk). */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	float NegativeNoVRatio = 0.0f;

	/** Fraction (0..1) of interior non-silhouette foreground pixels with dot(reflect(I, N), GeoN_from_Depth) < -0.05 and dark HDR (< 0.015). */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	float SubGeometricReflectionBlackSpotRatio = 0.0f;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	float EstimatedDynamicRangeStops = 0.0f;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	float CheckerboardScore = 0.0f;

	/** Name of the orbit angle (Front_0deg, Rim_120deg, Shadow_240deg, Overhead_65deg) with highest lookdev defect score. */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	FString WorstViewName;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	FString DiagnosticStripPngPath;

	/** Auto-emitted extra strip when a non-Front orbit view (e.g. Overhead_65deg) fails lookdev checks. */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	FString WorstViewStripPngPath;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	FString SummaryLog;
};

USTRUCT(BlueprintType)
struct AGENTDATAOPTICSEDITOR_API FADOLumenLightingHazardsReport
{
	GENERATED_BODY()

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	FString TargetName;

	/** True when zero UE 5.9 Lumen / HWRT / Classic RT Shadow lighting hazards were detected. */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	bool bPassed = false;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	bool bLumenCardSharingActive = false;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	bool bLumenHardwareRayTracingActive = false;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	bool bLumenHitLightingActive = false;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	bool bRayTracedShadowsEnabled = false;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	int32 InspectedPrimitiveCount = 0;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	int32 InspectedMaterialCount = 0;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	int32 InspectedLightCount = 0;

	/** Count of Nanite components with Custom Primitive Data materials colliding in Lumen Card Sharing (UE-313528). */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	int32 CardSharingCpdCollisionCount = 0;

	/** Count of BLEND_Masked material bindings exposed to HWRT HitLighting + MaxRefractionBounces > 0 phantom camera-origin rays / 2x sky. */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	int32 MaskedRefractionHazardMaterialCount = 0;

	/** Count of classic ray-traced Point/Spot lights with SourceLength > 0 risking shadow light leaks (RayTracingOcclusionRGS.usf). */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	int32 RtShadowCapsuleLeakLightCount = 0;

	/** Count of masked/hole-material Landscapes blocking HWRT Lumen direct lighting while r.RayTracing.Geometry.Landscape.VertexMask == 0 (UE-347428). */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	int32 MaskedLandscapeBlockingLumenCount = 0;

	/** Count of CastShadow Niagara components allocating dynamic GPUScene RT instances under HWRT (MeshCards index aliasing & shadow trails). */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	int32 NiagaraHwrtShadowAliasComponentCount = 0;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	int32 ShadowCastingBackdropCount = 0;

	/** Count of unlit/image-plane backdrop static meshes counted in distance field lighting. */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	int32 DistanceFieldBackdropCount = 0;

	/** Count of Nanite SkinnedMesh components set to Rigid/Static VSM invalidation behavior (UE-328823: ignored by GPU deformation path in stock UE 5.9). */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	int32 VsmNaniteSkinnedRigidComponentCount = 0;

	/** Count of Non-Nanite shadow casters exposed to stale VSM ghost shadows on destruction while r.Shadow.Virtual.NonNanite.IncludeInCoarsePages == 0 (UE-384626). */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	int32 VsmNonNaniteGhostShadowComponentCount = 0;

	/** Count of VSM local Point/Spot lights risking continuous every-frame distant-light cache eviction/re-render (UE-351204). */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	int32 VsmDistantPointLightThrashCount = 0;

	/** Count of enabled PostProcessVolumes risking extreme Bilateral Local Exposure PreExposure swings (UE-327117). */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	int32 LocalExposurePreExposureHazardVolumeCount = 0;

	/** Count of materials sampling TextureCubeArray with MipValueMode=None while HWRT is enabled (UE-263190 DXR closesthit compile error). */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	int32 HwrtCubeArrayOpcodeMaterialCount = 0;

	/** Count of internal WaterBodyInfoMeshComponent / WaterBodyStaticMeshComponent instances with CastShadow & bCastStaticShadow enabled (UE-238815). */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	int32 WaterBodyStaticShadowComponentCount = 0;

	/** Count of UGroomComponent instances with Skinning BindingAsset SampleCount == 0 and GlobalInterpolation enabled across any LOD (fatal UE 5.9 D3D12 RDG crash hazard). */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	int32 GroomZeroRbfGlobalInterpCrashComponentCount = 0;

	/** Count of USkeletalMeshComponent instances combining Skinned Nanite + BLEND_Masked + MorphTargets (UE 5.9 D3D12 RHIThread crash hazard HWRT_SKINNED_NANITE_MASKED_MORPHTARGET_CRASH_RISK). */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	int32 SkinnedNaniteMaskedMorphCrashCount = 0;

	/** Count of dynamic LeaderPoseComponent / Chaos Cloth followers with BLEND_Masked materials under HWRT Persistent SBT (HWRT_DYNAMIC_MASKED_FOLLOWER_SBT_RISK). */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	int32 DynamicMaskedFollowerHwrtSbtCount = 0;

	/** Count of material bindings missing required EMaterialUsage flags checked read-only via UMaterial::GetUsageByFlag (MATERIAL_MISSING_REQUIRED_USAGE_FLAG). */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	int32 MissingMaterialUsageFlagCount = 0;

	/** Count of conformal < 5 mm follower garments with CastShadow=true under VSM risking grazing self-shadow diamonds (VSM_CONFORMAL_FOLLOWER_SELF_SHADOW_DIAMOND_RISK). */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	int32 ConformalFollowerVsmSelfShadowCount = 0;

	/** Count of UTextRenderComponent / UWidgetComponent debug labels with CastShadow=true (FLOATING_DEBUG_TEXT_OR_WIDGET_CASTS_SHADOW). */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	int32 FloatingDebugTextOrWidgetShadowCount = 0;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	bool bHwrtMaskedRefractionPhantomRayRisk = false;

	/** True when Non-Lumen Movable SkyLight DFAO runs with ScreenPercentage < 100% or DynamicRes (UE-261854 double-scaled velocity UV offset). */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	bool bDfaoHistoryVelocityOffsetRisk = false;

	/** True when r.HZBOcclusion != 0 (UE-347709 per-frame FlushRHIThread stall, plus UE-347065 left-eye-only culling when vr.InstancedStereo != 0). */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	bool bHzbOcclusionFlushOrStereoRisk = false;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	TArray<FString> CardSharingCpdOffendingComponents;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	TArray<FString> CardSharingCpdOffendingMaterials;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	TArray<FString> MaskedRefractionHazardNames;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	TArray<FString> RtShadowCapsuleLeakLightNames;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	TArray<FString> MaskedLandscapeNames;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	TArray<FString> NiagaraHwrtShadowAliasNames;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	TArray<FADOLightingBackdrop> Backdrops;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	TArray<FString> VsmNaniteSkinnedRigidNames;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	TArray<FString> VsmNonNaniteGhostShadowNames;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	TArray<FString> VsmDistantPointLightThrashNames;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	TArray<FString> LocalExposurePreExposureHazardNames;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	TArray<FString> HwrtCubeArrayOpcodeMaterialNames;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	TArray<FString> WaterBodyStaticShadowNames;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	TArray<FString> GroomZeroRbfGlobalInterpCrashNames;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	TArray<FString> SkinnedNaniteMaskedMorphCrashNames;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	TArray<FString> DynamicMaskedFollowerHwrtSbtNames;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	TArray<FString> MissingMaterialUsageFlagNames;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	TArray<FString> ConformalFollowerVsmSelfShadowNames;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	TArray<FString> FloatingDebugTextOrWidgetShadowNames;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	TArray<FString> FailureCodes;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	TArray<FString> RecommendedActions;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	FString FailureCode;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	FString SummaryLog;
};

USTRUCT(BlueprintType)
struct AGENTDATAOPTICSEDITOR_API FADOLumenCardSharingAutoFixReport
{
	GENERATED_BODY()

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	bool bSuccess = false;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics", meta = (ScriptName = "AppliedGlobalCvarFallback;AppliedGlobalCVarFallback"))
	bool bAppliedGlobalCVarFallback = false;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	int32 BeforeCollisionCount = 0;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	int32 AfterCollisionCount = 0;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	int32 FixedMaterialCount = 0;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	int32 SkippedReadOnlyEngineMaterialCount = 0;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	TArray<FString> FixedMaterialNames;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	TArray<FString> SkippedMaterialNames;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	FString SummaryLog;
};

USTRUCT(BlueprintType)
struct AGENTDATAOPTICSEDITOR_API FADOModularSeamLodMetric
{
	GENERATED_BODY()

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Seam")
	int32 LodIndex = 0;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Seam")
	int32 PairedVertexCount = 0;

	/** Median 3D distance (mm) between paired open-boundary seam vertices at this LOD. */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Seam")
	float PositionGapP50Mm = 0.0f;

	/** 95th-percentile 3D distance (mm) between paired open-boundary seam vertices at this LOD. */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Seam")
	float PositionGapP95Mm = 0.0f;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Seam")
	float PositionGapMaxMm = 0.0f;

	/** 95th-percentile world-space vertex normal angle divergence (deg) across paired seam vertices at this LOD. */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Seam")
	float NormalDivergenceP95Deg = 0.0f;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Seam")
	float NormalDivergenceMaxDeg = 0.0f;

	/** 95th-percentile world-space vertex tangent-X divergence (deg) across paired seam vertices at this LOD. */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Seam")
	float TangentDivergenceP95Deg = 0.0f;
};

USTRUCT(BlueprintType)
struct AGENTDATAOPTICSEDITOR_API FADOModularSeamDifferentialReport
{
	GENERATED_BODY()

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Seam")
	FString ComponentAName;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Seam")
	FString ComponentBName;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Seam")
	bool bUsedHardwareRhi = false;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Seam")
	bool bPassed = false;

	/** Primary root-cause failure code (INVALID_INPUT, GEOMETRY_READBACK_FAILED, SEAM_NO_PAIRED_BOUNDARY_VERTICES, SEAM_NO_VISIBLE_BOUNDARY_PIXELS, SEAM_POSE_OR_BONE_DESYNC, SEAM_GEOMETRY_CRACK, SEAM_LOD_TOPOLOGY_DIVERGENCE, SEAM_NORMAL_DISCONTINUITY, SEAM_TANGENT_FRAME_TWIST, SEAM_BASECOLOR_OR_VT_MISMATCH, SEAM_CONTACT_SHADOW_LINE, SEAM_SSS_PROFILE_OR_BLEED, SEAM_SPECULAR_ROUGHNESS_STEP, or NONE). */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Seam")
	FString PrimarySeamCause;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Seam")
	TArray<FString> FailureCodes;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Seam")
	int32 ActiveLodA = 0;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Seam")
	int32 ActiveLodB = 0;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Seam")
	int32 PairedSeamVertexCount = 0;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Seam")
	float VramPositionGapP50Mm = 0.0f;

	/** 95th-percentile 3D distance (mm) between paired Body<->Face boundary vertices in live GPU SkinCache VRAM. */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Seam")
	float VramPositionGapP95Mm = 0.0f;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Seam")
	float VramPositionGapMaxMm = 0.0f;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Seam")
	float VramNormalDivergenceP50Deg = 0.0f;

	/** 95th-percentile world-space vertex normal divergence (deg) across paired seam vertices in live VRAM. */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Seam")
	float VramNormalDivergenceP95Deg = 0.0f;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Seam")
	float VramNormalDivergenceMaxDeg = 0.0f;

	/** 95th-percentile world-space tangent-X divergence (deg) across paired seam vertices (catches UV tangent twists). */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Seam")
	float VramTangentDivergenceP95Deg = 0.0f;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Seam")
	FVector SeamCentroidWorld = FVector::ZeroVector;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Seam")
	float SeamSpanCm = 0.0f;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Seam")
	FVector WorstGapWorldLocation = FVector::ZeroVector;

	/** Max world-space position delta (mm) among shared seam-adjacent skeleton bones (clavicles, neck, head). */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Seam")
	float MaxSharedBoneDeltaMm = 0.0f;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Seam")
	float MaxSharedBoneRotDeltaDeg = 0.0f;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Seam")
	FString WorstSharedBoneName;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Seam")
	bool bComponentACastsContactShadow = false;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Seam")
	bool bComponentBCastsContactShadow = false;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Seam")
	FString SubsurfaceProfileNameA;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Seam")
	FString SubsurfaceProfileNameB;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Seam")
	bool bSubsurfaceProfilesMatch = true;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Seam")
	bool bComponentAUsesVirtualTextures = false;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Seam")
	bool bComponentBUsesVirtualTextures = false;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Seam")
	int32 WorstLodIndex = 0;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Seam")
	float WorstLodPositionGapP95Mm = 0.0f;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Seam")
	float WorstLodNormalDivergenceP95Deg = 0.0f;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Seam")
	TArray<FADOModularSeamLodMetric> LodMetrics;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Seam")
	int32 EvaluatedViewCount = 0;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Seam")
	int32 TotalBoundaryPixelCount = 0;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Seam")
	int32 BackgroundCrackPixelCount = 0;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Seam")
	float AovDepthStepP95Mm = 0.0f;

	/** Control-subtracted P95 WorldNormal step (deg) directly across A<->B border pixels in G-Buffer. */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Seam")
	float AovNormalStepP95Deg = 0.0f;

	/** Control-subtracted P95 linear RGB BaseColor discontinuity across A<->B border pixels (0..1 scale). */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Seam")
	float BaseColorStepP95 = 0.0f;

	/** Signed mean luminance difference Lum(A) - Lum(B) along the seam (+ means A brighter than B). */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Seam")
	float BaseColorSignedLumaBias = 0.0f;

	/** Control-subtracted P95 linear HDR step in full lit render (SSS+ContactShadows+Specular ON). */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Seam")
	float LitBaselineStepP95 = 0.0f;

	/** Excess P95 HDR seam step uniquely attributable to screen-space Contact Shadows (CS ON minus CS OFF). */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Seam")
	float ContactShadowContributionP95 = 0.0f;

	/** Excess P95 HDR seam step uniquely attributable to Burley Subsurface Scattering (SSS ON minus SSS OFF). */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Seam")
	float SssContributionP95 = 0.0f;

	/** Excess P95 HDR seam step uniquely attributable to Specular/Roughness (Specular ON minus Specular OFF). */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Seam")
	float SpecularContributionP95 = 0.0f;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Seam")
	FString WorstSeamViewName;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Seam")
	FString DiagnosticStripPngPath;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Seam")
	FString SummaryLog;
};

/**
 * Report from AutoFixModularCharacterSeams (cross-LOD Body<->Face seam position, shared smooth normal,
 * and skin-weight welding + Contact Shadow / TickGroup / URO / SubsurfaceProfile remediation).
 */
USTRUCT(BlueprintType)
struct AGENTDATAOPTICSEDITOR_API FADOModularSeamFixReport
{
	GENERATED_BODY()

	/** True when at least one LOD was welded or runtime shading/tick hardening was applied. */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Seam")
	bool bSuccess = false;

	/** Number of paired Body LODs welded (also updates paired odd Face LODs on 8-LOD MetaHumans). */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Seam")
	int32 WeldedLodCount = 0;

	/** Total Body boundary seam vertices snapped onto paired Face boundary vertices (0.000 mm gap). */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Seam")
	int32 TotalWeldedBoundaryVertices = 0;

	/** Interior Body vertices smoothly feathered within PositionFeatherRadiusCm to avoid ring creases. */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Seam")
	int32 TotalFeatheredInteriorVertices = 0;

	/** Body seam vertices whose bone skin weights were copied from paired Face seam vertices. */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Seam")
	int32 TotalCopiedSkinWeightVertices = 0;

	/** Maximum seam position gap (mm) closed across welded LODs. */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Seam")
	float MaxClosedPositionGapMm = 0.0f;

	/** Maximum pre-weld Body<->Face boundary normal divergence (deg) before shared-normal welding. */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Seam")
	float MaxPreWeldNormalDivergenceDeg = 0.0f;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Seam")
	bool bDisabledContactShadows = false;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Seam")
	bool bSyncedTickGroupAndDisabledURO = false;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Seam")
	bool bUnifiedSubsurfaceProfile = false;

	/** Count of attached/actor UGroomBindingAsset objects targeting BodyMesh or FaceMesh that were automatically rebuilt after seam welding. */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Seam")
	int32 RebuiltGroomBindingCount = 0;

	/** Names of attached/actor UGroomBindingAsset objects invalidated by Body/Face SkeletalMesh rebuilds during seam welding. */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Seam")
	TArray<FString> InvalidatedGroomBindingNames;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Seam")
	FString SummaryLog;
};

/** One thing that makes a UI hard to use, with the widget at fault. */
USTRUCT(BlueprintType)
struct AGENTDATAOPTICSEDITOR_API FADOUiFinding
{
	GENERATED_BODY()

	/** What is wrong, such as UI_LIST_NEEDS_GROUPS. */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	FString Code;

	/** Serious, Problem or Note. */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	FString Severity;

	/** The widget at fault: its variable on the owning UUserWidget where it has one, else its object name. */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	FString WidgetName;

	/** What is wrong in plain words, with the text it concerns. */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	FString Message;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	float Measured = 0.0f;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	float Limit = 0.0f;

	/** Top-left corner in the captured picture. */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	FVector2D PositionPx = FVector2D::ZeroVector;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	FVector2D SizePx = FVector2D::ZeroVector;
};

/** One list, menu or grid of similar rows on screen. */
USTRUCT(BlueprintType)
struct AGENTDATAOPTICSEDITOR_API FADOUiListReport
{
	GENERATED_BODY()

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	FString WidgetName;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	FString FirstRowLabel;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	int32 RowCount = 0;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	int32 FullyVisibleRowCount = 0;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	int32 LongestRunWithoutHeading = 0;

	/** 1 when the whole list shows, 3 when it takes three views to see it all. */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	float ContentToViewRatio = 1.0f;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	float MedianDetailWordsPerRow = 0.0f;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	float MedianLinesPerRow = 1.0f;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	float DetailColumnSpreadPx = 0.0f;

	/** Rough lower bound for a newcomer reading down the list (0.1 s a line, 1 s a scroll). Use it to compare versions, not as a stopwatch. */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	float AverageFindSeconds = 0.0f;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	float WorstFindSeconds = 0.0f;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	bool bHasFilter = false;
};

/** How well a UI is organized: causes of a hard-to-use screen that can be measured. It can't tell whether the grouping makes sense or whether it looks good. */
USTRUCT(BlueprintType)
struct AGENTDATAOPTICSEDITOR_API FADOUiOrganizationReport
{
	GENERATED_BODY()

	/** False when it was switched off or there was no visible text or control to judge. */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	bool bMeasured = false;

	/** Two serious findings, or four kinds of problem at once. Fewer are listed in Findings without failing the screen. */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	bool bPoorlyOrganized = false;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	int32 SeriousCount = 0;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	int32 ProblemCount = 0;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	int32 NoteCount = 0;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	int32 VisibleWordCount = 0;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	int32 VisibleControlCount = 0;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	int32 DistinctTextSizeCount = 0;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	float SmallestTextPxAt1080p = 0.0f;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	float SmallTextWordRatio = 0.0f;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	TArray<FADOUiListReport> Lists;

	/** Worst first. The number drawn on FindingsPngPath is the place in this list, from 1. */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	TArray<FADOUiFinding> Findings;

	/** The captured picture with each finding outlined and numbered. Saved beside the diagnostic strip. */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	FString FindingsPngPath;

	/** What was on screen, for CompareUmgWidgetDataOptics. Written beside the strip, as <strip>_ui.json. */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	FString JsonPath;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	FString SummaryLog;
};

/** One spot where text or a shape is hard to tell from what is behind it. */
USTRUCT(BlueprintType)
struct AGENTDATAOPTICSEDITOR_API FADOUmgHudContrastSpot
{
	GENERATED_BODY()

	/** Empty when the lens was given a picture, which has no widgets. */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	FString WidgetName;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	bool bIsText = false;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	float Contrast = 0.0f;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	FVector2D PositionPx = FVector2D::ZeroVector;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	FVector2D SizePx = FVector2D::ZeroVector;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	FColor Lighter = FColor::White;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	FColor Darker = FColor::Black;
};

USTRUCT(BlueprintType)
struct AGENTDATAOPTICSEDITOR_API FADOUmgHudOpticsReport
{
	GENERATED_BODY()

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	bool bPassed = false;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	bool bIsUltrawideCanvas = false;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	bool bDetectedOuterWingSafeZoneLeak = false;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	bool bDetectedLowContrastOnSnow = false;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	bool bDetectedLowContrastOnDungeon = false;

	/** True when internal foreground text/glyph edges inside an opaque panel fall below MinWcagContrastRatio (p10). */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	bool bDetectedLowInternalTextContrast = false;

	/** True when icons or buttons without a label are hard to see. Live widgets only; in a picture these count as text. */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	bool bDetectedLowShapeContrast = false;

	/** True when the widget is in a running game whose window isn't Width x Height. The safe zone isn't judged then, because a HUD that lays itself out from the window size would be in the wrong place. */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	bool bGameWindowSizeDiffers = false;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	bool bDetectedHoverLayoutJitter = false;

	/** Failure codes: HUD_NULL_WIDGET, HUD_PNG_LOAD_FAILED, HUD_HOVER_PNG_LOAD_FAILED, HUD_HOVER_DIMENSION_MISMATCH, HUD_INVALID_BUFFER, HUD_REQUIRES_HARDWARE_RHI, HUD_REQUIRES_SLATE_APPLICATION, HUD_RENDER_TARGET_FAILED, HUD_READBACK_FAILED, HUD_EMPTY_TRANSPARENT_CANVAS, ULTRAWIDE_OUTER_WING_SAFEZONE_LEAK, HUD_HOVER_LAYOUT_JITTER, HUD_LOW_INTERNAL_TEXT_CONTRAST, HUD_LOW_SHAPE_CONTRAST, HUD_LOW_WCAG_CONTRAST, HUD_POORLY_ORGANIZED. */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	FString FailureCode;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	int32 Width = 0;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	int32 Height = 0;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	float AspectRatio = 0.0f;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	int32 ActiveUiPixelCount = 0;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	int32 OuterWingLeakPixelCount = 0;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	float OuterWingLeakRatio = 0.0f;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	float MeanWcagContrastOnSnow = 0.0f;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	float MeanWcagContrastOnDungeon = 0.0f;

	/** Count of opaque internal foreground/text edge pixels audited for local 5x5 panel-vs-text WCAG contrast. */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	int32 InternalEdgePixelCount = 0;

	/** 10th-percentile local WCAG contrast ratio of internal text/icons against their own panel backing (AA large >= 3.0, AA body >= 4.5). */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	float InternalTextWcagContrastP10 = 0.0f;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	float ShapeWcagContrastP10 = 0.0f;

	/** The worst low-contrast spots, at most 8, outlined in pink on the diagnostic strip. */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	TArray<FADOUmgHudContrastSpot> LowContrastSpots;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	float HoverPixelDiffRatio = 0.0f;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	float HoverCentroidShiftPx = 0.0f;

	/** Filled by RunUmgWidgetDataOptics only, since a picture has no widgets to name. */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	FADOUiOrganizationReport Organization;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	FString DiagnosticStripPngPath;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	FString SummaryLog;
};

USTRUCT(BlueprintType)
struct AGENTDATAOPTICSEDITOR_API FADOUiScrollChange
{
	GENERATED_BODY()

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	FString WidgetName;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	float Before = 0.0f;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	float After = 0.0f;

	/** How far it can scroll, in the same units. */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	float End = 0.0f;
};

USTRUCT(BlueprintType)
struct AGENTDATAOPTICSEDITOR_API FADOUiListChange
{
	GENERATED_BODY()

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	FString WidgetName;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	int32 RowsBefore = 0;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	int32 RowsAfter = 0;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	float AverageFindSecondsBefore = 0.0f;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	float AverageFindSecondsAfter = 0.0f;
};

/** What changed between two screens judged by RunUmgWidgetDataOptics. */
USTRUCT(BlueprintType)
struct AGENTDATAOPTICSEDITOR_API FADOUiCompareReport
{
	GENERATED_BODY()

	/** False when a report could not be read. */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	bool bValid = false;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	bool bChanged = false;

	/** Widgets that are only on the second screen. */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	TArray<FString> Appeared;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	TArray<FString> Disappeared;

	/** Widgets with a name of their own whose text differs. Without such a name, the old text is in Disappeared and the new one in Appeared. */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	TArray<FString> TextChanged;

	/** Leaves out what is inside a scrolled list, since scrolling moves all of it. */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	TArray<FString> Moved;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	TArray<FADOUiScrollChange> Scrolled;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	TArray<FADOUiListChange> Lists;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	TArray<FString> FixedFindings;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	TArray<FString> NewFindings;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	TArray<FString> RemainingFindings;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	int32 WordsBefore = 0;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	int32 WordsAfter = 0;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	FString SummaryLog;
};

USTRUCT(BlueprintType)
struct AGENTDATAOPTICSEDITOR_API FADOHudCoveredActor
{
	GENERATED_BODY()

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	FString ActorLabel;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	bool bOnScreen = false;

	/** Share (0..1) of its box on screen that is behind HUD panels. */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	float CoveredShare = 0.0f;

	/** The panel covering most of it first. */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	TArray<FString> Panels;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	FVector2D PositionPx = FVector2D::ZeroVector;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	FVector2D SizePx = FVector2D::ZeroVector;
};

USTRUCT(BlueprintType)
struct AGENTDATAOPTICSEDITOR_API FADOHudCoverReport
{
	GENERATED_BODY()

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	bool bPassed = false;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	FString FailureCode;

	/** Share (0..1) of the screen behind HUD panels. */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	float ScreenCoveredShare = 0.0f;

	/** Every panel on screen, the largest first. */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	TArray<FString> Panels;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	FVector2D ViewSizePx = FVector2D::ZeroVector;

	/** Most covered first. */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	TArray<FADOHudCoveredActor> Actors;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	FString SummaryLog;
};

/** One 3D text label at its worst over the samples. */
USTRUCT(BlueprintType)
struct AGENTDATAOPTICSEDITOR_API FADOSceneLabelResult
{
	GENERATED_BODY()

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	FString ActorLabel;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	FString ComponentName;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	FString Text;

	/** Samples in which most of it was on screen. The values below only cover those. */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	int32 OnScreenSamples = 0;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	float SmallestTextPxAt1080p = 0.0f;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	bool bContrastMeasured = false;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	float LowestContrast = 0.0f;

	/** Largest share (0..1) of its letters under the contrast limit at one sample. LowestContrast is what all but a fifth of them reach. */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	float MostDimShare = 0.0f;

	/** Share (0..1) hidden by objects at the worst moment. */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	float MostHiddenShare = 0.0f;

	/** Share (0..1) of the samples in which too much was hidden. */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	float HiddenSampleShare = 0.0f;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	FString HiddenBy;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	float MostOverlapShare = 0.0f;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	FString OverlapsWith;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	float MostHudCoveredShare = 0.0f;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	FString HudPanel;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	TArray<FString> FailureCodes;
};

USTRUCT(BlueprintType)
struct AGENTDATAOPTICSEDITOR_API FADOSceneLabelReport
{
	GENERATED_BODY()

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	bool bPassed = false;

	/** False without a graphics card: contrast and hidden parts are then unknown. */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	bool bPictureMeasured = false;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	FString FailureCode;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	TArray<FString> FailureCodes;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	int32 SampleCount = 0;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	FVector2D ViewSizePx = FVector2D::ZeroVector;

	/** Failing labels first. */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	TArray<FADOSceneLabelResult> Labels;

	/** The worst moment, with each fault outlined and a key below. */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	FString PngPath;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	FString SummaryLog;
};

USTRUCT(BlueprintType)
struct AGENTDATAOPTICSEDITOR_API FADONiagaraVfxOpticsReport
{
	GENERATED_BODY()

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	FString ComponentName;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	bool bPassed = false;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	bool bUsedHardwareRhi = false;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	bool bDetectedInvisibleOrDeadEmitter = false;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	bool bDetectedNanOrInfPixels = false;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	bool bDetectedOverbrightBlowout = false;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	bool bDetectedBoundsExplosion = false;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	FString FailureCode;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	int32 DifferentialActivePixelCount = 0;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	float ActiveScreenCoverageRatio = 0.0f;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	int32 NanOrInfPixelCount = 0;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	float PeakHdrLuminance = 0.0f;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	float OverbrightPixelRatio = 0.0f;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	float BoundsSpanCm = 0.0f;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	float TemporalDeltaRms = 0.0f;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	FString DiagnosticStripPngPath;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	FString SummaryLog;
};

USTRUCT(BlueprintType)
struct AGENTDATAOPTICSEDITOR_API FADOExternalLearnedOpticsReport
{
	GENERATED_BODY()

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Bridge")
	bool bExecuted = false;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Bridge")
	bool bPassed = false;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Bridge")
	FString Status;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Bridge")
	float FaceDetScoreFrontPbr = 0.0f;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Bridge")
	float ArcFaceIdentityCosine = 0.0f;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Bridge")
	float DinoPatchCosineMean = 0.0f;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Bridge")
	float LpipsAlex = 0.0f;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Bridge")
	float NormalMeanDeg = 0.0f;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Bridge")
	float NormalP90Deg = 0.0f;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Bridge")
	float NormalReliefRatio = 0.0f;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Bridge")
	TArray<FString> Flags;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Bridge")
	TArray<FString> Warnings;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Bridge")
	FString LearnedFaceStripPngPath;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Bridge")
	FString RawJsonPath;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Bridge")
	FString SummaryLog;
};

USTRUCT(BlueprintType)
struct AGENTDATAOPTICSEDITOR_API FADOBlindCriticPacketReport
{
	GENERATED_BODY()

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Bridge")
	bool bSuccess = false;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Bridge")
	FString PacketId;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Bridge")
	FString PacketDirectory;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Bridge")
	FString PromptFilePath;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Bridge")
	FString VerdictSchemaPath;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Bridge")
	FString SummaryLog;
};

USTRUCT(BlueprintType)
struct AGENTDATAOPTICSEDITOR_API FADOEscalationRouteReport
{
	GENERATED_BODY()

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Bridge")
	bool bExecuted = false;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Bridge")
	FString Route;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Bridge")
	bool bFinal = false;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Bridge")
	bool bNeedsBlindCritic = false;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Bridge")
	int32 ExitCode = -1;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Bridge")
	TArray<FString> Reasons;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Bridge")
	FString NextAction;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Bridge")
	FString SummaryLog;
};

/**
 * Read-only Stage-0 onboarding topology health report for any USkeletalMesh or UStaticMesh
 * (double walls, unwelded seams, slivers, Delaunay asymmetry, sharp creases, spikes, UV0, Nanite/LODs, initial body penetration).
 */
USTRUCT(BlueprintType)
struct AGENTDATAOPTICSEDITOR_API FADOMeshTopologyAuditReport
{
	GENERATED_BODY()

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Topology")
	bool bSuccess = false;

	/** True when OverallGrade == "Clean" (zero topology warnings or repair hazards). */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Topology")
	bool bPassed = false;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Topology")
	FString AssetPath;

	/** "Clean", "AuditWarnings", "NeedsRepair", or "Invalid". */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Topology")
	FString OverallGrade;

	/** Primary failure code (TOPO_INVALID_TARGET, TOPO_MISSING_MESH_DESCRIPTION, TOPO_COLLAPSED_UV0, TOPO_ISOLATED_SPIKES, TOPO_BOXY_CREASES, TOPO_OPEN_BODY_SPLIT_VOID, TOPO_INITIAL_PENETRATION, TOPO_SLIVER_TRIANGLES, TOPO_NANITE_ENABLED_ON_SKELMESH, TOPO_UNWELDED_SEAMS, TOPO_DOUBLE_WALLED, TOPO_UNSTRUCTURED_DELAUNAY, TOPO_COARSE_APEX_MESH, TOPO_AGGRESSIVE_LOD_SCREENSIZE, or NONE). */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Topology")
	FString FailureCode;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Topology")
	int32 TotalVertices = 0;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Topology")
	int32 TotalTriangles = 0;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Topology")
	int32 LodCount = 0;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Topology")
	bool bIsDoubleWalledMesh = false;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Topology")
	int32 DoubleWallInnerVertCount = 0;

	/** Estimated median wall thickness (cm) when a double-walled inner lining is detected. */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Topology")
	float EstimatedWallThicknessCm = 0.0f;

	/** Raw 1-manifold open boundary edges (TriCount == 1) on the full welded LOD0 mesh (0 on watertight double-walled garments). */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Topology")
	int32 RawOpenBoundaryEdgeCount = 0;

	/** Welded edges forming watertight double-wall 155..180 deg fold rims or beveled outer-to-inner shell transitions (collars, V-necks, cuffs, rolled hems). */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Topology")
	int32 WatertightFoldRimEdgeCount = 0;

	/** Connected edge-loop count across WatertightFoldRimEdgeCount (e.g. collar + 2 cuffs + bottom hem). */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Topology")
	int32 WatertightFoldRimLoopCount = 0;

	/** True when a double-walled mesh closes its openings along watertight folded rims rather than raw 1-manifold open edges. */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Topology")
	bool bHasWatertightFoldedRims = false;

	/** Fraction [0..1] of total mesh vertices belonging to the outer shell (1.0 single-walled; ~0.50 full double-walled). */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Topology")
	float OuterShellVertexRatio = 1.0f;

	/** Count of duplicate coincident split vertices (<= 0.45 mm) from unwelded sewing-panel seams. */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Topology")
	int32 UnweldedPanelSeamVertCount = 0;

	/** Count of near-zero-area or >25:1 aspect-ratio sliver outer triangles. */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Topology")
	int32 DegenerateOrSliverTriCount = 0;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Topology")
	float OuterMedianEdgeLengthCm = 0.0f;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Topology")
	float OuterP95EdgeLengthCm = 0.0f;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Topology")
	float OuterMaxEdgeLengthCm = 0.0f;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Topology")
	float BilateralAsymmetryRatio = 0.0f;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Topology")
	bool bIsUnstructuredDelaunay = false;

	/** Interior outer-shell edges whose adjacent triangle normals diverge by > 48 deg. */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Topology")
	int32 SharpOuterCreaseEdgeCount = 0;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Topology")
	float MaxOuterDihedralDeg = 0.0f;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Topology")
	bool bHasBoxyAuthoredCreases = false;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Topology")
	int32 IsolatedSpikeVertCount = 0;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Topology")
	float ApexZoneMaxEdgeCm = 0.0f;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Topology")
	bool bCoarseBustOrApexMesh = false;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Topology")
	int32 InitialPenetrationVertCount = 0;

	/** Worst pre-sim penetration depth (mm) into OptionalReferenceBodyMesh. */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Topology")
	float WorstInitialPenetrationMm = 0.0f;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Topology")
	bool bCrossesOpenBodySplitBoundary = false;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Topology")
	int32 OpenSplitExposedVertCount = 0;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Topology")
	bool bHasCompanionHeadMesh = false;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Topology")
	bool bHasConstantOrCollapsedUV0 = false;

	/** True when non-two-sided triangles have inverted winding (inside-out volumetric flux or opposing authored normals, invisible under D3D12 back-face culling). */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Topology")
	bool bHasInvertedSingleSidedWinding = false;

	/** Count of single-sided triangles with inverted winding. */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Topology")
	int32 InvertedWindingTriCount = 0;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Topology")
	bool bNaniteEnabled = false;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Topology")
	bool bHasAggressiveHigherLodScreenSize = false;

	/** True when RefSkeleton bones are missing from USkeleton or USkeleton is mounted under a read-only Engine/Plugin path like /MetaHumanCharacter/ (TOPO_READONLY_SKELETON_BONE_DESYNC). */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Topology")
	bool bHasReadOnlySkeletonBoneDesync = false;

	/** Count of RefSkeleton bones missing from the assigned USkeleton asset. */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Topology")
	int32 MissingSkeletonBoneCount = 0;

	/** Count of LOD0 triangles satisfying ((B - A) ^ (C - A)).SizeSquared() <= SMALL_NUMBER that hard-abort UE 5.9 ClothingAssetFactory.cpp:493 (TOPO_CLOTH_FACTORY_REJECT_DEGENERATE_TRIS). */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Topology")
	int32 ClothFactoryRejectTriCount = 0;

	/** True when LODInfo[0].ReductionSettings reduces base LOD0 below 99% triangles/vertices (TOPO_ACCIDENTAL_LOD0_REDUCTION). */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Topology")
	bool bHasAccidentalLod0Reduction = false;

	/** LODInfo[0].ReductionSettings.PercentOfTriangles [0..1]. */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Topology")
	float Lod0PercentTriangles = 1.0f;

	/** Maximum count of < 1.5 mm micro-triangles packed into a single 2 cm^3 spatial cell (> 500 trips TOPO_EXTREME_MICRO_TRIANGLE_CLUSTER). */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Topology")
	int32 MaxMicroTrisPer2Cm3Cell = 0;

	/** Count of > 8:1 aspect-ratio needle triangles concentrated along open/subdivision transition borders. */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Topology")
	int32 SeamTransitionSliverTriCount = 0;

	/** True when a UChaosClothAsset or multi-LOD USkinnedAsset has duplicate material slot names or > 15% higher-LOD bounds divergence vs LOD0 (TOPO_CHAOS_CLOTH_LOD_PARITY_DESYNC). */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Topology")
	bool bHasChaosClothLodSlotOrBoundsDesync = false;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Topology")
	TArray<FString> Findings;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Topology")
	FString SummaryJson;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Topology")
	FString SummaryLog;
};

/** Raw asset metadata & slot health summary (works directly on .uasset objects with no actor spawn). */
USTRUCT(BlueprintType)
struct AGENTDATAOPTICSEDITOR_API FADOAssetTopologyInspection
{
	GENERATED_BODY()

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Asset")
	bool bValid = false;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Asset")
	FString AssetPath;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Asset")
	FString AssetClass;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Asset")
	FString EngineVersion;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Asset")
	int32 VertexCount = 0;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Asset")
	int32 TriangleCount = 0;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Asset")
	int32 LodCount = 0;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Asset")
	int32 StrandCount = 0;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Asset")
	FBox LocalBoundsCm = FBox(ForceInit);

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Asset")
	TArray<FName> BoneNames;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Asset")
	TArray<FName> MaterialSlotNames;

	/** Material slot names bound to null, DefaultMaterial, or WorldGridMaterial. */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Asset")
	TArray<FString> FallbackMaterialSlotNames;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Asset")
	bool bHasPostProcessAnimBP = false;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Asset")
	int32 BoundClothingAssetCount = 0;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Asset")
	bool bNaniteEnabled = false;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Asset")
	FString SummaryJson;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Asset")
	FString SummaryLog;
};

/** 4 canonical orthographic views (Front, Right, Back, ThreeQuarter) rendered directly from an asset, component, or actor. */
USTRUCT(BlueprintType)
struct AGENTDATAOPTICSEDITOR_API FADODiagnosticViewsReport
{
	GENERATED_BODY()

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Visual")
	bool bSuccess = false;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Visual")
	bool bUsedHardwareRhi = false;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Visual")
	FString FrontPngPath;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Visual")
	FString RightPngPath;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Visual")
	FString BackPngPath;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Visual")
	FString ThreeQuarterPngPath;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Visual")
	FString CameraMetadataJson;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Visual")
	FString SummaryLog;
};

/** GPU-rendered mesh vs. ground-truth UGeometryCache RMSE & normal error report (ML Deformer / Morph / Alembic QA). */
USTRUCT(BlueprintType)
struct AGENTDATAOPTICSEDITOR_API FADOGeometryCacheRmseReport
{
	GENERATED_BODY()

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|GeometryCache")
	FString ComponentName;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|GeometryCache")
	FString GeometryCacheName;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|GeometryCache")
	bool bUsedHardwareRhi = false;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|GeometryCache")
	bool bPassed = false;

	/** True when vertices were paired via USkeletalMesh LOD0 MeshToImportVertexMap <-> UGeometryCache ImportedVertexNumbers; false when spatial nearest-point fallback was used. */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|GeometryCache")
	bool bUsedExactVertexIndexMatch = false;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|GeometryCache")
	bool bVertexCountMismatch = false;

	/** Failure codes: GEOCACHE_PLUGIN_NOT_ENABLED, GEOCACHE_INVALID_OR_EMPTY, GEOCACHE_NON_FINITE_VERTICES, GEOCACHE_RMSE_EXCEEDED, GEOCACHE_MAX_ERROR_EXCEEDED, or NONE. */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|GeometryCache")
	FString FailureCode;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|GeometryCache")
	int32 TrackIndex = 0;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|GeometryCache")
	int32 SampleIndex = 0;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|GeometryCache")
	int32 TargetVertexCount = 0;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|GeometryCache")
	int32 CacheVertexCount = 0;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|GeometryCache")
	int32 ComparedVertexCount = 0;

	/** Root-mean-square 3D surface error (mm) between live target mesh and ground-truth UGeometryCache. */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|GeometryCache")
	float RmseMm = 0.0f;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|GeometryCache")
	float MeanErrorMm = 0.0f;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|GeometryCache")
	float P95ErrorMm = 0.0f;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|GeometryCache")
	float MaxErrorMm = 0.0f;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|GeometryCache")
	FVector WorstErrorWorldLocation = FVector::ZeroVector;

	/** Mean surface normal angular error (deg) when TangentsZ normals exist in the cache. */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|GeometryCache")
	float MeanNormalErrorDeg = 0.0f;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|GeometryCache")
	float MaxNormalErrorDeg = 0.0f;

	/** Top highest-deviation vertices compared against the ground-truth GeometryCache. */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|GeometryCache")
	TArray<FADOOpticsVertexOffender> TopOffenders;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|GeometryCache")
	FString DiagnosticStripPngPath;

	/** Machine-readable JSON summary including scalar metrics and topOffenders[]. */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|GeometryCache")
	FString SummaryJson;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|GeometryCache")
	FString SummaryLog;
};

/** Pre-vs-Post surface deformation diff report (denting, muscle bulge, morph sculpts, or dynamic mesh edits). */
USTRUCT(BlueprintType)
struct AGENTDATAOPTICSEDITOR_API FADOSurfaceDeformationDiffReport
{
	GENERATED_BODY()

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Deformation")
	FString BaselineName;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Deformation")
	FString DeformedName;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Deformation")
	bool bUsedHardwareRhi = false;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Deformation")
	bool bPassed = false;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Deformation")
	bool bFallbackMaterialDetected = false;

	/** Failure codes: DEFORM_INVALID_INPUT, WORLD_GRID_FALLBACK_MATERIAL, DEFORM_PINNED_BORDER_DRIFT, DEFORM_FOLDED_TRIANGLES, DEFORM_NO_DISPLACEMENT_DETECTED, or NONE. */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Deformation")
	FString FailureCode;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Deformation")
	int32 BaselineVertexCount = 0;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Deformation")
	int32 DeformedVertexCount = 0;

	/** Count of vertices displaced by > 0.1 mm outside any pinned border region. */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Deformation")
	int32 DisplacedVertexCount = 0;

	/** Peak 3D vertex displacement (mm) inside the active deformation region. */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Deformation")
	float PeakDisplacementMm = 0.0f;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Deformation")
	float P95DisplacementMm = 0.0f;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Deformation")
	float MeanDisplacementMm = 0.0f;

	/** Area-weighted displaced surface volume integral (cm^3). */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Deformation")
	float DisplacedVolumeCm3 = 0.0f;

	/** Peak surface normal tilt change (deg) on displaced vertices (confirms rim/bulge normal recomputation). */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Deformation")
	float RimNormalTiltGainDeg = 0.0f;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Deformation")
	int32 PinnedBorderVertexCount = 0;

	/** Maximum unwanted drift (mm) on vertices outside PinnedBorderOutsideRadiusCm. */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Deformation")
	float PinnedBorderMaxDriftMm = 0.0f;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Deformation")
	int32 FoldedOrDegenerateTriangleCount = 0;

	/** Peak deformed-vs-baseline 3D triangle area stretch ratio (AreaDeformed / AreaBaseline). */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Deformation")
	float MaxRelativeUvAreaStretchRatio = 1.0f;

	/** 95th-percentile deformed-vs-baseline 3D triangle area stretch ratio. */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Deformation")
	float P95RelativeUvAreaStretchRatio = 1.0f;

	/** Peak deformed-vs-baseline 2D triangle singular-value anisotropy (sigma_max / sigma_min). */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Deformation")
	float MaxRelativeUvAnisotropyRatio = 1.0f;

	/** Baseline Hardware-RHI foreground G-Buffer Roughness mean [0..1] (-1 when unavailable). */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Deformation")
	float BaseRoughnessMean = -1.0f;

	/** Deformed Hardware-RHI foreground G-Buffer Roughness mean [0..1] (-1 when unavailable). */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Deformation")
	float DeformedRoughnessMean = -1.0f;

	/** DeformedRoughnessMean - BaseRoughnessMean (negative when strain smooths/stretches micro-roughness). */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Deformation")
	float RoughnessStrainDelta = 0.0f;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Deformation")
	FVector WorstDisplacementWorldLocation = FVector::ZeroVector;

	/** Top pinned-border drift, folded-triangle, or peak-displacement vertex offenders. */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Deformation")
	TArray<FADOOpticsVertexOffender> TopOffenders;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Deformation")
	FString DiagnosticStripPngPath;

	/** Machine-readable JSON summary including scalar metrics and topOffenders[]. */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Deformation")
	FString SummaryJson;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Deformation")
	FString SummaryLog;
};

// =============================================================================
// Skeletal LOD Pose Parity & MetaHuman Breast LOD AutoFix (PR #15585)
// =============================================================================

USTRUCT(BlueprintType)
struct AGENTDATAOPTICSEDITOR_API FADOLodBoneDriftSample
{
	GENERATED_BODY()

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|LodParity")
	int32 LodIndex = 0;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|LodParity")
	FString BoneName;

	/** True when this bone exists in RequiredBones and is evaluated (not collapsed to origin / stripped) at this LOD. */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|LodParity")
	bool bBonePresentInLod = false;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|LodParity")
	bool bListedInBonesToRemove = false;

	/** Count of vertices in this LOD with > 0.1% skin weight on this bone. */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|LodParity")
	int32 WeightedVertexCountInLod = 0;

	/** 3D position drift (mm) relative to ReferenceBone compared to LOD 0. */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|LodParity")
	float DeltaVsLod0Mm = 0.0f;

	/** Signed vertical Z shift (mm) relative to ReferenceBone compared to LOD 0 (+ = shifted upward). */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|LodParity")
	float VerticalDeltaVsLod0Mm = 0.0f;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|LodParity")
	FVector RelativePosToRefBoneCm = FVector::ZeroVector;
};

USTRUCT(BlueprintType)
struct AGENTDATAOPTICSEDITOR_API FADOSkeletalLodPoseParityReport
{
	GENERATED_BODY()

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|LodParity")
	FString MeshName;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|LodParity")
	FString ReferenceBoneName;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|LodParity")
	int32 NumLods = 0;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|LodParity")
	bool bPassed = false;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|LodParity")
	bool bUsedHardwareRhi = false;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|LodParity")
	int32 WorstLodIndex = 0;

	/** Maximum 3D corrective-bone drift (mm) across LOD 1..N-1 vs LOD 0. */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|LodParity")
	float MaxBoneDriftMm = 0.0f;

	/** Peak signed vertical Z shift (mm) across LOD 1..N-1 vs LOD 0 (+ = upward snap). */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|LodParity")
	float MaxVerticalDriftMm = 0.0f;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|LodParity")
	FString WorstBoneName;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|LodParity")
	TArray<FString> StrippedBoneNames;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|LodParity")
	TArray<FString> WeightDroppedLodsSummary;

	/** True when LOD 0 has an active GPU UMeshDeformer that drops off at a coarser LOD (MeshDeformerDropOffLod). */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|LodParity")
	bool bDetectedMeshDeformerLodDropOff = false;

	/** First LOD index (> 0) where an active LOD-0 GPU UMeshDeformer stops running (-1 if none). */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|LodParity")
	int32 MeshDeformerDropOffLod = -1;

	/** Failure codes: LOD_PARITY_INVALID_COMPONENT, LOD_PARITY_NO_AUDITED_BONES, METAHUMAN_BREAST_LOD_POSE_DRIFT, METAHUMAN_BREAST_LOD_WEIGHTS_DROPPED, SKELETAL_LOD_BONE_STRIPPED, SKELETAL_LOD_CORRECTIVE_DRIFT. */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|LodParity")
	TArray<FString> FailureCodes;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|LodParity")
	TArray<FADOLodBoneDriftSample> Samples;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|LodParity")
	FString DiagnosticStripPngPath;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|LodParity")
	FString SummaryLog;
};

USTRUCT(BlueprintType)
struct AGENTDATAOPTICSEDITOR_API FADOMetaHumanBreastLodFixReport
{
	GENERATED_BODY()

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|LodParity")
	bool bSuccess = false;

	/** True when a shared /MetaHumanCharacter/ LODSettings template was safely cloned into the mesh's own package before editing. */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|LodParity")
	bool bClonedLocalLodSettings = false;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|LodParity")
	int32 RestoredBonesInLodInfoCount = 0;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|LodParity")
	int32 TransferredSkinWeightLodCount = 0;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|LodParity")
	int32 TransferredSkinWeightVertexCount = 0;

	/** True when an owner ULODSyncComponent Body mapping was clamped to <= LOD 1 to bypass stock UE 5.9 RigLogic LOD 2+ drop. */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|LodParity")
	bool bPatchedLodSyncMapping = false;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|LodParity")
	bool bClampedHigherLodScreenSizes = false;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|LodParity")
	int32 RecommendedMaxStockRigLogicLod = 1;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|LodParity")
	FString SummaryLog;
};

// =============================================================================
// MetaHuman Baked Skin Texture Seam Audit & AutoFix (PR #15584)
// =============================================================================

USTRUCT(BlueprintType)
struct AGENTDATAOPTICSEDITOR_API FADOMetaHumanBakedTextureSeamMetric
{
	GENERATED_BODY()

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Seam")
	FString ComponentName;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Seam")
	FString MaterialName;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Seam")
	FString ParameterName;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Seam")
	FString TexturePath;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Seam")
	int32 Width = 0;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Seam")
	int32 Height = 0;

	/** Percentage (0..100%) of Mip 0 texels that are pure/near-black (#000000) UV-gutter pixels. */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Seam")
	float BlackGutterPercent = 0.0f;

	/** Count of #000000 gutter texels immediately bordering valid skin texels (bleed source on VT mips). */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Seam")
	int32 BorderBlackAdjacentPixels = 0;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Seam")
	bool bVirtualTextured = false;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Seam")
	bool bNeedsDilation = false;
};

USTRUCT(BlueprintType)
struct AGENTDATAOPTICSEDITOR_API FADOMetaHumanBakedTextureSeamReport
{
	GENERATED_BODY()

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Seam")
	bool bPassed = false;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Seam")
	bool bFoundHeadBentNormalSwitch = false;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Seam")
	bool bFoundBodyBentNormalSwitch = false;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Seam")
	bool bHeadUseBentNormal = false;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Seam")
	bool bBodyUseBentNormal = false;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Seam")
	bool bFoundHeadMaterialAOSwitch = false;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Seam")
	bool bFoundBodyMaterialAOSwitch = false;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Seam")
	bool bHeadUseMaterialAO = false;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Seam")
	bool bBodyUseMaterialAO = false;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Seam")
	float HeadMicroSkinTiling = 0.0f;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Seam")
	float BodyMicroSkinTiling = 0.0f;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Seam")
	bool bIndirectLightingSwitchMismatch = false;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Seam")
	bool bMicroTilingMismatch = false;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Seam")
	int32 UnpaddedTextureCount = 0;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Seam")
	float MaxBlackGutterPercent = 0.0f;

	/** Failure codes: BAKED_SEAM_INVALID_COMPONENTS, METAHUMAN_BAKED_UV_GUTTER_BLACK_BLEED, METAHUMAN_BAKED_SKIN_TEXTURES_UNINSPECTABLE, METAHUMAN_HEAD_BODY_INDIRECT_AO_MISMATCH, METAHUMAN_HEAD_BODY_MICRO_TILING_MISMATCH. */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Seam")
	TArray<FString> FailureCodes;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Seam")
	TArray<FADOMetaHumanBakedTextureSeamMetric> TextureMetrics;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Seam")
	FString SummaryLog;
};

USTRUCT(BlueprintType)
struct AGENTDATAOPTICSEDITOR_API FADOMetaHumanBakedTextureSeamFixReport
{
	GENERATED_BODY()

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Seam")
	bool bSuccess = false;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Seam")
	int32 DilatedTextureCount = 0;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Seam")
	int32 TotalDilatedPixels = 0;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Seam")
	bool bHarmonizedIndirectSwitches = false;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Seam")
	bool bHarmonizedMicroSkinTiling = false;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Seam")
	bool bRanGeometrySeamWeld = false;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Seam")
	FString SummaryLog;
};

// =============================================================================
// Nanite Assembly Negative-Scale & Hidden-Shadow Optics (PR #15582 & #15583)
// =============================================================================

USTRUCT(BlueprintType)
struct AGENTDATAOPTICSEDITOR_API FADONaniteDefectEntry
{
	GENERATED_BODY()

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Nanite")
	FString ActorOrAssetName;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Nanite")
	FString ComponentName;

	/** NANITE_ASSEMBLY_NEGATIVE_SCALE_INVERTED_WINDING or NANITE_OWNERSHIP_HIDDEN_SHADOW_DROPPED. */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Nanite")
	FString IssueCode;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Nanite")
	FString Detail;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Nanite")
	FString StockUE59Workaround;
};

USTRUCT(BlueprintType)
struct AGENTDATAOPTICSEDITOR_API FADONaniteOpticsAuditReport
{
	GENERATED_BODY()

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Nanite")
	bool bPassed = false;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Nanite")
	bool bVirtualShadowMapsEnabled = false;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Nanite")
	int32 InspectedStaticMeshCount = 0;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Nanite")
	int32 InspectedPrimitiveCount = 0;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Nanite")
	int32 NegativeScaleAssemblyPartCount = 0;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Nanite")
	int32 DroppedHiddenShadowPrimitiveCount = 0;

	/** Failure codes: NANITE_ASSEMBLY_NEGATIVE_SCALE_INVERTED_WINDING, NANITE_OWNERSHIP_HIDDEN_SHADOW_DROPPED, NANITE_OPTICS_INVALID_TARGET. */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Nanite")
	TArray<FString> FailureCodes;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Nanite")
	TArray<FADONaniteDefectEntry> Defects;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Nanite")
	FString SummaryLog;
};

// =============================================================================
// Medium-Quality MetaHuman Groom Card Binding & RBF Health (UE 5.9 Known Issue #1)
// =============================================================================

USTRUCT(BlueprintType)
struct AGENTDATAOPTICSEDITOR_API FADOGroomGroupBindingHealth
{
	GENERATED_BODY()

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Groom")
	int32 GroupIndex = 0;

	/** Guide authoring mode ("Imported", "Generated", or "Rigged"). */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Groom")
	FString GuideTypeName;

	/** Initial curve decimation factor [0..1]; <= 0.01 on Generated guides collapses sim guides to 1 curve. */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Groom")
	float CurveDecimation = 1.0f;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Groom")
	float VertexDecimation = 1.0f;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Groom")
	int32 SourceStrandCurveCount = 0;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Groom")
	int32 SimGuideCurveCount = 0;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Groom")
	int32 SimGuideVertexCount = 0;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Groom")
	bool bHasVisibleCardsLod = false;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Groom")
	bool bGlobalInterpolationEnabled = false;

	/** Minimum RBF sample count across bound mesh LODs (< 4 is always coplanar / singular). */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Groom")
	int32 MinRbfSampleCount = 0;

	/** Minimum 3D geometric thickness (cm) along the minor principal axis of RBF sample positions via 3x3 Jacobi eigensolver (< 0.5 cm = coplanar degenerate RBF). */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Groom")
	float MinRbfThicknessCm = 0.0f;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Groom")
	int32 CardGuideCount = 0;

	/** Distinct simulation guide indices referenced by Card guides (1 when >= 16 card guides = single-guide bottleneck). */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Groom")
	int32 DistinctCardSimCurveCount = 0;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Groom")
	bool bCollapsedByDecimation = false;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Groom")
	bool bDegenerateRbf = false;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Groom")
	bool bSingleGuideBottleneck = false;
};

USTRUCT(BlueprintType)
struct AGENTDATAOPTICSEDITOR_API FADOGroomBindingAuditReport
{
	GENERATED_BODY()

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Groom")
	FString GroomName;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Groom")
	FString BindingName;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Groom")
	int32 GroupCount = 0;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Groom")
	bool bPassed = false;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Groom")
	bool bUsedHardwareRhi = false;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Groom")
	int32 AffectedGroupCount = 0;

	/** Failure codes: GROOM_PLUGIN_NOT_ENABLED, GROOM_BINDING_INVALID_COMPONENT, GROOM_GENERATED_GUIDES_COLLAPSED_BY_DECIMATION, GROOM_RBF_INSUFFICIENT_OR_COPLANAR_SAMPLES, GROOM_CARDS_SINGLE_GUIDE_BOTTLENECK. */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Groom")
	TArray<FString> FailureCodes;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Groom")
	TArray<FADOGroomGroupBindingHealth> Groups;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Groom")
	FString DiagnosticStripPngPath;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Groom")
	FString SummaryLog;
};

USTRUCT(BlueprintType)
struct AGENTDATAOPTICSEDITOR_API FADOGroomBindingAutoFixReport
{
	GENERATED_BODY()

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Groom")
	bool bSuccess = false;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Groom")
	int32 FixedGroupCount = 0;

	/** True when HairDescription was unavailable and GlobalInterpolation was disabled on affected Card/Mesh LODs as a safe per-triangle fallback. */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Groom")
	bool bDisabledGlobalInterpFallback = false;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Groom")
	bool bRebuiltBinding = false;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Groom")
	bool bSavedAssets = false;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Groom")
	int32 BeforeMinSimGuides = 0;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Groom")
	int32 AfterMinSimGuides = 0;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Groom")
	int32 BeforeMinRbfSamples = 0;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Groom")
	int32 AfterMinRbfSamples = 0;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Groom")
	FString SummaryLog;
};

// =============================================================================
// Pose Integrity: MetaHuman Whole-Rig Head Drift, UAF Editor Pose & Bone Stretch
// (UE 5.9 Known Issues #2, #3, #4)
// =============================================================================

USTRUCT(BlueprintType)
struct AGENTDATAOPTICSEDITOR_API FADOMetaHumanFaceBodyPoseDriftReport
{
	GENERATED_BODY()

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|PoseIntegrity")
	FString BodyName;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|PoseIntegrity")
	FString FaceName;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|PoseIntegrity")
	bool bPassed = false;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|PoseIntegrity")
	bool bUsedHardwareRhi = false;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|PoseIntegrity")
	bool bFaceAttachedToBody = false;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|PoseIntegrity")
	bool bFaceRunsCopyPoseFromParent = false;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|PoseIntegrity")
	bool bFaceRunsRigLogic = false;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|PoseIntegrity")
	int32 SharedStructuralBoneCount = 0;

	/** Component-space RefSkeleton head position delta (mm) between BodyMesh and FaceMesh. */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|PoseIntegrity")
	float RefSkeletonHeadDeltaMm = 0.0f;

	/** Component-space RefSkeleton head rotation delta (deg) between BodyMesh and FaceMesh. */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|PoseIntegrity")
	float RefSkeletonHeadRotDeltaDeg = 0.0f;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|PoseIntegrity")
	float MaxSharedRefBoneDeltaMm = 0.0f;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|PoseIntegrity")
	FString WorstSharedRefBoneName;

	/** Peak neutral local-rotation offset (deg) across neck_01/neck_02/head/clavicle_l/clavicle_r vs Face DNA RefPose. */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|PoseIntegrity")
	float MaxRbfDriverNeutralRotDeltaDeg = 0.0f;

	/** Live Face head shift (mm) relative to Face DNA RefSkeleton neutral head pose. */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|PoseIntegrity")
	float LiveHeadShiftFromDnaRefMm = 0.0f;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|PoseIntegrity")
	float LiveHeadRotShiftFromDnaRefDeg = 0.0f;

	/** World-space distance (mm) between live Body head and live Face head. */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|PoseIntegrity")
	float LiveHeadMatchToBodyMm = 0.0f;

	/** Live neck-segment stretch/shear (mm) relative to Face DNA RefSkeleton. */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|PoseIntegrity")
	float LiveNeckShearMm = 0.0f;

	/** Failure codes: HEAD_POSE_INVALID_COMPONENTS, METAHUMAN_WHOLE_RIG_HEAD_DRIVEN_BY_UNMATCHED_BODY, METAHUMAN_HEAD_BODY_REFSKELETON_MISMATCH, METAHUMAN_FACE_NECK_STRETCH_FROM_BODY_COPY, METAHUMAN_FACE_SPURIOUS_RBF_DRIVER_OFFSET. */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|PoseIntegrity")
	TArray<FString> FailureCodes;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|PoseIntegrity")
	FString DiagnosticStripPngPath;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|PoseIntegrity")
	FString SummaryLog;
};

USTRUCT(BlueprintType)
struct AGENTDATAOPTICSEDITOR_API FADOMetaHumanWholeRigHeadPoseFixReport
{
	GENERATED_BODY()

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|PoseIntegrity")
	bool bSuccess = false;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|PoseIntegrity")
	bool bDetachedFaceFromBody = false;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|PoseIntegrity")
	bool bClearedCopyPoseMainAnimBp = false;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|PoseIntegrity")
	bool bReinitializedFaceAnim = false;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|PoseIntegrity")
	float BeforeHeadShiftMm = 0.0f;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|PoseIntegrity")
	float AfterHeadShiftMm = 0.0f;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|PoseIntegrity")
	float BeforeNeckShearMm = 0.0f;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|PoseIntegrity")
	float AfterNeckShearMm = 0.0f;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|PoseIntegrity")
	FString SummaryLog;
};

USTRUCT(BlueprintType)
struct AGENTDATAOPTICSEDITOR_API FADOUafMetaHumanEditorPoseReport
{
	GENERATED_BODY()

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|PoseIntegrity")
	FString ActorName;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|PoseIntegrity")
	FString BodyComponentName;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|PoseIntegrity")
	FString FaceComponentName;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|PoseIntegrity")
	FString UafComponentName;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|PoseIntegrity")
	bool bPassed = false;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|PoseIntegrity")
	bool bUsedHardwareRhi = false;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|PoseIntegrity")
	bool bHasUafComponent = false;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|PoseIntegrity")
	bool bFaceEnableAnimation = false;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|PoseIntegrity")
	bool bFaceHasLegacyPostProcessAnimBp = false;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|PoseIntegrity")
	bool bFaceHasUafPostProcessUserData = false;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|PoseIntegrity")
	bool bFaceHasValidBoneTransform = false;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|PoseIntegrity")
	bool bBodyHasValidBoneTransform = false;

	/** Maximum neutral facial bone displacement (mm) relative to Face DNA RefSkeleton. */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|PoseIntegrity")
	float FaceNeutralMaxDriftMm = 0.0f;

	/** Peak world-space desync (mm) between Body and Face on shared neck_01/neck_02/head joints. */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|PoseIntegrity")
	float HeadNeckDesyncMm = 0.0f;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|PoseIntegrity")
	bool bHasUnboundEditorMeshVars = false;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|PoseIntegrity")
	bool bHasStaleOverrideVariablesPath = false;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|PoseIntegrity")
	bool bHasMissingControlRigRefPoseSync = false;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|PoseIntegrity")
	TArray<FString> DiagnosticNotes;

	/** Failure codes: UAF_METAHUMAN_INVALID_ACTOR, UAF_FACE_INVALID_BONE_TRANSFORM_FLAG, UAF_BODY_INVALID_BONE_TRANSFORM_FLAG, UAF_METAHUMAN_FACE_EDITOR_POSE_DEFORMED, UAF_METAHUMAN_BODY_FACE_NECK_DESYNC, UAF_METAHUMAN_UNBOUND_EDITOR_MESH_VARS, UAF_METAHUMAN_STALE_OVERRIDE_VARIABLES_PATH, UAF_CONTROLRIG_MISSING_REFPOSE_SYNC. */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|PoseIntegrity")
	TArray<FString> FailureCodes;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|PoseIntegrity")
	FString SummaryLog;
};

USTRUCT(BlueprintType)
struct AGENTDATAOPTICSEDITOR_API FADOUafMetaHumanEditorPoseFixReport
{
	GENERATED_BODY()

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|PoseIntegrity")
	bool bSuccess = false;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|PoseIntegrity")
	bool bFinalizedFaceBoneTransforms = false;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|PoseIntegrity")
	bool bFinalizedBodyBoneTransforms = false;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|PoseIntegrity")
	bool bAlignedFaceStructuralBones = false;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|PoseIntegrity")
	bool bBoundUafVariables = false;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|PoseIntegrity")
	float BeforeFaceNeutralMaxDriftMm = 0.0f;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|PoseIntegrity")
	float AfterFaceNeutralMaxDriftMm = 0.0f;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|PoseIntegrity")
	float BeforeHeadNeckDesyncMm = 0.0f;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|PoseIntegrity")
	float AfterHeadNeckDesyncMm = 0.0f;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|PoseIntegrity")
	FString SummaryLog;
};

USTRUCT(BlueprintType)
struct AGENTDATAOPTICSEDITOR_API FADOSkeletalBoneStretchReport
{
	GENERATED_BODY()

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|PoseIntegrity")
	FString ComponentName;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|PoseIntegrity")
	FString MeshName;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|PoseIntegrity")
	bool bPassed = false;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|PoseIntegrity")
	int32 EvaluatedBoneCount = 0;

	/** Peak evaluated-to-rest segment length ratio (1.00 = exact bind length; > MaxAllowedStretchRatio fails). */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|PoseIntegrity")
	float MaxBoneStretchRatio = 1.0f;

	/** Minimum evaluated-to-rest segment length ratio (1.00 = exact bind length; < MinAllowedCompressionRatio fails). */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|PoseIntegrity")
	float MinBoneCompressionRatio = 1.0f;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|PoseIntegrity")
	FString WorstBoneName;

	/** Bind-pose segment length (cm) of WorstBoneName to its parent. */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|PoseIntegrity")
	float WorstRestLengthCm = 0.0f;

	/** Live evaluated segment length (cm) of WorstBoneName to its parent. */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|PoseIntegrity")
	float WorstEvaluatedLengthCm = 0.0f;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|PoseIntegrity")
	TArray<FString> StretchedBoneSummaries;

	/** Failure codes: SKELETAL_BONE_STRETCH_INVALID_COMPONENT, SKELETAL_POSE_BONE_STRETCH_DETECTED, SKELETAL_POSE_BONE_COMPRESSION_DETECTED, or empty on pass. */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|PoseIntegrity")
	FString FailureCode;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|PoseIntegrity")
	FString SummaryLog;
};

USTRUCT(BlueprintType)
struct AGENTDATAOPTICSEDITOR_API FADOPerfGpuPassEntry
{
	GENERATED_BODY()

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Performance")
	FString EventName;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Performance")
	FString FullPath;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Performance")
	FString Queue;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Performance")
	int32 Depth = 0;

	/** Inclusive GPU pass duration (ms) including child scopes. */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Performance")
	float InclusiveMs = 0.0f;

	/** Exclusive (self) GPU pass duration (ms) excluding direct child scopes. */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Performance")
	float ExclusiveSelfMs = 0.0f;

	/** Peak exclusive self-time (ms) of any single dispatch instance of this pass path (catches per-character dispatch skew). */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Performance")
	float MaxSingleDispatchMs = 0.0f;

	/** Raw ProfileGPU event label of the single most expensive dispatch instance of this pass path. */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Performance")
	FString WorstInstanceEventLabel;

	/** Number of times this pass path executed in a single frame (detects redundant multi-view dispatches). */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Performance")
	int32 DispatchCount = 1;

	/** Exclusive self-time share of total profiled GPU frame time (0..100%). */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Performance")
	float ShareOfGpuPct = 0.0f;
};

USTRUCT(BlueprintType)
struct AGENTDATAOPTICSEDITOR_API FADOPerfSubsystemAblationEntry
{
	GENERATED_BODY()

	/** Ablation bucket name: OutOfFrustumActors, MeshDeformers, ChaosCloth, Grooms, NiagaraVfx, or DynamicLights. */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Performance")
	FString BucketName;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Performance")
	int32 AffectedComponentCount = 0;

	/** Baseline median frame time (ms) before disabling this bucket. */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Performance")
	float BaselineMedianFrameMs = 0.0f;

	/** Median frame time (ms) while this bucket was temporarily disabled. */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Performance")
	float AblatedMedianFrameMs = 0.0f;

	/** Saved frame time (ms): Baseline - Ablated (positive = bucket cost removed when disabled). */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Performance")
	float DeltaFrameMs = 0.0f;

	/** Saved GPU time (ms): BaselineGpu - AblatedGpu. */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Performance")
	float DeltaGpuMs = 0.0f;

	/** Saved GameThread time (ms): BaselineGameThread - AblatedGameThread (surfaces ChaosCloth CPU sim cost). */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Performance")
	float DeltaGameThreadMs = 0.0f;

	/** Share of total baseline frame time saved when disabling this bucket (0..100%). */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Performance")
	float CostSharePct = 0.0f;
};

USTRUCT(BlueprintType)
struct AGENTDATAOPTICSEDITOR_API FADOPerfPassDeltaEntry
{
	GENERATED_BODY()

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Performance")
	FString EventName;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Performance")
	FString FullPath;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Performance")
	FString Queue;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Performance")
	float BaselineSelfMs = 0.0f;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Performance")
	float CurrentSelfMs = 0.0f;

	/** Change in exclusive self-time (ms): Current - Baseline (negative = faster, positive = slower). */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Performance")
	float DeltaSelfMs = 0.0f;

	/** Change in inclusive time (ms): Current - Baseline. */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Performance")
	float DeltaInclusiveMs = 0.0f;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Performance")
	int32 BaselineDispatchCount = 0;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Performance")
	int32 CurrentDispatchCount = 0;
};

USTRUCT(BlueprintType)
struct AGENTDATAOPTICSEDITOR_API FADOPerfOpticsReport
{
	GENERATED_BODY()

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Performance")
	bool bPassed = false;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Performance")
	bool bUsedHardwareRhi = false;

	/** Execution mode used: PIE, EditorViewport, HeadlessOffscreen, or NullRHI. */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Performance")
	FString ExecutionMode;

	/** Primary failure code (or NONE): PERF_INVALID_WORLD, PERF_GPU_FRAME_BUDGET_EXCEEDED, PERF_GAME_THREAD_BOUND, PERF_RENDER_THREAD_BOUND, PERF_FRAME_HITCH_SPIKE, PERF_SINGLE_PASS_DOMINANCE, PERF_OFFSCREEN_ACTOR_COST_LEAK, PERF_HIDDEN_COMPONENT_SIMULATION_LEAK, PERF_UNFRUSTUM_CULLED_COMPUTE_DISPATCH, PERF_TEXTURE_STREAMING_OVER_BUDGET, PERF_SHADER_COMPLEXITY_HOTSPOT, PERF_QUAD_OVERDRAW_HOTSPOT, PERF_PSO_COMPILES_PENDING. */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Performance")
	FString FailureCode;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Performance")
	TArray<FString> FailureCodes;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Performance")
	int32 SampledFrameCount = 0;

	/** Unclamped median frame time (ms). */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Performance")
	float MedianFrameMs = 0.0f;

	/** Unclamped mean frame time (ms). */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Performance")
	float MeanFrameMs = 0.0f;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Performance")
	float P90FrameMs = 0.0f;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Performance")
	float P99FrameMs = 0.0f;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Performance")
	float MaxFrameMs = 0.0f;

	/** Effective median frames per second (1000 / MedianFrameMs). */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Performance")
	float MedianFps = 0.0f;

	/** Hitch spike ratio (P99FrameMs / MedianFrameMs; hardware-invariant stutter indicator). */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Performance")
	float HitchRatio = 1.0f;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Performance")
	float MedianGameThreadMs = 0.0f;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Performance")
	float MedianRenderThreadMs = 0.0f;

	/** World time (ms) advanced per measured frame. In PIE it follows the frame time, as in real play; 0 when nothing was stepped. */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Performance")
	float MedianStepMs = 0.0f;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Performance")
	float MedianRhiThreadMs = 0.0f;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Performance")
	float MedianGpuMs = 0.0f;

	/** PerFrame (each frame's own GPU time), LastFrameCounter (fallback: one reading used for every frame), ProfiledFrame (fallback: one profiled frame), or None. */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Performance")
	FString GpuTimeSource;

	/** Bottleneck thread classification: GPU, GameThread, RenderThread, RHIThread, or Balanced. */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Performance")
	FString PrimaryBottleneckThread;

	/** Total profiled GPU busy time (ms) from UE 5.9 ProfileGPU JSON capture. */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Performance")
	float TotalProfiledGpuMs = 0.0f;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Performance")
	FString TopSelfPassName;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Performance")
	FString TopSelfPassFullPath;

	/** Exclusive self-time (ms) of the #1 GPU pass. */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Performance")
	float TopSelfPassMs = 0.0f;

	/** Share of total GPU time consumed by TopSelfPassName (0..100%; hardware-invariant dominance metric). */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Performance")
	float TopSelfPassDominancePct = 0.0f;

	/** Maximum per-frame execution count observed for any single pass path (catches duplicate multi-view dispatches). */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Performance")
	int32 MaxPassDispatchesPerFrame = 0;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Performance")
	FString MostDispatchedPassName;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Performance")
	TArray<FADOPerfGpuPassEntry> TopPasses;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Performance")
	int32 DrawCalls = 0;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Performance")
	int32 Primitives = 0;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Performance")
	float VramUsedMb = 0.0f;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Performance")
	float VramBudgetMb = 0.0f;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Performance")
	float TextureStreamingPoolBudgetMb = 0.0f;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Performance")
	float TextureStreamingRequiredMb = 0.0f;

	/** Texture Streaming Pool deficit (MB; > 0 means UE is silently down-mipping non-VT textures). */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Performance")
	float TextureStreamingOverBudgetMb = 0.0f;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Performance")
	int32 PsoPrecompilesRemaining = 0;

	/** Mean normalized PS instruction complexity (0..1+ where 0.333 = Unreal red 'Bad' threshold). */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Performance")
	float ShaderComplexityMeanNormalized = 0.0f;

	/** Fraction (0..1) of active pixels at or above Unreal's 1/3 red 'Bad' Shader Complexity threshold. */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Performance")
	float ShaderComplexityHotspotFraction = 0.0f;

	/** Mean quad overdraw estimate across active foreground pixels (0..10 scale). */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Performance")
	float QuadOverdrawMean = 0.0f;

	/** Fraction (0..1) of active foreground pixels at or above 6x quad overdraw (orange/red/purple/white). */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Performance")
	float QuadOverdrawHotspotFraction = 0.0f;

	/** False when the shader complexity picture came back empty: its readings are then unknown, not 0. */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Performance")
	bool bShaderComplexityMeasured = false;

	/** False when the quad overdraw picture came back empty: its readings are then unknown, not 0. */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Performance")
	bool bQuadOverdrawMeasured = false;

	/** Readings that should not be taken at face value, and why. Warnings don't fail the report. */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Performance")
	TArray<FString> Warnings;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Performance")
	int32 TotalVisibleMeshComponents = 0;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Performance")
	int32 ActiveMeshDeformerCount = 0;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Performance")
	int32 ActiveMeshDeformerVertices = 0;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Performance")
	int32 OffscreenActiveDeformerCount = 0;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Performance")
	int32 OffscreenActiveDeformerVertices = 0;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Performance")
	int32 OffscreenActiveClothCount = 0;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Performance")
	int32 OffscreenActiveGroomCount = 0;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Performance")
	int32 OffscreenActiveVfxCount = 0;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Performance")
	int32 OffscreenActiveShadowLightCount = 0;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Performance")
	TArray<FString> OffscreenActiveActorNames;

	/** Count of hidden USkeletalMeshComponent / UChaosClothComponent instances still ticking & running unsuspended cloth simulation (PERF_HIDDEN_COMPONENT_SIMULATION_LEAK). */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Performance")
	int32 HiddenSimulatingClothCount = 0;

	/** Actor names owning hidden unsuspended cloth simulations. */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Performance")
	TArray<FString> HiddenSimulatingActorNames;

	/** Count of active ISceneViewExtension instances gathered for the profiled world scene (including custom RDG deformers). */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Performance")
	int32 ActiveSceneViewExtensionCount = 0;

	/** Total registered UActorComponent instances with PrimaryComponentTick enabled. */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Performance")
	int32 ActiveTickingComponentCount = 0;

	/** Ranked summary of top ticking/cloth-simulating actors, dominant ETickingGroup, and top GameThread cycle stat. */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Performance")
	FString TopTickingActorSummary;

	/** Median frame time (ms) during the 180-deg upward empty-sky frustum-cull probe when bRunSubsystemAblation=true. */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Performance")
	float EmptySkyFrameMs = 0.0f;

	/** Median GPU time (ms) during the empty-sky probe (un-frustum-culled compute dispatches trip PERF_UNFRUSTUM_CULLED_COMPUTE_DISPATCH). */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Performance")
	float EmptySkyGpuMs = 0.0f;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Performance")
	bool bRanSubsystemAblation = false;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Performance")
	FString TopAblationCulprit;

	/** Frame time saved (ms) by disabling out-of-frustum active components/shadow lights during ablation. */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Performance")
	float OffscreenAblationDeltaMs = 0.0f;

	/** Fraction (0..1) of baseline frame time consumed by out-of-frustum active work. */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Performance")
	float OffscreenCostFraction = 0.0f;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Performance")
	TArray<FADOPerfSubsystemAblationEntry> AblationResults;

	/** Per-actor reversible ablation deltas for the top 4 heavy actors when bRunSubsystemAblation=true. */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Performance")
	TArray<FADOPerfSubsystemAblationEntry> TopActorCosts;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Performance")
	FString GpuAdapterName;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Performance")
	FIntPoint ViewportResolution = FIntPoint::ZeroValue;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Performance")
	FString MapName;

	/** Camera the frames were measured from (cm, degrees). */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Performance")
	FVector CameraLocation = FVector::ZeroVector;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Performance")
	FRotator CameraRotation = FRotator::ZeroRotator;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Performance")
	float CameraFovDeg = 0.0f;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Performance")
	float ScreenPercentage = 100.0f;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Performance")
	bool bHwrtEnabled = false;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Performance")
	FString ScalabilitySummary;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Performance")
	FString DiagnosticStripPngPath;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Performance")
	FString ReportJsonPath;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Performance")
	FString ReportJson;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Performance")
	FString SummaryLog;
};

USTRUCT(BlueprintType)
struct AGENTDATAOPTICSEDITOR_API FADOPerfOpticsDiffReport
{
	GENERATED_BODY()

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Performance")
	bool bValid = false;

	/** True when frame or GPU median regressed beyond RegressionThresholdPct (and >= 0.5 ms). */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Performance")
	bool bRegressed = false;

	/** False when the two reports did not measure the same map, camera, window size, settings or amount of scene. Check before trusting bRegressed. */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Performance")
	bool bLikeForLike = true;

	/** What differed, in plain words, e.g. "Draw calls: 141, then 240". */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Performance")
	TArray<FString> SceneDifferences;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Performance")
	float BaselineMedianFrameMs = 0.0f;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Performance")
	float CurrentMedianFrameMs = 0.0f;

	/** Delta median frame time (ms): Current - Baseline (negative = faster). */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Performance")
	float DeltaMedianFrameMs = 0.0f;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Performance")
	float BaselineMedianGpuMs = 0.0f;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Performance")
	float CurrentMedianGpuMs = 0.0f;

	/** Delta median GPU time (ms): Current - Baseline (negative = faster). */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Performance")
	float DeltaMedianGpuMs = 0.0f;

	/** Frame-time speedup ratio (BaselineMedianFrameMs / CurrentMedianFrameMs; > 1.0 = faster). */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Performance")
	float SpeedupFactor = 1.0f;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Performance")
	int32 DeltaDrawCalls = 0;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Performance")
	int32 DeltaPrimitives = 0;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Performance")
	int32 DeltaActiveMeshDeformerCount = 0;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Performance")
	float DeltaShaderComplexityHotspotFraction = 0.0f;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Performance")
	float DeltaQuadOverdrawHotspotFraction = 0.0f;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Performance")
	TArray<FADOPerfPassDeltaEntry> TopImprovedPasses;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Performance")
	TArray<FADOPerfPassDeltaEntry> TopRegressedPasses;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Performance")
	FString SummaryLog;
};

USTRUCT(BlueprintType)
struct AGENTDATAOPTICSEDITOR_API FADOSkinWeightLeakOffender
{
	GENERATED_BODY()

	/** Spatially closest true host bone on the mesh where leaked influences landed. */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|SkinWeights")
	FString HostBoneName;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|SkinWeights")
	FString HostRegion;

	/** Kinematically disjoint bone whose weight leaked onto HostBoneName's vertices. */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|SkinWeights")
	FString LeakedBoneName;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|SkinWeights")
	FString LeakedRegion;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|SkinWeights")
	int32 AffectedVertexCount = 0;

	/** Maximum leaked weight (0..1) observed across affected vertices. */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|SkinWeights")
	float MaxLeakedWeight = 0.0f;

	/** Mean leaked weight (0..1) across affected vertices. */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|SkinWeights")
	float MeanLeakedWeight = 0.0f;

	/** Rest-pose centroid (cm) of the leaked vertex cluster in component local space. */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|SkinWeights")
	FVector CentroidCm = FVector::ZeroVector;

	/** True when Stage B pose evaluation confirmed edge stretching (> MaxAllowedEdgeStretchRatio) between this pair. */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|SkinWeights")
	bool bVerifiedByPoseStrain = false;

	/** Peak posed edge stretch ratio (L_posed / L_rest) measured across this bone pair. */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|SkinWeights")
	float PeakPoseStretchRatio = 1.0f;
};

USTRUCT(BlueprintType)
struct AGENTDATAOPTICSEDITOR_API FADODeformationStageMetrics
{
	GENERATED_BODY()

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|SkinWeights")
	bool bEvaluated = false;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|SkinWeights")
	FString StageLabel;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|SkinWeights")
	int32 EvaluatedVertexCount = 0;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|SkinWeights")
	int32 EvaluatedTriangleCount = 0;

	/** Count of inverted, area-collapsed (<4% rest area), or non-finite triangles in this stage. */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|SkinWeights")
	int32 FoldedOrInvertedTriangleCount = 0;

	/** Maximum edge stretch ratio (L_stage / L_rest; 1.0 = unstretched). */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|SkinWeights")
	float MaxEdgeStretchRatio = 1.0f;

	/** 99th-percentile edge stretch ratio (L_stage / L_rest). */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|SkinWeights")
	float P99EdgeStretchRatio = 1.0f;

	/** Minimum edge compression ratio (L_stage / L_rest; < 1.0 = compressed). */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|SkinWeights")
	float MinEdgeCompressionRatio = 1.0f;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|SkinWeights")
	int32 StretchedEdgeCount = 0;

	/** Peak UV-seam-safe 27-neighbor welded interior dihedral angle (deg). */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|SkinWeights")
	float MaxDihedralCreaseDeg = 0.0f;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|SkinWeights")
	int32 SharpCreaseEdgeCount = 0;

	/** Component-local 3D location (cm) of the worst geometric anomaly in this stage. */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|SkinWeights")
	FVector WorstDefectLocationCm = FVector::ZeroVector;

	/** Dominant or kinematically disjoint bone pair driving the worst offending triangle. */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|SkinWeights")
	FString WorstDefectBonePair;
};

USTRUCT(BlueprintType)
struct AGENTDATAOPTICSEDITOR_API FADOSkinWeightOpticsReport
{
	GENERATED_BODY()

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|SkinWeights")
	bool bPassed = false;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|SkinWeights")
	bool bUsedHardwareRhi = false;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|SkinWeights")
	FString TargetName;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|SkinWeights")
	int32 EvaluatedLod = 0;

	/** Deterministic 3-stage attribution: CLEAN, STAGE_A_REST_POSE, STAGE_B_LBS_SKIN_WEIGHTS, STAGE_C_CLOTH_OR_DEFORMER, or INVALID_INPUT. */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|SkinWeights")
	FString PrimaryDefectStage;

	/** Primary failure code (or NONE): SKIN_WEIGHT_INVALID_TARGET, SKIN_WEIGHT_UNREADABLE_DATA, STAGE_A_REST_POSE_DEFECT, SKIN_WEIGHT_UNNORMALIZED_OR_ZERO, SKIN_WEIGHT_CROSS_REGION_LEAK, STAGE_B_LBS_FOLD_OR_STRETCH_SPIKE, STAGE_C_SIM_OR_DEFORMER_FOLD_OR_STRETCH_SPIKE. */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|SkinWeights")
	FString FailureCode;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|SkinWeights")
	TArray<FString> FailureCodes;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|SkinWeights")
	int32 TotalVertexCount = 0;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|SkinWeights")
	int32 TotalTriangleCount = 0;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|SkinWeights")
	int32 BoneCount = 0;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|SkinWeights")
	int32 MaxInfluencesPerVertex = 0;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|SkinWeights")
	int32 ZeroOrUnnormalizedVertexCount = 0;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|SkinWeights")
	int32 CrossRegionLeakVertexCount = 0;

	/** Maximum cross-region leaked bone weight (0..1) across the mesh. */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|SkinWeights")
	float MaxLeakedCrossRegionWeight = 0.0f;

	/** Peak posed mesh-space RefToLocal bone scale ratio divergence max(SP/SC, SC/SP) - 1.0 across co-weighted parent/child helper joints (> 0.14 trips SKIN_WEIGHT_HELPER_BONE_SCALE_BUCKLE). */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|SkinWeights")
	float MaxHelperBoneScaleDivergence = 0.0f;

	/** Count of co-weighted parent/child helper bone pairs exhibiting posed scale divergence buckling. */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|SkinWeights")
	int32 HelperBoneScaleBuckleCount = 0;

	/** Name and scale summary of the worst co-weighted parent/child bone scale buckle pair. */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|SkinWeights")
	FString WorstHelperBoneScalePair;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|SkinWeights")
	TArray<FADOSkinWeightLeakOffender> TopBonePairOffenders;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|SkinWeights")
	FADODeformationStageMetrics StageA_RestPose;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|SkinWeights")
	FADODeformationStageMetrics StageB_PosedLbs;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|SkinWeights")
	FADODeformationStageMetrics StageC_LiveGpuOrSim;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|SkinWeights")
	TArray<FString> EvaluatedPoseNames;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|SkinWeights")
	FString DiagnosticStripPngPath;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|SkinWeights")
	FString SummaryJson;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|SkinWeights")
	FString SummaryLog;
};

USTRUCT(BlueprintType)
struct AGENTDATAOPTICSEDITOR_API FADOPhysicsAssetColliderOffender
{
	GENERATED_BODY()

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|PhysicsAsset")
	FString BoneName;

	/** Sphere, Sphyl, TaperedCapsule, Box, or Convex. */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|PhysicsAsset")
	FString PrimitiveType;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|PhysicsAsset")
	int32 PrimitiveIndex = 0;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|PhysicsAsset")
	FString SourceAssetName;

	/** SKIN_OVERSHOOT, UNCOVERED_SKIN, STEP_CLIFF, DUPLICATE_OVERLAP, MIDAIR_IN_MOTION, or STERNUM_BRIDGE_ABOVE_APERTURE. */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|PhysicsAsset")
	FString IssueType;

	/** Magnitude of protrusion, uncovered skin gap, longitudinal step cliff, or motion mid-air gap (mm). */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|PhysicsAsset")
	float SeverityMm = 0.0f;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|PhysicsAsset")
	float WorstTimeSec = 0.0f;

	/** Component-local 3D location (cm) of the worst defect point. */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|PhysicsAsset")
	FVector LocationCm = FVector::ZeroVector;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|PhysicsAsset")
	FString Detail;
};

USTRUCT(BlueprintType)
struct AGENTDATAOPTICSEDITOR_API FADOPhysicsAssetOpticsReport
{
	GENERATED_BODY()

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|PhysicsAsset")
	bool bPassed = false;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|PhysicsAsset")
	FString TargetName;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|PhysicsAsset")
	FString PhysicsAssetName;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|PhysicsAsset")
	FString CompanionPhysicsAssetName;

	/** Primary failure code (or NONE): PHYSICS_ASSET_INVALID_TARGET, PHYSICS_ASSET_MISSING, PHYSICS_ASSET_EMPTY, PHYSICS_ASSET_UNREADABLE_MESH, PHYSICS_ASSET_UNREADABLE_ANIMATION, COLLIDER_TAPERED_CAPSULE_GUILLOTINE_TRUNCATION, COLLIDER_CENTER_OUTSIDE_REST_GARMENT_NORMAL_FLIP, COLLIDER_CROSS_BONE_PINCH_TRAP, COLLIDER_TRAPPED_INSIDE_GARMENT_AT_FRAME0, COLLIDER_STERNUM_BRIDGE_EXPOSED_ABOVE_APERTURE, COLLIDER_SKIN_OVERSHOOT_BULGE, COLLIDER_UNCOVERED_LIMB_GAP, COLLIDER_LONGITUDINAL_STEP_CLIFF, COLLIDER_DUPLICATE_OVERLAP, COLLIDER_MIDAIR_PROTRUSION_IN_MOTION. */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|PhysicsAsset")
	FString FailureCode;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|PhysicsAsset")
	TArray<FString> FailureCodes;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|PhysicsAsset")
	bool bUsedHardwareRhi = false;

	/** True when active UMorphTarget weights/curves on TargetMeshOrComponent were applied to the evaluated skin surface. */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|PhysicsAsset")
	bool bAppliedActiveMorphTargets = false;

	/** Name of OptionalGarmentMeshOrComponent when Frame-0 garment-vs-collider checks were evaluated. */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|PhysicsAsset")
	FString GarmentTargetName;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|PhysicsAsset")
	int32 EvaluatedLod = 0;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|PhysicsAsset")
	int32 AuditedBodySetupCount = 0;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|PhysicsAsset")
	int32 AuditedPrimitiveCount = 0;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|PhysicsAsset")
	int32 CompanionPrimitiveCount = 0;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|PhysicsAsset")
	int32 EvaluatedFrameCount = 1;

	/** Maximum signed protrusion (mm) of any collider surface outside the real skinned surface in rest pose (> 0 = overshoot bulge). */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|PhysicsAsset")
	float WorstColliderSkinProtrusionMm = 0.0f;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|PhysicsAsset")
	float P95ColliderSkinProtrusionMm = 0.0f;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|PhysicsAsset")
	int32 OvershootPrimitiveCount = 0;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|PhysicsAsset")
	FString WorstOvershootBoneName;

	/** Maximum distance (mm) real skin on collider-covered bones extends outside all colliders (> MaxAllowedUncoveredSkinMm = poke risk). */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|PhysicsAsset")
	float WorstUncoveredSkinMm = 0.0f;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|PhysicsAsset")
	int32 UncoveredSkinVertexCount = 0;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|PhysicsAsset")
	FString WorstUncoveredBoneName;

	/** Maximum skin-referenced longitudinal step discontinuity (mm) across stacked/adjacent primitives on a multi-primitive bone. */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|PhysicsAsset")
	float WorstLongitudinalStepCliffMm = 0.0f;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|PhysicsAsset")
	int32 StepCliffCount = 0;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|PhysicsAsset")
	FString WorstStepCliffBoneName;

	/** Count of stacked duplicate or heavily overlapping (>=80% symmetric containment) primitive pairs within the PA or across Primary + Companion PA. */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|PhysicsAsset")
	int32 DuplicateColliderPairCount = 0;

	/** Count of FKTaperedCapsuleElem primitives with 0 < Length < 1.15 * |Radius0 - Radius1| (guillotined into a flat shelf in UE 5.9 FTaperedCapsule::PhiWithNormal). */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|PhysicsAsset")
	int32 GuillotineTruncatedTaperedCapsuleCount = 0;

	/** Count of collider primitives whose axis/center sits outside the rest-pose garment shell (180-deg inward Chaos Cloth push-normal flip). */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|PhysicsAsset")
	int32 CenterOutsideGarmentPrimitiveCount = 0;

	/** Count of cross-bone collider pairs separated by < 2 * ClothCollisionThicknessCm where rest garment fabric sits in the opposing vise valley. */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|PhysicsAsset")
	int32 CrossBonePinchPairCount = 0;

	/** Count of distal arm/hand collider primitives trapped inside a closed torso/skirt garment cone at Frame 0. */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|PhysicsAsset")
	int32 TrappedInsideGarmentPrimitiveCount = 0;

	/** Count of axial concavity-bridge collider samples (groin/inter-thigh/sternum valleys inside local convex hull) exempted when OptionalGarmentMeshOrComponent is supplied. */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|PhysicsAsset")
	int32 ConcavityBridgeExemptSampleCount = 0;

	/** Count of skin vertices outside garment reach (bare toes/fingers/head or downward plantar sole) excluded from uncovered-skin counts when OptionalGarmentMeshOrComponent is supplied. */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|PhysicsAsset")
	int32 OutOfGarmentExcludedSkinVertexCount = 0;

	/** True when OptionalGarmentMeshOrComponent has a detected anterior neckline aperture below its upper shoulder top. */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|PhysicsAsset")
	bool bDetectedAnteriorNecklineAperture = false;

	/** Detected component-space elevation along character UpAxis (cm) of the garment's anterior-medial neckline rim. */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|PhysicsAsset")
	float DetectedAnteriorNecklineApertureZCm = 0.0f;

	/** Peak vertical exposure (mm) of an anterior-medial sternum/chest concavity-bridge collider protruding above the garment's open anterior neckline aperture (propping a low-cut collar off the chest). */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|PhysicsAsset")
	float SternumBridgeExposedAboveApertureMm = 0.0f;

	/** Count of collider primitives with anterior-medial bridge samples exposed above the garment's open neckline aperture. */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|PhysicsAsset")
	int32 SternumBridgeExposedPrimitiveCount = 0;

	/** Maximum distance (mm) any collider surface sweeps into mid-air away from live posed skin during animation or live component pose. */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|PhysicsAsset")
	float WorstMotionMidAirGapMm = 0.0f;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|PhysicsAsset")
	float WorstMotionFrameTimeSec = 0.0f;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|PhysicsAsset")
	int32 MotionMidAirPrimitiveCount = 0;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|PhysicsAsset")
	FString WorstMotionBoneName;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|PhysicsAsset")
	TArray<FADOPhysicsAssetColliderOffender> TopOffenders;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|PhysicsAsset")
	FString DiagnosticStripPngPath;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|PhysicsAsset")
	FString SummaryJson;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|PhysicsAsset")
	FString SummaryLog;
};

// =============================================================================
// Vertical Silhouette Continuity & Garment Trim / Hem / Fold-Rim Fidelity
// =============================================================================

USTRUCT(BlueprintType)
struct AGENTDATAOPTICSEDITOR_API FADOSilhouetteBandSample
{
	GENERATED_BODY()

	/** Height along character up axis (cm). */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|SilhouetteTrim")
	float HeightZCm = 0.0f;

	/** Normalized height within garment/character Z span [0..1]. */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|SilhouetteTrim")
	float NormalizedHeight = 0.0f;

	/** Outer left lateral extent (cm) in character axis space. */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|SilhouetteTrim")
	float LeftExtentCm = 0.0f;

	/** Outer right lateral extent (cm) in character axis space. */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|SilhouetteTrim")
	float RightExtentCm = 0.0f;

	/** Outer anterior (+Forward) extent (cm) in character axis space. */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|SilhouetteTrim")
	float FrontExtentCm = 0.0f;

	/** Outer posterior (-Forward) extent (cm) in character axis space. */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|SilhouetteTrim")
	float BackExtentCm = 0.0f;

	/** Bilateral lateral extent difference |LeftExtentCm - RightExtentCm| * 10 (mm) at this height band. */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|SilhouetteTrim")
	float BilateralExtentDiffMm = 0.0f;
};

USTRUCT(BlueprintType)
struct AGENTDATAOPTICSEDITOR_API FADOTrimRimLoopSummary
{
	GENERATED_BODY()

	/** Loop role: Neckline, Hem, Armhole_L, Armhole_R, Cuff_L, Cuff_R, or Opening. */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|SilhouetteTrim")
	FString LoopRole;

	/** Rim kind: OpenBoundary (single-wall 1-manifold) or WatertightFoldRim (double-wall bevel / >=155 deg fold). */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|SilhouetteTrim")
	FString RimKind;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|SilhouetteTrim")
	int32 EdgeCount = 0;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|SilhouetteTrim")
	bool bIsClosedLoop = false;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|SilhouetteTrim")
	float MeanHeightZCm = 0.0f;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|SilhouetteTrim")
	float OpeningWidthCm = 0.0f;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|SilhouetteTrim")
	float OpeningDepthCm = 0.0f;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|SilhouetteTrim")
	float HeightSpanCm = 0.0f;

	/** Localized upward snag arch above median hem height (mm). */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|SilhouetteTrim")
	float LocalizedSnagArchMm = 0.0f;

	/** Count of anterior bowtie midline crossovers / 2D self-intersections along a V-neck or trim opening. */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|SilhouetteTrim")
	int32 MidlineCrossoverCount = 0;

	/** Peak outward-to-inward back-roll curl angle (deg) around a hem rim. */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|SilhouetteTrim")
	float MaxBackRollCurlDeg = 0.0f;

	/** Peak 1D rim-polyline discrete-Laplacian sawtooth / V-notch jaggedness step (mm). */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|SilhouetteTrim")
	float MaxRimSawtoothStepMm = 0.0f;

	/** Count of alternating sawtooth / V-notch jagged vertices along this rim loop. */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|SilhouetteTrim")
	int32 SawtoothNotchVertexCount = 0;
};

USTRUCT(BlueprintType)
struct AGENTDATAOPTICSEDITOR_API FADOSilhouetteAndTrimReport
{
	GENERATED_BODY()

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|SilhouetteTrim")
	bool bPassed = false;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|SilhouetteTrim")
	bool bUsedHardwareRhi = false;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|SilhouetteTrim")
	FString TargetName;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|SilhouetteTrim")
	FString ReferenceName;

	/** Primary failure code (or NONE): SILHOUETTE_INVALID_TARGET, SILHOUETTE_UNREADABLE_MESH, SILHOUETTE_UNREADABLE_REFERENCE, SILHOUETTE_SLOPE_REVERSAL_SHELF, SILHOUETTE_LIMB_RIPPLE_OSCILLATION, TRIM_OPENING_WIDTH_DRIFT_OR_CROSSOVER, HEM_LEVELNESS_OR_SNAG_ARCH. */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|SilhouetteTrim")
	FString FailureCode;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|SilhouetteTrim")
	TArray<FString> FailureCodes;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|SilhouetteTrim")
	int32 EvaluatedLod = 0;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|SilhouetteTrim")
	int32 OuterVertexCount = 0;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|SilhouetteTrim")
	int32 EvaluatedBandCount = 0;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|SilhouetteTrim")
	bool bIsDoubleWalledMesh = false;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|SilhouetteTrim")
	int32 DetectedRimLoopCount = 0;

	/** Worst abrupt horizontal shelf / slope-reversal step (mm) across R_left(Z), R_right(Z), Y_front(Z), Y_back(Z). */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|SilhouetteTrim")
	float WorstShelfStepMm = 0.0f;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|SilhouetteTrim")
	FString WorstShelfProfileName;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|SilhouetteTrim")
	float WorstShelfHeightZCm = 0.0f;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|SilhouetteTrim")
	int32 ShelfDefectCount = 0;

	/** Worst sustained alternating ripple oscillation count along a vertical silhouette profile. */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|SilhouetteTrim")
	int32 WorstRippleAlternationCount = 0;

	/** Peak-to-trough amplitude (mm) of the worst vertical silhouette ripple. */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|SilhouetteTrim")
	float WorstRippleAmplitudeMm = 0.0f;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|SilhouetteTrim")
	FString WorstRippleProfileName;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|SilhouetteTrim")
	bool bDetectedNecklineLoop = false;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|SilhouetteTrim")
	float NecklineOpeningWidthCm = 0.0f;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|SilhouetteTrim")
	float ReferenceNecklineWidthCm = 0.0f;

	/** Fractional neckline width drift vs stature-normalized reference mesh (0.25 = 25%). */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|SilhouetteTrim")
	float NecklineWidthDriftRatio = 0.0f;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|SilhouetteTrim")
	int32 NecklineCrossoverCount = 0;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|SilhouetteTrim")
	bool bDetectedHemLoop = false;

	/** Localized upward hem snag arch above median hem height (mm). */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|SilhouetteTrim")
	float HemLocalizedSnagArchMm = 0.0f;

	/** Full hem height drop span (max - min Z, mm). */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|SilhouetteTrim")
	float HemTotalLevelDropMm = 0.0f;

	/** Peak outward-to-inward back-roll / S-fold curl angle (deg) around the hem rim. */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|SilhouetteTrim")
	float HemMaxBackRollCurlDeg = 0.0f;

	/** Count of vertical Z-slice bands where detached lateral sleeve/cuff contour rings were excluded from the main torso/skirt silhouette profile. */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|SilhouetteTrim")
	int32 DetachedLimbContourExcludedBandCount = 0;

	/** Peak pose-trend-detrended asymmetric one-sided lateral wing/spike outlier (mm) on |LeftExtent(Z) - RightExtent(Z)| (SILHOUETTE_ASYMMETRIC_WING_OR_SPIKE). */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|SilhouetteTrim")
	float MaxBilateralWingOutlierMm = 0.0f;

	/** Count of vertical profile bands exceeding the asymmetric lateral wing outlier bound. */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|SilhouetteTrim")
	int32 BilateralWingOutlierBandCount = 0;

	/** Peak 1D rim-polyline sawtooth / V-notch jaggedness step (mm) across all detected trim/hem loops (TRIM_SAWTOOTH_OR_V_NOTCH_JAGGEDNESS). */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|SilhouetteTrim")
	float MaxRimSawtoothStepMm = 0.0f;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|SilhouetteTrim")
	TArray<FADOSilhouetteBandSample> ProfileBands;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|SilhouetteTrim")
	TArray<FADOTrimRimLoopSummary> RimLoops;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|SilhouetteTrim")
	FString DiagnosticStripPngPath;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|SilhouetteTrim")
	FString SummaryJson;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|SilhouetteTrim")
	FString SummaryLog;
};

// =============================================================================
// Chaos Cloth Weight-Map / Tether Graph, Self-Fold Gash & Sub-Cloth Slip
// =============================================================================

USTRUCT(BlueprintType)
struct AGENTDATAOPTICSEDITOR_API FADOClothSolverOffender
{
	GENERATED_BODY()

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|ClothSolver")
	FString AssetOrSectionName;

	/** Issue type: LIMB_TETHER, DOUBLE_WALL_PIN_DESYNC, ZERO_SLACK_TISSUE, SELF_FOLD_GASH, or SUBCLOTH_SLIP_GLUED. */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|ClothSolver")
	FString IssueType;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|ClothSolver")
	FString BoneName;

	/** Magnitude in issue-specific units (ratio 0..1, deg crease, or mm). */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|ClothSolver")
	float SeverityValue = 0.0f;

	/** Component-local 3D location (cm) of the offending vertex or edge. */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|ClothSolver")
	FVector LocationCm = FVector::ZeroVector;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|ClothSolver")
	FString Detail;
};

USTRUCT(BlueprintType)
struct AGENTDATAOPTICSEDITOR_API FADOClothSolverOpticsReport
{
	GENERATED_BODY()

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|ClothSolver")
	bool bPassed = false;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|ClothSolver")
	bool bUsedHardwareRhi = false;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|ClothSolver")
	bool bReadLiveClothSimData = false;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|ClothSolver")
	FString TargetName;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|ClothSolver")
	FString UnderlyingBodyName;

	/** Primary failure code (or NONE): CLOTH_SOLVER_INVALID_TARGET, CLOTH_SOLVER_NO_CLOTH_DATA, CLOTH_SOLVER_UNREADABLE_ANIMATION, CLOTH_CAUSTIC_MESH_TO_MESH_BARYCENTRICS, CLOTH_MAPPING_INVERTED_SIM_NORMAL_SIGN, CLOTH_POST_BIND_REST_TO_PROXY_DRIFT, CLOTH_MAPPING_UNWELDED_SEAM_TEAR_RISK, CLOTH_MAPPING_ISOLATED_STATIC_PIN_PUCKER, CLOTH_MAPPING_ABRUPT_KINEMATIC_TRANSITION_CLIFF, CLOTH_HIDDEN_COMPONENT_SIMULATING_LEAK, CLOTH_UNPROXIED_HIGH_POLY_SIM_MESH, CLOTH_EXP_STIFFNESS_DEAD_ZONE, CLOTH_ANIM_DRIVE_BONE_SWAY_CONTAMINATION, CLOTH_SELF_COLLISION_DISABLED_ON_FREE_SKIRT, CLOTH_TETHER_ANCHORED_TO_LIMB, CLOTH_DOUBLE_WALL_PIN_DESYNC, CLOTH_ZERO_SLACK_OVER_DYNAMIC_TISSUE, CLOTH_SELF_FOLD_GASH_OR_HEM_CURL, CLOTH_SUBCLOTH_SLIP_GLUED. */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|ClothSolver")
	FString FailureCode;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|ClothSolver")
	TArray<FString> FailureCodes;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|ClothSolver")
	int32 EvaluatedLod = 0;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|ClothSolver")
	int32 AuditedClothingAssetCount = 0;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|ClothSolver")
	int32 SimVertexCount = 0;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|ClothSolver")
	int32 KinematicVertexCount = 0;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|ClothSolver")
	int32 DynamicVertexCount = 0;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|ClothSolver")
	int32 AuditedTorsoSkirtTetherCount = 0;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|ClothSolver")
	int32 LimbAnchoredTetherCount = 0;

	/** Fraction (0..1) of torso/pelvis/skirt dynamic tethers anchored to arm/forearm/hand/calf/foot limb vertices. */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|ClothSolver")
	float LimbAnchoredTetherRatio = 0.0f;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|ClothSolver")
	FString WorstLimbAnchorBoneName;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|ClothSolver")
	int32 PairedDoubleWallVertCount = 0;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|ClothSolver")
	int32 DoubleWallPinDesyncCount = 0;

	/** Fraction (0..1) of paired double-wall vertices whose kinematic/dynamic MaxDistance pin states disagree. */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|ClothSolver")
	float DoubleWallPinDesyncRatio = 0.0f;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|ClothSolver")
	bool bReflectedChaosConfig = false;

	/** Reflected ChaosClothConfig FrictionCoefficient (-1 if not reflected). */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|ClothSolver")
	float ReflectedFrictionCoefficient = -1.0f;

	/** Reflected ChaosClothConfig CollisionThickness (cm; -1 if not reflected). */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|ClothSolver")
	float ReflectedCollisionThicknessCm = -1.0f;

	/** Reflected ChaosClothConfig TetherScale.Low (-1 if not reflected). */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|ClothSolver")
	float ReflectedTetherScaleLow = -1.0f;

	/** Reflected ChaosClothConfig TetherStiffness.Low (-1 if not reflected). */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|ClothSolver")
	float ReflectedTetherStiffnessLow = -1.0f;

	/** Reflected ChaosClothConfig FlatnessRatio.Low (-1 if not reflected). */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|ClothSolver")
	float ReflectedFlatnessRatioLow = -1.0f;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|ClothSolver")
	bool bReflectedUseSelfCollisions = false;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|ClothSolver")
	bool bReflectedUseSelfIntersections = false;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|ClothSolver")
	bool bReflectedUseCCD = false;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|ClothSolver")
	int32 ReflectedSolverIterationCount = -1;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|ClothSolver")
	int32 ReflectedSolverMaxIterationCount = -1;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|ClothSolver")
	int32 ReflectedSolverSubdivisionCount = -1;

	/** Ratio of cloth simulation vertices to mapped render section vertices (~1.0 without a low-poly sim proxy). */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|ClothSolver")
	float SimToRenderVertexRatio = 0.0f;

	/** True when TargetClothMeshOrComponent is hidden in game/editor without suspending cloth simulation. */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|ClothSolver")
	bool bHiddenComponentSimulatingLeak = false;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|ClothSolver")
	int32 ZeroSlackDynamicTissueVertCount = 0;

	/** Minimum effective UE 5.9 FPBDStiffness (1000^x - 1)/999 EdgeStiffness [0..1] across dynamic particles (-1 if not reflected). */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|ClothSolver")
	float ReflectedEffectiveEdgeStiffnessMin = -1.0f;

	/** Minimum effective UE 5.9 FPBDStiffness (1000^x - 1)/999 AreaStiffness [0..1] across dynamic particles (-1 if not reflected). */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|ClothSolver")
	float ReflectedEffectiveAreaStiffnessMin = -1.0f;

	/** Minimum effective UE 5.9 FPBDStiffness (1000^x - 1)/999 TetherStiffness [0..1] across dynamic particles (-1 if not reflected). */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|ClothSolver")
	float ReflectedEffectiveTetherStiffnessMin = -1.0f;

	/** Maximum effective UE 5.9 FPBDStiffness (1000^x - 1)/999 AnimDriveStiffness [0..1] across dynamic particles (-1 if not reflected). */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|ClothSolver")
	float ReflectedEffectiveAnimDriveStiffnessMax = -1.0f;

	/** Count of active Chaos Cloth spring constraints configured inside the raw (0.01..0.35) exponential stiffness dead zone (< 1.03% effective stiffness). */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|ClothSolver")
	int32 ExpStiffnessDeadZoneConstraintCount = 0;

	/** Count of dynamic torso/chest PhysicalMeshData.BoneData particles retaining soft-body (pp_*, breast, glute, flesh) or pectoral/clavicle RBF helper bone weights. */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|ClothSolver")
	int32 SwayContaminatedBoneWeightVertCount = 0;

	/** Peak contaminating soft-body or pectoral/RBF bone weight [0..1] on dynamic torso cloth particles. */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|ClothSolver")
	float MaxSwayContaminantBoneWeight = 0.0f;

	/** Measured live lateral/3D AnimationPositions sway (mm) induced by contaminating soft-body or pectoral/RBF bone weights. */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|ClothSolver")
	float InducedAnimDriveSwayMm = 0.0f;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|ClothSolver")
	FString WorstSwayContaminantBoneName;

	/** Count of render vertices audited across FMeshToMeshVertData (ClothMappingDataLODs). */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|ClothSolver")
	int32 AuditedMappedRenderVertexCount = 0;

	/** Count of render vertices with caustic/extrapolated FMeshToMeshVertData barycentrics or NaN/extreme normal offsets (ClothingMeshUtils.cpp:1077 spike trap). */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|ClothSolver")
	int32 CausticMappingVertexCount = 0;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|ClothSolver")
	float MaxMappingBarycentricAbs = 0.0f;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|ClothSolver")
	float MaxMappingNormalDistCm = 0.0f;

	/** Count of coincident split sewing-panel seam vertex pairs driven by different dynamic sim triangles that diverge > 1.5 cm. */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|ClothSolver")
	int32 UnweldedSeamTearPairCount = 0;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|ClothSolver")
	float MaxSeamMappingDriverJumpCm = 0.0f;

	/** Count of isolated 0xFFFF static-pinned render vertices surrounded by dynamic cloth triangles (raycast-miss pucker holes). */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|ClothSolver")
	int32 IsolatedStaticPinVertexCount = 0;

	/** Count of render mesh edges jumping directly from 0.0 static LBS to >= 0.85 dynamic cloth weight with no transition ramp. */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|ClothSolver")
	int32 AbruptKinematicCliffEdgeCount = 0;

	/** Count of mapped render vertices whose rest position drifted > 20 mm away from their reconstructed FMeshToMeshVertData rest point. */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|ClothSolver")
	int32 PostBindDriftVertexCount = 0;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|ClothSolver")
	float MaxPostBindRestDriftMm = 0.0f;

	/** Count of mapped render vertices whose FMeshToMeshVertData NormalBaryCoordsAndDist fails to negate SimTriN (ChaosClothingSimulation.cpp:822 180-deg flip). */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|ClothSolver")
	int32 InvertedMappingNormalVertexCount = 0;

	/** Peak welded outer-shell dihedral crease angle (deg) on dynamic cloth triangles. */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|ClothSolver")
	float WorstSelfFoldCreaseDeg = 0.0f;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|ClothSolver")
	int32 SelfFoldGashEdgeCount = 0;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|ClothSolver")
	bool bMeasuredSubClothSlip = false;

	/** Median tangential displacement (cm) of underlying body skin vs rest. */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|ClothSolver")
	float MedianBodyTangentialDispCm = 0.0f;

	/** Decoupled tangential slip ratio (0..1; near 0 = cloth glued to underlying moving body skin). */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|ClothSolver")
	float SubClothTangentialSlipRatio = 1.0f;

	/** Count of registered AddClothCollisionSource entries on the garment component. */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|ClothSolver")
	int32 ExternalCollisionSourceCount = 0;

	/** Total sphere/capsule primitives across all registered AddClothCollisionSource entries. */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|ClothSolver")
	int32 ExternalCollisionPrimitiveCount = 0;

	/** External AddClothCollisionSource primitives attached to animated limb/torso/soft-tissue bones (UE 5.9 ExtractCollisions strips BoneIndex=INDEX_NONE -> zero substep interpolation & zero CCD; CLOTH_EXTERNAL_COLLIDER_NO_SUBSTEP_INTERP). */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|ClothSolver")
	int32 ExternalDynamicBoneCollisionCount = 0;

	/** Worst outward protrusion (mm) of any external AddClothCollisionSource collider surface beyond the live underlying body skin. */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|ClothSolver")
	float WorstExternalColliderSkinOvershootMm = 0.0f;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|ClothSolver")
	FString WorstExternalColliderBoneName;

	/** Peak thigh/calf animated bone speed (cm/s) measured across OptionalAnimationAsset. */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|ClothSolver")
	float PeakAnimatedLimbSpeedCmPerSec = 0.0f;

	/** Estimated limb displacement per Chaos Cloth substep (cm) at LowFpsStressTargetFps given SubdivisionCount (CLOTH_FIXED_SUBSTEPS_LOW_FPS_TUNNEL_RISK). */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|ClothSolver")
	float EstimatedLowFpsTravelPerSubstepCm = 0.0f;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|ClothSolver")
	TArray<FADOClothSolverOffender> TopOffenders;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|ClothSolver")
	FString DiagnosticStripPngPath;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|ClothSolver")
	FString SummaryJson;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|ClothSolver")
	FString SummaryLog;
};

/**
 * Woven garment drape, two-sided sternum bridge (vacuum cleft & outward bow), underbust drape-lip departure,
 * gore-flute convexity, 120 Hz walk-cycle ribcage-relative bodice sway slip, and cinch-belt layering report.
 */
USTRUCT(BlueprintType)
struct AGENTDATAOPTICSEDITOR_API FADODrapeAndLayeringReport
{
	GENERATED_BODY()

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Drape")
	bool bSuccess = false;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Drape")
	bool bPassed = false;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Drape")
	bool bUsedHardwareRhi = false;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Drape")
	FString BodyComponentName;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Drape")
	FString GarmentComponentName;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Drape")
	FString CinchBeltComponentName;

	/** Primary failure code (DRAPE_INVALID_INPUT, DRAPE_COMPONENT_DESTROYED, GARMENT_BODY_POKE_THROUGH, CINCH_INNER_POKE_THROUGH, CINCH_FLOATING_BAND, CLOTH_PULLED_BETWEEN_LEGS, WOVEN_BUST_VACUUM_CLEFT, STERNUM_BRIDGE_OUTWARD_BOW, UNBELTED_IMF_SHRINK_WRAP, CLOTH_BUCKLED_OR_FOLDED, SUB_APEX_FLAT_WEDGE_OVEREXTENSION, STATIC_DRAPE_POINT_PINNED_TO_SPINE, BODICE_LATERAL_SWAY_GLUE, CLOTH_NOT_MOVING_FREELY, or NONE). */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Drape")
	FString FailureCode = TEXT("NONE");

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Drape")
	TArray<FString> FailureCodes;

	/** Inward curtain concavity (mm) behind the left-to-right mid-thigh outer tangent chord (> 0 = sucked inward). */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Drape")
	float InterThighInwardConcavityMm = 0.0f;

	/** Woven sternum-bridge span ratio (0.0 = vacuum-painted down to skin sternum, 1.0 = straight L-R bust crest chord, > 1.04 = outward convex bow). */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Drape")
	float SternumBridgeSpanRatio = 1.0f;

	/** Outward convex bow (mm) of the central sternum cloth bridge ahead of the straight L-R bust-apex tangent chord. */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Drape")
	float SternumBridgeOutwardBowMm = 0.0f;

	/** Vertical mid-bridge saddle concavity (mm) along the central sternum bridge column. */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Drape")
	float SternumBridgeMidSaddleMm = 0.0f;

	/** Inward departure angle (deg) from vertical gravity plumb immediately below the underbust drape lip (0 deg = plumb hang, > 32 deg = IMF shrink-wrap). */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Drape")
	float UnderbustLipDepartureDeg = 0.0f;

	/** Azimuthal polar convexity score (0..1) across 36 mid-thigh sectors (1.0 = smooth convex gore flutes). */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Drape")
	float GoreFluteConvexityScore = 1.0f;

	/** Peak-to-peak ribcage-relative lateral breast sway excursion (mm) across the 120 Hz stride sweep. */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Drape")
	float BreastLateralSwayExcursionMm = 0.0f;

	/** Peak-to-peak ribcage-relative lateral drag (mm) of the central anterior bodice cloth across the 120 Hz stride sweep. */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Drape")
	float BodiceLateralDragMm = 0.0f;

	/** Ratio BodiceLateralDragMm / BreastLateralSwayExcursionMm (0 = free tangential slip; > 0.45 = bodice glued to lateral breast sway). */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Drape")
	float BodiceLateralDragRatio = 0.0f;

	/** Peak-to-peak ribcage-relative local anterior/surface relief travel (mm) on cloth directly over the moving left/right breast domes during walk sway (low values despite >= 6 mm breast sway trip CLOTH_NOT_MOVING_FREELY). */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Drape")
	float LocalBustMoundReliefExcursionMm = 0.0f;

	/** Ratio LocalBustMoundReliefExcursionMm / BreastLateralSwayExcursionMm. */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Drape")
	float LocalBustMoundReliefRatio = 0.0f;

	/** False when the waist could not be checked for a pouch in every pose sampled: open front, a belt, or a hip bent past 90 degrees. The readings below are then not a pass. */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Drape")
	bool bWaistPouchMeasured = false;

	/** Peak outward anterior waist/abdomen pouch bulge (mm) ahead of the underbust-to-pelvis plumb chord (CLOTH_BUCKLED_OR_FOLDED). */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Drape")
	float WaistPouchOutwardBulgeMm = 0.0f;

	/** Sharp inward/backward lower fold-lip angle (deg) immediately beneath a protruding anterior waist pouch. */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Drape")
	float WaistPouchBottomLipDeg = 0.0f;

	/** Count of anterior waist/abdomen backward-folded pouch-lip triangles (double-wall filtered). */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Drape")
	int32 WaistPouchFoldTriCount = 0;

	/** Sub-apex forward overextension (mm) where cloth below the live breast apex juts further forward than the apex itself before kinking inward (SUB_APEX_FLAT_WEDGE_OVEREXTENSION). */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Drape")
	float SubApexForwardOverextensionMm = 0.0f;

	/** Standoff ramp gain (mm) between upper-pole cloth clearance and sub-apex wedge standoff ahead of the breast meridian. */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Drape")
	float SubApexWedgeStandoffRampMm = 0.0f;

	/** Sharp inward lower break-off corner turn angle (deg) beneath a protruding sub-apex wedge. */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Drape")
	float SubApexBreakOffCornerDeg = 0.0f;

	/** Maximum adjacent silhouette-edge polygon bend angle (deg) over the upper-bust meridian (catches coarse polygon faceting). */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Drape")
	float UpperBustSilhouetteFacetMaxDeg = 0.0f;

	/** Peak live breast-apex vertical/anterior excursion (mm) across the animation sweep used to validate dynamic drape-point tracking. */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Drape")
	float BreastApexDynamicExcursionMm = 0.0f;

	/** Correlated cloth drape break-off point travel (mm) following the moving breast apex during animation. */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Drape")
	float ClothDrapePointTravelMm = 0.0f;

	/** Ratio ClothDrapePointTravelMm / BreastApexDynamicExcursionMm (< MinExpectedDrapePointTrackingRatio trips STATIC_DRAPE_POINT_PINNED_TO_SPINE). */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Drape")
	float DrapePointTrackingRatio = 1.0f;

	/** Peak vertical/anterior lag distance (mm) between the live breast apex and the garment drape break-off point. */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Drape")
	float PeakDrapePointLagMm = 0.0f;

	/** 90th-percentile radial gap (mm) between an optional cinch belt's inner waist hoop and the underlying garment. */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Drape")
	float CinchHorizonGapP90Mm = 0.0f;

	/** Underlying garment vertices poking outward beyond an optional cinch belt's outer wall. */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Drape")
	int32 CinchInnerPokeVertexCount = 0;

	/** Body/Face skin vertices poking outward through the garment shell away from open cuffs/collars/hems. */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Drape")
	int32 BodyPokeThroughVertexCount = 0;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Drape")
	bool bDetectedBifurcatedLowerGarment = false;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Drape")
	bool bDetectedOpenVerticalFront = false;

	/** Ranked top offending vertices (poke-through, sub-apex overextension, waist pouch) with exact vertex index, location (cm), and severity (mm). */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Drape")
	TArray<FADOOpticsVertexOffender> TopOffenders;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Drape")
	FString DiagnosticStripPngPath;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Drape")
	FString SummaryJson;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Drape")
	FString SummaryLog;
};

/** Per-tier volume & cross-section sample from AuditAnatomicalCrossSectionsAndContinuumOptics. */
USTRUCT(BlueprintType)
struct AGENTDATAOPTICSEDITOR_API FADOMorphContinuumTierSample
{
	GENERATED_BODY()

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Morphology")
	FString TierLabel;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Morphology")
	float AppliedWeight = 1.0f;

	/** Enclosed anterior bilateral mound volume above the ribcage chest-wall baseline (mL == cm^3). */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Morphology")
	float TotalMoundVolumeMl = 0.0f;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Morphology")
	float LeftMoundVolumeMl = 0.0f;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Morphology")
	float RightMoundVolumeMl = 0.0f;

	/** Outward lateral splay angle (deg) from character ForwardAxis. */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Morphology")
	float BilateralApexSplayAngleDeg = 0.0f;

	/** Continuous nearly-horizontal underside plank span (mm) on double-valued sagittal chains. */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Morphology")
	float BottomFlatPlankSpanMm = 0.0f;

	/** Double-valued vertical overhang drop (cm) from lowest underside tangent up to the tucked IMF crease root. */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Morphology")
	float ImfOverhangDropCm = 0.0f;

	/** Peak anterior projection (cm) from torso midline. */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Morphology")
	float AnteriorProjectionCm = 0.0f;

	/** Clinical upper-pole sagittal fraction UP/(UP+LP) (0..1; natural ~0.45..0.52 vs artificial implant-shelf > 0.58). */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Morphology")
	float UpperPoleFraction = 0.0f;

	/** Peak perpendicular outward bulge (mm) of the upper-pole sagittal contour above the upper-entry-to-apex chord. */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Morphology")
	float UpperPoleShelfBulgeMm = 0.0f;

	/** Horizontal caliper base footprint width of each mound from medial to lateral root (cm, averaged L/R). */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Morphology")
	float BaseFootprintWidthCm = 0.0f;

	/** Ratio of lateral mound root reach to ribcage flank half-width (|LatRoot.X| / RibHalfLat; measures lateral sidewinder coverage). */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Morphology")
	float LateralSidewinderReachRatio = 0.0f;
};

/**
 * Exact 3D triangle-plane anatomical cross-section (arm-free horizontal torso loops + double-valued overhang
 * sagittal meridian chains) and single-session MorphTarget mL volume continuum report.
 */
USTRUCT(BlueprintType)
struct AGENTDATAOPTICSEDITOR_API FADOMorphologyOpticsReport
{
	GENERATED_BODY()

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Morphology")
	bool bPassed = false;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Morphology")
	bool bUsedHardwareRhi = false;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Morphology")
	FString TargetName;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Morphology")
	int32 EvaluatedLod = 0;

	/** Primary failure code (MORPH_OPTICS_INVALID_TARGET, MORPH_OPTICS_NO_TORSO_CONTOUR, MORPH_EXCESSIVE_LATERAL_APEX_SPLAY, MORPH_FLAT_HORIZONTAL_UNDERSIDE_PLANK, MORPH_UPPER_PECTORAL_C1_SLOPE_KINK, MORPH_UPPER_POLE_IMPLANT_SHELF_RATIO, MORPH_SAGITTAL_SKI_RAMP_BEAK, MORPH_INTRA_MOUND_CONCAVE_SADDLE_DENT, MORPH_PERIPHERAL_SIDE_CURVE_DEFLATION, MORPH_TORPEDO_FLAT_SIDE_WALLS, MORPH_CONTINUUM_VOLUME_NON_MONOTONIC, or NONE). */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Morphology")
	FString FailureCode = TEXT("NONE");

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Morphology")
	TArray<FString> FailureCodes;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Morphology")
	int32 ArmExcludedTriangleCount = 0;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Morphology")
	int32 HorizontalLoopSegmentCount = 0;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Morphology")
	int32 LeftSagittalSegmentCount = 0;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Morphology")
	int32 RightSagittalSegmentCount = 0;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Morphology")
	float SliceApexElevationCm = 0.0f;

	/** Outward lateral splay angle (deg) of bilateral mound apices relative to character ForwardAxis (> 38 deg = excessive lateral splay). */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Morphology")
	float BilateralApexSplayAngleDeg = 0.0f;

	/** Peak inward concave dent depth (mm) behind an individual mound's anterior horizontal convex hull (> 2.5 mm = crater/saddle dent). */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Morphology")
	float IntraMoundConcaveDentMm = 0.0f;

	/** Curvature-sign inflection reversals along the lateral torso-to-mound transition arc (catches deflated side-curve ghost halos). */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Morphology")
	int32 PeripheralGhostHaloInflectionCount = 0;

	/** Fraction (0..1) of the lateral mound wall with near-zero planar curvature (> 0.72 = flat torpedo wall). */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Morphology")
	float LateralWallFlatnessRatio = 0.0f;

	/** Longest continuous horizontal underside plank span (mm) on the double-valued sagittal chain (> 28 mm = flat box plank). */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Morphology")
	float BottomFlatPlankSpanMm = 0.0f;

	/** Peak discrete slope kink (deg) along the upper pectoral-to-mound sagittal entry (> 26 deg = C1 pectoral shelf kink). */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Morphology")
	float UpperBoundaryC1KinkDeg = 0.0f;

	/** Minimum sagittal interior included angle (deg) at the mound apex (< 72 deg = pointy ski-ramp beak). */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Morphology")
	float ApexSagittalBeakAngleDeg = 180.0f;

	/** Double-valued vertical overhang drop (cm) from lowest underside tangent back up to the tucked IMF crease root. */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Morphology")
	float ImfOverhangDropCm = 0.0f;

	/** Exterior turn angle (deg) at the tucked IMF sulcus root. */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Morphology")
	float InferolateralImfCornerSharpnessDeg = 0.0f;

	/** Enclosed 3D anterior mound prism volume above the ribcage chest-wall baseline (mL == cm^3; Total = Left + Right). */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Morphology")
	float TotalMoundVolumeMl = 0.0f;

	/** Left single-mound enclosed volume (mL == cm^3). */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Morphology")
	float LeftMoundVolumeMl = 0.0f;

	/** Right single-mound enclosed volume (mL == cm^3). */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Morphology")
	float RightMoundVolumeMl = 0.0f;

	/** Mean single-mound enclosed volume (mL == cm^3; 0.5 * (Left + Right), directly comparable to clinical per-breast mL tiers). */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Morphology")
	float MeanSingleMoundVolumeMl = 0.0f;

	/** Clinical upper-pole sagittal fraction UP/(UP+LP) (0..1; natural ~0.45..0.52 vs artificial implant-shelf > 0.58). */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Morphology")
	float UpperPoleFraction = 0.0f;

	/** Peak perpendicular outward bulge (mm) of the upper-pole sagittal contour above the upper-entry-to-apex straight chord (clinical shelf > 14 mm). */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Morphology")
	float UpperPoleShelfBulgeMm = 0.0f;

	/** Horizontal caliper base footprint width of each mound from medial to lateral root (cm, averaged L/R). */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Morphology")
	float BaseFootprintWidthCm = 0.0f;

	/** Ratio of lateral mound root reach to ribcage flank half-width (|LatRoot.X| / RibHalfLat; ~0.70..0.85 narrow tube vs ~0.95..1.08 anatomical sidewinder wrap). */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Morphology")
	float LateralSidewinderReachRatio = 0.0f;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Morphology")
	bool bContinuumMonotonic = true;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Morphology")
	TArray<FADOMorphContinuumTierSample> ContinuumTiers;

	/** Top morphology/continuum defect offenders sorted by severity. */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Morphology")
	TArray<FADOOpticsVertexOffender> TopOffenders;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Morphology")
	FString DiagnosticStripPngPath;

	/** Machine-readable JSON summary including scalar metrics and topOffenders[]. */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Morphology")
	FString SummaryJson;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Morphology")
	FString SummaryLog;
};

/**
 * Same-woman / same-character 1G anatomical pose-delta biomechanics report (Neutral -> ArmsOverhead or ForwardLean):
 * aligns both states into an invariant upper-ribcage frame and measures torso-local apex lift (mm), anterior gravity
 * pendulation (mm), IMF vertical shift (mm), upper-pole fascia stretch ratio, and bilateral L/R symmetry.
 */
USTRUCT(BlueprintType)
struct AGENTDATAOPTICSEDITOR_API FADOAnatomicalPoseDeltaReport
{
	GENERATED_BODY()

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Morphology")
	bool bPassed = false;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Morphology")
	bool bUsedHardwareRhi = false;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Morphology")
	FString NeutralTargetName;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Morphology")
	FString PosedTargetName;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Morphology")
	FString AppliedPoseDeltaMode = TEXT("Auto");

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Morphology")
	int32 EvaluatedLod = 0;

	/** Primary failure code (POSE_DELTA_INVALID_INPUT, POSE_DELTA_UNREADABLE_GEOMETRY, POSE_DELTA_FROZEN_RIGID_TISSUE, POSE_DELTA_EXCESSIVE_TISSUE_EXPLOSION, POSE_DELTA_BILATERAL_ASYMMETRY, MORPH_OPTICS_DISABLED, or NONE). */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Morphology")
	FString FailureCode = TEXT("NONE");

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Morphology")
	TArray<FString> FailureCodes;

	/** Auto-detected arm elevation delta (deg) between Neutral and Posed states. */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Morphology")
	float DetectedArmRaiseDeltaDeg = 0.0f;

	/** Auto-detected forward torso pitch delta (deg) between Neutral and Posed states. */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Morphology")
	float DetectedTorsoPitchDeltaDeg = 0.0f;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Morphology")
	float EvaluatedPosedTimeSec = 0.0f;

	/** Torso-local vertical apex shift (+ = upward pectoral-fascia lift on ArmsOverhead, - = downward drop; mm). */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Morphology")
	float LeftApexLiftMm = 0.0f;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Morphology")
	float RightApexLiftMm = 0.0f;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Morphology")
	float MeanApexLiftMm = 0.0f;

	/** Torso-local anterior apex pendulation off ribcage (+ = forward gravity hang on ForwardLean; mm). */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Morphology")
	float LeftApexAnteriorPendulationMm = 0.0f;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Morphology")
	float RightApexAnteriorPendulationMm = 0.0f;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Morphology")
	float MeanApexAnteriorPendulationMm = 0.0f;

	/** Torso-local outward lateral apex shift (+ = outward lateral migration; mm). */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Morphology")
	float LeftApexLateralShiftMm = 0.0f;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Morphology")
	float RightApexLateralShiftMm = 0.0f;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Morphology")
	float MeanApexLateralShiftMm = 0.0f;

	/** Mean 3D torso-local apex displacement magnitude between Neutral and Posed (mm). */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Morphology")
	float MeanApexTotalShiftMm = 0.0f;

	/** Mean vertical shift of the tucked IMF crease along torso UpAxis (mm). */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Morphology")
	float MeanImfVerticalShiftMm = 0.0f;

	/** Upper-pole sagittal arc stretch ratio (Posed / Neutral; > 1.0 = pectoral fascia / tail-of-Spence stretch). */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Morphology")
	float UpperPoleStretchRatio = 1.0f;

	/** Bilateral L/R asymmetry in 3D apex displacement magnitude (mm). */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Morphology")
	float BilateralApexShiftAsymmetryMm = 0.0f;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Morphology")
	TArray<FADOOpticsVertexOffender> TopOffenders;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Morphology")
	FString DiagnosticStripPngPath;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Morphology")
	FString SummaryJson;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Morphology")
	FString SummaryLog;
};

/** What a set of morph targets does to one region of the surface at one size. Offsets are from the marker, or from the highest point without one; + is outward or up. */
USTRUCT(BlueprintType)
struct AGENTDATAOPTICSEDITOR_API FADOShapeRegionSample
{
	GENERATED_BODY()

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Morphology")
	FString TierLabel;

	/** "left", "right" or "middle" (character side). */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Morphology")
	FString Side;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Morphology")
	float VolumeMl = 0.0f;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Morphology")
	float DepthCm = 0.0f;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Morphology")
	float InnerReachCm = 0.0f;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Morphology")
	float OuterReachCm = 0.0f;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Morphology")
	float UpperReachCm = 0.0f;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Morphology")
	float LowerReachCm = 0.0f;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Morphology")
	float OuterVolumeShare = 0.0f;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Morphology")
	float UpperVolumeShare = 0.0f;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Morphology")
	float FacingOutwardDeg = 0.0f;

	/** Highest point along the facing direction, with the marker's own relief bridged. */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Morphology")
	float TopOffsetOutCm = 0.0f;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Morphology")
	float TopOffsetUpCm = 0.0f;

	/** Middle of the front half of the form: shows mass sitting to one side even when the highest point lines up. */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Morphology")
	float FrontHalfOffsetOutCm = 0.0f;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Morphology")
	float FrontHalfOffsetUpCm = 0.0f;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Morphology")
	float LowerFoldDeg = 0.0f;

	/** How far the lowest point of the form lies below the fold it hides; 0 when it does not hang. */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Morphology")
	float HangCm = 0.0f;

	/** Height and width, seen from the front, of the part that stands out more than half the full depth. */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Morphology")
	float RaisedHeightCm = 0.0f;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Morphology")
	float RaisedWidthCm = 0.0f;

	/** Sharpest outward turn over 1 cm that the morph adds to skin in view. */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Morphology")
	float SharpBendDeg = 0.0f;

	/** The same inward, away from the fold under the form. */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Morphology")
	float CreaseDeg = 0.0f;

	/** Mesh faces turned over against the skin around them, away from that fold. */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Morphology")
	int32 FoldedFaces = 0;

	/** True when a fold was found below the form. Without one the next five are 0 and mean nothing. */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Morphology")
	bool bHasFold = false;

	/** Height of the fold at its inner and outer end against its middle; below 0 it drops toward that end. */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Morphology")
	float FoldInnerEndCm = 0.0f;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Morphology")
	float FoldOuterEndCm = 0.0f;

	/** How far the fold falls to its inner end from the highest place on the way there. */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Morphology")
	float FoldInnerDropCm = 0.0f;

	/** The opening behind a hanging part: how high it reaches above the lowest skin, and its usual width halfway up. */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Morphology")
	float ChannelDepthCm = 0.0f;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Morphology")
	float ChannelGapMm = 0.0f;

	/** True for a pair with folds: then BridgeCm is how far the skin between the two stands off the reference, level with the folds. */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Morphology")
	bool bHasBridge = false;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Morphology")
	float BridgeCm = 0.0f;

	/** How far the skin tilts where the morph stops, away from the lower side. */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Morphology")
	float EdgeSlopeDeg = 0.0f;

	/** Share of directions (0..1) in which a raised shelf shows inside the region. */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Morphology")
	float InnerLedgeShare = 0.0f;

	/** The shape in words, including level and upright outlines. */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Morphology")
	TArray<FString> Sentences;
};

/** A place worth looking at, with what to expect there. Not a pass or fail. */
USTRUCT(BlueprintType)
struct AGENTDATAOPTICSEDITOR_API FADOShapeNote
{
	GENERATED_BODY()

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Morphology")
	FString Code;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Morphology")
	FString TierLabel;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Morphology")
	FString Side;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Morphology")
	FString Text;
};

/** Morph shapes described in numbers and sentences, without rendering anything. */
USTRUCT(BlueprintType)
struct AGENTDATAOPTICSEDITOR_API FADOShapeDescriptionReport
{
	GENERATED_BODY()

	/** True when the shape could be measured. Notes never make it false. */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Morphology")
	bool bPassed = false;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Morphology")
	FString TargetName;

	/** SHAPE_INVALID_TARGET, SHAPE_NO_TIERS, SHAPE_TOPOLOGY_MISMATCH, SHAPE_MARKER_NOT_FOUND, SHAPE_NOTHING_MOVES, MORPH_OPTICS_DISABLED, or NONE. */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Morphology")
	FString FailureCode = TEXT("NONE");

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Morphology")
	TArray<FADOShapeRegionSample> Regions;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Morphology")
	TArray<FADOShapeNote> Notes;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Morphology")
	TArray<FString> Growth;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Morphology")
	TArray<FString> ChangesFromEarlier;

	/** Everything above as readable text. Start here. */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Morphology")
	FString Description;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Morphology")
	FString SummaryJson;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Morphology")
	FString SummaryLog;
};

/** Per-zone bare-skin color, HSV chroma, roughness, and micro-normal summary. */
USTRUCT(BlueprintType)
struct AGENTDATAOPTICSEDITOR_API FADOBareSkinZoneMetric
{
	GENERATED_BODY()

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|BareSkin")
	FString ZoneName;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|BareSkin")
	int32 SampleCount = 0;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|BareSkin")
	float MeanLinearLuminance = 0.0f;

	/** Perceptual sRGB HSV saturation (0..1; chromatic human skin ~0.35..0.72 vs baked grey underwear ~0.00..0.08). */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|BareSkin")
	float MeanHsvChroma = 0.0f;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|BareSkin")
	float MeanRoughness = -1.0f;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|BareSkin")
	float MicroNormalRoughnessDeg = 0.0f;
};

/**
 * Character bare-skin & texture purity audit report (catches baked MetaHuman grey underwear albedo,
 * baked tank-top/bra/waistband normal & SRMF roughness impressions, active Underwear_Mask / Use Body Hider
 * parameters, and localized 8x8 sub-zone micro-normal stucco hotspots).
 */
USTRUCT(BlueprintType)
struct AGENTDATAOPTICSEDITOR_API FADOBareSkinOpticsReport
{
	GENERATED_BODY()

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|BareSkin")
	bool bPassed = false;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|BareSkin")
	bool bUsedHardwareRhi = false;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|BareSkin")
	FString TargetName;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|BareSkin")
	int32 InspectedSkinComponentCount = 0;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|BareSkin")
	int32 InspectedMaterialSlotCount = 0;

	/** Primary failure code (BARE_SKIN_INVALID_TARGET, WORLD_GRID_FALLBACK_MATERIAL, SKIN_ACTIVE_UNDERWEAR_MASK_OR_BODY_HIDER, SKIN_BAKED_GREY_UNDERWEAR_ALBEDO, SKIN_BAKED_GARMENT_NORMAL_OR_ROUGHNESS_IMPRESSION, SKIN_LOCALIZED_NORMAL_STUCCO_HOTSPOT, or NONE). */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|BareSkin")
	FString FailureCode = TEXT("NONE");

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|BareSkin")
	TArray<FString> FailureCodes;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|BareSkin")
	TArray<FString> ActiveUnderwearOrBodyHiderParams;

	/** Reference bare-skin HSV saturation (0..1) across UpperChestShoulders, UpperThighs, and UnderbustMidriff. */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|BareSkin")
	float ReferenceSkinChroma = 0.0f;

	/** PelvisGroinGlutes HSV saturation (0..1). */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|BareSkin")
	float PelvisZoneChroma = 0.0f;

	/** Ratio PelvisZoneChroma / ReferenceSkinChroma (< 0.48 on chromatic skin indicates baked grey underwear shorts). */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|BareSkin")
	float PelvisToSkinChromaRatio = 1.0f;

	/** Linear RGB Euclidean color jump between PelvisGroinGlutes and reference bare skin. */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|BareSkin")
	float PelvisToSkinAlbedoDelta = 0.0f;

	/** Peak residual shading-normal ridge step (deg) across smooth-geometry waistband, bra-band, or brief-leg horizons. */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|BareSkin")
	float MaxGarmentHorizonNormalStepDeg = 0.0f;

	/** Peak linear Roughness step (0..1) across smooth-geometry waistband, bra-band, or brief-leg horizons. */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|BareSkin")
	float MaxGarmentHorizonRoughnessStep = 0.0f;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|BareSkin")
	FString WorstGarmentImpressionHorizon;

	/** Median sub-zone micro-normal roughness (deg) across all bare-skin sub-patches. */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|BareSkin")
	float MedianSubZoneNormalRoughnessDeg = 0.0f;

	/** Peak localized sub-zone micro-normal stucco roughness (deg) across 8x8 anatomical sub-patches. */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|BareSkin")
	float MaxSubZoneNormalStuccoDeg = 0.0f;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|BareSkin")
	FString WorstStuccoSubZoneLabel;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|BareSkin")
	TArray<FADOBareSkinZoneMetric> ZoneMetrics;

	/** Top bare-skin / baked-underwear / horizon-seam / stucco offenders sorted by severity. */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|BareSkin")
	TArray<FADOOpticsVertexOffender> TopOffenders;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|BareSkin")
	FString DiagnosticStripPngPath;

	/** Machine-readable JSON summary including scalar metrics and topOffenders[]. */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|BareSkin")
	FString SummaryJson;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|BareSkin")
	FString SummaryLog;
};

/**
 * Dual-state (State A <-> State B) transitional garment / body-glove macro conformity &
 * Panel-4 "Digital Sheer X-Ray" cutaway report.
 */
USTRUCT(BlueprintType)
struct AGENTDATAOPTICSEDITOR_API FADOBodyGloveOpticsReport
{
	GENERATED_BODY()

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|BodyGlove")
	bool bPassed = false;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|BodyGlove")
	bool bUsedHardwareRhi = false;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|BodyGlove")
	FString BodyTargetName;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|BodyGlove")
	FString GarmentTargetName;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|BodyGlove")
	FVector EvaluatedApexWorld = FVector::ZeroVector;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|BodyGlove")
	float DetectedApexRadiusCm = 0.0f;

	/** Primary failure code (CONFORM_INVALID_INPUT, CONFORM_RADIAL_SLACK_WEDGE_BUNCHING, CONFORM_APEX_TIP_AIR_POCKET_OR_LEDGE, CONFORM_BOTTLE_CAP_CROWN_PLATEAU, CONFORM_COARSE_ORIGAMI_APEX_FACETING, CONFORM_VACUUM_BUTTON_BASE_UNDERCUT, CONFORM_UNROTATED_SHADING_NORMALS, CONFORM_MORPH_LOD_REMAP_COLLAPSE, CONFORM_PIGMENT_TO_SULCUS_DRIFT, or NONE). */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|BodyGlove")
	FString FailureCode = TEXT("NONE");

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|BodyGlove")
	TArray<FString> FailureCodes;

	/** State A -> State B peak 3D apex relief gain (mm). */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|BodyGlove")
	float StateBApexReliefGainMm = 0.0f;

	/** Circumferential radial slack-wedge wave count around the annular apex skirt. */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|BodyGlove")
	int32 RadialSlackWedgeWaveCount = 0;

	/** Peak circumferential radial slack-wedge oscillation amplitude (mm). */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|BodyGlove")
	float MaxRadialSlackAmplitudeMm = 0.0f;

	/** Signed 3D garment-to-body gap (mm) at the apex tip (> MaxAllowedTipAirPocketMm = floating tent air-pocket; < -0.50 mm = tip poke). */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|BodyGlove")
	float TipAirPocketGapMm = 0.0f;

	/** Medial/peripheral overhang tenting ledge slope divergence (deg) from underlying body tangent. */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|BodyGlove")
	float MedialOverhangLedgeSlopeDeg = 0.0f;

	/** Area fraction (0..1) of apex-crown triangles flattened within 6 deg of the apex normal (> 0.68 = bottle-cap plateau). */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|BodyGlove")
	float CrownPlateauFlatnessRatio = 0.0f;

	/** Distinct welded triangle edges spanning across the elevated apex dome (< 4 on >= 3 mm relief = coarse origami faceting). */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|BodyGlove")
	int32 ApexSpanningEdgeCount = 0;

	/** Peak transition-wall inward turn angle (deg) from apex normal (> 75 deg = vacuum-button base undercut). */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|BodyGlove")
	float MaxBaseUndercutAngleDeg = 0.0f;

	/** 3D geometric triangle normal tilt gain (deg) from State A to State B. */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|BodyGlove")
	float GeometricSlopeGainDeg = 0.0f;

	/** GPU/vertex shading-normal tilt gain (deg) from State A to State B. */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|BodyGlove")
	float ShadingNormalTiltGainDeg = 0.0f;

	/** Ratio ShadingNormalTiltGainDeg / GeometricSlopeGainDeg (< 0.25 on >= 8 deg slope gain = unrotated LBS shading normals). */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|BodyGlove")
	float NormalToGeoTiltGainRatio = 1.0f;

	/** Count of higher LODs (LOD 1..N-1) whose MorphLODModels lost all deltas or exploded > 3.5x LOD0 peak delta. */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|BodyGlove")
	int32 CollapsedOrExplodedMorphLodCount = 0;

	/** Radial drift (mm) between unlit BaseColor pigment transition ring and 3D sulcus curvature ring (-1 when no pigment contrast ring exists). */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|BodyGlove")
	float PigmentToSulcusDriftMm = -1.0f;

	/** Top macro conformity offenders sorted by severity. */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|BodyGlove")
	TArray<FADOOpticsVertexOffender> TopOffenders;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|BodyGlove")
	FString DiagnosticStripPngPath;

	/** Machine-readable JSON summary including scalar metrics and topOffenders[]. */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|BodyGlove")
	FString SummaryJson;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|BodyGlove")
	FString SummaryLog;
};

/**
 * AnimBlueprint, linked-graph CDO zero-pin clobber, USkeleton retarget-mode corrective starvation,
 * RBF/UPoseAsset synthetic ROM liveness, limb twist counter-rotation, and shoulder-girdle plunge report.
 */
USTRUCT(BlueprintType)
struct AGENTDATAOPTICSEDITOR_API FADOAnimPipelineOpticsReport
{
	GENERATED_BODY()

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|AnimPipeline")
	bool bPassed = false;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|AnimPipeline")
	FString TargetName;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|AnimPipeline")
	FString MainAnimClassName;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|AnimPipeline")
	FString PostProcessAnimClassName;

	/** Primary failure code (ANIM_PIPELINE_INVALID_TARGET, ANIM_POSTPROCESS_SKELETON_MISMATCH, ANIM_LINKED_GRAPH_CDO_ZERO_PIN_CLOBBER, ANIM_SKELETON_RETARGET_STARVES_CORRECTIVE_TRANSLATION, ANIM_CORRECTIVE_RBF_OR_POSE_DEAD_IN_ROM, ANIM_TWIST_BONE_COUNTER_ROTATION_COLLAPSE, ANIM_SHOULDER_GIRDLE_PLUNGE_OR_PEC_SKEW, or NONE). */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|AnimPipeline")
	FString FailureCode = TEXT("NONE");

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|AnimPipeline")
	TArray<FString> FailureCodes;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|AnimPipeline")
	bool bHasMainAnimInstance = false;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|AnimPipeline")
	bool bHasPostProcessAnimBlueprint = false;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|AnimPipeline")
	bool bPostProcessInstanceActive = false;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|AnimPipeline")
	bool bPostProcessSkeletonMismatch = false;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|AnimPipeline")
	int32 InspectedAnimNodeCount = 0;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|AnimPipeline")
	int32 InspectedLinkedGraphNodeCount = 0;

	/** Count of exposed FAnimNode_CustomProperty / FAnimNode_LinkedAnimGraph pins where UE 5.9 zero-defaulted a non-zero sub-instance CDO default. */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|AnimPipeline")
	int32 ClobberedLinkedGraphPinCount = 0;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|AnimPipeline")
	TArray<FString> ClobberedLinkedGraphPins;

	/** Corrective/helper bones using EBoneTranslationRetargetingMode::Skeleton (which strips all PoseAsset/additive translations). */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|AnimPipeline")
	int32 StarvedSkeletonRetargetBoneCount = 0;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|AnimPipeline")
	TArray<FString> StarvedSkeletonRetargetBoneNames;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|AnimPipeline")
	int32 DiscoveredPoseAssetCount = 0;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|AnimPipeline")
	int32 TotalCorrectivePoseCount = 0;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|AnimPipeline")
	int32 ActiveCorrectivePoseCountInRom = 0;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|AnimPipeline")
	float MaxCorrectiveRomDisplacementMm = 0.0f;

	/** Peak axial twist counter-rotation jump (deg) across upperarm/lowerarm/thigh/calf twist chains. */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|AnimPipeline")
	float MaxTwistBoneCounterRotDeg = 0.0f;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|AnimPipeline")
	FString WorstTwistBonePair;

	/** Downward shoulder-girdle / glenohumeral pivot plunge (mm) below neck_01 relative to bind RefSkeleton ("giraffe neck" even when NeckSegmentLengthRatio == 1.00x). */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|AnimPipeline")
	float ShoulderGirdleVerticalPlungeMm = 0.0f;

	/** ShoulderGirdleVerticalPlunge normalized by torso spine length (0..1; > 0.045 = > 4.5% torso plunge). */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|AnimPipeline")
	float ShoulderGirdlePlungeTorsoRatio = 0.0f;

	/** Live neck_01->head segment length divided by RefSkeleton bind length (1.0 = exact bind length). */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|AnimPipeline")
	float NeckSegmentLengthRatio = 1.0f;

	/** Bilateral left/right pectoral helper mirror asymmetry (mm) in symmetric girdle poses. */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|AnimPipeline")
	float BilateralPecAsymmetryMm = 0.0f;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|AnimPipeline")
	FString DiagnosticStripPngPath;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|AnimPipeline")
	FString SummaryLog;
};

/**
 * Single-mesh intra-component self-penetration (auxiliary dangling bone-chains, embedded cloth sections,
 * and live double-wall inner-lining bleed) plus 120 Hz soft-tissue temporal dynamics report.
 */
USTRUCT(BlueprintType)
struct AGENTDATAOPTICSEDITOR_API FADOIntraMeshDynamicsReport
{
	GENERATED_BODY()

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|IntraMeshDynamics")
	bool bPassed = false;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|IntraMeshDynamics")
	bool bUsedHardwareRhi = false;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|IntraMeshDynamics")
	FString TargetName;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|IntraMeshDynamics")
	int32 EvaluatedLod = 0;

	/** Primary failure code (INTRAMESH_INVALID_TARGET, INTRAMESH_UNREADABLE_MESH, INTRAMESH_AUX_CHAIN_BODY_PENETRATION, INTRAMESH_EMBEDDED_CLOTH_BODY_PENETRATION, INTRAMESH_DOUBLE_WALL_INNER_LINING_BLEED, TISSUE_EXCURSION_EXCEEDS_ANATOMICAL_RELIEF, TISSUE_UNDERDAMPED_OSCILLATION_JIGGLE, TISSUE_BLISTER_SHEAR_CORE_DECOHESION, TISSUE_FLUSH_PANEL_FLAPPING, or NONE). */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|IntraMeshDynamics")
	FString FailureCode = TEXT("NONE");

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|IntraMeshDynamics")
	TArray<FString> FailureCodes;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|IntraMeshDynamics")
	int32 CoreBodyVertexCount = 0;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|IntraMeshDynamics")
	int32 AuxiliaryChainVertexCount = 0;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|IntraMeshDynamics")
	int32 AuxiliaryChainBoneCount = 0;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|IntraMeshDynamics")
	TArray<FString> DetectedAuxiliaryRootBones;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|IntraMeshDynamics")
	int32 EmbeddedClothSectionCount = 0;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|IntraMeshDynamics")
	int32 PairedDoubleWallVertexCount = 0;

	/** Auxiliary dangling bone-chain vertices stabbing inside the Core Body Hull. */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|IntraMeshDynamics")
	int32 AuxChainPenetratingVertexCount = 0;

	/** Peak inward penetration depth (mm) of auxiliary bone-chain vertices into the Core Body Hull. */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|IntraMeshDynamics")
	float MaxAuxChainPenetrationMm = 0.0f;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|IntraMeshDynamics")
	FString WorstAuxChainBoneName;

	/** Single-mesh embedded Chaos Cloth vertices clipping inside non-cloth Core Body sections. */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|IntraMeshDynamics")
	int32 EmbeddedClothPenetratingVertexCount = 0;

	/** Peak inward penetration depth (mm) of embedded cloth section vertices into Core Body sections. */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|IntraMeshDynamics")
	float MaxEmbeddedClothPenetrationMm = 0.0f;

	/** Inner-lining vertices bleeding outward past paired outer-shell triangles on double-walled sections. */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|IntraMeshDynamics")
	int32 DoubleWallBleedVertexCount = 0;

	/** Peak outward inner-lining bleed distance (mm) past the outer garment shell. */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|IntraMeshDynamics")
	float MaxDoubleWallBleedMm = 0.0f;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|IntraMeshDynamics")
	int32 EvaluatedTemporalFrames = 0;

	/** Peak parent-structural-bone-local soft-tissue excursion (mm) across the 120 Hz temporal sweep. */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|IntraMeshDynamics")
	float PeakParentLocalExcursionMm = 0.0f;

	/** Measured local anatomical rest-pose relief (mm) of the soft-tissue dome above its structural base ring. */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|IntraMeshDynamics")
	float MeasuredAnatomicalRestReliefMm = 0.0f;

	/** Ratio PeakParentLocalExcursionMm / MeasuredAnatomicalRestReliefMm (> 0.85 = exaggerated tissue excursion). */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|IntraMeshDynamics")
	float ExcursionToRestReliefRatio = 0.0f;

	/** Full post-impulse back-and-forth oscillation ring cycles observed at 120 Hz. */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|IntraMeshDynamics")
	int32 PostImpulseRingCycles = 0;

	/** Estimated logarithmic-decrement damping ratio zeta (0..1; < 0.18 with >= 3 cycles = underdamped jello ringing). */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|IntraMeshDynamics")
	float EstimatedDampingRatioZeta = 1.0f;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|IntraMeshDynamics")
	float IdleRespiratoryFrequencyHz = 0.0f;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|IntraMeshDynamics")
	float IdleHeaveAmplitudeMm = 0.0f;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|IntraMeshDynamics")
	float CoreToPeripheryCohesionRatio = 1.0f;

	/** Peak angular blister shear (deg) between tissue core displacement and pinned/lagging peripheral ring (> 42 deg = blister bulb shear). */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|IntraMeshDynamics")
	float MaxPeripheralBlisterShearDeg = 0.0f;

	/** Peak dynamic outward separation (mm) of flush single-mesh garment panels from the underlying body core. */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|IntraMeshDynamics")
	float MaxFlushGarmentPanelFlapMm = 0.0f;

	/** Top intra-mesh penetration, double-wall bleed, and soft-tissue dynamics offenders sorted by severity. */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|IntraMeshDynamics")
	TArray<FADOOpticsVertexOffender> TopOffenders;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|IntraMeshDynamics")
	FString DiagnosticStripPngPath;

	/** Machine-readable JSON summary including scalar metrics and topOffenders[]. */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|IntraMeshDynamics")
	FString SummaryJson;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|IntraMeshDynamics")
	FString SummaryLog;
};

/**
 * PIE lifecycle, dirty /Game/ package sync, stale cached verification artifact timestamp,
 * non-idempotent duplicate rigging, modular follower LeaderPoseComponent sync, and AController input-lock report.
 */
USTRUCT(BlueprintType)
struct AGENTDATAOPTICSEDITOR_API FADOPieLifecycleReadinessReport
{
	GENERATED_BODY()

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|PieReadiness")
	bool bPassed = false;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|PieReadiness")
	FString TargetScopeName;

	/** Primary failure code (PIE_SYNC_INVALID_WORLD_OR_TARGET, PIE_DIRTY_UNSAVED_GAME_PACKAGES, PIE_STALE_VERIFICATION_ARTIFACTS, PIE_NON_IDEMPOTENT_DUPLICATE_RIG_ARTIFACTS, PIE_FOLLOWER_MISSING_LEADER_POSE_SYNC, PIE_CONTROLLER_INPUT_LOCK_LEAK, or NONE). */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|PieReadiness")
	FString FailureCode = TEXT("NONE");

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|PieReadiness")
	TArray<FString> FailureCodes;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|PieReadiness")
	int32 InspectedActorCount = 0;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|PieReadiness")
	int32 InspectedGamePackageCount = 0;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|PieReadiness")
	int32 DirtyUnsavedPackageCount = 0;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|PieReadiness")
	TArray<FString> DirtyUnsavedPackageNames;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|PieReadiness")
	int32 StaleVerificationFileCount = 0;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|PieReadiness")
	TArray<FString> StaleVerificationFiles;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|PieReadiness")
	int32 DuplicateRigArtifactCount = 0;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|PieReadiness")
	TArray<FString> DuplicateRigArtifacts;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|PieReadiness")
	int32 UnsyncedFollowerComponentCount = 0;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|PieReadiness")
	TArray<FString> UnsyncedFollowerComponents;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|PieReadiness")
	int32 LockedInputControllerCount = 0;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|PieReadiness")
	TArray<FString> ControllerInputWarnings;

	/** Machine-readable JSON summary of PIE lifecycle, package sync, and follower readiness checks. */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|PieReadiness")
	FString SummaryJson;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|PieReadiness")
	FString SummaryLog;
};

// =============================================================================
// Dynamic Morph-Expansion vs Chaos Cloth MaxDistance / Tether / Transient Optics
// =============================================================================

USTRUCT(BlueprintType)
struct AGENTDATAOPTICSEDITOR_API FADOMorphTransientTrajectorySample
{
	GENERATED_BODY()

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|ClothMorphTransient")
	float TimeSec = 0.0f;

	/** Outward projection (cm) of the morphed body skin apex along character ForwardAxis. */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|ClothMorphTransient")
	float MorphedSkinApexProjCm = 0.0f;

	/** Outward projection (cm) of AnimPos + OutwardNormal * MaxDistance over the apex region. */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|ClothMorphTransient")
	float MaxDistanceHorizonProjCm = 0.0f;

	/** Live simulated cloth frontmost apex projection (cm) at TimeSec. */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|ClothMorphTransient")
	float ClothFrontProjCm = 0.0f;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|ClothMorphTransient")
	int32 PokeVertexCount = 0;
};

USTRUCT(BlueprintType)
struct AGENTDATAOPTICSEDITOR_API FADOClothMorphTransientReport
{
	GENERATED_BODY()

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|ClothMorphTransient")
	bool bPassed = false;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|ClothMorphTransient")
	bool bUsedHardwareRhi = false;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|ClothMorphTransient")
	bool bRanLiveTransientSimulation = false;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|ClothMorphTransient")
	bool bUsedGpuVramCheckpoints = false;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|ClothMorphTransient")
	FString BodyTargetName;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|ClothMorphTransient")
	FString ClothTargetName;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|ClothMorphTransient")
	FString EvaluatedMorphName;

	/** Primary failure code (CLOTH_MORPH_INVALID_INPUT, CLOTH_MORPH_NO_CLOTH_DATA, CLOTH_MAXDISTANCE_BEHIND_EXPANDED_COLLIDER_CENTER, CLOTH_MAXDISTANCE_CHOKES_MORPH_EXPANSION, CLOTH_TETHER_CHOKES_MORPH_EXPANSION, CLOTH_COLLIDER_RAMP_TUNNELING_SPEED, CLOTH_MORPH_TRANSIENT_EARLY_POKE, CLOTH_MORPH_SETTLED_POKE_OR_CRATER, CLOTH_MORPH_DISABLED, or NONE). */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|ClothMorphTransient")
	FString FailureCode = TEXT("NONE");

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|ClothMorphTransient")
	TArray<FString> FailureCodes;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|ClothMorphTransient")
	int32 EvaluatedLod = 0;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|ClothMorphTransient")
	int32 ExpandingRegionClothVertexCount = 0;

	/** Peak outward skin surface expansion from Base state to Target morphed state (mm). */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|ClothMorphTransient")
	float PeakMorphOutwardExpansionMm = 0.0f;

	/** Reflected or fallback Chaos Cloth CollisionThickness (cm). */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|ClothMorphTransient")
	float EffectiveCollisionThicknessCm = 0.5f;

	/** Dynamic cloth particles whose AnimPos + MaxDistance horizon sits behind an expanded collider primitive's center/axis (180-deg inward normal flip -> square volcano crater). */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|ClothMorphTransient")
	int32 SphereCenterInversionVertexCount = 0;

	/** Cloth particles over the expanding region whose AnimPos + MaxDistance horizon cannot reach the expanded skin/collider front. */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|ClothMorphTransient")
	int32 MaxDistanceSkinChokeVertexCount = 0;

	/** Worst shortfall (mm) by which AnimPos + MaxDistance falls behind ExpandedSkin + CollisionThickness (> 0 = choked). */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|ClothMorphTransient")
	float WorstMaxDistanceShortfallMm = 0.0f;

	/** Recommended minimum MaxDistance (cm) over the expanding region so cloth clears expanded skin and collider thickness. */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|ClothMorphTransient")
	float RecommendedMinMaxDistanceCm = 0.0f;

	/** Required 3D meridian surface / tether over-apex arc expansion ratio (>= 1.0). */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|ClothMorphTransient")
	float RequiredMeridianArcRatio = 1.0f;

	/** Maximum effective TetherScale available over the expanding region (1.0 = zero extra slack). */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|ClothMorphTransient")
	float AvailableTetherScaleMax = 1.0f;

	/** Minimum ramp substeps required so per-substep outward surface advance stays <= 0.90 * EffectiveCollisionThicknessCm. */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|ClothMorphTransient")
	int32 MinRequiredAntiTunnelSubsteps = 1;

	/** Per-substep outward surface advance (cm) when ColliderRampSubsteps > 0. */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|ClothMorphTransient")
	float EvaluatedSurfaceStepPerSubstepCm = 0.0f;

	/** Early-transient (default 83 ms) poke-through vertex count & worst depth (mm). */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|ClothMorphTransient")
	int32 EarlyTransientPokeVertexCount = 0;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|ClothMorphTransient")
	float EarlyWorstPokeDepthMm = 0.0f;

	/** Settled (default 1.2 s) poke-through vertex count, worst depth (mm), and concave volcano-crater vertex count. */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|ClothMorphTransient")
	int32 SettledPokeVertexCount = 0;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|ClothMorphTransient")
	float SettledWorstPokeDepthMm = 0.0f;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|ClothMorphTransient")
	int32 SettledCraterInversionVertexCount = 0;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|ClothMorphTransient")
	TArray<FADOMorphTransientTrajectorySample> TrajectorySamples;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|ClothMorphTransient")
	FString DiagnosticStripPngPath;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|ClothMorphTransient")
	FString SummaryJson;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|ClothMorphTransient")
	FString SummaryLog;
};

// =============================================================================
// Multi-Stride Continuous Walk Hem Ratchet, Floor-Sag & Lower-Leg Wrap Optics
// =============================================================================

USTRUCT(BlueprintType)
struct AGENTDATAOPTICSEDITOR_API FADOStrideRatchetCheckpointSample
{
	GENERATED_BODY()

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|StrideRatchet")
	float TimeSec = 0.0f;

	/** Pelvis-bob-compensated hem mean elevation above detected floor plane (cm). */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|StrideRatchet")
	float PelvisCompensatedHemMeanZCm = 0.0f;

	/** Pelvis-bob-compensated anterior-sector (Fwd > 0) hem mean elevation above detected floor plane (cm). */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|StrideRatchet")
	float PelvisCompensatedAnteriorHemZCm = 0.0f;

	/** Peak outward anterior waist-pouch bulge observed at this walk checkpoint (mm). */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|StrideRatchet")
	float WaistPouchBulgeMm = 0.0f;

	/** Raw 5th-percentile lowest hem elevation above detected floor plane (cm; < 0 = sagged below floor into foot path). */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|StrideRatchet")
	float RawHemP05AboveFloorCm = 0.0f;

	/** Lateral opening width of the lower hem loop (cm). */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|StrideRatchet")
	float HemLateralWidthCm = 0.0f;

	/** Ratio of current HemLateralWidthCm to settled baseline width. */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|StrideRatchet")
	float BellWidthRetentionRatio = 1.0f;

	/** Peak azimuthal wrap fraction (0..1 across 12 sectors) around left or right lower shin. */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|StrideRatchet")
	float PeakShinWrapArcFraction = 0.0f;

	/** Lower-leg / dorsal-instep body skin vertices protruding outside the enclosing skirt bell above hem height. */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|StrideRatchet")
	int32 LowerLegTunnelingVertexCount = 0;
};

USTRUCT(BlueprintType)
struct AGENTDATAOPTICSEDITOR_API FADOStrideRatchetOpticsReport
{
	GENERATED_BODY()

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|StrideRatchet")
	bool bPassed = false;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|StrideRatchet")
	bool bUsedHardwareRhi = false;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|StrideRatchet")
	bool bSteppedLiveClothSimulation = false;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|StrideRatchet")
	bool bUsedGpuVramCheckpoints = false;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|StrideRatchet")
	bool bUsedPieHitchProfile = false;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|StrideRatchet")
	bool bDetectedBifurcatedTrousers = false;

	/** True when the whole running game was stepped, instead of only the body and garment. */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|StrideRatchet")
	bool bSteppedRealPlay = false;

	/** Whole game frames stepped, and how many of them had the garment off screen (games may simulate it more cheaply there). */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|StrideRatchet")
	int32 PlayFrameCount = 0;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|StrideRatchet")
	int32 PlayOffCameraFrameCount = 0;

	/** Frames in which game code replaced or moved the requested clip (any trips PLAY_MOTION_OVERRIDDEN). */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|StrideRatchet")
	int32 PlayMotionMismatchFrameCount = 0;

	/** Anything that limits how far a real Play result can be trusted (empty when nothing does). */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|StrideRatchet")
	FString PlayNote;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|StrideRatchet")
	FString BodyTargetName;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|StrideRatchet")
	FString GarmentTargetName;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|StrideRatchet")
	FString AnimationName;

	/** Primary failure code (STRIDE_RATCHET_INVALID_INPUT, STRIDE_RATCHET_UNREADABLE_GEOMETRY, GARMENT_HEM_FLOOR_SAG_STEP_OVER, GARMENT_STRIDE_HEM_RIDEUP_RATCHET, GARMENT_HEM_GIRTH_TOO_NARROW_FOR_STRIDE, GARMENT_LOWER_LEG_WRAP_COLLAPSE, GARMENT_BODY_POKE_THROUGH, CLOTH_BUCKLED_OR_FOLDED, PLAY_STOPPED_EARLY, PLAY_MOTION_OVERRIDDEN, STRIDE_RATCHET_DISABLED, or NONE). */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|StrideRatchet")
	FString FailureCode = TEXT("NONE");

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|StrideRatchet")
	TArray<FString> FailureCodes;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|StrideRatchet")
	int32 EvaluatedCheckpointCount = 0;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|StrideRatchet")
	int32 TotalSimulatedSubsteps = 0;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|StrideRatchet")
	float DetectedFloorZCm = 0.0f;

	/** Gravity-settled baseline hem mean elevation above floor (cm) and lateral bell width (cm) at t = 0. */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|StrideRatchet")
	float BaselineHemMeanAboveFloorCm = 0.0f;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|StrideRatchet")
	float BaselineHemLateralWidthCm = 0.0f;

	/** Late-walk cycle trough-to-baseline irreversible upward hem ratchet rise (mm; periodic stride kicks returning to ankle score ~0 mm). */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|StrideRatchet")
	float NetHemRatchetRiseMm = 0.0f;

	/** Late-walk anterior-sector (front knee-snag) irreversible upward hem ratchet rise (mm). */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|StrideRatchet")
	float AnteriorSectorNetHemRiseMm = 0.0f;

	/** Measured closed-skirt hem loop circumference (cm). */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|StrideRatchet")
	float MeasuredHemCircumferenceCm = 0.0f;

	/** Peak knee-to-knee stride separation (cm) across walk checkpoints. */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|StrideRatchet")
	float PeakKneeStrideSepCm = 0.0f;

	/** Peak ankle-to-ankle stride separation (cm) across walk checkpoints. */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|StrideRatchet")
	float PeakAnkleStrideSepCm = 0.0f;

	/** Ratio of closed-skirt hem circumference to peak locomotion stride envelope (< MinAllowedHemGirthToStrideRatio trips GARMENT_HEM_GIRTH_TOO_NARROW_FOR_STRIDE). */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|StrideRatchet")
	float HemGirthToStrideEnvelopeRatio = 1.0f;

	/** Peak walking anterior waist-pouch outward bulge across all checkpoints (mm). */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|StrideRatchet")
	float PeakWalkWaistPouchBulgeMm = 0.0f;

	/** Checkpoints at which the waist front was buckled or folded over. */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|StrideRatchet")
	int32 WaistPouchBuckledCheckpointCount = 0;

	/** Linear regression upward hem drift slope across the walk (mm/sec). */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|StrideRatchet")
	float HemElevationSlopeMmPerSec = 0.0f;

	/** Peak downward hem sag below the detected sole/floor plane across all checkpoints (mm; > 0 = below floor). */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|StrideRatchet")
	float WorstFloorSubmergenceMm = 0.0f;

	/** Minimum lower-skirt lateral bell width retention ratio observed in late walk (1.0 = full width retained; < 0.62 = collapsed). */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|StrideRatchet")
	float MinLateBellWidthRetentionRatio = 1.0f;

	/** Peak azimuthal wrap fraction (0..1 across 12 sectors) of skirt fabric hugging a lower shin cylinder (< 15 mm). */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|StrideRatchet")
	float PeakShinWrapArcFraction = 0.0f;

	/** Peak count of lower-leg / dorsal-instep body skin vertices spearing outside the enclosing skirt bell above hem height. */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|StrideRatchet")
	int32 PeakLowerLegTunnelingVertexCount = 0;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|StrideRatchet")
	TArray<FADOStrideRatchetCheckpointSample> Checkpoints;

	/** Ranked worst offending vertices (lower-leg tunneling, waist pouch buckle) with exact vertex/checkpoint index, location (cm), and severity (mm). */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|StrideRatchet")
	TArray<FADOOpticsVertexOffender> TopOffenders;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|StrideRatchet")
	FString DiagnosticStripPngPath;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|StrideRatchet")
	FString SummaryJson;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|StrideRatchet")
	FString SummaryLog;
};

// =============================================================================
// GPU-Deformer Ablation Diff & Consecutive-Frame Cloth Temporal Jitter Optics
// =============================================================================

USTRUCT(BlueprintType)
struct AGENTDATAOPTICSEDITOR_API FADOGarmentDeformerAblationReport
{
	GENERATED_BODY()

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|GarmentFit")
	FString BodyComponentName;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|GarmentFit")
	FString GarmentComponentName;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|GarmentFit")
	bool bUsedHardwareRhi = false;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|GarmentFit")
	bool bDetectedActiveGpuDeformer = false;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|GarmentFit")
	bool bPassed = false;

	/** Failure code (DEFORMER_ABLATION_INVALID_INPUT, DEFORMER_ABLATION_UNREADABLE_GEOMETRY, DEFORMER_RESIDUAL_POKE_THROUGH, DEFORMER_SHADING_NORMAL_INVERSION, DEFORMER_EXCESSIVE_GPU_PUSH_OFFSET, DEFORMER_COLLAR_RIM_OVERPUSH, or NONE). */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|GarmentFit")
	FString FailureCode = TEXT("NONE");

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|GarmentFit")
	int32 ComparedVertexCount = 0;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|GarmentFit")
	int32 DeformedVertexCount = 0;

	/** Peak 3D vertex displacement (mm) added by GPU MeshDeformer / SceneViewExtension over CPU Chaos Cloth. */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|GarmentFit")
	float MaxDeformerDisplacementMm = 0.0f;

	/** 95th-percentile 3D GPU deformer displacement (mm). */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|GarmentFit")
	float P95DeformerDisplacementMm = 0.0f;

	/** Peak GPU push displacement (mm) on vertices that were ALREADY outside body skin (air-gap over-push; trips DEFORMER_EXCESSIVE_GPU_PUSH_OFFSET). */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|GarmentFit")
	float MaxAirGapOverPushMm = 0.0f;

	/** Peak GPU rescue displacement (mm) on vertices that started buried inside body skin (PreClr < -1 mm) and landed cleanly outside skin (informational, NOT a push failure). */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|GarmentFit")
	float MaxBurialRescueDisplacementMm = 0.0f;

	/** Count of vertices rescued from buried pre-deformer penetration to clean post-deformer clearance. */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|GarmentFit")
	int32 BurialRescueVertexCount = 0;

	/** Count of already-exterior vertices pushed excessively further into air (> MaxAllowedDeformerPushMm). */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|GarmentFit")
	int32 AirGapOverPushVertexCount = 0;

	/** Peak non-burial-rescue GPU deformer push (mm) on collar/neckline rim and its 1-ring bevel (> MaxAllowedCollarRimOverPushMm trips DEFORMER_COLLAR_RIM_OVERPUSH). */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|GarmentFit")
	float MaxCollarRimOverPushMm = 0.0f;

	/** Count of collar/neckline rim & 1-ring bevel vertices pushed beyond MaxAllowedCollarRimOverPushMm. */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|GarmentFit")
	int32 CollarRimOverPushVertexCount = 0;

	/** Median anterior bust-apex clearance (mm) BEFORE vs AFTER GPU deformer. */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|GarmentFit")
	float BustApexPreDeformerGapMm = 0.0f;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|GarmentFit")
	float BustApexPostDeformerGapMm = 0.0f;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|GarmentFit")
	int32 PreDeformerPokeVertexCount = 0;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|GarmentFit")
	int32 PostDeformerPokeVertexCount = 0;

	/** Peak normal angular rotation (deg) introduced by the GPU deformer. */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|GarmentFit")
	float MaxDeformerNormalFlipDeg = 0.0f;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|GarmentFit")
	int32 DeformerInvertedNormalCount = 0;

	/** Ranked worst offending vertices (air-gap over-push, burial rescues, residual pokes, normal flips) with exact vertex index, region, location (cm), and pre/post clearances (mm). */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|GarmentFit")
	TArray<FADOOpticsVertexOffender> TopOffenders;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|GarmentFit")
	FString DiagnosticStripPngPath;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|GarmentFit")
	FString SummaryJson;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|GarmentFit")
	FString SummaryLog;
};

USTRUCT(BlueprintType)
struct AGENTDATAOPTICSEDITOR_API FADOClothTemporalJitterReport
{
	GENERATED_BODY()

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|ClothJitter")
	bool bPassed = false;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|ClothJitter")
	bool bUsedHardwareRhi = false;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|ClothJitter")
	bool bSteppedLiveClothSimulation = false;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|ClothJitter")
	bool bReadPostDeformerGpuVram = false;

	/** True when the whole running game was stepped, instead of only the body and garment. */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|ClothJitter")
	bool bSteppedRealPlay = false;

	/** Whole game frames stepped, and how many of them had the garment off screen (games may simulate it more cheaply there). */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|ClothJitter")
	int32 PlayFrameCount = 0;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|ClothJitter")
	int32 PlayOffCameraFrameCount = 0;

	/** Frames in which game code replaced or moved the requested clip (any trips PLAY_MOTION_OVERRIDDEN). */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|ClothJitter")
	int32 PlayMotionMismatchFrameCount = 0;

	/** Anything that limits how far a real Play result can be trusted (empty when nothing does). */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|ClothJitter")
	FString PlayNote;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|ClothJitter")
	FString BodyTargetName;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|ClothJitter")
	FString GarmentTargetName;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|ClothJitter")
	FString AnimationName;

	/** Primary failure code (JITTER_INVALID_INPUT, JITTER_UNREADABLE_GEOMETRY, CLOTH_GPU_DEFORMER_TEMPORAL_JITTER, CLOTH_CPU_SOLVER_TEMPORAL_JITTER, CLOTH_BODY_TISSUE_DRIVEN_JITTER, CLOTH_UNATTRIBUTED_TEMPORAL_JITTER, CLOTH_CONVERSATION_DISTANCE_BUST_JITTER, CLOTH_SHADING_NORMAL_FLICKER_JITTER, CLOTH_LOW_FREQ_WOBBLE_NORMAL, CLOTH_LOW_FREQ_WOBBLE_TANGENTIAL, PLAY_STOPPED_EARLY, PLAY_MOTION_OVERRIDDEN, CLOTH_JITTER_DISABLED, or NONE). */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|ClothJitter")
	FString FailureCode = TEXT("NONE");

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|ClothJitter")
	TArray<FString> FailureCodes;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|ClothJitter")
	int32 EvaluatedFrameCount = 0;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|ClothJitter")
	int32 AuditedVertexCount = 0;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|ClothJitter")
	int32 BustRoiVertexCount = 0;

	/** Applied simulation/animation time dilation multiplier (1.0 = real-time; e.g. 0.20 or 0.08 for slow-mo audit). */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|ClothJitter")
	float AppliedTimeDilation = 1.0f;

	/** Global multi-zone bone-local 2nd-difference temporal jitter metrics across all garment vertices (mm). */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|ClothJitter")
	float GlobalRmsJitterMm = 0.0f;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|ClothJitter")
	float GlobalP95JitterMm = 0.0f;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|ClothJitter")
	float GlobalPeakSnapMm = 0.0f;

	/** Anterior bust/chest ROI 2nd-difference temporal jitter metrics (mm) & sign-reversal chatter rate (0..1). */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|ClothJitter")
	float BustRmsJitterMm = 0.0f;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|ClothJitter")
	float BustP95JitterMm = 0.0f;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|ClothJitter")
	float BustPeakSnapMm = 0.0f;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|ClothJitter")
	float BustSignFlipChatterRate = 0.0f;

	/** Simultaneous bare-body bust ROI temporal jitter (mm) separating SBP breast tissue oscillation (BodyDriven) from cloth solver / GPU deformer jitter. */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|ClothJitter")
	float BodyBustRmsJitterMm = 0.0f;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|ClothJitter")
	float BodyBustP95JitterMm = 0.0f;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|ClothJitter")
	float BodyBustPeakSnapMm = 0.0f;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|ClothJitter")
	float BodyBustSignFlipChatterRate = 0.0f;

	/** Projected screen-space P95 pixel shimmer (px) in the bust ROI at NPC conversation camera distance (CLOTH_CONVERSATION_DISTANCE_BUST_JITTER). */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|ClothJitter")
	float ConversationBustPixelShimmerPx = 0.0f;

	/** Count of frame-to-frame GPU deformer contact binary-toggle transitions in the bust ROI. */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|ClothJitter")
	int32 BustGpuContactToggleCount = 0;

	/** CPU pre-deformer vs GPU post-deformer bust jitter attribution (mm). */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|ClothJitter")
	float PreDeformerBustRmsJitterMm = 0.0f;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|ClothJitter")
	float PreDeformerBustPeakSnapMm = 0.0f;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|ClothJitter")
	float PostDeformerBustRmsJitterMm = 0.0f;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|ClothJitter")
	float PostDeformerBustPeakSnapMm = 0.0f;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|ClothJitter")
	float GpuDeformerAddedJitterMm = 0.0f;

	/** Attribution label: None, GpuDeformer, CpuClothSolver, BodyDriven, BodyAndGpu, BothCpuAndGpu, ShadingNormals, or Unknown. */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|ClothJitter")
	FString PrimaryJitterSource = TEXT("None");

	/** Bust-ROI-only attribution label isolated from unrelated hem or wrist spikes. */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|ClothJitter")
	FString BustPrimaryJitterSource = TEXT("None");

	/** Frame-to-frame shading normal angular jitter in the bust/chest ROI (deg). */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|ClothJitter")
	float BustNormalFlickerP95Deg = 0.0f;

	/** Peak frame-to-frame shading normal angular jump strictly inside the bust ROI (deg). */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|ClothJitter")
	float BustPeakNormalFlickerDeg = 0.0f;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|ClothJitter")
	float PeakNormalFlickerDeg = 0.0f;

	/** Slow (~0.5-4 Hz) cloth-vs-skin wobble over the whole garment. False when it was disabled or not measurable (see LowFreqWobbleNote). */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|ClothJitter")
	bool bLowFreqWobbleEvaluated = false;

	/** True when the body was near-idle, so the slow-wobble gates were applied. */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|ClothJitter")
	bool bLowFreqWobbleGateApplied = false;

	/** Why the slow wobble was not evaluated or not gated (empty when it was). */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|ClothJitter")
	FString LowFreqWobbleNote;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|ClothJitter")
	float LowFreqWindowSec = 0.0f;

	/** Vertices resting on the body (gated) vs hanging free (reported only). */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|ClothJitter")
	int32 LowFreqSupportedVertexCount = 0;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|ClothJitter")
	int32 LowFreqHangingVertexCount = 0;

	/** Worst-patch slow wobble toward/away from the skin and along it (mm peak-to-peak; gated). */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|ClothJitter")
	float WorstLowFreqNormalWobbleMm = 0.0f;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|ClothJitter")
	float WorstLowFreqTangentialWobbleMm = 0.0f;

	/** P95 slow wobble over all body-supported cloth (mm peak-to-peak). */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|ClothJitter")
	float P95LowFreqNormalWobbleMm = 0.0f;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|ClothJitter")
	float P95LowFreqTangentialWobbleMm = 0.0f;

	/** The same worst patches measured on pre-deformer CPU cloth (mm; -1 when unavailable). */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|ClothJitter")
	float CpuLowFreqNormalWobbleMm = -1.0f;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|ClothJitter")
	float CpuLowFreqTangentialWobbleMm = -1.0f;

	/** One-way creep over the window (mm, P95; reported, not gated). */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|ClothJitter")
	float LowFreqDriftP95Mm = 0.0f;

	/** World-space skin travel used for the near-idle test (mm peak-to-peak, P95). */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|ClothJitter")
	float LowFreqBodyTravelP95Mm = 0.0f;

	/** Attribution label: None, CpuClothSolver, GpuDeformer, BothCpuAndGpu, or Unknown. */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|ClothJitter")
	FString LowFreqWobbleSource = TEXT("None");

	/** Where the worst slow wobble is: nearest bone (a location, not a gate input) and world position (cm). */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|ClothJitter")
	FString LowFreqWorstLocationBone;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|ClothJitter")
	FVector LowFreqWorstLocationCm = FVector::ZeroVector;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|ClothJitter")
	FString WorstJitterRegion = TEXT("None");

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|ClothJitter")
	TArray<float> FrameBustSnapTraceMm;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|ClothJitter")
	TArray<float> FramePreDeformerBustSnapTraceMm;

	/** Ranked worst jitter offending vertices with exact vertex index, frame index, region, location (cm), and pre/post snap (mm). */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|ClothJitter")
	TArray<FADOOpticsVertexOffender> TopOffenders;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|ClothJitter")
	FString DiagnosticStripPngPath;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|ClothJitter")
	FString SummaryJson;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|ClothJitter")
	FString SummaryLog;
};

// =============================================================================
// Dressed Bare-Body Anatomy & Protrusion Printing Preservation Optics
// =============================================================================

USTRUCT(BlueprintType)
struct AGENTDATAOPTICSEDITOR_API FADODressedProtrusionPreservationReport
{
	GENERATED_BODY()

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|BodyGlove")
	bool bPassed = false;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|BodyGlove")
	bool bUsedHardwareRhi = false;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|BodyGlove")
	bool bToggledStateViaMorph = false;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|BodyGlove")
	bool bToggledStateViaComponentReflection = false;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|BodyGlove")
	FString BodyTargetName;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|BodyGlove")
	FString GarmentTargetName;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|BodyGlove")
	FString StateBControlName;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|BodyGlove")
	FVector EvaluatedApexWorld = FVector::ZeroVector;

	/** Primary failure code (PROTRUSION_INVALID_INPUT, PROTRUSION_UNREADABLE_GEOMETRY, GARMENT_ILLEGAL_BARE_BODY_ANATOMY_SUPPRESSION, GARMENT_NIPPLE_PRINTING_UNRESPONSIVE, GARMENT_PROTRUSION_POKE_THROUGH, BODY_GLOVE_DISABLED, or NONE). */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|BodyGlove")
	FString FailureCode = TEXT("NONE");

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|BodyGlove")
	TArray<FString> FailureCodes;

	/** State A -> State B peak 3D outward apex relief gain (mm) on the bare Body mesh underneath the garment. */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|BodyGlove")
	float BodyStateBApexReliefGainMm = 0.0f;

	/** Static State-B local apex prominence (mm) above the surrounding base ring on the Body mesh. */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|BodyGlove")
	float BodyStaticApexProminenceMm = 0.0f;

	/** State A -> State B local outward printing relief delta (mm) on the Garment shell over the apex. */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|BodyGlove")
	float GarmentStateBPrintingGainMm = 0.0f;

	/** State A -> State B shading normal tilt gain (deg) on the Garment shell over the apex. */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|BodyGlove")
	float GarmentStateBNormalTiltGainDeg = 0.0f;

	/** Expected minimum garment soft-printing relief gain (mm) scaled by (1 - ExpectedFabricProtrusionResistance). */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|BodyGlove")
	float ExpectedMinGarmentPrintingMm = 0.0f;

	/** Minimum signed 3D garment-to-body clearance (mm) in State B (< -0.5 mm trips GARMENT_PROTRUSION_POKE_THROUGH). */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|BodyGlove")
	float StateBMinClearanceMm = 0.0f;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|BodyGlove")
	int32 StateBApexPokeVertexCount = 0;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|BodyGlove")
	TArray<FADOOpticsVertexOffender> TopOffenders;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|BodyGlove")
	FString DiagnosticStripPngPath;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|BodyGlove")
	FString SummaryJson;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|BodyGlove")
	FString SummaryLog;
};

// =============================================================================
// Extreme-Pose Gravity-Inverted Cloth, Floor Pooling & Stand-Up Recovery Optics
// =============================================================================

USTRUCT(BlueprintType)
struct AGENTDATAOPTICSEDITOR_API FADOExtremePoseCheckpointSample
{
	GENERATED_BODY()

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|ExtremePose")
	float TimeSec = 0.0f;

	/** Torso pitch angle from vertical upright (deg; >= 55 deg = gravity-inverted bent-over / all-fours phase). */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|ExtremePose")
	float TorsoPitchFromUpDeg = 0.0f;

	/** True when anterior torso normal faces downward toward world -Z (distinguishes forward bow/all-fours from backward arch). */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|ExtremePose")
	bool bTorsoFacingDown = true;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|ExtremePose")
	float MaxHipFlexionDeg = 0.0f;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|ExtremePose")
	float MaxKneeFlexionDeg = 0.0f;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|ExtremePose")
	float PelvisHeightAboveFloorCm = 0.0f;

	/** Downward (-WorldZ) loose bodice gravity tenting sag (mm) relative to upright anterior chest standoff. */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|ExtremePose")
	float BodiceGravityTentDropMm = 0.0f;

	/** Downward drape drop angle (deg below horizontal) of rear skirt hem behind pitched hips. */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|ExtremePose")
	float RearHemGravityDropDeg = 90.0f;

	/** Informational telemetry only: smooth rear-hem ride-up / exposure along upper thighs under high hip flexion (mm; NOT a failure on honest short-skirt physics). */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|ExtremePose")
	float RearSkirtExposureRiseMm = 0.0f;

	/** Anterior groin/pelvis-fold cloth standoff delta vs upright baseline (mm). */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|ExtremePose")
	float PelvisFoldBalloonDeltaMm = 0.0f;

	/** Informational downward (-WorldZ) gravity drape at pelvis/belly on gravity-inverted loose tunics/robes (mm; separated from collider ballooning). */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|ExtremePose")
	float PelvisGravityDrapeDropMm = 0.0f;

	/** Horizontal posterior rear-glute/hip shelf overhang delta above the floor pool along HorizBackDir (mm; catches rigid "phantom second butt" jut on all-fours). */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|ExtremePose")
	float PosteriorPelvisShelfOverhangMm = 0.0f;

	/** Lowest hem P05 submergence below FloorZ (mm; > 0 = below floor). */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|ExtremePose")
	float FloorSubmergenceMm = 0.0f;

	/** Horizontal floor-pool spread radius (cm) of hem vertices resting within 0..4 cm above FloorZ. */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|ExtremePose")
	float FloorPoolSpreadCm = 0.0f;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|ExtremePose")
	float HemMeanAboveFloorCm = 0.0f;

	/** Skin vertices poking through the cloth, anywhere except the arms, hands and head. */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|ExtremePose")
	int32 BodyPokeVertCount = 0;

	/** Deepest of those (mm under the skin). */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|ExtremePose")
	float DeepestPokeMm = 0.0f;

	/** Bone nearest to the deepest one. */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|ExtremePose")
	FString DeepestPokeNearestBone;

	/** Peak single-step hem vertex snap jump (mm) since the previous checkpoint during stand-up recovery. */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|ExtremePose")
	float HemTransitionSnapMm = 0.0f;

	/** True when both hands are lowered into floor-support quadruped stance (distinguishing All-Fours from raised-hand KneelPrayer). */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|ExtremePose")
	bool bQuadrupedHandsLowered = false;

	/** Worst left/right lowest palm-to-floor vertical gap (mm) during quadruped hand support. */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|ExtremePose")
	float QuadrupedHandFloorGapMm = 0.0f;

	/** Worst left/right thumb-below-palm vertical drop (mm) during quadruped hand support (catches downward thumb kickstands). */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|ExtremePose")
	float QuadrupedThumbBelowPalmMm = 0.0f;

	/** Number of floor-pooled bottom-hem border edges piercing non-adjacent upper-skirt triangles at this checkpoint. */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|ExtremePose")
	int32 FloorHemSelfIntersectionCount = 0;

	/** Bridge-adjusted loft (mm) of cloth above upward-facing skin at this checkpoint, and the unadjusted gap of that patch. */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|ExtremePose")
	float UpwardSurfaceLoftMm = 0.0f;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|ExtremePose")
	float UpwardSurfaceRawGapMm = 0.0f;

	/** Upward-facing skin vertices with cloth over them (0 = nothing measurable). */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|ExtremePose")
	int32 UpwardSurfaceSampleCount = 0;

	/** Nearest bone to the worst loft patch (a location, not a gate input). */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|ExtremePose")
	FString UpwardLoftNearestBone;

	/** Cloth simulation points inside the body at this checkpoint, before any GPU clean-up: count, percent of free points, and deepest (mm). */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|ExtremePose")
	int32 RawInsidePointCount = 0;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|ExtremePose")
	float RawInsidePct = 0.0f;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|ExtremePose")
	float RawInsideDepthMm = 0.0f;

	/** Deepest the drawn garment gets inside the body at this checkpoint, after the clean-up (mm). */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|ExtremePose")
	float RenderedInsideDepthMm = 0.0f;
};

USTRUCT(BlueprintType)
struct AGENTDATAOPTICSEDITOR_API FADONecklineCheckpointSample
{
	GENERATED_BODY()

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|ExtremePose")
	float TimeSec = 0.0f;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|ExtremePose")
	float TorsoPitchFromUpDeg = 0.0f;

	/** True when anterior torso normal tilts downward toward -WorldZ (distinguishing forward lean from backward arch). */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|ExtremePose")
	bool bTorsoFacingDown = true;

	/** Asymmetric torso/shoulder axial twist angle (deg) relative to upright baseline. */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|ExtremePose")
	float TorsoAxialTwistDeg = 0.0f;

	/** 90th-percentile 3D clearance of shoulder-saddle neckline rim vertices over body shoulders (mm). */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|ExtremePose")
	float ShoulderSaddleGapP90Mm = 0.0f;

	/** Gravity-driven outward/downward separation of the free anterior neckline rim from anterior chest wall vs upright baseline (mm). */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|ExtremePose")
	float AnteriorNecklineGapeMm = 0.0f;

	/** Signed margin (mm) of closest 1D anterior neckline rim vertex relative to live Left SBP breast apex (> 0 covered, ~0 grazing, < 0 slipped past). */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|ExtremePose")
	float LeftRimToApexMarginMm = 0.0f;

	/** Signed margin (mm) of closest 1D anterior neckline rim vertex relative to live Right SBP breast apex (> 0 covered, ~0 grazing, < 0 slipped past). */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|ExtremePose")
	float RightRimToApexMarginMm = 0.0f;

	/** Peak single-step torso-local displacement jump (mm) of anterior neckline rim vertices near chest/apex. */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|ExtremePose")
	float RimSingleStepSnapMm = 0.0f;

	/** Peak discrete 1D polyline bend angle (deg) along the anterior neckline rim within 8 cm of either live breast apex. */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|ExtremePose")
	float RimApexSnagKinkDeg = 0.0f;

	/** Count of 1D anterior neckline border edge segments piercing straight through interior body chest/breast triangles. */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|ExtremePose")
	int32 RimEdgeBreastPierceCount = 0;

	/** Deepest 1D rim-edge penetration behind the body chest/breast surface normal (mm). */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|ExtremePose")
	float WorstRimEdgePierceDepthMm = 0.0f;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|ExtremePose")
	bool bAnySideGrazingApex = false;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|ExtremePose")
	bool bAnySideSlippedPastApex = false;
};

USTRUCT(BlueprintType)
struct AGENTDATAOPTICSEDITOR_API FADONecklineCheckResult
{
	GENERATED_BODY()

	/** False when the neckline check was off, or when no neckline edge was found (then FailureCodes says so). */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|ExtremePose")
	bool bEvaluated = false;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|ExtremePose")
	bool bPassed = false;

	/** Also added to the pose report's own FailureCodes: OPEN_NECKLINE_NO_RIM_LOOP_FOUND, EXTREME_POSE_UNREADABLE_GEOMETRY, GARMENT_FLOATING_SUPPORT_ZONE, CLOTH_NOT_MOVING_FREELY, NECKLINE_RIM_DEFORMER_TELEPORT_SNAP, NECKLINE_RIM_APEX_VHOOK_SNAG, NECKLINE_RIM_BREAST_PHASE_THROUGH, NECKLINE_RIM_STANDUP_PHASE_THROUGH. */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|ExtremePose")
	TArray<FString> FailureCodes;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|ExtremePose")
	int32 DetectedNecklineRimVertexCount = 0;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|ExtremePose")
	int32 AnteriorRimVertexCount = 0;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|ExtremePose")
	int32 ShoulderSaddleVertexCount = 0;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|ExtremePose")
	float PeakTorsoPitchFromUpDeg = 0.0f;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|ExtremePose")
	float PeakTorsoAxialTwistDeg = 0.0f;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|ExtremePose")
	bool bReachedForwardLeanPhase = false;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|ExtremePose")
	bool bReachedStandUpRecoveryPhase = false;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|ExtremePose")
	float PeakShoulderSaddleGapP90Mm = 0.0f;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|ExtremePose")
	float PeakAnteriorNecklineGapeMm = 0.0f;

	/** Informational: lowest signed margin of the anterior neckline rim relative to live SBP apices (mm; negative = slipped past apex). */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|ExtremePose")
	float MinRimToApexMarginMm = 0.0f;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|ExtremePose")
	float PeakRimSingleStepSnapMm = 0.0f;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|ExtremePose")
	float PeakRimApexSnagKinkDeg = 0.0f;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|ExtremePose")
	int32 PeakRimEdgeBreastPierceCount = 0;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|ExtremePose")
	float WorstRimEdgePierceDepthMm = 0.0f;

	/** Informational Low-Cut Top Velma Rule flags: physically honest drape/slip/catch are never failures by themselves. */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|ExtremePose")
	bool bDetectedApexGrazing = false;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|ExtremePose")
	bool bDetectedRimSlippedPastApex = false;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|ExtremePose")
	bool bRecoveredCleanlyOnStandUp = false;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|ExtremePose")
	bool bHonestlyCaughtUnderBustOnStandUp = false;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|ExtremePose")
	TArray<FADONecklineCheckpointSample> Checkpoints;

	/** "<pose strip name>_neckline.png" beside the pose strip, when a strip path was given. */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|ExtremePose")
	FString DiagnosticStripPngPath;
};

USTRUCT(BlueprintType)
struct AGENTDATAOPTICSEDITOR_API FADOExtremePoseOpticsReport
{
	GENERATED_BODY()

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|ExtremePose")
	bool bPassed = false;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|ExtremePose")
	bool bUsedHardwareRhi = false;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|ExtremePose")
	bool bSteppedLiveClothSimulation = false;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|ExtremePose")
	bool bUsedGpuVramCheckpoints = false;

	/** True when the whole running game was stepped, instead of only the body and garment. */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|ExtremePose")
	bool bSteppedRealPlay = false;

	/** Whole game frames stepped, and how many of them had the garment off screen (games may simulate it more cheaply there). */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|ExtremePose")
	int32 PlayFrameCount = 0;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|ExtremePose")
	int32 PlayOffCameraFrameCount = 0;

	/** Frames in which game code replaced or moved the requested clip (any trips PLAY_MOTION_OVERRIDDEN). */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|ExtremePose")
	int32 PlayMotionMismatchFrameCount = 0;

	/** Anything that limits how far a real Play result can be trusted (empty when nothing does). */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|ExtremePose")
	FString PlayNote;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|ExtremePose")
	FString BodyTargetName;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|ExtremePose")
	FString GarmentTargetName;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|ExtremePose")
	FString AnimationName;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|ExtremePose")
	FString AppliedGarmentStyle = TEXT("tunic");

	/** Primary failure code (EXTREME_POSE_INVALID_INPUT, EXTREME_POSE_UNREADABLE_GEOMETRY, CLOTH_NOT_MOVING_FREELY, SKIRT_STIFF_BOARD_GRAVITY_DEFY, EXTREME_POSE_REAR_PELVIS_SHELF_OVERHANG, EXTREME_POSE_UPWARD_SURFACE_GRAVITY_LOFT, GARMENT_BODY_POKE_THROUGH, EXTREME_POSE_PELVIS_COLLIDER_BALLOON, GARMENT_FLOOR_POOL_TUNNELING, EXTREME_POSE_FLOOR_HEM_SELF_INTERSECTION, EXTREME_POSE_FLOATING_HANDS_GAP, GARMENT_STANDUP_HEM_SNAG_EXPLOSION, CLOTH_SOLVER_INSIDE_BODY, PLAY_STOPPED_EARLY, PLAY_MOTION_OVERRIDDEN, EXTREME_POSE_DISABLED, or NONE). */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|ExtremePose")
	FString FailureCode = TEXT("NONE");

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|ExtremePose")
	TArray<FString> FailureCodes;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|ExtremePose")
	int32 EvaluatedCheckpointCount = 0;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|ExtremePose")
	int32 TotalSimulatedSubsteps = 0;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|ExtremePose")
	float DetectedFloorZCm = 0.0f;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|ExtremePose")
	float BaselinePelvisHeightCm = 0.0f;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|ExtremePose")
	float BaselineHemAboveFloorCm = 0.0f;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|ExtremePose")
	float PeakTorsoPitchFromUpDeg = 0.0f;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|ExtremePose")
	float PeakHipFlexionDeg = 0.0f;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|ExtremePose")
	float PeakKneeFlexionDeg = 0.0f;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|ExtremePose")
	bool bReachedGravityInvertedPhase = false;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|ExtremePose")
	bool bReachedFloorContactKneelPhase = false;

	/** True when quadruped All-Fours floor hand support was reached (hands lowered near floor while torso pitched >= 55 deg downward). */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|ExtremePose")
	bool bReachedQuadrupedHandSupportPhase = false;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|ExtremePose")
	bool bReachedStandUpRecoveryPhase = false;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|ExtremePose")
	float PeakBodiceGravityTentDropMm = 0.0f;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|ExtremePose")
	float MinRearHemGravityDropDeg = 90.0f;

	/** Informational telemetry only: honest smooth rear-hem ride-up along thighs under 90-deg hip flexion (mm). */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|ExtremePose")
	float PeakInformationalRearSkirtExposureMm = 0.0f;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|ExtremePose")
	float PeakPelvisFoldBalloonDeltaMm = 0.0f;

	/** Peak horizontal posterior rear-glute/hip shelf overhang delta above floor pool (mm; > 55 mm catches rigid "phantom second butt" jut on all-fours). */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|ExtremePose")
	float PeakPosteriorPelvisShelfMm = 0.0f;

	/** True when the garment's live cloth simulation points could be read; RawClothDepthNote says why not. */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|ExtremePose")
	bool bRawClothDepthEvaluated = false;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|ExtremePose")
	FString RawClothDepthNote;

	/** Free cloth simulation points inside the body before any GPU clean-up (percent), held over 2 consecutive checkpoints (> MaxAllowedRawInsidePct trips CLOTH_SOLVER_INSIDE_BODY). */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|ExtremePose")
	float SustainedRawInsidePct = 0.0f;

	/** Highest single-checkpoint count of those points, and the deepest one (mm under the skin). */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|ExtremePose")
	int32 PeakRawInsidePointCount = 0;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|ExtremePose")
	float PeakRawInsideDepthMm = 0.0f;

	/** Deepest the drawn garment gets inside the body after the clean-up (mm). Near 0 with a high raw depth means the clean-up is hiding it. */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|ExtremePose")
	float PeakRenderedInsideDepthMm = 0.0f;

	/** Nearest bone and checkpoint index where the raw cloth was deepest (a location, not a gate input; -1 when none). */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|ExtremePose")
	FString DeepestRawNearestBone;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|ExtremePose")
	int32 DeepestRawCheckpoint = -1;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|ExtremePose")
	float WorstFloorSubmergenceMm = 0.0f;

	/** Loft (mm) of cloth above upward-facing skin on any body part, held over 2 consecutive checkpoints (gated). */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|ExtremePose")
	float SustainedUpwardSurfaceLoftMm = 0.0f;

	/** Highest single-checkpoint patch loft and P90 loft (mm; telemetry). */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|ExtremePose")
	float PeakUpwardSurfaceLoftMm = 0.0f;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|ExtremePose")
	float PeakUpwardSurfaceLoftP90Mm = 0.0f;

	/** Nearest bone and checkpoint index where the sustained loft was worst (-1 when none). */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|ExtremePose")
	FString WorstUpwardLoftNearestBone;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|ExtremePose")
	int32 WorstUpwardLoftCheckpoint = -1;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|ExtremePose")
	float PeakFloorPoolSpreadCm = 0.0f;

	/** Most skin vertices poking through the cloth at any one checkpoint (> MaxAllowedBodyPokeVertCount trips GARMENT_BODY_POKE_THROUGH). */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|ExtremePose")
	int32 PeakBodyPokeVertCount = 0;

	/** Deepest skin poke at any checkpoint (mm) and the bone nearest to it. */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|ExtremePose")
	float DeepestPokeMm = 0.0f;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|ExtremePose")
	FString DeepestPokeNearestBone;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|ExtremePose")
	float StandUpPeakHemSnapMm = 0.0f;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|ExtremePose")
	float PostStandUpResidualHemRiseMm = 0.0f;

	/** Peak quadruped palm-to-floor hovering gap (mm; > MaxAllowedQuadrupedHandFloorGapMm trips EXTREME_POSE_FLOATING_HANDS_GAP). */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|ExtremePose")
	float PeakQuadrupedHandFloorGapMm = 0.0f;

	/** Peak downward thumb protrusion below palm plane during quadruped support (mm; > MaxAllowedQuadrupedThumbBelowPalmMm trips EXTREME_POSE_FLOATING_HANDS_GAP). */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|ExtremePose")
	float PeakQuadrupedThumbBelowPalmMm = 0.0f;

	/** Peak count of floor-pooled bottom-hem border edges piercing non-adjacent upper-skirt triangles (> MaxAllowedFloorHemSelfIntersectionCount trips EXTREME_POSE_FLOOR_HEM_SELF_INTERSECTION). */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|ExtremePose")
	int32 PeakFloorHemSelfIntersectionCount = 0;

	/** Open-neckline readings, filled when bCheckOpenNeckline is on. */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|ExtremePose")
	FADONecklineCheckResult Neckline;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|ExtremePose")
	TArray<FADOExtremePoseCheckpointSample> Checkpoints;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|ExtremePose")
	TArray<FADOOpticsVertexOffender> TopOffenders;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|ExtremePose")
	FString DiagnosticStripPngPath;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|ExtremePose")
	FString SummaryJson;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|ExtremePose")
	FString SummaryLog;
};

// =============================================================================
// Animated Groom Gravity-Inversion Drape & Stand-Up Recovery Optics
// =============================================================================

USTRUCT(BlueprintType)
struct AGENTDATAOPTICSEDITOR_API FADOGroomGravityDrapeReport
{
	GENERATED_BODY()

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Groom")
	bool bPassed = false;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Groom")
	bool bUsedHardwareRhi = false;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Groom")
	bool bReadActualGpuStrandVram = false;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Groom")
	FString GroomTargetName;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Groom")
	FString BodyTargetName;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Groom")
	FString AnimationName;

	/** Primary failure code (GROOM_PLUGIN_NOT_ENABLED, GROOM_INVALID_COMPONENT, GROOM_GRAVITY_INVALID_INPUT, GROOM_GRAVITY_NO_HEAD_PITCH, GROOM_GRAVITY_NO_VALID_STRANDS, GROOM_GRAVITY_FROZEN_RIGID_LACQUER, GROOM_DYNAMIC_HEAD_OR_BODY_PENETRATION, GROOM_STANDUP_RECOVERY_ENTANGLEMENT, GROOM_EXPLODED_STRANDS, GROOM_SCALP_ROOT_DETACHMENT, or NONE). */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Groom")
	FString FailureCode = TEXT("NONE");

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Groom")
	TArray<FString> FailureCodes;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Groom")
	int32 EvaluatedCheckpointCount = 0;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Groom")
	int32 AuditedStrandCount = 0;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Groom")
	float MeanFreeStrandLengthCm = 0.0f;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Groom")
	float PeakHeadPitchDownDeg = 0.0f;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Groom")
	float PeakHeadPitchTimeSec = 0.0f;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Groom")
	bool bReachedGravityInversionPhase = false;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Groom")
	bool bDetectedStandUpRecoveryPhase = false;

	/** Head-local downward (-WorldZ) tip shift (mm) at peak head pitch (low shift on long hair trips GROOM_GRAVITY_FROZEN_RIGID_LACQUER). */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Groom")
	float PeakGravityTipShiftMm = 0.0f;

	/** Fraction (0..1) of free strand tips aligned within 55 deg of world -Z at peak head pitch. */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Groom")
	float PeakGravityAlignmentRatio = 0.0f;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Groom")
	int32 PeakDynamicPenetratingPointCount = 0;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Groom")
	float PeakDynamicPenetratingRatio = 0.0f;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Groom")
	float WorstDynamicPenetrationMm = 0.0f;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Groom")
	float WorstPenetrationTimeSec = 0.0f;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Groom")
	int32 PeakExplodedStrandSegmentCount = 0;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Groom")
	float MaxScalpRootDetachmentMm = 0.0f;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Groom")
	float BaselineAnteriorFaceStrandFraction = 0.0f;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Groom")
	float PostStandUpAnteriorFaceStrandFraction = 0.0f;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Groom")
	float StandUpResidualFaceDelta = 0.0f;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Groom")
	TArray<FADOOpticsVertexOffender> TopOffenders;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Groom")
	FString DiagnosticStripPngPath;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Groom")
	FString SummaryJson;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Groom")
	FString SummaryLog;
};

// =============================================================================
// Targeted Component / Outfit Visibility A/B Performance Delta Optics
// =============================================================================

USTRUCT(BlueprintType)
struct AGENTDATAOPTICSEDITOR_API FADOComponentPerfDeltaReport
{
	GENERATED_BODY()

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Performance")
	bool bPassed = false;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Performance")
	bool bUsedHardwareRhi = false;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Performance")
	FString ExecutionMode;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Performance")
	FString TargetComponentName;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Performance")
	FString OwnerActorName;

	/** Primary failure code (PERF_COMPONENT_INVALID_TARGET, PERF_COMPONENT_FRAME_COST_EXCEEDED, PERF_COMPONENT_GPU_COST_EXCEEDED, PERF_COMPONENT_GAMETHREAD_COST_EXCEEDED, PERF_COMPONENT_FPS_FLOOR_BREACHED, PERF_COMPONENT_OFFSCREEN_EQUIPPED_COST_LEAK, or NONE). */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Performance")
	FString FailureCode = TEXT("NONE");

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Performance")
	TArray<FString> FailureCodes;

	/** State A (TargetComponent visible & simulating): median frame time (ms), FPS, GPU ms, GameThread ms, RenderThread ms, draw calls, primitives. */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Performance")
	float VisibleMedianFrameMs = 0.0f;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Performance")
	float VisibleMedianFps = 0.0f;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Performance")
	float VisibleMedianGpuMs = 0.0f;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Performance")
	float VisibleMedianGameThreadMs = 0.0f;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Performance")
	float VisibleMedianRenderThreadMs = 0.0f;

	/** World time (ms) advanced per measured frame. In PIE it follows the frame time, as in real play; 0 when nothing was stepped. */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Performance")
	float VisibleMedianStepMs = 0.0f;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Performance")
	int32 VisibleDrawCalls = 0;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Performance")
	int32 VisiblePrimitives = 0;

	/** State B (TargetComponent hidden & cloth suspended): median frame time (ms), FPS, GPU ms, GameThread ms, RenderThread ms, draw calls, primitives. */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Performance")
	float HiddenMedianFrameMs = 0.0f;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Performance")
	float HiddenMedianFps = 0.0f;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Performance")
	float HiddenMedianGpuMs = 0.0f;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Performance")
	float HiddenMedianGameThreadMs = 0.0f;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Performance")
	float HiddenMedianRenderThreadMs = 0.0f;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Performance")
	int32 HiddenDrawCalls = 0;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Performance")
	int32 HiddenPrimitives = 0;

	/** Visibility cost deltas (Visible - Hidden; positive = ms/FPS drop added by TargetComponent). */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Performance")
	float AddedFrameMs = 0.0f;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Performance")
	float AddedGpuMs = 0.0f;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Performance")
	float AddedGameThreadMs = 0.0f;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Performance")
	float AddedRenderThreadMs = 0.0f;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Performance")
	float FpsDropFromHidden = 0.0f;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Performance")
	int32 AddedDrawCalls = 0;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Performance")
	int32 AddedPrimitives = 0;

	/** Sub-bucket isolation on TargetComponent: MeshDeformer OFF only vs ChaosCloth Simulation Suspended only. */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Performance")
	bool bHasMeshDeformer = false;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Performance")
	bool bHasActiveClothSim = false;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Performance")
	float DeformerOnlyDeltaFrameMs = 0.0f;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Performance")
	float DeformerOnlyDeltaGpuMs = 0.0f;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Performance")
	float ClothSimOnlyDeltaFrameMs = 0.0f;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Performance")
	float ClothSimOnlyDeltaGameThreadMs = 0.0f;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Performance")
	float ClothSimOnlyDeltaGpuMs = 0.0f;

	/** In-view cost (ms) removed by turning off only ray tracing visibility, or only shadow casting, on TargetComponent. */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Performance")
	bool bMeasuredRayTracingOnly = false;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Performance")
	float RayTracingOnlyDeltaFrameMs = 0.0f;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Performance")
	float RayTracingOnlyDeltaGpuMs = 0.0f;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Performance")
	bool bMeasuredShadowOnly = false;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Performance")
	float ShadowOnlyDeltaFrameMs = 0.0f;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Performance")
	float ShadowOnlyDeltaGpuMs = 0.0f;

	/** True when this lens ticked the target itself because the world was not playing (GameThread cost is then an upper bound). */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Performance")
	bool bSteppedTargetOutsidePie = false;

	/** Off-frustum probe: camera faces away, equipped compared with hidden from that same view. False when it could not run (see OffFrustumNote). */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Performance")
	bool bOffFrustumProbeValid = false;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Performance")
	FString OffFrustumNote;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Performance")
	float OffFrustumEquippedMedianFrameMs = 0.0f;

	/** World time (ms) advanced per measured frame. In PIE it follows the frame time, as in real play; 0 when nothing was stepped. */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Performance")
	float OffFrustumEquippedMedianStepMs = 0.0f;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Performance")
	float OffFrustumHiddenMedianFrameMs = 0.0f;

	/** Cost (ms) TargetComponent adds while out of view. */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Performance")
	float OffFrustumAddedFrameMs = 0.0f;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Performance")
	float OffFrustumAddedGpuMs = 0.0f;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Performance")
	float OffFrustumAddedGameThreadMs = 0.0f;

	/** Out-of-view cost (ms) removed by each single switch: cloth suspended, ray tracing off, shadow off. */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Performance")
	float OffFrustumClothSimDeltaGameThreadMs = 0.0f;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Performance")
	float OffFrustumClothSimDeltaGpuMs = 0.0f;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Performance")
	float OffFrustumRayTracingDeltaGpuMs = 0.0f;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Performance")
	float OffFrustumShadowDeltaGpuMs = 0.0f;

	/** Largest out-of-view cost: ClothSim, RayTracing, Shadow, OtherGameThread, OtherGpu, Negligible, or NotMeasured. */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Performance")
	FString OffFrustumCostBucket = TEXT("NotMeasured");

	/** Total added GPU self-time (ms) from FSceneViewExtension / SkinCache / ClothSkinContact / Deformer passes (separates GPU post-cloth compute from ChaosClothCpu GameThread cost). */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Performance")
	float AddedSceneExtensionOrSkinCacheGpuMs = 0.0f;

	/** Number of untruncated ProfileGPU frames median-aggregated per visibility state. */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Performance")
	int32 ProfileGpuSampleCount = 0;

	/** Dominant cost bucket: MeshDeformer, ClothGpuOrPostDeformer, RayTracing, Shadow, ChaosClothCpu, ShaderOrGeometry, GameThreadHelper, or Negligible. */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Performance")
	FString PrimaryCostBucket = TEXT("Negligible");

	/** Top ProfileGPU passes ranked by Visible - Hidden exclusive self-time delta (ms). */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Performance")
	TArray<FADOPerfPassDeltaEntry> TopAddedGpuPasses;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Performance")
	FString SummaryJson;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Performance")
	FString SummaryLog;
};
