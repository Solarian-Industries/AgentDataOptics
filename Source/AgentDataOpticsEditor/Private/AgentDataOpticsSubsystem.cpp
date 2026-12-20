// Copyright Solarian Industries LLC. MIT License.

#include "AgentDataOpticsSubsystem.h"

#include "ADO/ADO_ContourSymmetry.h"
#include "ADO/ADO_Destructible.h"
#include "ADO/ADO_GarmentFit.h"
#include "ADO/ADO_Groom.h"
#include "ADO/ADO_LevelGrounding.h"
#include "ADO/ADO_LocomotionVat.h"
#include "ADO/ADO_LumenLookdev.h"
#include "ADO/ADO_MultiComponent.h"
#include "ADO/ADO_NiagaraVfx.h"
#include "ADO/ADO_RhiGuards.h"
#include "ADO/ADO_SkinCache.h"
#include "ADO/ADO_UmgHud.h"

#include "Dom/JsonObject.h"
#include "Engine/Engine.h"
#include "Engine/World.h"
#include "HAL/PlatformMisc.h"
#include "HAL/PlatformProcess.h"
#include "Misc/FileHelper.h"
#include "Misc/Paths.h"
#include "Serialization/JsonReader.h"
#include "Serialization/JsonSerializer.h"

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

namespace
{
	FString ResolveGameAssetPipelineScript(const FString& GameAssetPipelineRoot, const FString& ScriptName)
	{
		FString Root = GameAssetPipelineRoot;
		if (Root.IsEmpty())
		{
			Root = FPlatformMisc::GetEnvironmentVariable(TEXT("GAME_ASSET_PIPELINE_ROOT"));
		}
		if (Root.IsEmpty())
		{
			const FString Candidate = FPaths::Combine(FPaths::ProjectDir(), TEXT("scripts"), ScriptName);
			if (FPaths::FileExists(Candidate)) return Candidate;
			return ScriptName;
		}
		return FPaths::Combine(Root, TEXT("scripts"), ScriptName);
	}

	FString QuoteArg(const FString& Value)
	{
		FString Escaped = Value;
		Escaped.ReplaceInline(TEXT("\""), TEXT("\\\""));
		return FString::Printf(TEXT("\"%s\""), *Escaped);
	}

	FString ResolvePythonExe(const FString& Requested)
	{
		if (!Requested.IsEmpty() && FPaths::FileExists(Requested))
		{
			return Requested;
		}
#if PLATFORM_WINDOWS
		// Search PATH for python.exe (ExecProcess needs an absolute or resolvable executable path)
		const FString EnvPath = FPlatformMisc::GetEnvironmentVariable(TEXT("PATH"));
		TArray<FString> Dirs;
		EnvPath.ParseIntoArray(Dirs, TEXT(";"), true);
		const FString ExeName = Requested.EndsWith(TEXT(".exe"), ESearchCase::IgnoreCase) ? Requested : (Requested + TEXT(".exe"));
		for (const FString& Dir : Dirs)
		{
			const FString Full = FPaths::Combine(Dir, ExeName);
			if (FPaths::FileExists(Full))
			{
				return Full;
			}
		}
#endif
		return Requested.IsEmpty() ? TEXT("python") : Requested;
	}
}

FADOLevelGroundingReport UAgentDataOpticsSubsystem::RunLevelGroundingDataOptics(
	UObject* WorldContextObject,
	const TArray<AActor*>& TargetActors,
	float MaxAllowedHoverMm,
	float MaxAllowedSinkMm,
	float TraceSearchDistanceCm,
	const FString& OptionalDiagnosticStripPngPath)
{
	FADOLevelGroundingReport Out;
	UWorld* World = GEngine ? GEngine->GetWorldFromContextObject(WorldContextObject, EGetWorldErrorMode::ReturnNull) : nullptr;
	if (!World && TargetActors.Num() > 0 && TargetActors[0])
	{
		World = TargetActors[0]->GetWorld();
	}
#if ADO_WITH_LEVEL_GROUNDING
	const ADO_NS::FLevelGroundingReport In = ADO_NS::RunLevelGroundingDataOptics(
		World, TargetActors, MaxAllowedHoverMm, MaxAllowedSinkMm, TraceSearchDistanceCm, OptionalDiagnosticStripPngPath);
	Out.bPassed = In.bPassed;
	Out.AuditedActorCount = In.AuditedActorCount;
	Out.FloatingActorCount = In.FloatingActorCount;
	Out.SunkActorCount = In.SunkActorCount;
	Out.UnsupportedActorCount = In.UnsupportedActorCount;
	Out.WorstFloatingGapMm = In.WorstFloatingGapMm;
	Out.WorstSunkDepthMm = In.WorstSunkDepthMm;
	Out.WorstActorName = In.WorstActorName;
	for (const ADO_NS::FLevelGroundedActorMetric& M : In.ActorMetrics)
	{
		FADOLevelGroundedActorMetric OM;
		OM.ActorName = M.ActorName;
		OM.bHasSupportingSurface = M.bHasSupportingSurface;
		OM.bFloating = M.bFloating;
		OM.bSunk = M.bSunk;
		OM.MinGapToSurfaceMm = M.MinGapToSurfaceMm;
		OM.P50GapToSurfaceMm = M.P50GapToSurfaceMm;
		OM.MaxGapToSurfaceMm = M.MaxGapToSurfaceMm;
		OM.SurfaceSlopeDeg = M.SurfaceSlopeDeg;
		OM.BottomCenterWorld = M.BottomCenterWorld;
		Out.ActorMetrics.Add(MoveTemp(OM));
	}
	Out.DiagnosticStripPngPath = In.DiagnosticStripPngPath;
	Out.SummaryLog = In.SummaryLog;
#endif
	return Out;
}

FADOLocomotionVatReport UAgentDataOpticsSubsystem::RunLocomotionVatDataOptics(
	UPrimitiveComponent* TargetComponent,
	UAnimSequenceBase* OptionalAnimationAsset,
	int32 NumPhases,
	float DurationSec,
	float MinExpectedMotionCm,
	float MaxAllowedJumpMm,
	float MaxAllowedFootSlideCmPerSec,
	const FString& OptionalDiagnosticStripPngPath)
{
	FADOLocomotionVatReport Out;
#if ADO_WITH_LOCOMOTION_VAT
	const ADO_NS::FLocomotionVatReport In = ADO_NS::RunLocomotionVatDataOptics(
		TargetComponent, OptionalAnimationAsset, NumPhases, DurationSec,
		MinExpectedMotionCm, MaxAllowedJumpMm, MaxAllowedFootSlideCmPerSec, OptionalDiagnosticStripPngPath);
	Out.ComponentName = In.ComponentName;
	Out.bPassed = In.bPassed;
	Out.bUsedHardwareRhi = In.bUsedHardwareRhi;
	Out.bDetectedFrozenMotion = In.bDetectedFrozenMotion;
	Out.bDetectedSkinningSpike = In.bDetectedSkinningSpike;
	Out.bDetectedFootSkate = In.bDetectedFootSkate;
	Out.FailureCode = In.FailureCode;
	Out.EvaluatedPhaseCount = In.EvaluatedPhaseCount;
	Out.PeakMeanDisplacementCm = In.PeakMeanDisplacementCm;
	Out.PeakVertexJumpMm = In.PeakVertexJumpMm;
	Out.PeakFootSlideCmPerSec = In.PeakFootSlideCmPerSec;
	for (const ADO_NS::FLocomotionPhaseSample& S : In.PhaseSamples)
	{
		FADOLocomotionPhaseSample OS;
		OS.TimeSec = S.TimeSec;
		OS.MeanVertexDisplacementCm = S.MeanVertexDisplacementCm;
		OS.MaxVertexJumpMm = S.MaxVertexJumpMm;
		OS.MinFootZCm = S.MinFootZCm;
		OS.FootHorizontalSlideCmPerSec = S.FootHorizontalSlideCmPerSec;
		Out.PhaseSamples.Add(OS);
	}
	Out.DiagnosticStripPngPath = In.DiagnosticStripPngPath;
	Out.SummaryLog = In.SummaryLog;
#endif
	return Out;
}

FADOLumenLookdevReport UAgentDataOpticsSubsystem::RunLumenLookdevDataOptics(
	AActor* TargetActor,
	int32 Resolution,
	float MaxAllowedCoalRatio,
	float MaxAllowedSnowRatio,
	float MaxAllowedHdrClipRatio,
	float MaxAllowedGrazingGlareRatio,
	const FString& OptionalDiagnosticStripPngPath)
{
	FADOLumenLookdevReport Out;
#if ADO_WITH_LUMEN_LOOKDEV
	const ADO_NS::FLumenLookdevReport In = ADO_NS::RunLumenLookdevDataOptics(
		TargetActor, Resolution, MaxAllowedCoalRatio, MaxAllowedSnowRatio,
		MaxAllowedHdrClipRatio, MaxAllowedGrazingGlareRatio, OptionalDiagnosticStripPngPath);
	Out.TargetName = In.TargetName;
	Out.bPassed = In.bPassed;
	Out.bUsedHardwareRhi = In.bUsedHardwareRhi;
	Out.bFallbackMaterialDetected = In.bFallbackMaterialDetected;
	Out.bDetectedCoalAlbedoTrap = In.bDetectedCoalAlbedoTrap;
	Out.bDetectedSnowAlbedoTrap = In.bDetectedSnowAlbedoTrap;
	Out.bDetectedHdrClipping = In.bDetectedHdrClipping;
	Out.bDetectedGrazingFresnelGlare = In.bDetectedGrazingFresnelGlare;
	Out.FailureCode = In.FailureCode;
	Out.ForegroundPixelCount = In.ForegroundPixelCount;
	Out.MeanBaseColorLuminance = In.MeanBaseColorLuminance;
	Out.DarkCoalRatio = In.DarkCoalRatio;
	Out.BlownSnowRatio = In.BlownSnowRatio;
	Out.HdrClippedHighlightRatio = In.HdrClippedHighlightRatio;
	Out.CrushedBlackRatio = In.CrushedBlackRatio;
	Out.GrazingFresnelGlareRatio = In.GrazingFresnelGlareRatio;
	Out.EstimatedDynamicRangeStops = In.EstimatedDynamicRangeStops;
	Out.CheckerboardScore = In.CheckerboardScore;
	Out.DiagnosticStripPngPath = In.DiagnosticStripPngPath;
	Out.SummaryLog = In.SummaryLog;
#endif
	return Out;
}

FADOUmgHudOpticsReport UAgentDataOpticsSubsystem::RunUmgHudPngDataOptics(
	const FString& HudPngPath,
	const FString& OptionalHoverPngPath,
	float MaxAllowedOuterWingLeakRatio,
	float MinWcagContrastRatio,
	float MaxAllowedHoverJitterPx,
	const FString& OptionalDiagnosticStripPngPath)
{
	FADOUmgHudOpticsReport Out;
#if ADO_WITH_UMG_HUD
	const ADO_NS::FUmgHudOpticsReport In = ADO_NS::RunUmgHudPngDataOptics(
		HudPngPath, OptionalHoverPngPath, MaxAllowedOuterWingLeakRatio,
		MinWcagContrastRatio, MaxAllowedHoverJitterPx, OptionalDiagnosticStripPngPath);
	Out.bPassed = In.bPassed;
	Out.bIsUltrawideCanvas = In.bIsUltrawideCanvas;
	Out.bDetectedOuterWingSafeZoneLeak = In.bDetectedOuterWingSafeZoneLeak;
	Out.bDetectedLowContrastOnSnow = In.bDetectedLowContrastOnSnow;
	Out.bDetectedLowContrastOnDungeon = In.bDetectedLowContrastOnDungeon;
	Out.bDetectedHoverLayoutJitter = In.bDetectedHoverLayoutJitter;
	Out.FailureCode = In.FailureCode;
	Out.Width = In.Width;
	Out.Height = In.Height;
	Out.AspectRatio = In.AspectRatio;
	Out.ActiveUiPixelCount = In.ActiveUiPixelCount;
	Out.OuterWingLeakPixelCount = In.OuterWingLeakPixelCount;
	Out.OuterWingLeakRatio = In.OuterWingLeakRatio;
	Out.MeanWcagContrastOnSnow = In.MeanWcagContrastOnSnow;
	Out.MeanWcagContrastOnDungeon = In.MeanWcagContrastOnDungeon;
	Out.HoverPixelDiffRatio = In.HoverPixelDiffRatio;
	Out.HoverCentroidShiftPx = In.HoverCentroidShiftPx;
	Out.DiagnosticStripPngPath = In.DiagnosticStripPngPath;
	Out.SummaryLog = In.SummaryLog;
#endif
	return Out;
}

FADONiagaraVfxOpticsReport UAgentDataOpticsSubsystem::RunNiagaraVfxDataOptics(
	UPrimitiveComponent* VfxComponent,
	int32 Resolution,
	float MaxAllowedBoundsSpanCm,
	float MaxAllowedPeakHdrLuminance,
	float MaxAllowedOverbrightRatio,
	const FString& OptionalDiagnosticStripPngPath)
{
	FADONiagaraVfxOpticsReport Out;
#if ADO_WITH_NIAGARA_VFX
	const ADO_NS::FNiagaraVfxOpticsReport In = ADO_NS::RunNiagaraVfxDataOptics(
		VfxComponent, Resolution, MaxAllowedBoundsSpanCm, MaxAllowedPeakHdrLuminance,
		MaxAllowedOverbrightRatio, OptionalDiagnosticStripPngPath);
	Out.ComponentName = In.ComponentName;
	Out.bPassed = In.bPassed;
	Out.bUsedHardwareRhi = In.bUsedHardwareRhi;
	Out.bDetectedInvisibleOrDeadEmitter = In.bDetectedInvisibleOrDeadEmitter;
	Out.bDetectedNanOrInfPixels = In.bDetectedNanOrInfPixels;
	Out.bDetectedOverbrightBlowout = In.bDetectedOverbrightBlowout;
	Out.bDetectedBoundsExplosion = In.bDetectedBoundsExplosion;
	Out.FailureCode = In.FailureCode;
	Out.DifferentialActivePixelCount = In.DifferentialActivePixelCount;
	Out.ActiveScreenCoverageRatio = In.ActiveScreenCoverageRatio;
	Out.NanOrInfPixelCount = In.NanOrInfPixelCount;
	Out.PeakHdrLuminance = In.PeakHdrLuminance;
	Out.OverbrightPixelRatio = In.OverbrightPixelRatio;
	Out.BoundsSpanCm = In.BoundsSpanCm;
	Out.TemporalDeltaRms = In.TemporalDeltaRms;
	Out.DiagnosticStripPngPath = In.DiagnosticStripPngPath;
	Out.SummaryLog = In.SummaryLog;
#endif
	return Out;
}

FADOExternalLearnedOpticsReport UAgentDataOpticsSubsystem::RunExternalLearnedCharacterOptics(
	const FString& RoiDirectory,
	const FString& ReferenceFaceImagePath,
	const FString& Style,
	const FString& OutputDirectory,
	const FString& GameAssetPipelineRoot,
	const FString& OptionalServerUrl,
	const FString& PythonExecutable)
{
	FADOExternalLearnedOpticsReport Out;
	const FString ScriptPath = ResolveGameAssetPipelineScript(GameAssetPipelineRoot, TEXT("data_optics.py"));
	if (!FPaths::FileExists(ScriptPath))
	{
		Out.SummaryLog = FString::Printf(TEXT("[AgentDataOptics — Bridge] Script not found: %s"), *ScriptPath);
		return Out;
	}

	const FString OutDir = OutputDirectory.IsEmpty() ? FPaths::Combine(RoiDirectory, TEXT("learned_optics")) : OutputDirectory;
	FString Params = FString::Printf(
		TEXT("%s character --roi-dir %s --style %s --out-dir %s"),
		*QuoteArg(ScriptPath), *QuoteArg(RoiDirectory), *QuoteArg(Style.IsEmpty() ? TEXT("realistic") : Style), *QuoteArg(OutDir));
	if (!ReferenceFaceImagePath.IsEmpty())
	{
		Params += FString::Printf(TEXT(" --ref-face %s"), *QuoteArg(ReferenceFaceImagePath));
	}
	if (!OptionalServerUrl.IsEmpty())
	{
		Params += FString::Printf(TEXT(" --server %s"), *QuoteArg(OptionalServerUrl));
	}

	int32 ReturnCode = -1;
	FString StdOut, StdErr;
	const bool bRan = FPlatformProcess::ExecProcess(*ResolvePythonExe(PythonExecutable), *Params, &ReturnCode, &StdOut, &StdErr);
	Out.bExecuted = bRan;

	const FString JsonPath = FPaths::Combine(OutDir, TEXT("learned_optics_report.json"));
	Out.RawJsonPath = JsonPath;
	FString JsonStr;
	if (!FFileHelper::LoadFileToString(JsonStr, *JsonPath))
	{
		Out.SummaryLog = FString::Printf(TEXT("[AgentDataOptics — Bridge] Learned optics did not write %s (rc=%d): %s"), *JsonPath, ReturnCode, *StdErr.Left(300));
		return Out;
	}

	TSharedPtr<FJsonObject> RootObj;
	const TSharedRef<TJsonReader<>> Reader = TJsonReaderFactory<>::Create(JsonStr);
	if (FJsonSerializer::Deserialize(Reader, RootObj) && RootObj.IsValid())
	{
		RootObj->TryGetStringField(TEXT("status"), Out.Status);
		Out.bPassed = !Out.Status.Equals(TEXT("FAIL"), ESearchCase::IgnoreCase);

		const TArray<TSharedPtr<FJsonValue>>* ArrPtr = nullptr;
		if (RootObj->TryGetArrayField(TEXT("flags"), ArrPtr))
		{
			for (const TSharedPtr<FJsonValue>& V : *ArrPtr) { FString S; if (V && V->TryGetString(S)) Out.Flags.Add(S); }
		}
		if (RootObj->TryGetArrayField(TEXT("warnings"), ArrPtr))
		{
			for (const TSharedPtr<FJsonValue>& V : *ArrPtr) { FString S; if (V && V->TryGetString(S)) Out.Warnings.Add(S); }
		}

		const TSharedPtr<FJsonObject>* Sub = nullptr;
		if (RootObj->TryGetObjectField(TEXT("detection"), Sub) && Sub && (*Sub).IsValid())
		{
			const TSharedPtr<FJsonObject>* Front = nullptr;
			const TSharedPtr<FJsonObject>* Pbr = nullptr;
			if ((*Sub)->TryGetObjectField(TEXT("front"), Front) && (*Front)->TryGetObjectField(TEXT("pbr"), Pbr))
			{
				double V = 0.0;
				if ((*Pbr)->TryGetNumberField(TEXT("det_score"), V)) Out.FaceDetScoreFrontPbr = static_cast<float>(V);
			}
		}
		if (RootObj->TryGetObjectField(TEXT("identity"), Sub) && Sub && (*Sub).IsValid())
		{
			double V = 0.0;
			if ((*Sub)->TryGetNumberField(TEXT("arcface_cosine"), V)) Out.ArcFaceIdentityCosine = static_cast<float>(V);
		}
		if (RootObj->TryGetObjectField(TEXT("structure"), Sub) && Sub && (*Sub).IsValid())
		{
			double V = 0.0;
			if ((*Sub)->TryGetNumberField(TEXT("dino_patch_cos_mean"), V)) Out.DinoPatchCosineMean = static_cast<float>(V);
			if ((*Sub)->TryGetNumberField(TEXT("lpips_alex"), V)) Out.LpipsAlex = static_cast<float>(V);
		}
		if (RootObj->TryGetObjectField(TEXT("normal_relief"), Sub) && Sub && (*Sub).IsValid())
		{
			double V = 0.0;
			if ((*Sub)->TryGetNumberField(TEXT("mean_deg"), V)) Out.NormalMeanDeg = static_cast<float>(V);
			if ((*Sub)->TryGetNumberField(TEXT("p90_deg"), V)) Out.NormalP90Deg = static_cast<float>(V);
			if ((*Sub)->TryGetNumberField(TEXT("relief_ratio_3d_vs_prior"), V)) Out.NormalReliefRatio = static_cast<float>(V);
		}
		if (RootObj->TryGetObjectField(TEXT("outputs"), Sub) && Sub && (*Sub).IsValid())
		{
			(*Sub)->TryGetStringField(TEXT("strip"), Out.LearnedFaceStripPngPath);
		}
	}

	Out.SummaryLog = FString::Printf(
		TEXT("[AgentDataOptics — Bridge Learned] %s | Det=%.2f ArcFace=%.2f DINO=%.2f LPIPS=%.2f Normal=%.1fdeg(P90=%.1f,Ratio=%.2f) | Flags=%d"),
		*Out.Status, Out.FaceDetScoreFrontPbr, Out.ArcFaceIdentityCosine, Out.DinoPatchCosineMean,
		Out.LpipsAlex, Out.NormalMeanDeg, Out.NormalP90Deg, Out.NormalReliefRatio, Out.Flags.Num());
	return Out;
}

FADOBlindCriticPacketReport UAgentDataOpticsSubsystem::BuildBlindCriticPacket(
	const FString& ArtBrief,
	const FString& ReferenceImagePath,
	const TArray<FString>& StripPngPaths,
	const FString& OutputDirectory,
	const FString& GameAssetPipelineRoot,
	const FString& PythonExecutable)
{
	FADOBlindCriticPacketReport Out;
	const FString ScriptPath = ResolveGameAssetPipelineScript(GameAssetPipelineRoot, TEXT("blind_critic.py"));
	if (!FPaths::FileExists(ScriptPath))
	{
		Out.SummaryLog = FString::Printf(TEXT("[AgentDataOptics — Bridge] Script not found: %s"), *ScriptPath);
		return Out;
	}

	FString Params = FString::Printf(
		TEXT("%s --brief %s --ref-image %s --out-dir %s --backend packet"),
		*QuoteArg(ScriptPath), *QuoteArg(ArtBrief), *QuoteArg(ReferenceImagePath), *QuoteArg(OutputDirectory));
	for (const FString& Strip : StripPngPaths)
	{
		if (!Strip.IsEmpty())
		{
			Params += FString::Printf(TEXT(" --strip %s"), *QuoteArg(Strip));
		}
	}

	int32 ReturnCode = -1;
	FString StdOut, StdErr;
	FPlatformProcess::ExecProcess(*ResolvePythonExe(PythonExecutable), *Params, &ReturnCode, &StdOut, &StdErr);

	const FString PacketDir = FPaths::Combine(OutputDirectory, TEXT("blind_critic_packet"));
	const FString ManifestPath = FPaths::Combine(PacketDir, TEXT("packet_manifest.json"));
	FString ManifestStr;
	if (ReturnCode == 0 && FFileHelper::LoadFileToString(ManifestStr, *ManifestPath))
	{
		TSharedPtr<FJsonObject> RootObj;
		const TSharedRef<TJsonReader<>> Reader = TJsonReaderFactory<>::Create(ManifestStr);
		if (FJsonSerializer::Deserialize(Reader, RootObj) && RootObj.IsValid())
		{
			RootObj->TryGetStringField(TEXT("packet_id"), Out.PacketId);
		}
		Out.bSuccess = true;
		Out.PacketDirectory = FPaths::ConvertRelativePathToFull(PacketDir);
		Out.PromptFilePath = FPaths::Combine(Out.PacketDirectory, TEXT("prompt.md"));
		Out.VerdictSchemaPath = FPaths::Combine(Out.PacketDirectory, TEXT("verdict_schema.json"));
		Out.SummaryLog = FString::Printf(TEXT("[AgentDataOptics — Bridge CriticPacket] OK id=%s -> %s"), *Out.PacketId, *Out.PacketDirectory);
	}
	else
	{
		Out.SummaryLog = FString::Printf(TEXT("[AgentDataOptics — Bridge CriticPacket] Failed (rc=%d): %s"), ReturnCode, *StdErr.Left(300));
	}
	return Out;
}

FADOEscalationRouteReport UAgentDataOpticsSubsystem::RouteDataOpticsEscalation(
	const TArray<FString>& MeshReportPaths,
	const FString& UeReportPath,
	const FString& LearnedReportPath,
	const FString& CriticVerdictPath,
	const FString& OutputJsonPath,
	const FString& GameAssetPipelineRoot,
	const FString& PythonExecutable)
{
	FADOEscalationRouteReport Out;
	const FString ScriptPath = ResolveGameAssetPipelineScript(GameAssetPipelineRoot, TEXT("blind_critic.py"));
	if (!FPaths::FileExists(ScriptPath))
	{
		Out.SummaryLog = FString::Printf(TEXT("[AgentDataOptics — Bridge] Script not found: %s"), *ScriptPath);
		return Out;
	}

	FString Params = FString::Printf(TEXT("%s route"), *QuoteArg(ScriptPath));
	for (const FString& Mp : MeshReportPaths)
	{
		if (!Mp.IsEmpty()) Params += FString::Printf(TEXT(" --mesh-report %s"), *QuoteArg(Mp));
	}
	if (!UeReportPath.IsEmpty()) Params += FString::Printf(TEXT(" --ue-report %s"), *QuoteArg(UeReportPath));
	if (!LearnedReportPath.IsEmpty()) Params += FString::Printf(TEXT(" --learned-report %s"), *QuoteArg(LearnedReportPath));
	if (!CriticVerdictPath.IsEmpty()) Params += FString::Printf(TEXT(" --verdict %s"), *QuoteArg(CriticVerdictPath));
	if (!OutputJsonPath.IsEmpty()) Params += FString::Printf(TEXT(" --out %s"), *QuoteArg(OutputJsonPath));

	int32 ReturnCode = -1;
	FString StdOut, StdErr;
	Out.bExecuted = FPlatformProcess::ExecProcess(*ResolvePythonExe(PythonExecutable), *Params, &ReturnCode, &StdOut, &StdErr);
	Out.ExitCode = ReturnCode;

	FString JsonStr = StdOut;
	if (!OutputJsonPath.IsEmpty() && FPaths::FileExists(OutputJsonPath))
	{
		FFileHelper::LoadFileToString(JsonStr, *OutputJsonPath);
	}

	TSharedPtr<FJsonObject> RootObj;
	const TSharedRef<TJsonReader<>> Reader = TJsonReaderFactory<>::Create(JsonStr);
	if (FJsonSerializer::Deserialize(Reader, RootObj) && RootObj.IsValid())
	{
		RootObj->TryGetStringField(TEXT("route"), Out.Route);
		RootObj->TryGetBoolField(TEXT("final"), Out.bFinal);
		RootObj->TryGetBoolField(TEXT("needs_blind_critic"), Out.bNeedsBlindCritic);
		RootObj->TryGetStringField(TEXT("next_action"), Out.NextAction);
		const TArray<TSharedPtr<FJsonValue>>* ArrPtr = nullptr;
		if (RootObj->TryGetArrayField(TEXT("reasons"), ArrPtr))
		{
			for (const TSharedPtr<FJsonValue>& V : *ArrPtr) { FString S; if (V && V->TryGetString(S)) Out.Reasons.Add(S); }
		}
	}

	Out.SummaryLog = FString::Printf(
		TEXT("[AgentDataOptics — Bridge Route] route=%s final=%s needs_critic=%s rc=%d"),
		*Out.Route, Out.bFinal ? TEXT("true") : TEXT("false"), Out.bNeedsBlindCritic ? TEXT("true") : TEXT("false"), Out.ExitCode);
	return Out;
}
