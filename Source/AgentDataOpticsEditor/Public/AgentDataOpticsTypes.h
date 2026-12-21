// Copyright Solarian Industries LLC. MIT License.

#pragma once

#include "CoreMinimal.h"
#include "AgentDataOpticsTypes.generated.h"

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

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	float MaxCpuBoneOnlyVsGpuMm = 0.0f;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	float MaxCpuFullVsGpuMm = 0.0f;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	int32 GpuFoldedOrDegenerateTriangleCount = 0;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	float GpuMaxDihedralCreaseDeg = 0.0f;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	float GpuMaxGeometricFaceSlopeDeg = 0.0f;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	float GpuMaxEdgeStretchRatio = 1.0f;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	float GpuMinEdgeCompressionRatio = 1.0f;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	float GpuLocalApexProminenceMm = 0.0f;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	float GpuMinGarmentToBodyClearanceMm = 0.0f;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	int32 GpuPokeThroughVertexCount = 0;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	int32 GbufferTargetForegroundPixelCount = 0;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	int32 GbufferBackgroundPinholePixelCount = 0;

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

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	FString DiagnosticStripPngPath;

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

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	float LocalMaxVertexJumpMm = 0.0f;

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

	/** Auto-emitted tight 1:1 perspective zoom strip centered on WorstDefectWorldLocation when an off-axis defect trips. */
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

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	TArray<FADOGarmentZoneFitMetric> ZoneMetrics;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	FString CutawayStripPngPath;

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

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	FString SummaryLog;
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

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	float BilateralDepthMaxAsymmetryMm = 0.0f;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	float BilateralNormalAsymmetryMeanDeg = 0.0f;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	float BilateralSilhouetteOverlapIoU = 1.0f;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	float Surface3DMirrorAsymmetryRmsMm = 0.0f;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	float Surface3DMirrorAsymmetryP95Mm = 0.0f;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	float Face3DMirrorAsymmetryP95Mm = 0.0f;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	float FaceLaplacianRoughnessP90Mm = 0.0f;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	TArray<float> FrontWidthProfileCm;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	TArray<float> SideDepthProfileCm;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	FString DiagnosticStripPngPath;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	FString FaceRoiMatcapStripPngPath;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	FString SummaryLog;
};

USTRUCT(BlueprintType)
struct AGENTDATAOPTICSEDITOR_API FADOGroomValidationReport
{
	GENERATED_BODY()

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

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	FString DiagnosticStripPngPath;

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

	/** True when any HDR pixel across the 3 orbit views contains NaN or Inf (shader firefly explosion). */
	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	bool bDetectedNanOrInfFireflies = false;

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

	/** Primary root-cause failure code (e.g. SEAM_GEOMETRY_CRACK, SEAM_NORMAL_DISCONTINUITY, SEAM_BASECOLOR_OR_VT_MISMATCH, SEAM_CONTACT_SHADOW_LINE, SEAM_SSS_PROFILE_OR_BLEED, SEAM_SPECULAR_ROUGHNESS_STEP, SEAM_POSE_OR_BONE_DESYNC, SEAM_LOD_TOPOLOGY_DIVERGENCE, or NONE). */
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

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics|Seam")
	FString SummaryLog;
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

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	bool bDetectedHoverLayoutJitter = false;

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
	float HoverPixelDiffRatio = 0.0f;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	float HoverCentroidShiftPx = 0.0f;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	FString DiagnosticStripPngPath;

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
