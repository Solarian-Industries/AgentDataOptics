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

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	FString DiagnosticStripPngPath;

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

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	bool bUsedHardwareRhi = false;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	bool bPassed = false;

	UPROPERTY(BlueprintReadOnly, Category = "AgentDataOptics")
	bool bDetectedFloatingGarment = false;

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
