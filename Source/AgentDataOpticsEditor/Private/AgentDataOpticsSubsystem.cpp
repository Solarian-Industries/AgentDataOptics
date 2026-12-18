// Copyright Solarian Industries LLC. MIT License.

#include "AgentDataOpticsSubsystem.h"

#include "ADO/ADO_ContourSymmetry.h"
#include "ADO/ADO_Destructible.h"
#include "ADO/ADO_GarmentFit.h"
#include "ADO/ADO_Groom.h"
#include "ADO/ADO_MultiComponent.h"
#include "ADO/ADO_RhiGuards.h"
#include "ADO/ADO_SkinCache.h"

#include "Engine/Engine.h"
#include "Engine/World.h"

namespace
{
	FADOMeshValidationStamp ConvertMeshStamp(const ADO_NS::FMeshValidationStamp& In)
	{
		FADOMeshValidationStamp Out;
		Out.bReadActualGpuSkinCacheVram = In.bReadActualGpuSkinCacheVram;
		Out.bCapturedGbufferAovs = In.bCapturedGbufferAovs;
		Out.ActiveRenderedLOD = In.ActiveRenderedLOD;
		Out.RenderedVertexCount = In.RenderedVertexCount;
		Out.RenderedTriangleCount = In.RenderedTriangleCount;
		Out.MaxCpuBoneOnlyVsGpuMm = In.MaxCpuBoneOnlyVsGpuMm;
		Out.MaxCpuFullVsGpuMm = In.MaxCpuFullVsGpuMm;
		Out.GpuFoldedOrDegenerateTriangleCount = In.GpuFoldedOrDegenerateTriangleCount;
		Out.GpuMaxDihedralCreaseDeg = In.GpuMaxDihedralCreaseDeg;
		Out.GpuMaxGeometricFaceSlopeDeg = In.GpuMaxGeometricFaceSlopeDeg;
		Out.GpuMaxEdgeStretchRatio = In.GpuMaxEdgeStretchRatio;
		Out.GpuMinEdgeCompressionRatio = In.GpuMinEdgeCompressionRatio;
		Out.GpuLocalApexProminenceMm = In.GpuLocalApexProminenceMm;
		Out.GpuMinGarmentToBodyClearanceMm = In.GpuMinGarmentToBodyClearanceMm;
		Out.GpuPokeThroughVertexCount = In.GpuPokeThroughVertexCount;
		Out.GbufferTargetForegroundPixelCount = In.GbufferTargetForegroundPixelCount;
		Out.GbufferBackgroundPinholePixelCount = In.GbufferBackgroundPinholePixelCount;
		Out.GbufferMaxAdjacentNormalStepDeg = In.GbufferMaxAdjacentNormalStepDeg;
		Out.GbufferBaseColorMeanLuminance = In.GbufferBaseColorMeanLuminance;
		Out.GbufferBaseColorDarkCoalRatio = In.GbufferBaseColorDarkCoalRatio;
		Out.GbufferBaseColorBlownWhiteRatio = In.GbufferBaseColorBlownWhiteRatio;
		Out.GbufferHdrClippedPixelRatio = In.GbufferHdrClippedPixelRatio;
		Out.GbufferFallbackCheckerboardScore = In.GbufferFallbackCheckerboardScore;
		Out.bGbufferFallbackMaterialDetected = In.bGbufferFallbackMaterialDetected;
		Out.DiagnosticStripPngPath = In.DiagnosticStripPngPath;
		Out.SummaryLog = In.SummaryLog;
		return Out;
	}
}

FADOMeshValidationStamp UAgentDataOpticsSubsystem::RunMeshDataOptics(
	UPrimitiveComponent* TargetComponent,
	FVector WorldFocusPoint,
	FVector ExpectedOutwardNormal,
	float FocusRadiusCm,
	const FString& OptionalDiagnosticStripPngPath,
	FVector OptionalCameraLocation,
	FRotator OptionalCameraRotation,
	float CameraFovDeg,
	UPrimitiveComponent* OptionalUnderlyingBodyComponent,
	int32 Resolution)
{
	return ConvertMeshStamp(ADO_NS::RunMeshDataOptics(
		TargetComponent,
		WorldFocusPoint,
		ExpectedOutwardNormal,
		FocusRadiusCm,
		OptionalDiagnosticStripPngPath,
		OptionalCameraLocation,
		OptionalCameraRotation,
		CameraFovDeg,
		OptionalUnderlyingBodyComponent,
		Resolution));
}

FADOAnimationValidationReport UAgentDataOpticsSubsystem::RunAnimationDataOptics(
	USkeletalMeshComponent* TargetComponent,
	UAnimSequenceBase* AnimationAsset,
	FName FocusSocketOrBoneName,
	float FocusRadiusCm,
	int32 NumTimeSamples,
	float StartTimeSec,
	float EndTimeSec,
	bool bRenderWorstKeyframeScreenshots,
	const FString& OutputDirectory,
	UPrimitiveComponent* OptionalUnderlyingBodyComponent)
{
	const ADO_NS::FAnimationValidationReport In = ADO_NS::RunAnimationDataOptics(
		TargetComponent,
		AnimationAsset,
		FocusSocketOrBoneName,
		FocusRadiusCm,
		NumTimeSamples,
		StartTimeSec,
		EndTimeSec,
		bRenderWorstKeyframeScreenshots,
		OutputDirectory,
		OptionalUnderlyingBodyComponent);

	FADOAnimationValidationReport Out;
	Out.ComponentName = In.ComponentName;
	Out.AnimationAssetName = In.AnimationAssetName;
	Out.SampledFrameCount = In.SampledFrameCount;
	Out.TotalFoldedTriangleFrames = In.TotalFoldedTriangleFrames;
	Out.PeakFoldedTriangleCount = In.PeakFoldedTriangleCount;
	Out.WorstFoldedFrameTimeSec = In.WorstFoldedFrameTimeSec;
	Out.PeakDihedralCreaseDeg = In.PeakDihedralCreaseDeg;
	Out.WorstDihedralFrameTimeSec = In.WorstDihedralFrameTimeSec;
	Out.PeakEdgeStretchRatio = In.PeakEdgeStretchRatio;
	Out.WorstEdgeStretchFrameTimeSec = In.WorstEdgeStretchFrameTimeSec;
	Out.MinEdgeCompressionRatio = In.MinEdgeCompressionRatio;
	Out.WorstEdgeCompressionFrameTimeSec = In.WorstEdgeCompressionFrameTimeSec;
	Out.PeakLocalVertexJumpMm = In.PeakLocalVertexJumpMm;
	Out.WorstJumpFrameTimeSec = In.WorstJumpFrameTimeSec;
	Out.TotalPokeThroughFrames = In.TotalPokeThroughFrames;
	Out.SavedKeyframePaths = In.SavedKeyframePaths;
	Out.SavedDataOpticsStripPaths = In.SavedDataOpticsStripPaths;
	Out.SummaryLog = In.SummaryLog;
	Out.FrameStamps.Reserve(In.FrameStamps.Num());
	for (const ADO_NS::FAnimationFrameStamp& FS : In.FrameStamps)
	{
		FADOAnimationFrameStamp OutFS;
		OutFS.TimeSec = FS.TimeSec;
		OutFS.FocusWorldLocation = FS.FocusWorldLocation;
		OutFS.LocalMaxVertexJumpMm = FS.LocalMaxVertexJumpMm;
		OutFS.MeshStamp = ConvertMeshStamp(FS.MeshStamp);
		Out.FrameStamps.Add(MoveTemp(OutFS));
	}
	return Out;
}

bool UAgentDataOpticsSubsystem::RenderDataOpticsDiagnosticStrip(
	UPrimitiveComponent* TargetComponent,
	const FString& OutputPngPath,
	FVector FocusPointWorld,
	float FocusRadiusCm,
	FVector CameraLocation,
	FRotator CameraRotation,
	float CameraFovDeg,
	UPrimitiveComponent* OptionalUnderlyingBodyComponent,
	int32 Resolution)
{
	return ADO_NS::RenderDiagnosticStrip(
		TargetComponent,
		OutputPngPath,
		FocusPointWorld,
		FocusRadiusCm,
		CameraLocation,
		CameraRotation,
		CameraFovDeg,
		OptionalUnderlyingBodyComponent,
		Resolution);
}

bool UAgentDataOpticsSubsystem::CaptureFullDetailShowcaseScreenshot(
	UObject* WorldContextObject,
	const FString& OutputPngPath,
	FVector CameraLocation,
	FRotator CameraRotation,
	float FovDegrees,
	int32 Width,
	int32 Height,
	int32 WarmupFrames,
	float ExposureBias)
{
	if (!WorldContextObject) return false;
	UWorld* World = Cast<UWorld>(WorldContextObject);
	if (!World && GEngine)
	{
		World = GEngine->GetWorldFromContextObject(WorldContextObject, EGetWorldErrorMode::ReturnNull);
	}
	return ADO_NS::CaptureFullDetailShowcaseScreenshot(
		World,
		OutputPngPath,
		CameraLocation,
		CameraRotation,
		FovDegrees,
		Width,
		Height,
		WarmupFrames,
		ExposureBias);
}

FADOActorMultiComponentReport UAgentDataOpticsSubsystem::RunActorMultiComponentDataOptics(
	AActor* TargetActor,
	int32 Resolution,
	bool bIncludeFourCanonicalViews,
	const FString& OptionalDiagnosticStripPngPath,
	float MaxLayerSearchDepthCm,
	float HoverAlertThresholdMm)
{
	const ADO_NS::FActorMultiComponentReport In = ADO_NS::RunActorMultiComponentDataOptics(
		TargetActor,
		Resolution,
		bIncludeFourCanonicalViews,
		OptionalDiagnosticStripPngPath,
		MaxLayerSearchDepthCm,
		HoverAlertThresholdMm);

	FADOActorMultiComponentReport Out;
	Out.ActorName = In.ActorName;
	Out.bUsedHardwareRhi = In.bUsedHardwareRhi;
	Out.VisibleComponentCount = In.VisibleComponentCount;
	Out.EvaluatedViewCount = In.EvaluatedViewCount;
	Out.TotalPokeThroughPixels = In.TotalPokeThroughPixels;
	Out.TotalCoplanarZFightPixels = In.TotalCoplanarZFightPixels;
	Out.TotalHoveringFloatingPixels = In.TotalHoveringFloatingPixels;
	Out.WorstScreenSpaceClearanceMm = In.WorstScreenSpaceClearanceMm;
	Out.WorstP95HoverClearanceMm = In.WorstP95HoverClearanceMm;
	Out.TotalModularSeamCrackPixels = In.TotalModularSeamCrackPixels;
	Out.WorstModularSeamStepMm = In.WorstModularSeamStepMm;
	Out.DiagnosticStripPngPath = In.DiagnosticStripPngPath;
	Out.SummaryLog = In.SummaryLog;

	for (const ADO_NS::FLayerPairMetric& P : In.LayerPairMetrics)
	{
		FADOLayerPairMetric OutP;
		OutP.InnerComponentName = P.InnerComponentName;
		OutP.OuterComponentName = P.OuterComponentName;
		OutP.OverlappingPixelCount = P.OverlappingPixelCount;
		OutP.PokeThroughPixelCount = P.PokeThroughPixelCount;
		OutP.CoplanarZFightPixelCount = P.CoplanarZFightPixelCount;
		OutP.HoveringFloatingPixelCount = P.HoveringFloatingPixelCount;
		OutP.MinScreenSpaceClearanceMm = P.MinScreenSpaceClearanceMm;
		OutP.P50ScreenSpaceClearanceMm = P.P50ScreenSpaceClearanceMm;
		OutP.P90ScreenSpaceClearanceMm = P.P90ScreenSpaceClearanceMm;
		OutP.P95ScreenSpaceClearanceMm = P.P95ScreenSpaceClearanceMm;
		OutP.MaxScreenSpaceClearanceMm = P.MaxScreenSpaceClearanceMm;
		OutP.WorstPokeWorldLocation = P.WorstPokeWorldLocation;
		OutP.WorstFloatingWorldLocation = P.WorstFloatingWorldLocation;
		Out.LayerPairMetrics.Add(MoveTemp(OutP));
	}

	for (const ADO_NS::FModularSeamMetric& S : In.ModularSeamMetrics)
	{
		FADOModularSeamMetric OutS;
		OutS.ComponentA = S.ComponentA;
		OutS.ComponentB = S.ComponentB;
		OutS.BoundaryPixelCount = S.BoundaryPixelCount;
		OutS.BackgroundCrackPixelCount = S.BackgroundCrackPixelCount;
		OutS.MaxDepthStepMm = S.MaxDepthStepMm;
		OutS.P95DepthStepMm = S.P95DepthStepMm;
		OutS.MaxNormalDiscontinuityDeg = S.MaxNormalDiscontinuityDeg;
		OutS.MeanNormalDiscontinuityDeg = S.MeanNormalDiscontinuityDeg;
		OutS.WorstSeamWorldLocation = S.WorstSeamWorldLocation;
		Out.ModularSeamMetrics.Add(MoveTemp(OutS));
	}
	return Out;
}

FADOGarmentFitReport UAgentDataOpticsSubsystem::RunGarmentFitDataOptics(
	UPrimitiveComponent* BodyComponent,
	UPrimitiveComponent* GarmentComponent,
	const FString& OptionalCutawayStripPngPath,
	int32 Resolution,
	float CollarMaxP90Mm,
	float ShoulderMaxP90Mm,
	float UpperBackMaxP90Mm,
	float UpperChestMaxP90Mm,
	float PokeThroughFloorMm)
{
	const ADO_NS::FGarmentFitReport In = ADO_NS::RunGarmentFitDataOptics(
		BodyComponent,
		GarmentComponent,
		OptionalCutawayStripPngPath,
		Resolution,
		CollarMaxP90Mm,
		ShoulderMaxP90Mm,
		UpperBackMaxP90Mm,
		UpperChestMaxP90Mm,
		PokeThroughFloorMm);

	FADOGarmentFitReport Out;
	Out.BodyComponentName = In.BodyComponentName;
	Out.GarmentComponentName = In.GarmentComponentName;
	Out.bUsedHardwareRhi = In.bUsedHardwareRhi;
	Out.bPassed = In.bPassed;
	Out.bDetectedFloatingGarment = In.bDetectedFloatingGarment;
	Out.FailureCode = In.FailureCode;
	Out.CollarRimGapP90Mm = In.CollarRimGapP90Mm;
	Out.ShoulderSupportP90Mm = In.ShoulderSupportP90Mm;
	Out.UpperBackP90Mm = In.UpperBackP90Mm;
	Out.UpperChestP90Mm = In.UpperChestP90Mm;
	Out.TotalPokeThroughVertexCount = In.TotalPokeThroughVertexCount;
	Out.TotalSupportHoverVertexCount = In.TotalSupportHoverVertexCount;
	Out.CutawayStripPngPath = In.CutawayStripPngPath;
	Out.SummaryLog = In.SummaryLog;

	for (const ADO_NS::FGarmentZoneFitMetric& Z : In.ZoneMetrics)
	{
		FADOGarmentZoneFitMetric OutZ;
		OutZ.ZoneName = Z.ZoneName;
		OutZ.bIsSupportZone = Z.bIsSupportZone;
		OutZ.SampleVertexCount = Z.SampleVertexCount;
		OutZ.MinClearanceMm = Z.MinClearanceMm;
		OutZ.P10ClearanceMm = Z.P10ClearanceMm;
		OutZ.P50ClearanceMm = Z.P50ClearanceMm;
		OutZ.P90ClearanceMm = Z.P90ClearanceMm;
		OutZ.MaxClearanceMm = Z.MaxClearanceMm;
		OutZ.PokeThroughVertexCount = Z.PokeThroughVertexCount;
		OutZ.HoveringVertexCount = Z.HoveringVertexCount;
		OutZ.UpperP90ThresholdMm = Z.UpperP90ThresholdMm;
		OutZ.bFailedPokeThrough = Z.bFailedPokeThrough;
		OutZ.bFailedHover = Z.bFailedHover;
		Out.ZoneMetrics.Add(MoveTemp(OutZ));
	}
	return Out;
}

FADOClothSettleDeltaReport UAgentDataOpticsSubsystem::RunClothSettleDeltaOptics(
	UPrimitiveComponent* BodyComponent,
	UPrimitiveComponent* ClothComponent,
	int32 PreSettleSubsteps,
	float StepDeltaSec,
	float MaxAllowedInflationHoverDeltaMm,
	float MinExpectedFreeDrapeSagMm)
{
	const ADO_NS::FClothSettleDeltaReport In = ADO_NS::RunClothSettleDeltaOptics(
		BodyComponent,
		ClothComponent,
		PreSettleSubsteps,
		StepDeltaSec,
		MaxAllowedInflationHoverDeltaMm,
		MinExpectedFreeDrapeSagMm);

	FADOClothSettleDeltaReport Out;
	Out.ClothComponentName = In.ClothComponentName;
	Out.bPassed = In.bPassed;
	Out.bDetectedColliderInflationHover = In.bDetectedColliderInflationHover;
	Out.bDetectedFrozenRigidCloth = In.bDetectedFrozenRigidCloth;
	Out.FailureCode = In.FailureCode;
	Out.SimulatedSubsteps = In.SimulatedSubsteps;
	Out.PreSimSupportClearanceP50Mm = In.PreSimSupportClearanceP50Mm;
	Out.PostSimSupportClearanceP50Mm = In.PostSimSupportClearanceP50Mm;
	Out.SupportZoneClearanceDeltaMm = In.SupportZoneClearanceDeltaMm;
	Out.FreeDrapeSagDeltaMm = In.FreeDrapeSagDeltaMm;
	Out.SummaryLog = In.SummaryLog;
	return Out;
}

FADOContourAndSymmetryReport UAgentDataOpticsSubsystem::RunContourAndSymmetryDataOptics(
	UObject* TargetActorOrComponentOrAsset,
	int32 Resolution,
	const FString& OptionalDiagnosticStripPngPath,
	const FString& OptionalFaceRoiMatcapPngPath,
	int32 FaceRoiResolution)
{
	const ADO_NS::FContourAndSymmetryReport In = ADO_NS::RunContourAndSymmetryDataOptics(
		TargetActorOrComponentOrAsset,
		Resolution,
		OptionalDiagnosticStripPngPath,
		OptionalFaceRoiMatcapPngPath,
		FaceRoiResolution);

	FADOContourAndSymmetryReport Out;
	Out.bUsedHardwareRhi = In.bUsedHardwareRhi;
	Out.TotalHeightCm = In.TotalHeightCm;
	Out.ShoulderPeakWidthCm = In.ShoulderPeakWidthCm;
	Out.BustPeakDepthCm = In.BustPeakDepthCm;
	Out.WaistMinWidthCm = In.WaistMinWidthCm;
	Out.HipPeakWidthCm = In.HipPeakWidthCm;
	Out.NeckMinWidthCm = In.NeckMinWidthCm;
	Out.BilateralDepthAsymmetryRmsMm = In.BilateralDepthAsymmetryRmsMm;
	Out.BilateralDepthMaxAsymmetryMm = In.BilateralDepthMaxAsymmetryMm;
	Out.BilateralNormalAsymmetryMeanDeg = In.BilateralNormalAsymmetryMeanDeg;
	Out.BilateralSilhouetteOverlapIoU = In.BilateralSilhouetteOverlapIoU;
	Out.Surface3DMirrorAsymmetryRmsMm = In.Surface3DMirrorAsymmetryRmsMm;
	Out.Surface3DMirrorAsymmetryP95Mm = In.Surface3DMirrorAsymmetryP95Mm;
	Out.Face3DMirrorAsymmetryP95Mm = In.Face3DMirrorAsymmetryP95Mm;
	Out.FaceLaplacianRoughnessP90Mm = In.FaceLaplacianRoughnessP90Mm;
	Out.FrontWidthProfileCm = In.FrontWidthProfileCm;
	Out.SideDepthProfileCm = In.SideDepthProfileCm;
	Out.DiagnosticStripPngPath = In.DiagnosticStripPngPath;
	Out.FaceRoiMatcapStripPngPath = In.FaceRoiMatcapStripPngPath;
	Out.SummaryLog = In.SummaryLog;
	return Out;
}

FADOGroomValidationReport UAgentDataOpticsSubsystem::InspectGroomDataOptics(
	UGroomComponent* GroomComponent,
	UPrimitiveComponent* OptionalHeadgearComponent,
	int32 Resolution,
	const FString& OptionalDiagnosticStripPngPath)
{
	FADOGroomValidationReport Out;
#if ADO_WITH_GROOM
	const ADO_NS::FGroomValidationReport In = ADO_NS::InspectGroomDataOptics(
		GroomComponent,
		OptionalHeadgearComponent,
		Resolution,
		OptionalDiagnosticStripPngPath);
	Out.bReadActualGpuStrandVram = In.bReadActualGpuStrandVram;
	Out.bReadDifferentialHairPass = In.bReadDifferentialHairPass;
	Out.EvaluatedGroupCount = In.EvaluatedGroupCount;
	Out.TotalGpuControlPointCount = In.TotalGpuControlPointCount;
	Out.GpuStrandsWorldBounds = In.GpuStrandsWorldBounds;
	Out.MaxStrandStepLengthCm = In.MaxStrandStepLengthCm;
	Out.ExplodedStrandSegmentCount = In.ExplodedStrandSegmentCount;
	Out.DifferentialHairPixelCount = In.DifferentialHairPixelCount;
	Out.bHairMaterialValid = In.bHairMaterialValid;
	Out.HeadgearExteriorPokeThroughPointCount = In.HeadgearExteriorPokeThroughPointCount;
	Out.MaxHeadgearPokeThroughMm = In.MaxHeadgearPokeThroughMm;
	Out.HairCrownCompressionMm = In.HairCrownCompressionMm;
	Out.DiagnosticStripPngPath = In.DiagnosticStripPngPath;
	Out.SummaryLog = In.SummaryLog;
#else
	Out.SummaryLog = TEXT("[AgentDataOptics — Groom] Disabled (ADO_WITH_GROOM=0).");
#endif
	return Out;
}

FADODestructibleValidationReport UAgentDataOpticsSubsystem::InspectDestructibleDataOptics(
	UObject* TargetGeometryCollectionOrComponent,
	int32 Resolution,
	const FString& OptionalDiagnosticStripPngPath)
{
	FADODestructibleValidationReport Out;
#if ADO_WITH_GEOMETRY_COLLECTION
	const ADO_NS::FDestructibleValidationReport In = ADO_NS::InspectDestructibleDataOptics(
		TargetGeometryCollectionOrComponent,
		Resolution,
		OptionalDiagnosticStripPngPath);
	Out.bSuccess = In.bSuccess;
	Out.bUsedHardwareRhi = In.bUsedHardwareRhi;
	Out.IntactRootProxyPinholePixels = In.IntactRootProxyPinholePixels;
	Out.RootProxyToCollectionSurfacePopMm = In.RootProxyToCollectionSurfacePopMm;
	Out.bInternalFractureFaceFallbackDetected = In.bInternalFractureFaceFallbackDetected;
	Out.bFallbackMaterialDetected = In.bFallbackMaterialDetected;
	Out.FracturedShardDispersionSpanCm = In.FracturedShardDispersionSpanCm;
	Out.DiagnosticStripPngPath = In.DiagnosticStripPngPath;
	Out.SummaryLog = In.SummaryLog;
#else
	Out.SummaryLog = TEXT("[AgentDataOptics — Destructible] Disabled (ADO_WITH_GEOMETRY_COLLECTION=0).");
#endif
	return Out;
}
