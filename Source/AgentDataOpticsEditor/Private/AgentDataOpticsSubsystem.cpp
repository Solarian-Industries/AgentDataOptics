// Copyright 2026 Solarian Industries LLC. All Rights Reserved.

#include "AgentDataOpticsSubsystem.h"
#include "AgentDataOpticsUiLayoutCollector.h"

#include "ADO/ADO_AnimPipelineOptics.h"
#include "ADO/ADO_BareSkinOptics.h"
#include "ADO/ADO_BodyGloveOptics.h"
#include "ADO/ADO_ClothMorphTransientOptics.h"
#include "ADO/ADO_ClothSolverOptics.h"
#include "ADO/ADO_ClothTemporalJitterOptics.h"
#include "ADO/ADO_ContourSymmetry.h"
#include "ADO/ADO_DeformationDiff.h"
#include "ADO/ADO_Destructible.h"
#include "ADO/ADO_DrapeAndLayering.h"
#include "ADO/ADO_ExtremePoseOptics.h"
#include "ADO/ADO_GarmentFit.h"
#include "ADO/ADO_Groom.h"
#include "ADO/ADO_IntraMeshDynamicsOptics.h"
#include "ADO/ADO_LevelGrounding.h"
#include "ADO/ADO_LocomotionVat.h"
#include "ADO/ADO_LodPoseParity.h"
#include "ADO/ADO_LumenLookdev.h"
#include "ADO/ADO_MorphologyOptics.h"
#include "ADO/ADO_ShapeDescription.h"
#include "ADO/ADO_MultiComponent.h"
#include "ADO/ADO_NaniteOptics.h"
#include "ADO/ADO_NiagaraVfx.h"
#include "ADO/ADO_OptionalBackends.h"
#include "ADO/ADO_PerfOptics.h"
#include "ADO/ADO_PhysicsAssetOptics.h"
#include "ADO/ADO_PoseIntegrity.h"
#include "ADO/ADO_RhiGuards.h"
#include "ADO/ADO_SceneLabels.h"
#include "ADO/ADO_SeamDiff.h"
#include "ADO/ADO_SilhouetteAndTrimOptics.h"
#include "ADO/ADO_SkinCache.h"
#include "ADO/ADO_SkinWeightOptics.h"
#include "ADO/ADO_StrideRatchetOptics.h"
#include "ADO/ADO_PngStrip.h"
#include "ADO/ADO_TopologyAudit.h"
#include "ADO/ADO_UiLayout.h"
#include "ADO/ADO_UmgHud.h"

#include "Animation/PoseAsset.h"
#include "Blueprint/UserWidget.h"
#include "Blueprint/WidgetBlueprintGeneratedClass.h"
#include "Blueprint/WidgetTree.h"
#include "Camera/CameraComponent.h"
#include "Components/DynamicEntryBoxBase.h"
#include "Components/ListViewBase.h"
#include "Components/NamedSlot.h"
#include "Components/NamedSlotInterface.h"
#include "Components/NativeWidgetHost.h"
#include "Components/PanelWidget.h"
#include "Dom/JsonObject.h"
#include "Editor.h"
#include "Engine/Blueprint.h"
#include "Engine/Engine.h"
#include "Engine/GameViewportClient.h"
#include "Engine/TextureRenderTarget2D.h"
#include "Engine/UserInterfaceSettings.h"
#include "Engine/World.h"
#include "EngineUtils.h"
#include "Framework/Application/SlateApplication.h"
#include "HAL/FileManager.h"
#include "HAL/PlatformMisc.h"
#include "HAL/PlatformProcess.h"
#include "HAL/PlatformTime.h"
#include "Interfaces/IPluginManager.h"
#include "Misc/App.h"
#include "Misc/EngineVersion.h"
#include "Misc/FileHelper.h"
#include "Misc/Paths.h"
#include "PhysicsEngine/PhysicsAsset.h"
#include "RHI.h"
#include "RenderingThread.h"
#include "Serialization/JsonReader.h"
#include "Serialization/JsonSerializer.h"
#include "Serialization/JsonWriter.h"
#include "Slate/WidgetRenderer.h"
#include "ToolsetCore/ToolsetRegistration.h"

UAgentDataOpticsSubsystem::UAgentDataOpticsSubsystem() = default;
UAgentDataOpticsSubsystem::~UAgentDataOpticsSubsystem() = default;

void UAgentDataOpticsSubsystem::Initialize(FSubsystemCollectionBase& Collection)
{
	Super::Initialize(Collection);
	// Register with UE 5.9's native MCP ToolsetRegistry via core ToolsetCore (zero plugin dependency):
	// waits for ToolsetRegistry if loaded later, and does nothing cleanly if ToolsetRegistry is disabled.
	if (!HasAnyFlags(RF_ClassDefaultObject))
	{
		ToolsetRegistration = MakeUnique<UE::Toolset::FToolsetRegistration>(StaticClass());
	}
}

void UAgentDataOpticsSubsystem::Deinitialize()
{
	ToolsetRegistration.Reset();
	Super::Deinitialize();
}

UObject* UAgentDataOpticsSubsystem::ResolveToolDispatchTarget() const
{
	return GEditor ? GEditor->GetEditorSubsystem<UAgentDataOpticsSubsystem>() : nullptr;
}

namespace
{
	// Reject CDOs, archetypes, Blueprint SCS component templates, and saved UWidgetBlueprint::WidgetTree
	// widgets (whose RF_ArchetypeObject flag is stripped on PostLoad in UE 5.9 WidgetBlueprint.cpp:1075),
	// while still permitting genuine raw assets (UStaticMesh/USkeletalMesh/UMaterialInterface/UGeometryCollection)
	// and UWorld targets on asset-accepting APIs.
	bool IsRejectedTemplateObject(const UObject* Obj)
	{
		// Let nullptr pass through so each Core lens produces its canonical null-input FailureCode / anomaly.
		if (Obj == nullptr) return false;
		if (!IsValid(Obj)) return true;
		if (Obj->IsTemplate()) return true;
		if ((Obj->GetTypedOuter<UBlueprint>() != nullptr || Obj->GetTypedOuter<UClass>() != nullptr) &&
			(Obj->IsA<AActor>() || Obj->IsA<UActorComponent>() || Obj->IsA<UWidget>()))
		{
			return true;
		}
		return false;
	}

	TArray<FADOOpticsVertexOffender> ConvertOpticsOffenders(const TArray<ADO_NS::FOpticsVertexOffender>& In)
	{
		TArray<FADOOpticsVertexOffender> Out;
		Out.Reserve(In.Num());
		for (const ADO_NS::FOpticsVertexOffender& Src : In)
		{
			FADOOpticsVertexOffender Dst;
			Dst.VertexIndex = Src.VertexIndex;
			Dst.FrameIndex = Src.FrameIndex;
			Dst.IssueType = Src.IssueType;
			Dst.RegionName = Src.RegionName;
			Dst.BoneName = Src.BoneName;
			Dst.LocationCm = Src.LocationCm;
			Dst.SeverityMm = Src.SeverityMm;
			Dst.SecondaryMetricMm = Src.SecondaryMetricMm;
			Dst.bIsBurialRescue = Src.bIsBurialRescue;
			Dst.Detail = Src.Detail;
			Out.Add(MoveTemp(Dst));
		}
		return Out;
	}

	FADOMeshValidationStamp ConvertMeshStamp(const ADO_NS::FMeshValidationStamp& In)
	{
		FADOMeshValidationStamp Out;
		Out.bReadActualGpuSkinCacheVram = In.bReadActualGpuSkinCacheVram;
		Out.bCapturedGbufferAovs = In.bCapturedGbufferAovs;
		Out.ActiveRenderedLOD = In.ActiveRenderedLOD;
		Out.RenderedVertexCount = In.RenderedVertexCount;
		Out.RenderedTriangleCount = In.RenderedTriangleCount;
		Out.FocusRegionVertexCount = In.FocusRegionVertexCount;
		Out.GpuApexWorldLocation = In.GpuApexWorldLocation;
		Out.MaxCpuBoneOnlyVsGpuMm = In.MaxCpuBoneOnlyVsGpuMm;
		Out.MaxCpuFullVsGpuMm = In.MaxCpuFullVsGpuMm;
		Out.GpuFoldedOrDegenerateTriangleCount = In.GpuFoldedOrDegenerateTriangleCount;
		Out.GpuMaxDihedralCreaseDeg = In.GpuMaxDihedralCreaseDeg;
		Out.GpuMaxGeometricFaceSlopeDeg = In.GpuMaxGeometricFaceSlopeDeg;
		Out.GpuMaxShadingNormalTiltDeg = In.GpuMaxShadingNormalTiltDeg;
		Out.GpuInvertedVertexNormalCount = In.GpuInvertedVertexNormalCount;
		Out.GpuShadingVsSmoothGeoNormalP95Deg = In.GpuShadingVsSmoothGeoNormalP95Deg;
		Out.GpuMaxEdgeStretchRatio = In.GpuMaxEdgeStretchRatio;
		Out.GpuMinEdgeCompressionRatio = In.GpuMinEdgeCompressionRatio;
		Out.GpuLocalApexProminenceMm = In.GpuLocalApexProminenceMm;
		Out.GpuMinGarmentToBodyClearanceMm = In.GpuMinGarmentToBodyClearanceMm;
		Out.bMeasuredGarmentBodyClearance = In.bMeasuredGarmentBodyClearance;
		Out.GpuPokeThroughVertexCount = In.GpuPokeThroughVertexCount;
		Out.GbufferTargetForegroundPixelCount = In.GbufferTargetForegroundPixelCount;
		Out.GbufferBackgroundPinholePixelCount = In.GbufferBackgroundPinholePixelCount;
		Out.GbufferLocalApexProminenceMm = In.GbufferLocalApexProminenceMm;
		Out.GbufferMaxWorldNormalTiltDeg = In.GbufferMaxWorldNormalTiltDeg;
		Out.GbufferMicroNormalRoughnessDeg = In.GbufferMicroNormalRoughnessDeg;
		Out.GbufferMaxAdjacentNormalStepDeg = In.GbufferMaxAdjacentNormalStepDeg;
		Out.GbufferBaseColorMeanLuminance = In.GbufferBaseColorMeanLuminance;
		Out.GbufferBaseColorDarkCoalRatio = In.GbufferBaseColorDarkCoalRatio;
		Out.GbufferBaseColorBlownWhiteRatio = In.GbufferBaseColorBlownWhiteRatio;
		Out.GbufferHdrClippedPixelRatio = In.GbufferHdrClippedPixelRatio;
		Out.GbufferFallbackCheckerboardScore = In.GbufferFallbackCheckerboardScore;
		Out.bGbufferFallbackMaterialDetected = In.bGbufferFallbackMaterialDetected;
		Out.MaxUvAreaStretchRatio = In.MaxUvAreaStretchRatio;
		Out.P95UvAreaStretchRatio = In.P95UvAreaStretchRatio;
		Out.MaxUvAnisotropyRatio = In.MaxUvAnisotropyRatio;
		Out.P95UvAnisotropyRatio = In.P95UvAnisotropyRatio;
		Out.MicroSkinTilingParameter = In.MicroSkinTilingParameter;
		Out.GbufferRoughnessMean = In.GbufferRoughnessMean;
		Out.GbufferRoughnessP10 = In.GbufferRoughnessP10;
		Out.GbufferSubsurfaceLuminanceRatio = In.GbufferSubsurfaceLuminanceRatio;
		Out.OpenBoundaryExcludedPokeCount = In.OpenBoundaryExcludedPokeCount;
		Out.bRoiCroppedAtFrameBorder = In.bRoiCroppedAtFrameBorder;
		Out.TopOffenders = ConvertOpticsOffenders(In.TopOffenders);
		Out.DiagnosticStripPngPath = In.DiagnosticStripPngPath;
		Out.SummaryJson = In.SummaryJson;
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
	int32 Resolution,
	FName OptionalFocusBoneName)
{
	if (IsRejectedTemplateObject(TargetComponent) ||
		(OptionalUnderlyingBodyComponent != nullptr && IsRejectedTemplateObject(OptionalUnderlyingBodyComponent)))
	{
		FADOMeshValidationStamp Out;
		Out.SummaryLog = TEXT("[AgentDataOptics — Mesh] Rejected invalid or CDO/Blueprint template component.");
		return Out;
	}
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
		Resolution,
		OptionalFocusBoneName));
}

FADOFourAngleMeshReport UAgentDataOpticsSubsystem::RunMeshFourAngleDataOptics(
	UPrimitiveComponent* TargetComponent,
	FVector WorldFocusPoint,
	FVector ForwardHint,
	float FocusRadiusCm,
	const FString& OutputDirectory,
	const FString& FilePrefix,
	float CameraFovDeg,
	UPrimitiveComponent* OptionalUnderlyingBodyComponent,
	int32 Resolution,
	FName OptionalFocusBoneName)
{
	if (IsRejectedTemplateObject(TargetComponent) ||
		(OptionalUnderlyingBodyComponent != nullptr && IsRejectedTemplateObject(OptionalUnderlyingBodyComponent)))
	{
		FADOFourAngleMeshReport Out;
		Out.FailureCode = TEXT("GEOMETRY_READBACK_FAILED");
		Out.SummaryLog = TEXT("[AgentDataOptics — MeshFourAngle] Rejected invalid or CDO/Blueprint template component.");
		return Out;
	}
	const ADO_NS::FFourAngleMeshReport In = ADO_NS::RunMeshFourAngleDataOptics(
		TargetComponent,
		WorldFocusPoint,
		ForwardHint,
		FocusRadiusCm,
		OutputDirectory,
		FilePrefix,
		CameraFovDeg,
		OptionalUnderlyingBodyComponent,
		Resolution,
		OptionalFocusBoneName);

	FADOFourAngleMeshReport Out;
	Out.ComponentName = In.ComponentName;
	Out.bUsedHardwareRhi = In.bUsedHardwareRhi;
	Out.bPassed = In.bPassed;
	Out.FailureCode = In.FailureCode;
	Out.EvaluatedViewCount = In.EvaluatedViewCount;
	Out.WorstFoldedTriangleCount = In.WorstFoldedTriangleCount;
	Out.WorstInvertedVertexNormalCount = In.WorstInvertedVertexNormalCount;
	Out.WorstShadingVsSmoothGeoNormalP95Deg = In.WorstShadingVsSmoothGeoNormalP95Deg;
	Out.WorstDihedralCreaseDeg = In.WorstDihedralCreaseDeg;
	Out.WorstEdgeStretchRatio = In.WorstEdgeStretchRatio;
	Out.MinEdgeCompressionRatio = In.MinEdgeCompressionRatio;
	Out.MinGarmentToBodyClearanceMm = In.MinGarmentToBodyClearanceMm;
	Out.TotalPokeThroughVertexCount = In.TotalPokeThroughVertexCount;
	Out.TotalBackgroundPinholePixels = In.TotalBackgroundPinholePixels;
	Out.bFallbackMaterialDetected = In.bFallbackMaterialDetected;
	Out.MaxMultiViewStaticDriftMm = In.MaxMultiViewStaticDriftMm;
	Out.FlippedTangentHandednessVertexCount = In.FlippedTangentHandednessVertexCount;
	Out.bDetectedNonIdempotentDeformer = In.bDetectedNonIdempotentDeformer;
	Out.WorstViewName = In.WorstViewName;
	Out.FrontStripPngPath = In.FrontStripPngPath;
	Out.SideStripPngPath = In.SideStripPngPath;
	Out.OverheadStripPngPath = In.OverheadStripPngPath;
	Out.UnderViewStripPngPath = In.UnderViewStripPngPath;
	Out.TopOffenders = ConvertOpticsOffenders(In.TopOffenders);
	Out.SummaryJson = In.SummaryJson;
	Out.SummaryLog = In.SummaryLog;
	Out.ViewStamps.Reserve(In.ViewStamps.Num());
	for (const ADO_NS::FMeshValidationStamp& S : In.ViewStamps)
	{
		Out.ViewStamps.Add(ConvertMeshStamp(S));
	}
	return Out;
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
	UPrimitiveComponent* OptionalUnderlyingBodyComponent,
	FVector LocalFocusOffset,
	FVector LocalOutwardAxis,
	float SubstepHz)
{
	if (IsRejectedTemplateObject(TargetComponent) ||
		(OptionalUnderlyingBodyComponent != nullptr && IsRejectedTemplateObject(OptionalUnderlyingBodyComponent)))
	{
		FADOAnimationValidationReport Out;
		Out.SummaryLog = TEXT("[AgentDataOptics — Animation] Rejected invalid or CDO/Blueprint template component.");
		return Out;
	}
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
		OptionalUnderlyingBodyComponent,
		[](USkeletalMeshComponent* Comp, UAnimSequenceBase*) -> USkeletalMeshComponent*
		{
			// Walk multi-hop LeaderPoseComponent chains iteratively with cycle & null-mesh guards.
			USkeletalMeshComponent* Cur = Comp;
			TSet<const USkeletalMeshComponent*> Visited;
			while (IsValid(Cur) && !Visited.Contains(Cur))
			{
				Visited.Add(Cur);
				USkeletalMeshComponent* Next = Cast<USkeletalMeshComponent>(Cur->LeaderPoseComponent.Get());
				if (!IsValid(Next) || Next->IsTemplate() || Next->GetSkeletalMeshAsset() == nullptr || Visited.Contains(Next))
				{
					break;
				}
				Cur = Next;
			}
			return Cur;
		},
		LocalFocusOffset,
		LocalOutwardAxis,
		SubstepHz);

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
	Out.TopOffenders = ConvertOpticsOffenders(In.TopOffenders);
	Out.SavedKeyframePaths = In.SavedKeyframePaths;
	Out.SavedDataOpticsStripPaths = In.SavedDataOpticsStripPaths;
	Out.SummaryJson = In.SummaryJson;
	Out.SummaryLog = In.SummaryLog;
	Out.FrameStamps.Reserve(In.FrameStamps.Num());
	for (const ADO_NS::FAnimationFrameStamp& FS : In.FrameStamps)
	{
		FADOAnimationFrameStamp OutFS;
		OutFS.TimeSec = FS.TimeSec;
		OutFS.FocusWorldLocation = FS.FocusWorldLocation;
		OutFS.LocalMaxVertexJumpMm = FS.LocalMaxVertexJumpMm;
		OutFS.LocalMaxVertexSpeedCmPerSec = FS.LocalMaxVertexSpeedCmPerSec;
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
	if (IsRejectedTemplateObject(TargetComponent) ||
		(OptionalUnderlyingBodyComponent != nullptr && IsRejectedTemplateObject(OptionalUnderlyingBodyComponent)))
	{
		return false;
	}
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
	UObject* OptionalWorldContext,
	const FString& OutputPngPath,
	FVector CameraLocation,
	FRotator CameraRotation,
	float FovDegrees,
	int32 Width,
	int32 Height,
	int32 WarmupFrames,
	float ExposureBias)
{
	UWorld* World = IsValid(OptionalWorldContext) ? Cast<UWorld>(OptionalWorldContext) : nullptr;
	if (!IsValid(World) && IsValid(OptionalWorldContext) && GEngine)
	{
		World = GEngine->GetWorldFromContextObject(OptionalWorldContext, EGetWorldErrorMode::ReturnNull);
	}
	if (!IsValid(World) && GEditor)
	{
		World = GEditor->GetEditorWorldContext().World();
	}
	if (!IsValid(World)) return false;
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
	if (IsRejectedTemplateObject(TargetActor))
	{
		FADOActorMultiComponentReport Out;
		Out.SummaryLog = TEXT("[AgentDataOptics — MultiComponent] Rejected invalid or CDO/Blueprint template actor.");
		return Out;
	}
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
	Out.FallbackMaterialComponentCount = In.FallbackMaterialComponentCount;
	Out.FallbackMaterialComponentNames = In.FallbackMaterialComponentNames;
	Out.IntentionalForegroundLimbPixels = In.IntentionalForegroundLimbPixels;
	Out.ExtremityHookIntersectionCount = In.ExtremityHookIntersectionCount;
	Out.ThroughHoleBackfaceSlitPixels = In.ThroughHoleBackfaceSlitPixels;
	Out.DitheredMaskedComponentCount = In.DitheredMaskedComponentCount;
	Out.FailureCodes = In.FailureCodes;
	Out.WorstDefectViewName = In.WorstDefectViewName;
	Out.WorstDefectViewScore = In.WorstDefectViewScore;
	Out.WorstDefectWorldLocation = In.WorstDefectWorldLocation;
	Out.DiagnosticStripPngPath = In.DiagnosticStripPngPath;
	Out.WorstDefectStripPngPath = In.WorstDefectStripPngPath;
	Out.WorstDefectZoomPngPath = In.WorstDefectZoomPngPath;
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

namespace
{
	FADOGarmentFitReport ConvertGarmentFitReport(const ADO_NS::FGarmentFitReport& In)
	{
		FADOGarmentFitReport Out;
		Out.BodyComponentName = In.BodyComponentName;
		Out.GarmentComponentName = In.GarmentComponentName;
		Out.AppliedGarmentStyle = In.AppliedGarmentStyle;
		Out.SupportSurfaceComponentCount = In.SupportSurfaceComponentCount;
		Out.bAutoIncludedCompanionFace = In.bAutoIncludedCompanionFace;
		Out.bUsedHardwareRhi = In.bUsedHardwareRhi;
		Out.bPassed = In.bPassed;
		Out.bDetectedFloatingGarment = In.bDetectedFloatingGarment;
		Out.bDetectedUnderbustShrinkWrap = In.bDetectedUnderbustShrinkWrap;
		Out.bDetectedSkirtLampshade = In.bDetectedSkirtLampshade;
		Out.bDetectedGravityInvertedPose = In.bDetectedGravityInvertedPose;
		Out.DetectedTorsoPitchFromUpDeg = In.DetectedTorsoPitchFromUpDeg;
		Out.FailureCode = In.FailureCode;
		Out.CollarRimGapP90Mm = In.CollarRimGapP90Mm;
		Out.ShoulderSupportP90Mm = In.ShoulderSupportP90Mm;
		Out.UpperBackP90Mm = In.UpperBackP90Mm;
		Out.UpperChestP90Mm = In.UpperChestP90Mm;
		Out.UnderbustDrapeP50Mm = In.UnderbustDrapeP50Mm;
		Out.SkirtLampshadeP90Mm = In.SkirtLampshadeP90Mm;
		Out.TotalPokeThroughVertexCount = In.TotalPokeThroughVertexCount;
		Out.TotalSupportHoverVertexCount = In.TotalSupportHoverVertexCount;
		Out.SubTriangleChordPokeCount = In.SubTriangleChordPokeCount;
		Out.WorstChordPokeMm = In.WorstChordPokeMm;
		Out.BustConvexCrestGapP90Mm = In.BustConvexCrestGapP90Mm;
		Out.BustApexCapGapP50Mm = In.BustApexCapGapP50Mm;
		Out.BustApexCapGapP90Mm = In.BustApexCapGapP90Mm;
		Out.UpperBustSlopeShelfDeg = In.UpperBustSlopeShelfDeg;
		Out.UnderbustFoldedFlapCount = In.UnderbustFoldedFlapCount;
		Out.WaistFoldedFlapCount = In.WaistFoldedFlapCount;
		Out.bWaistPouchMeasured = In.bWaistPouchMeasured;
		Out.WaistPouchBulgeMm = In.WaistPouchBulgeMm;
		Out.WaistPouchLipDeg = In.WaistPouchLipDeg;
		Out.HipTrochanterGapP90Mm = In.HipTrochanterGapP90Mm;
		Out.bDetectedFlatMorphPhantomCup = In.bDetectedFlatMorphPhantomCup;
		Out.TopOffenders = ConvertOpticsOffenders(In.TopOffenders);
		Out.CutawayStripPngPath = In.CutawayStripPngPath;
		Out.SummaryJson = In.SummaryJson;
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
	float PokeThroughFloorMm,
	const FString& GarmentStyle)
{
	if (IsRejectedTemplateObject(BodyComponent) || IsRejectedTemplateObject(GarmentComponent))
	{
		FADOGarmentFitReport Out;
		Out.FailureCode = TEXT("GEOMETRY_READBACK_FAILED");
		Out.SummaryLog = TEXT("[AgentDataOptics — GarmentFit] Rejected invalid or CDO/Blueprint template component.");
		return Out;
	}
	return ConvertGarmentFitReport(ADO_NS::RunGarmentFitDataOptics(
		BodyComponent, GarmentComponent, OptionalCutawayStripPngPath, Resolution,
		CollarMaxP90Mm, ShoulderMaxP90Mm, UpperBackMaxP90Mm, UpperChestMaxP90Mm,
		PokeThroughFloorMm, GarmentStyle));
}

FADOGarmentFitReport UAgentDataOpticsSubsystem::RunMultiLayerGarmentFitDataOptics(
	UPrimitiveComponent* BodyComponent,
	UPrimitiveComponent* OuterGarmentComponent,
	const TArray<UPrimitiveComponent*>& AdditionalSupportComponents,
	const FString& OptionalCutawayStripPngPath,
	int32 Resolution,
	const FString& GarmentStyle,
	float PokeThroughFloorMm)
{
	if (IsRejectedTemplateObject(BodyComponent) || IsRejectedTemplateObject(OuterGarmentComponent))
	{
		FADOGarmentFitReport Out;
		Out.FailureCode = TEXT("GEOMETRY_READBACK_FAILED");
		Out.SummaryLog = TEXT("[AgentDataOptics — MultiLayerGarmentFit] Rejected invalid or CDO/Blueprint template component.");
		return Out;
	}
	TArray<UPrimitiveComponent*> ValidAdditional;
	ValidAdditional.Reserve(AdditionalSupportComponents.Num());
	for (UPrimitiveComponent* Sup : AdditionalSupportComponents)
	{
		if (IsValid(Sup) && !IsRejectedTemplateObject(Sup))
		{
			ValidAdditional.Add(Sup);
		}
	}
	return ConvertGarmentFitReport(ADO_NS::RunGarmentFitDataOptics(
		BodyComponent, OuterGarmentComponent, OptionalCutawayStripPngPath, Resolution,
		18.0f, 14.0f, 22.0f, 28.0f, PokeThroughFloorMm, GarmentStyle, ValidAdditional));
}

FADOClothSettleDeltaReport UAgentDataOpticsSubsystem::RunClothSettleDeltaOptics(
	UPrimitiveComponent* BodyComponent,
	UPrimitiveComponent* ClothComponent,
	int32 PreSettleSubsteps,
	float StepDeltaSec,
	float MaxAllowedInflationHoverDeltaMm,
	float MinExpectedFreeDrapeSagMm)
{
	if (IsRejectedTemplateObject(BodyComponent) || IsRejectedTemplateObject(ClothComponent))
	{
		FADOClothSettleDeltaReport Out;
		Out.FailureCode = TEXT("CLOTH_SETTLE_INVALID_INPUT");
		Out.SummaryLog = TEXT("[AgentDataOptics — ClothSettleDelta] Rejected invalid or CDO/Blueprint template component.");
		return Out;
	}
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
	Out.TopOffenders = ConvertOpticsOffenders(In.TopOffenders);
	Out.SummaryJson = In.SummaryJson;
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
	if (IsRejectedTemplateObject(TargetActorOrComponentOrAsset))
	{
		FADOContourAndSymmetryReport Out;
		Out.SummaryLog = TEXT("[AgentDataOptics — ContourSymmetry] Rejected invalid or CDO/Blueprint template target.");
		return Out;
	}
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
	Out.BilateralDepthAsymmetryP95Mm = In.BilateralDepthAsymmetryP95Mm;
	Out.BilateralDepthMaxAsymmetryMm = In.BilateralDepthMaxAsymmetryMm;
	Out.BilateralNormalAsymmetryMeanDeg = In.BilateralNormalAsymmetryMeanDeg;
	Out.BilateralNormalAsymmetryP95Deg = In.BilateralNormalAsymmetryP95Deg;
	Out.MaxLocalizedNormalAsymmetryPatchDeg = In.MaxLocalizedNormalAsymmetryPatchDeg;
	Out.BilateralSilhouetteOverlapIoU = In.BilateralSilhouetteOverlapIoU;
	Out.MaxVerticalWeightCliffStepMm = In.MaxVerticalWeightCliffStepMm;
	Out.Surface3DMirrorAsymmetryRmsMm = In.Surface3DMirrorAsymmetryRmsMm;
	Out.Surface3DMirrorAsymmetryP95Mm = In.Surface3DMirrorAsymmetryP95Mm;
	Out.Face3DMirrorAsymmetryP95Mm = In.Face3DMirrorAsymmetryP95Mm;
	Out.FaceLaplacianRoughnessP90Mm = In.FaceLaplacianRoughnessP90Mm;
	Out.bPass1VisualSanityClean = In.bPass1VisualSanityClean;
	Out.DetectedSanityAnomalies = In.DetectedSanityAnomalies;
	Out.CrossSectionBands.Reserve(In.CrossSectionBands.Num());
	for (const ADO_NS::FContourCrossSectionBand& B : In.CrossSectionBands)
	{
		FADOContourCrossSectionBand OutB;
		OutB.BandName = B.BandName;
		OutB.NormalizedHeightPct = B.NormalizedHeightPct;
		OutB.WorldZCm = B.WorldZCm;
		OutB.ValidSampleCount = B.ValidSampleCount;
		OutB.DetectedProminentPeakCount = B.DetectedProminentPeakCount;
		OutB.CentralValleyDepthMm = B.CentralValleyDepthMm;
		OutB.FlatShelfSpanRatio = B.FlatShelfSpanRatio;
		OutB.bCentralRidgeAnomaly = B.bCentralRidgeAnomaly;
		OutB.bFlatBoxShelfAnomaly = B.bFlatBoxShelfAnomaly;
		Out.CrossSectionBands.Add(MoveTemp(OutB));
	}
	Out.FrontWidthProfileCm = In.FrontWidthProfileCm;
	Out.SideDepthProfileCm = In.SideDepthProfileCm;
	Out.TopOffenders = ConvertOpticsOffenders(In.TopOffenders);
	Out.DiagnosticStripPngPath = In.DiagnosticStripPngPath;
	Out.FaceRoiMatcapStripPngPath = In.FaceRoiMatcapStripPngPath;
	Out.SummaryJson = In.SummaryJson;
	Out.SummaryLog = In.SummaryLog;
	return Out;
}

FADOGroomValidationReport UAgentDataOpticsSubsystem::InspectGroomDataOptics(
	UPrimitiveComponent* GroomComponent,
	UPrimitiveComponent* OptionalHeadgearComponent,
	int32 Resolution,
	const FString& OptionalDiagnosticStripPngPath)
{
	FADOGroomValidationReport Out;
	if (IsRejectedTemplateObject(GroomComponent) ||
		(OptionalHeadgearComponent != nullptr && IsRejectedTemplateObject(OptionalHeadgearComponent)))
	{
		Out.bPassed = false;
		Out.FailureCodes.AddUnique(TEXT("GROOM_INVALID_COMPONENT"));
		Out.SummaryLog = TEXT("[AgentDataOptics — Groom] Rejected invalid or CDO/Blueprint template component.");
		return Out;
	}
	const ADO_NS::FGroomValidationReport In = ADO_NS::InspectGroomDataOptics(
		GroomComponent,
		OptionalHeadgearComponent,
		Resolution,
		OptionalDiagnosticStripPngPath);
	Out.bPassed = In.bPassed;
	Out.FailureCodes = In.FailureCodes;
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
	Out.CrossMeshBindingRefPoseOffsetMm = In.CrossMeshBindingRefPoseOffsetMm;
	Out.DetachedScalpRootCount = In.DetachedScalpRootCount;
	Out.MaxScalpRootDistanceMm = In.MaxScalpRootDistanceMm;
	Out.InteriorSkullPenetratingPointCount = In.InteriorSkullPenetratingPointCount;
	Out.MaxInteriorSkullPenetrationMm = In.MaxInteriorSkullPenetrationMm;
	Out.HeadgearStrapPenetratingPointCount = In.HeadgearStrapPenetratingPointCount;
	Out.RimShelfKinkStrandCount = In.RimShelfKinkStrandCount;
	Out.InvertedDirectionStrandCount = In.InvertedDirectionStrandCount;
	Out.UncookedStrandsLodMismatchCount = In.UncookedStrandsLodMismatchCount;
	Out.CardLodHeadgearPokeVertexCount = In.CardLodHeadgearPokeVertexCount;
	Out.WideShotHairPixelCount = In.WideShotHairPixelCount;
	Out.BlownSpecularHairPixelFraction = In.BlownSpecularHairPixelFraction;
	Out.PeakHairLinearLuminance = In.PeakHairLinearLuminance;
	Out.TopOffenders = ConvertOpticsOffenders(In.TopOffenders);
	Out.DiagnosticStripPngPath = In.DiagnosticStripPngPath;
	Out.SummaryJson = In.SummaryJson;
	Out.SummaryLog = In.SummaryLog;
	return Out;
}

FADOGroomBindingAuditReport UAgentDataOpticsSubsystem::AuditGroomCardBindingAndRbfHealth(
	UPrimitiveComponent* GroomComponent,
	float MinRequiredRbfSamples,
	float MinRbfNonCoplanarThicknessCm,
	const FString& OptionalDiagnosticStripPngPath,
	int32 Resolution)
{
	FADOGroomBindingAuditReport Out;
	if (IsRejectedTemplateObject(GroomComponent))
	{
		Out.FailureCodes.AddUnique(TEXT("GROOM_BINDING_INVALID_INPUT"));
		Out.SummaryLog = TEXT("[AgentDataOptics — GroomBindingAudit] Rejected invalid or CDO/Blueprint template component.");
		return Out;
	}
	const ADO_NS::FGroomBindingAuditReport In = ADO_NS::AuditGroomCardBindingAndRbfHealth(
		GroomComponent,
		MinRequiredRbfSamples,
		MinRbfNonCoplanarThicknessCm,
		OptionalDiagnosticStripPngPath,
		Resolution);
	Out.GroomName = In.GroomName;
	Out.BindingName = In.BindingName;
	Out.GroupCount = In.GroupCount;
	Out.bPassed = In.bPassed;
	Out.bUsedHardwareRhi = In.bUsedHardwareRhi;
	Out.AffectedGroupCount = In.AffectedGroupCount;
	Out.FailureCodes = In.FailureCodes;
	Out.Groups.Reserve(In.Groups.Num());
	for (const ADO_NS::FGroomGroupBindingHealth& G : In.Groups)
	{
		FADOGroomGroupBindingHealth OG;
		OG.GroupIndex = G.GroupIndex;
		OG.GuideTypeName = G.GuideTypeName;
		OG.CurveDecimation = G.CurveDecimation;
		OG.VertexDecimation = G.VertexDecimation;
		OG.SourceStrandCurveCount = G.SourceStrandCurveCount;
		OG.SimGuideCurveCount = G.SimGuideCurveCount;
		OG.SimGuideVertexCount = G.SimGuideVertexCount;
		OG.bHasVisibleCardsLod = G.bHasVisibleCardsLod;
		OG.bGlobalInterpolationEnabled = G.bGlobalInterpolationEnabled;
		OG.MinRbfSampleCount = G.MinRbfSampleCount;
		OG.MinRbfThicknessCm = G.MinRbfThicknessCm;
		OG.CardGuideCount = G.CardGuideCount;
		OG.DistinctCardSimCurveCount = G.DistinctCardSimCurveCount;
		OG.bCollapsedByDecimation = G.bCollapsedByDecimation;
		OG.bDegenerateRbf = G.bDegenerateRbf;
		OG.bSingleGuideBottleneck = G.bSingleGuideBottleneck;
		Out.Groups.Add(MoveTemp(OG));
	}
	Out.DiagnosticStripPngPath = In.DiagnosticStripPngPath;
	Out.SummaryLog = In.SummaryLog;
	return Out;
}

FADOGroomBindingAutoFixReport UAgentDataOpticsSubsystem::AutoFixMetaHumanMediumGroomCardBinding(
	UPrimitiveComponent* GroomComponent,
	bool bRestoreDecimationOnGeneratedGuideGroups,
	bool bDisableGlobalInterpFallbackIfNoHairDesc,
	bool bRebuildBindingSynchronously,
	bool bSaveModifiedAssets)
{
	FADOGroomBindingAutoFixReport Out;
	if (IsRejectedTemplateObject(GroomComponent))
	{
		Out.SummaryLog = TEXT("[AgentDataOptics — GroomBindingAutoFix] Rejected invalid or CDO/Blueprint template component.");
		return Out;
	}
	const ADO_NS::FGroomBindingAutoFixReport In = ADO_NS::AutoFixMetaHumanMediumGroomCardBinding(
		GroomComponent,
		bRestoreDecimationOnGeneratedGuideGroups,
		bDisableGlobalInterpFallbackIfNoHairDesc,
		bRebuildBindingSynchronously,
		bSaveModifiedAssets);
	Out.bSuccess = In.bSuccess;
	Out.FixedGroupCount = In.FixedGroupCount;
	Out.bDisabledGlobalInterpFallback = In.bDisabledGlobalInterpFallback;
	Out.bRebuiltBinding = In.bRebuiltBinding;
	Out.bSavedAssets = In.bSavedAssets;
	Out.BeforeMinSimGuides = In.BeforeMinSimGuides;
	Out.AfterMinSimGuides = In.AfterMinSimGuides;
	Out.BeforeMinRbfSamples = In.BeforeMinRbfSamples;
	Out.AfterMinRbfSamples = In.AfterMinRbfSamples;
	Out.SummaryLog = In.SummaryLog;
	return Out;
}

FADOGroomGravityDrapeReport UAgentDataOpticsSubsystem::AuditGroomGravityDrapeOptics(
	UPrimitiveComponent* GroomComponent,
	UPrimitiveComponent* BodyOrHeadMeshComponent,
	UAnimSequenceBase* OptionalAnimationAsset,
	int32 CheckpointCount,
	float SubstepHz,
	float MinHeadPitchForGravityCheckDeg,
	float MinFreeStrandLengthCm,
	float MinExpectedGravityTipShiftMm,
	float MaxAllowedDynamicPenetrationRatio,
	float MaxAllowedStandUpResidualFaceFractionDelta,
	bool bRestoreStateOnExit,
	const FString& OptionalDiagnosticStripPngPath,
	int32 StripResolution,
	float UprightSettleWarmupSec,
	bool bAllowStaticLivePose)
{
	FADOGroomGravityDrapeReport Out;
	if (IsRejectedTemplateObject(GroomComponent) ||
		IsRejectedTemplateObject(BodyOrHeadMeshComponent) ||
		IsRejectedTemplateObject(OptionalAnimationAsset))
	{
		Out.FailureCode = TEXT("GROOM_GRAVITY_INVALID_INPUT");
		Out.FailureCodes.AddUnique(TEXT("GROOM_GRAVITY_INVALID_INPUT"));
		Out.SummaryLog = TEXT("[AgentDataOptics — GroomGravity] Rejected invalid or CDO/Blueprint template input.");
		return Out;
	}
	ADO_NS::FGroomGravityDrapeConfig Cfg;
	Cfg.CheckpointCount = CheckpointCount;
	Cfg.SubstepHz = SubstepHz;
	Cfg.UprightSettleWarmupSec = UprightSettleWarmupSec;
	Cfg.bAllowStaticLivePose = bAllowStaticLivePose;
	Cfg.MinHeadPitchForGravityCheckDeg = MinHeadPitchForGravityCheckDeg;
	Cfg.MinFreeStrandLengthCm = MinFreeStrandLengthCm;
	Cfg.MinExpectedGravityTipShiftMm = MinExpectedGravityTipShiftMm;
	Cfg.MaxAllowedDynamicPenetrationRatio = MaxAllowedDynamicPenetrationRatio;
	Cfg.MaxAllowedStandUpResidualFaceFractionDelta = MaxAllowedStandUpResidualFaceFractionDelta;
	Cfg.bRestoreStateOnExit = bRestoreStateOnExit;
	Cfg.OptionalDiagnosticStripPngPath = OptionalDiagnosticStripPngPath;
	Cfg.StripResolution = StripResolution;

	const ADO_NS::FGroomGravityDrapeReport In = ADO_NS::AuditGroomGravityDrapeOptics(
		GroomComponent,
		BodyOrHeadMeshComponent,
		OptionalAnimationAsset,
		Cfg);
	Out.bPassed = In.bPassed;
	Out.bUsedHardwareRhi = In.bUsedHardwareRhi;
	Out.bReadActualGpuStrandVram = In.bReadActualGpuStrandVram;
	Out.GroomTargetName = In.GroomTargetName;
	Out.BodyTargetName = In.BodyTargetName;
	Out.AnimationName = In.AnimationName;
	Out.FailureCode = In.FailureCode;
	Out.FailureCodes = In.FailureCodes;
	Out.EvaluatedCheckpointCount = In.EvaluatedCheckpointCount;
	Out.AuditedStrandCount = In.AuditedStrandCount;
	Out.MeanFreeStrandLengthCm = In.MeanFreeStrandLengthCm;
	Out.PeakHeadPitchDownDeg = In.PeakHeadPitchDownDeg;
	Out.PeakHeadPitchTimeSec = In.PeakHeadPitchTimeSec;
	Out.bReachedGravityInversionPhase = In.bReachedGravityInversionPhase;
	Out.bDetectedStandUpRecoveryPhase = In.bDetectedStandUpRecoveryPhase;
	Out.PeakGravityTipShiftMm = In.PeakGravityTipShiftMm;
	Out.PeakGravityAlignmentRatio = In.PeakGravityAlignmentRatio;
	Out.PeakDynamicPenetratingPointCount = In.PeakDynamicPenetratingPointCount;
	Out.PeakDynamicPenetratingRatio = In.PeakDynamicPenetratingRatio;
	Out.WorstDynamicPenetrationMm = In.WorstDynamicPenetrationMm;
	Out.WorstPenetrationTimeSec = In.WorstPenetrationTimeSec;
	Out.PeakExplodedStrandSegmentCount = In.PeakExplodedStrandSegmentCount;
	Out.MaxScalpRootDetachmentMm = In.MaxScalpRootDetachmentMm;
	Out.BaselineAnteriorFaceStrandFraction = In.BaselineAnteriorFaceStrandFraction;
	Out.PostStandUpAnteriorFaceStrandFraction = In.PostStandUpAnteriorFaceStrandFraction;
	Out.StandUpResidualFaceDelta = In.StandUpResidualFaceDelta;
	Out.TopOffenders = ConvertOpticsOffenders(In.TopOffenders);
	Out.DiagnosticStripPngPath = In.DiagnosticStripPngPath;
	Out.SummaryJson = In.SummaryJson;
	Out.SummaryLog = In.SummaryLog;
	return Out;
}

FADOMetaHumanFaceBodyPoseDriftReport UAgentDataOpticsSubsystem::AuditMetaHumanFaceBodyPoseDrift(
	USkeletalMeshComponent* BodyComponent,
	USkeletalMeshComponent* FaceComponent,
	float MaxAllowedHeadShiftMm,
	float MaxAllowedHeadRotDriftDeg,
	const FString& OptionalDiagnosticStripPngPath,
	int32 Resolution)
{
	FADOMetaHumanFaceBodyPoseDriftReport Out;
	if (IsRejectedTemplateObject(BodyComponent) || IsRejectedTemplateObject(FaceComponent))
	{
		Out.FailureCodes.AddUnique(TEXT("POSE_INTEGRITY_INVALID_INPUT"));
		Out.SummaryLog = TEXT("[AgentDataOptics — FaceBodyPoseDrift] Rejected invalid or CDO/Blueprint template component.");
		return Out;
	}
#if ADO_WITH_POSE_INTEGRITY
	const ADO_NS::FMetaHumanFaceBodyPoseDriftReport In = ADO_NS::AuditMetaHumanFaceBodyPoseDrift(
		BodyComponent,
		FaceComponent,
		MaxAllowedHeadShiftMm,
		MaxAllowedHeadRotDriftDeg,
		OptionalDiagnosticStripPngPath,
		Resolution);
	Out.BodyName = In.BodyName;
	Out.FaceName = In.FaceName;
	Out.bPassed = In.bPassed;
	Out.bUsedHardwareRhi = In.bUsedHardwareRhi;
	Out.bFaceAttachedToBody = In.bFaceAttachedToBody;
	Out.bFaceRunsCopyPoseFromParent = In.bFaceRunsCopyPoseFromParent;
	Out.bFaceRunsRigLogic = In.bFaceRunsRigLogic;
	Out.SharedStructuralBoneCount = In.SharedStructuralBoneCount;
	Out.RefSkeletonHeadDeltaMm = In.RefSkeletonHeadDeltaMm;
	Out.RefSkeletonHeadRotDeltaDeg = In.RefSkeletonHeadRotDeltaDeg;
	Out.MaxSharedRefBoneDeltaMm = In.MaxSharedRefBoneDeltaMm;
	Out.WorstSharedRefBoneName = In.WorstSharedRefBoneName;
	Out.MaxRbfDriverNeutralRotDeltaDeg = In.MaxRbfDriverNeutralRotDeltaDeg;
	Out.LiveHeadShiftFromDnaRefMm = In.LiveHeadShiftFromDnaRefMm;
	Out.LiveHeadRotShiftFromDnaRefDeg = In.LiveHeadRotShiftFromDnaRefDeg;
	Out.LiveHeadMatchToBodyMm = In.LiveHeadMatchToBodyMm;
	Out.LiveNeckShearMm = In.LiveNeckShearMm;
	Out.FailureCodes = In.FailureCodes;
	Out.DiagnosticStripPngPath = In.DiagnosticStripPngPath;
	Out.SummaryLog = In.SummaryLog;
#else
	Out.FailureCodes.AddUnique(TEXT("POSE_INTEGRITY_DISABLED"));
	Out.SummaryLog = TEXT("[AgentDataOptics — FaceBodyPoseDrift] Disabled (ADO_WITH_POSE_INTEGRITY=0).");
#endif
	return Out;
}

FADOMetaHumanWholeRigHeadPoseFixReport UAgentDataOpticsSubsystem::AutoFixMetaHumanWholeRigHeadPose(
	USkeletalMeshComponent* BodyComponent,
	USkeletalMeshComponent* FaceComponent,
	bool bClearCopyPoseMainAnimBp,
	bool bReinitFaceAnimation)
{
	FADOMetaHumanWholeRigHeadPoseFixReport Out;
	if (IsRejectedTemplateObject(BodyComponent) || IsRejectedTemplateObject(FaceComponent))
	{
		Out.SummaryLog = TEXT("[AgentDataOptics — WholeRigHeadPoseFix] Rejected invalid or CDO/Blueprint template component.");
		return Out;
	}
#if ADO_WITH_POSE_INTEGRITY
	const ADO_NS::FMetaHumanWholeRigHeadPoseFixReport In = ADO_NS::AutoFixMetaHumanWholeRigHeadPose(
		BodyComponent,
		FaceComponent,
		bClearCopyPoseMainAnimBp,
		bReinitFaceAnimation);
	Out.bSuccess = In.bSuccess;
	Out.bDetachedFaceFromBody = In.bDetachedFaceFromBody;
	Out.bClearedCopyPoseMainAnimBp = In.bClearedCopyPoseMainAnimBp;
	Out.bReinitializedFaceAnim = In.bReinitializedFaceAnim;
	Out.BeforeHeadShiftMm = In.BeforeHeadShiftMm;
	Out.AfterHeadShiftMm = In.AfterHeadShiftMm;
	Out.BeforeNeckShearMm = In.BeforeNeckShearMm;
	Out.AfterNeckShearMm = In.AfterNeckShearMm;
	Out.SummaryLog = In.SummaryLog;
#else
	Out.SummaryLog = TEXT("[AgentDataOptics — WholeRigHeadPoseFix] Disabled (ADO_WITH_POSE_INTEGRITY=0).");
#endif
	return Out;
}

FADOUafMetaHumanEditorPoseReport UAgentDataOpticsSubsystem::AuditUafMetaHumanEditorPose(
	AActor* TargetActor,
	float MaxAllowedFaceDriftMm,
	float MaxAllowedHeadNeckDesyncMm)
{
	FADOUafMetaHumanEditorPoseReport Out;
	if (IsRejectedTemplateObject(TargetActor))
	{
		Out.FailureCodes.AddUnique(TEXT("POSE_INTEGRITY_INVALID_INPUT"));
		Out.SummaryLog = TEXT("[AgentDataOptics — UafEditorPose] Rejected invalid or CDO/Blueprint template actor.");
		return Out;
	}
#if ADO_WITH_POSE_INTEGRITY
	const ADO_NS::FUafMetaHumanEditorPoseReport In = ADO_NS::AuditUafMetaHumanEditorPose(
		TargetActor,
		MaxAllowedFaceDriftMm,
		MaxAllowedHeadNeckDesyncMm);
	Out.ActorName = In.ActorName;
	Out.BodyComponentName = In.BodyComponentName;
	Out.FaceComponentName = In.FaceComponentName;
	Out.UafComponentName = In.UafComponentName;
	Out.bPassed = In.bPassed;
	Out.bUsedHardwareRhi = In.bUsedHardwareRhi;
	Out.bHasUafComponent = In.bHasUafComponent;
	Out.bFaceEnableAnimation = In.bFaceEnableAnimation;
	Out.bFaceHasLegacyPostProcessAnimBp = In.bFaceHasLegacyPostProcessAnimBp;
	Out.bFaceHasUafPostProcessUserData = In.bFaceHasUafPostProcessUserData;
	Out.bFaceHasValidBoneTransform = In.bFaceHasValidBoneTransform;
	Out.bBodyHasValidBoneTransform = In.bBodyHasValidBoneTransform;
	Out.FaceNeutralMaxDriftMm = In.FaceNeutralMaxDriftMm;
	Out.HeadNeckDesyncMm = In.HeadNeckDesyncMm;
	Out.bHasUnboundEditorMeshVars = In.bHasUnboundEditorMeshVars;
	Out.bHasStaleOverrideVariablesPath = In.bHasStaleOverrideVariablesPath;
	Out.bHasMissingControlRigRefPoseSync = In.bHasMissingControlRigRefPoseSync;
	Out.DiagnosticNotes = In.DiagnosticNotes;
	Out.FailureCodes = In.FailureCodes;
	Out.SummaryLog = In.SummaryLog;
#else
	Out.FailureCodes.AddUnique(TEXT("POSE_INTEGRITY_DISABLED"));
	Out.SummaryLog = TEXT("[AgentDataOptics — UafEditorPose] Disabled (ADO_WITH_POSE_INTEGRITY=0).");
#endif
	return Out;
}

FADOUafMetaHumanEditorPoseFixReport UAgentDataOpticsSubsystem::AutoFixUafMetaHumanEditorPose(
	AActor* TargetActor,
	bool bAlignFaceStructuralBonesToBody,
	bool bTryBindUafMeshVariables)
{
	FADOUafMetaHumanEditorPoseFixReport Out;
	if (IsRejectedTemplateObject(TargetActor))
	{
		Out.SummaryLog = TEXT("[AgentDataOptics — UafEditorPoseFix] Rejected invalid or CDO/Blueprint template actor.");
		return Out;
	}
#if ADO_WITH_POSE_INTEGRITY
	const ADO_NS::FUafMetaHumanEditorPoseFixReport In = ADO_NS::AutoFixUafMetaHumanEditorPose(
		TargetActor,
		bAlignFaceStructuralBonesToBody,
		bTryBindUafMeshVariables);
	Out.bSuccess = In.bSuccess;
	Out.bFinalizedFaceBoneTransforms = In.bFinalizedFaceBoneTransforms;
	Out.bFinalizedBodyBoneTransforms = In.bFinalizedBodyBoneTransforms;
	Out.bAlignedFaceStructuralBones = In.bAlignedFaceStructuralBones;
	Out.bBoundUafVariables = In.bBoundUafVariables;
	Out.BeforeFaceNeutralMaxDriftMm = In.BeforeFaceNeutralMaxDriftMm;
	Out.AfterFaceNeutralMaxDriftMm = In.AfterFaceNeutralMaxDriftMm;
	Out.BeforeHeadNeckDesyncMm = In.BeforeHeadNeckDesyncMm;
	Out.AfterHeadNeckDesyncMm = In.AfterHeadNeckDesyncMm;
	Out.SummaryLog = In.SummaryLog;
#else
	Out.SummaryLog = TEXT("[AgentDataOptics — UafEditorPoseFix] Disabled (ADO_WITH_POSE_INTEGRITY=0).");
#endif
	return Out;
}

FADOSkeletalBoneStretchReport UAgentDataOpticsSubsystem::AuditSkeletalBoneStretchAndProportions(
	USkeletalMeshComponent* TargetComponent,
	float MaxAllowedStretchRatio,
	float MinAllowedCompressionRatio,
	float MinBoneLengthCm,
	const FString& OptionalIgnoreBoneSubstringsCsv)
{
	FADOSkeletalBoneStretchReport Out;
	if (IsRejectedTemplateObject(TargetComponent))
	{
		Out.FailureCode = TEXT("POSE_INTEGRITY_INVALID_INPUT");
		Out.SummaryLog = TEXT("[AgentDataOptics — BoneStretch] Rejected invalid or CDO/Blueprint template component.");
		return Out;
	}
#if ADO_WITH_POSE_INTEGRITY
	TArray<FName> ParsedIgnoreSubstrings;
	if (!OptionalIgnoreBoneSubstringsCsv.IsEmpty())
	{
		TArray<FString> Tokens;
		OptionalIgnoreBoneSubstringsCsv.ParseIntoArray(Tokens, TEXT(","), true);
		for (FString& Tok : Tokens)
		{
			Tok.TrimStartAndEndInline();
			if (!Tok.IsEmpty())
			{
				ParsedIgnoreSubstrings.AddUnique(FName(*Tok));
			}
		}
	}
	const ADO_NS::FSkeletalBoneStretchReport In = ADO_NS::AuditSkeletalBoneStretchAndProportions(
		TargetComponent,
		MaxAllowedStretchRatio,
		MinAllowedCompressionRatio,
		MinBoneLengthCm,
		ParsedIgnoreSubstrings);
	Out.ComponentName = In.ComponentName;
	Out.MeshName = In.MeshName;
	Out.bPassed = In.bPassed;
	Out.EvaluatedBoneCount = In.EvaluatedBoneCount;
	Out.MaxBoneStretchRatio = In.MaxBoneStretchRatio;
	Out.MinBoneCompressionRatio = In.MinBoneCompressionRatio;
	Out.WorstBoneName = In.WorstBoneName;
	Out.WorstRestLengthCm = In.WorstRestLengthCm;
	Out.WorstEvaluatedLengthCm = In.WorstEvaluatedLengthCm;
	Out.StretchedBoneSummaries = In.StretchedBoneSummaries;
	Out.FailureCode = In.FailureCode;
	Out.SummaryLog = In.SummaryLog;
#else
	Out.FailureCode = TEXT("POSE_INTEGRITY_DISABLED");
	Out.SummaryLog = TEXT("[AgentDataOptics — BoneStretch] Disabled (ADO_WITH_POSE_INTEGRITY=0).");
#endif
	return Out;
}

FADODestructibleValidationReport UAgentDataOpticsSubsystem::InspectDestructibleDataOptics(
	UObject* TargetGeometryCollectionOrComponent,
	int32 Resolution,
	const FString& OptionalDiagnosticStripPngPath)
{
	FADODestructibleValidationReport Out;
	if (IsRejectedTemplateObject(TargetGeometryCollectionOrComponent))
	{
		Out.SummaryLog = TEXT("[AgentDataOptics — Destructible] Rejected invalid or CDO/Blueprint template target.");
		return Out;
	}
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
	FString CanonicalizeBridgePath(const FString& InPath, bool bIsDirectory = false)
	{
		if (InPath.IsEmpty()) return FString();
		FString Full = FPaths::ConvertRelativePathToFull(InPath);
		if (bIsDirectory)
		{
			FPaths::NormalizeDirectoryName(Full);
		}
		else
		{
			FPaths::NormalizeFilename(Full);
		}
		return Full;
	}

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
			if (FPaths::FileExists(Candidate)) return CanonicalizeBridgePath(Candidate);
			return ScriptName;
		}
		return CanonicalizeBridgePath(FPaths::Combine(Root, TEXT("scripts"), ScriptName));
	}

	FString QuoteArg(const FString& Value)
	{
#if PLATFORM_WINDOWS
		// Full Windows CommandLineToArgvW / MSVCRT escaping:
		// double every run of backslashes preceding a quote AND all trailing backslashes before the closing quote.
		FString Out;
		Out.Reserve(Value.Len() + 8);
		Out.AppendChar(TEXT('"'));
		int32 PendingBackslashes = 0;
		for (int32 i = 0; i < Value.Len(); ++i)
		{
			const TCHAR Ch = Value[i];
			if (Ch == TEXT('\\'))
			{
				++PendingBackslashes;
			}
			else if (Ch == TEXT('"'))
			{
				for (int32 b = 0; b < PendingBackslashes * 2 + 1; ++b) Out.AppendChar(TEXT('\\'));
				Out.AppendChar(TEXT('"'));
				PendingBackslashes = 0;
			}
			else
			{
				for (int32 b = 0; b < PendingBackslashes; ++b) Out.AppendChar(TEXT('\\'));
				Out.AppendChar(Ch);
				PendingBackslashes = 0;
			}
		}
		for (int32 b = 0; b < PendingBackslashes * 2; ++b) Out.AppendChar(TEXT('\\'));
		Out.AppendChar(TEXT('"'));
		return Out;
#else
		// FMacPlatformProcess / FUnixPlatformProcess split Parms on whitespace/double-quotes without
		// MSVCRT backslash-quote rules, so sanitize embedded double quotes inside quoted args.
		FString Safe = Value;
		Safe.ReplaceInline(TEXT("\""), TEXT("'"));
		return FString::Printf(TEXT("\"%s\""), *Safe);
#endif
	}

	FString ResolvePythonExe(const FString& Requested)
	{
		FString EffectiveReq = Requested;
		EffectiveReq.TrimStartAndEndInline();
		while (EffectiveReq.StartsWith(TEXT("\"")) || EffectiveReq.EndsWith(TEXT("\"")))
		{
			const int32 PrevLen = EffectiveReq.Len();
			EffectiveReq.TrimQuotesInline();
			EffectiveReq.TrimStartAndEndInline();
			if (EffectiveReq.Len() == PrevLen)
			{
				EffectiveReq.ReplaceInline(TEXT("\""), TEXT(""));
				EffectiveReq.TrimStartAndEndInline();
				break;
			}
		}
		if (EffectiveReq.IsEmpty())
		{
			EffectiveReq = TEXT("python");
		}
		if (FPaths::FileExists(EffectiveReq))
		{
			return EffectiveReq;
		}
		const FString EnvPath = FPlatformMisc::GetEnvironmentVariable(TEXT("PATH"));
		TArray<FString> Dirs;
#if PLATFORM_WINDOWS
		EnvPath.ParseIntoArray(Dirs, TEXT(";"), true);
		const FString ExeName = EffectiveReq.EndsWith(TEXT(".exe"), ESearchCase::IgnoreCase) ? EffectiveReq : (EffectiveReq + TEXT(".exe"));
		const TArray<FString> CandidateNames = { ExeName };
#else
		EnvPath.ParseIntoArray(Dirs, TEXT(":"), true);
		TArray<FString> CandidateNames;
		CandidateNames.Add(EffectiveReq);
		if (EffectiveReq.Equals(TEXT("python"), ESearchCase::IgnoreCase))
		{
			CandidateNames.Add(TEXT("python3"));
		}
#endif
		for (const FString& CandName : CandidateNames)
		{
			for (FString Dir : Dirs)
			{
				Dir.TrimStartAndEndInline();
				Dir.TrimQuotesInline();
				if (Dir.IsEmpty()) continue;
				const FString Full = FPaths::Combine(Dir, CandName);
				if (FPaths::FileExists(Full))
				{
					return Full;
				}
			}
		}
		return EffectiveReq;
	}

	bool ExecProcessWithTimeout(
		const FString& Url,
		const FString& Parms,
		int32* OutReturnCode,
		FString* OutStdOut,
		FString* OutStdErr,
		double TimeoutSec = 120.0)
	{
		if (OutReturnCode) *OutReturnCode = -1;
		if (OutStdOut) OutStdOut->Reset();
		if (OutStdErr) OutStdErr->Reset();

		if (Url.IsEmpty() || Url.StartsWith(TEXT("\"")))
		{
			if (OutStdErr) *OutStdErr = TEXT("Invalid executable URL (empty or starts with quote).");
			return false;
		}

		void* ReadStdOut = nullptr;
		void* WriteStdOut = nullptr;
		void* ReadStdErr = nullptr;
		void* WriteStdErr = nullptr;
		if (!FPlatformProcess::CreatePipe(ReadStdOut, WriteStdOut, /*bWritePipeLocal=*/false))
		{
			if (OutStdErr) *OutStdErr = TEXT("Failed to create stdout pipe.");
			return false;
		}
		if (!FPlatformProcess::CreatePipe(ReadStdErr, WriteStdErr, /*bWritePipeLocal=*/false))
		{
			FPlatformProcess::ClosePipe(ReadStdOut, WriteStdOut);
			if (OutStdErr) *OutStdErr = TEXT("Failed to create stderr pipe.");
			return false;
		}

		// Use bLaunchDetached=true (matching UE's FWindows/FMac/FUnixPlatformProcess::ExecProcess):
		// sets CREATE_NO_WINDOW on Windows and prevents Linux CloseProc() from blocking forever on a wedged child.
		FProcHandle Proc = FPlatformProcess::CreateProc(
			*Url,
			*Parms,
			/*bLaunchDetached=*/true,
			/*bLaunchHidden=*/true,
			/*bLaunchReallyHidden=*/true,
			nullptr,
			0,
			nullptr,
			WriteStdOut,
			nullptr,
			WriteStdErr);

		if (!Proc.IsValid())
		{
			FPlatformProcess::ClosePipe(ReadStdOut, WriteStdOut);
			FPlatformProcess::ClosePipe(ReadStdErr, WriteStdErr);
			if (OutStdErr) *OutStdErr = FString::Printf(TEXT("Failed to launch process: %s"), *Url);
			return false;
		}

		// Accumulate raw pipe bytes with bounded chunk/time/memory budgets (avoids Linux 4095-byte
		// truncation, split UTF-8 corruption, timeout bypass on chatty children, and unbounded OOM).
		constexpr int32 MaxRetainedPipeBytes = 16 * 1024 * 1024;
		TArray<uint8> StdOutBytes;
		TArray<uint8> StdErrBytes;
		TArray<uint8> ScratchChunk;
		auto DrainPipeBounded = [&ScratchChunk](void* ReadPipe, TArray<uint8>& DestBytes, bool bKeep, double StopTime, int32 MaxChunks)
		{
			for (int32 ChunkIdx = 0; ChunkIdx < MaxChunks; ++ChunkIdx)
			{
				if (FPlatformTime::Seconds() >= StopTime)
				{
					break;
				}
				ScratchChunk.Reset();
				if (!FPlatformProcess::ReadPipeToArray(ReadPipe, ScratchChunk) || ScratchChunk.Num() == 0)
				{
					break;
				}
				if (bKeep && DestBytes.Num() < MaxRetainedPipeBytes)
				{
					const int32 SpaceLeft = MaxRetainedPipeBytes - DestBytes.Num();
					const int32 CopyCount = FMath::Min(ScratchChunk.Num(), SpaceLeft);
					DestBytes.Append(ScratchChunk.GetData(), CopyCount);
				}
			}
		};
		auto DrainPipes = [&](double StopTime, int32 MaxChunks)
		{
			DrainPipeBounded(ReadStdOut, StdOutBytes, OutStdOut != nullptr, StopTime, MaxChunks);
			DrainPipeBounded(ReadStdErr, StdErrBytes, OutStdErr != nullptr, StopTime, MaxChunks);
		};

		const double Deadline = FPlatformTime::Seconds() + FMath::Max(TimeoutSec, 1.0);
		bool bTimedOut = false;
		while (FPlatformProcess::IsProcRunning(Proc))
		{
			DrainPipes(Deadline, 64);
			if (FPlatformTime::Seconds() > Deadline)
			{
				bTimedOut = true;
				FPlatformProcess::TerminateProc(Proc, /*bKillTree=*/true);
				const double GraceDeadline = FPlatformTime::Seconds() + 0.25;
				while (FPlatformProcess::IsProcRunning(Proc) && FPlatformTime::Seconds() < GraceDeadline)
				{
					DrainPipes(GraceDeadline, 16);
					FPlatformProcess::Sleep(0.01f);
				}
				break;
			}
			FPlatformProcess::Sleep(0.01f);
		}
		const double FinalDrainDeadline = FPlatformTime::Seconds() + (bTimedOut ? 0.05 : 1.0);
		DrainPipes(FinalDrainDeadline, bTimedOut ? 16 : 4096);

		int32 Rc = -1;
		const bool bGotReturnCode = !bTimedOut && FPlatformProcess::GetProcReturnCode(Proc, &Rc);
		FPlatformProcess::CloseProc(Proc);
		FPlatformProcess::ClosePipe(ReadStdOut, WriteStdOut);
		FPlatformProcess::ClosePipe(ReadStdErr, WriteStdErr);

		if (OutStdOut && StdOutBytes.Num() > 0)
		{
			const FUTF8ToTCHAR Conv(reinterpret_cast<const ANSICHAR*>(StdOutBytes.GetData()), StdOutBytes.Num());
			*OutStdOut = FString::ConstructFromPtrSize(Conv.Get(), Conv.Length());
		}
		if (OutStdErr && StdErrBytes.Num() > 0)
		{
			const FUTF8ToTCHAR Conv(reinterpret_cast<const ANSICHAR*>(StdErrBytes.GetData()), StdErrBytes.Num());
			*OutStdErr = FString::ConstructFromPtrSize(Conv.Get(), Conv.Length());
		}

		if (bTimedOut)
		{
			if (OutStdErr)
			{
				if (!OutStdErr->IsEmpty()) *OutStdErr += TEXT("\n");
				*OutStdErr += FString::Printf(TEXT("Subprocess timed out after %.0fs."), TimeoutSec);
			}
			if (OutReturnCode) *OutReturnCode = -1;
			return false;
		}
		if (!bGotReturnCode)
		{
			if (OutStdErr && OutStdErr->IsEmpty())
			{
				*OutStdErr = TEXT("Subprocess terminated abnormally (no exit code returned).");
			}
			if (OutReturnCode) *OutReturnCode = -1;
			return false;
		}
		if (OutReturnCode) *OutReturnCode = Rc;
		return true;
	}
}

FADOLevelGroundingReport UAgentDataOpticsSubsystem::RunLevelGroundingDataOptics(
	const TArray<AActor*>& TargetActors,
	float MaxAllowedHoverMm,
	float MaxAllowedSinkMm,
	float TraceSearchDistanceCm,
	const FString& OptionalDiagnosticStripPngPath,
	UObject* OptionalWorldContext)
{
	FADOLevelGroundingReport Out;
	TArray<AActor*> FilteredActors;
	if (TargetActors.Num() > 0)
	{
		FilteredActors.Reserve(TargetActors.Num());
		for (AActor* Act : TargetActors)
		{
			if (IsValid(Act) && !IsRejectedTemplateObject(Act))
			{
				FilteredActors.Add(Act);
			}
		}
		if (FilteredActors.IsEmpty())
		{
			Out.SummaryLog = TEXT("[AgentDataOptics — LevelGrounding] Rejected: all supplied TargetActors were invalid or CDO/Blueprint templates.");
			return Out;
		}
	}
	UWorld* World = IsValid(OptionalWorldContext) ? Cast<UWorld>(OptionalWorldContext) : nullptr;
	if (!IsValid(World) && IsValid(OptionalWorldContext) && GEngine)
	{
		World = GEngine->GetWorldFromContextObject(OptionalWorldContext, EGetWorldErrorMode::ReturnNull);
	}
	if (!IsValid(World))
	{
		for (AActor* Act : FilteredActors)
		{
			if (IsValid(Act) && IsValid(Act->GetWorld()))
			{
				World = Act->GetWorld();
				break;
			}
		}
	}
	if (!IsValid(World) && GEditor)
	{
		World = GEditor->GetEditorWorldContext().World();
	}
	if (!IsValid(World))
	{
		World = nullptr;
	}
#if ADO_WITH_LEVEL_GROUNDING
	const ADO_NS::FLevelGroundingReport In = ADO_NS::RunLevelGroundingDataOptics(
		World, FilteredActors, MaxAllowedHoverMm, MaxAllowedSinkMm, TraceSearchDistanceCm, OptionalDiagnosticStripPngPath);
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
#else
	Out.SummaryLog = TEXT("[AgentDataOptics — LevelGrounding] Disabled (ADO_WITH_LEVEL_GROUNDING=0).");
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
	if (IsRejectedTemplateObject(TargetComponent))
	{
		Out.FailureCode = TEXT("FROZEN_LOCOMOTION_OR_VAT");
		Out.SummaryLog = TEXT("[AgentDataOptics — LocomotionVat] Rejected invalid or CDO/Blueprint template component.");
		return Out;
	}
#if ADO_WITH_LOCOMOTION_VAT
	const ADO_NS::FLocomotionVatReport In = ADO_NS::RunLocomotionVatDataOptics(
		TargetComponent, OptionalAnimationAsset, NumPhases, DurationSec,
		MinExpectedMotionCm, MaxAllowedJumpMm, MaxAllowedFootSlideCmPerSec, OptionalDiagnosticStripPngPath);
	Out.ComponentName = In.ComponentName;
	Out.bPassed = In.bPassed;
	Out.bUsedHardwareRhi = In.bUsedHardwareRhi;
	Out.bUsedSkeletalFootBones = In.bUsedSkeletalFootBones;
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
#else
	Out.FailureCode = TEXT("LOCOMOTION_VAT_DISABLED");
	Out.SummaryLog = TEXT("[AgentDataOptics — LocomotionVat] Disabled (ADO_WITH_LOCOMOTION_VAT=0).");
#endif
	return Out;
}

#if ADO_WITH_LUMEN_LOOKDEV
static void CopyLightingBackdrops(const TArray<ADO_NS::FLightingBackdrop>& In, TArray<FADOLightingBackdrop>& Out)
{
	for (const ADO_NS::FLightingBackdrop& B : In)
	{
		FADOLightingBackdrop& Dst = Out.AddDefaulted_GetRef();
		Dst.ActorLabel = B.ActorLabel;
		Dst.ComponentPath = B.ComponentPath;
		Dst.MeshName = B.MeshName;
		Dst.MaterialName = B.MaterialName;
		Dst.Reason = B.Reason;
		Dst.bCastsShadow = B.bCastsShadow;
		Dst.bInDistanceFieldLighting = B.bInDistanceFieldLighting;
	}
}
#endif

FADOLumenLookdevReport UAgentDataOpticsSubsystem::RunLumenLookdevDataOptics(
	AActor* TargetActor,
	int32 Resolution,
	float MaxAllowedCoalRatio,
	float MaxAllowedSnowRatio,
	float MaxAllowedHdrClipRatio,
	float MaxAllowedGrazingGlareRatio,
	const FString& OptionalDiagnosticStripPngPath,
	float MaxAllowedCrushedBlackRatio,
	float MaxAllowedNegativeNoVRatio,
	float MaxAllowedSubGeoBlackSpotRatio)
{
	FADOLumenLookdevReport Out;
	if (IsRejectedTemplateObject(TargetActor))
	{
		Out.FailureCode = TEXT("LUMEN_NO_FOREGROUND_PIXELS");
		Out.SummaryLog = TEXT("[AgentDataOptics — LumenLookdev] Rejected invalid or CDO/Blueprint template actor.");
		return Out;
	}
#if ADO_WITH_LUMEN_LOOKDEV
	const ADO_NS::FLumenLookdevReport In = ADO_NS::RunLumenLookdevDataOptics(
		TargetActor, Resolution, MaxAllowedCoalRatio, MaxAllowedSnowRatio,
		MaxAllowedHdrClipRatio, MaxAllowedGrazingGlareRatio, OptionalDiagnosticStripPngPath,
		MaxAllowedCrushedBlackRatio, MaxAllowedNegativeNoVRatio, MaxAllowedSubGeoBlackSpotRatio);
	Out.TargetName = In.TargetName;
	Out.bPassed = In.bPassed;
	Out.bUsedHardwareRhi = In.bUsedHardwareRhi;
	Out.bFallbackMaterialDetected = In.bFallbackMaterialDetected;
	Out.bDetectedCoalAlbedoTrap = In.bDetectedCoalAlbedoTrap;
	Out.bDetectedSnowAlbedoTrap = In.bDetectedSnowAlbedoTrap;
	Out.bDetectedHdrClipping = In.bDetectedHdrClipping;
	Out.bDetectedGrazingFresnelGlare = In.bDetectedGrazingFresnelGlare;
	Out.bDetectedNanOrInfFireflies = In.bDetectedNanOrInfFireflies;
	Out.bDetectedCrushedShadows = In.bDetectedCrushedShadows;
	Out.bDetectedNegativeNoVReflectionRisk = In.bDetectedNegativeNoVReflectionRisk;
	Out.bDetectedSubGeometricReflectionBlackSpots = In.bDetectedSubGeometricReflectionBlackSpots;
	Out.FailureCode = In.FailureCode;
	Out.EvaluatedViewCount = In.EvaluatedViewCount;
	Out.NanOrInfPixelCount = In.NanOrInfPixelCount;
	Out.ForegroundPixelCount = In.ForegroundPixelCount;
	Out.ShadowCastingBackdropCount = In.ShadowCastingBackdropCount;
	Out.DistanceFieldBackdropCount = In.DistanceFieldBackdropCount;
	CopyLightingBackdrops(In.Backdrops, Out.Backdrops);
	Out.MeanBaseColorLuminance = In.MeanBaseColorLuminance;
	Out.DarkCoalRatio = In.DarkCoalRatio;
	Out.BlownSnowRatio = In.BlownSnowRatio;
	Out.HdrClippedHighlightRatio = In.HdrClippedHighlightRatio;
	Out.CrushedBlackRatio = In.CrushedBlackRatio;
	Out.GrazingFresnelGlareRatio = In.GrazingFresnelGlareRatio;
	Out.NegativeNoVRatio = In.NegativeNoVRatio;
	Out.SubGeometricReflectionBlackSpotRatio = In.SubGeometricReflectionBlackSpotRatio;
	Out.EstimatedDynamicRangeStops = In.EstimatedDynamicRangeStops;
	Out.CheckerboardScore = In.CheckerboardScore;
	Out.WorstViewName = In.WorstViewName;
	Out.DiagnosticStripPngPath = In.DiagnosticStripPngPath;
	Out.WorstViewStripPngPath = In.WorstViewStripPngPath;
	Out.SummaryLog = In.SummaryLog;
#else
	Out.FailureCode = TEXT("LUMEN_LOOKDEV_DISABLED");
	Out.SummaryLog = TEXT("[AgentDataOptics — LumenLookdev] Disabled (ADO_WITH_LUMEN_LOOKDEV=0).");
#endif
	return Out;
}

FADOLumenLightingHazardsReport UAgentDataOpticsSubsystem::AuditLumenAndRayTracingSceneHazards(
	UObject* TargetWorldOrActorOrMaterial)
{
	FADOLumenLightingHazardsReport Out;
	if (TargetWorldOrActorOrMaterial != nullptr && IsRejectedTemplateObject(TargetWorldOrActorOrMaterial))
	{
		Out.SummaryLog = TEXT("[AgentDataOptics — LumenLightingHazards] Rejected invalid or CDO/Blueprint template target.");
		return Out;
	}
#if ADO_WITH_LUMEN_LOOKDEV
	const ADO_NS::FLumenLightingHazardsReport In = ADO_NS::AuditLumenAndRayTracingSceneHazards(TargetWorldOrActorOrMaterial);
	Out.TargetName = In.TargetName;
	Out.bPassed = In.bPassed;
	Out.bLumenCardSharingActive = In.bLumenCardSharingActive;
	Out.bLumenHardwareRayTracingActive = In.bLumenHardwareRayTracingActive;
	Out.bLumenHitLightingActive = In.bLumenHitLightingActive;
	Out.bRayTracedShadowsEnabled = In.bRayTracedShadowsEnabled;
	Out.InspectedPrimitiveCount = In.InspectedPrimitiveCount;
	Out.InspectedMaterialCount = In.InspectedMaterialCount;
	Out.InspectedLightCount = In.InspectedLightCount;
	Out.CardSharingCpdCollisionCount = In.CardSharingCpdCollisionCount;
	Out.MaskedRefractionHazardMaterialCount = In.MaskedRefractionHazardMaterialCount;
	Out.RtShadowCapsuleLeakLightCount = In.RtShadowCapsuleLeakLightCount;
	Out.MaskedLandscapeBlockingLumenCount = In.MaskedLandscapeBlockingLumenCount;
	Out.NiagaraHwrtShadowAliasComponentCount = In.NiagaraHwrtShadowAliasComponentCount;
	Out.ShadowCastingBackdropCount = In.ShadowCastingBackdropCount;
	Out.DistanceFieldBackdropCount = In.DistanceFieldBackdropCount;
	Out.VsmNaniteSkinnedRigidComponentCount = In.VsmNaniteSkinnedRigidComponentCount;
	Out.VsmNonNaniteGhostShadowComponentCount = In.VsmNonNaniteGhostShadowComponentCount;
	Out.VsmDistantPointLightThrashCount = In.VsmDistantPointLightThrashCount;
	Out.LocalExposurePreExposureHazardVolumeCount = In.LocalExposurePreExposureHazardVolumeCount;
	Out.HwrtCubeArrayOpcodeMaterialCount = In.HwrtCubeArrayOpcodeMaterialCount;
	Out.WaterBodyStaticShadowComponentCount = In.WaterBodyStaticShadowComponentCount;
	Out.GroomZeroRbfGlobalInterpCrashComponentCount = In.GroomZeroRbfGlobalInterpCrashComponentCount;
	Out.SkinnedNaniteMaskedMorphCrashCount = In.SkinnedNaniteMaskedMorphCrashCount;
	Out.DynamicMaskedFollowerHwrtSbtCount = In.DynamicMaskedFollowerHwrtSbtCount;
	Out.MissingMaterialUsageFlagCount = In.MissingMaterialUsageFlagCount;
	Out.ConformalFollowerVsmSelfShadowCount = In.ConformalFollowerVsmSelfShadowCount;
	Out.FloatingDebugTextOrWidgetShadowCount = In.FloatingDebugTextOrWidgetShadowCount;
	Out.bHwrtMaskedRefractionPhantomRayRisk = In.bHwrtMaskedRefractionPhantomRayRisk;
	Out.bDfaoHistoryVelocityOffsetRisk = In.bDfaoHistoryVelocityOffsetRisk;
	Out.bHzbOcclusionFlushOrStereoRisk = In.bHzbOcclusionFlushOrStereoRisk;
	Out.CardSharingCpdOffendingComponents = In.CardSharingCpdOffendingComponents;
	Out.CardSharingCpdOffendingMaterials = In.CardSharingCpdOffendingMaterials;
	Out.MaskedRefractionHazardNames = In.MaskedRefractionHazardNames;
	Out.RtShadowCapsuleLeakLightNames = In.RtShadowCapsuleLeakLightNames;
	Out.MaskedLandscapeNames = In.MaskedLandscapeNames;
	Out.NiagaraHwrtShadowAliasNames = In.NiagaraHwrtShadowAliasNames;
	CopyLightingBackdrops(In.Backdrops, Out.Backdrops);
	Out.VsmNaniteSkinnedRigidNames = In.VsmNaniteSkinnedRigidNames;
	Out.VsmNonNaniteGhostShadowNames = In.VsmNonNaniteGhostShadowNames;
	Out.VsmDistantPointLightThrashNames = In.VsmDistantPointLightThrashNames;
	Out.LocalExposurePreExposureHazardNames = In.LocalExposurePreExposureHazardNames;
	Out.HwrtCubeArrayOpcodeMaterialNames = In.HwrtCubeArrayOpcodeMaterialNames;
	Out.WaterBodyStaticShadowNames = In.WaterBodyStaticShadowNames;
	Out.GroomZeroRbfGlobalInterpCrashNames = In.GroomZeroRbfGlobalInterpCrashNames;
	Out.SkinnedNaniteMaskedMorphCrashNames = In.SkinnedNaniteMaskedMorphCrashNames;
	Out.DynamicMaskedFollowerHwrtSbtNames = In.DynamicMaskedFollowerHwrtSbtNames;
	Out.MissingMaterialUsageFlagNames = In.MissingMaterialUsageFlagNames;
	Out.ConformalFollowerVsmSelfShadowNames = In.ConformalFollowerVsmSelfShadowNames;
	Out.FloatingDebugTextOrWidgetShadowNames = In.FloatingDebugTextOrWidgetShadowNames;
	Out.FailureCodes = In.FailureCodes;
	Out.RecommendedActions = In.RecommendedActions;
	Out.FailureCode = In.FailureCode;
	Out.SummaryLog = In.SummaryLog;
#else
	Out.FailureCode = TEXT("LUMEN_LOOKDEV_DISABLED");
	Out.SummaryLog = TEXT("[AgentDataOptics — LumenLightingHazards] Disabled (ADO_WITH_LUMEN_LOOKDEV=0).");
#endif
	return Out;
}

FADOLumenCardSharingAutoFixReport UAgentDataOpticsSubsystem::AutoFixLumenCardSharingForCustomPrimitiveData(
	UObject* TargetWorldOrActorOrMaterial,
	bool bUseGlobalCvarFallback,
	bool bSaveModifiedAssets)
{
	FADOLumenCardSharingAutoFixReport Out;
	if (TargetWorldOrActorOrMaterial != nullptr && IsRejectedTemplateObject(TargetWorldOrActorOrMaterial))
	{
		Out.SummaryLog = TEXT("[AgentDataOptics — AutoFixLumenCardSharingCPD] Rejected invalid or CDO/Blueprint template target.");
		return Out;
	}
#if ADO_WITH_LUMEN_LOOKDEV
	const ADO_NS::FLumenCardSharingAutoFixReport In = ADO_NS::AutoFixLumenCardSharingForCustomPrimitiveData(
		TargetWorldOrActorOrMaterial, bUseGlobalCvarFallback, bSaveModifiedAssets);
	Out.bSuccess = In.bSuccess;
	Out.bAppliedGlobalCVarFallback = In.bAppliedGlobalCVarFallback;
	Out.BeforeCollisionCount = In.BeforeCollisionCount;
	Out.AfterCollisionCount = In.AfterCollisionCount;
	Out.FixedMaterialCount = In.FixedMaterialCount;
	Out.SkippedReadOnlyEngineMaterialCount = In.SkippedReadOnlyEngineMaterialCount;
	Out.FixedMaterialNames = In.FixedMaterialNames;
	Out.SkippedMaterialNames = In.SkippedMaterialNames;
	Out.SummaryLog = In.SummaryLog;
#else
	Out.SummaryLog = TEXT("[AgentDataOptics — AutoFixLumenCardSharingCPD] Disabled (ADO_WITH_LUMEN_LOOKDEV=0).");
#endif
	return Out;
}

FADOModularSeamDifferentialReport UAgentDataOpticsSubsystem::RunModularSeamDifferentialOptics(
	UPrimitiveComponent* ComponentA,
	UPrimitiveComponent* ComponentB,
	int32 Resolution,
	const FString& OptionalDiagnosticStripPngPath,
	bool bAuditLods0To3,
	float SeamPairMaxSearchMm,
	float MaxAllowedGapP95Mm,
	float MaxAllowedNormalStepP95Deg,
	float MaxAllowedBaseColorStepP95,
	float MaxAllowedShadingStageStepP95)
{
	FADOModularSeamDifferentialReport Out;
	if (IsRejectedTemplateObject(ComponentA) || IsRejectedTemplateObject(ComponentB))
	{
		Out.PrimarySeamCause = TEXT("GEOMETRY_READBACK_FAILED");
		Out.FailureCodes.Add(TEXT("GEOMETRY_READBACK_FAILED"));
		Out.SummaryLog = TEXT("[AgentDataOptics — SeamDiff] Rejected invalid or CDO/Blueprint template component.");
		return Out;
	}
#if ADO_WITH_SEAM_DIFF
	const ADO_NS::FModularSeamDifferentialReport In = ADO_NS::RunModularSeamDifferentialOptics(
		ComponentA,
		ComponentB,
		Resolution,
		OptionalDiagnosticStripPngPath,
		bAuditLods0To3,
		SeamPairMaxSearchMm,
		MaxAllowedGapP95Mm,
		MaxAllowedNormalStepP95Deg,
		MaxAllowedBaseColorStepP95,
		MaxAllowedShadingStageStepP95);

	Out.ComponentAName = In.ComponentAName;
	Out.ComponentBName = In.ComponentBName;
	Out.bUsedHardwareRhi = In.bUsedHardwareRhi;
	Out.bPassed = In.bPassed;
	Out.PrimarySeamCause = In.PrimarySeamCause;
	Out.FailureCodes = In.FailureCodes;
	Out.ActiveLodA = In.ActiveLodA;
	Out.ActiveLodB = In.ActiveLodB;
	Out.PairedSeamVertexCount = In.PairedSeamVertexCount;
	Out.VramPositionGapP50Mm = In.VramPositionGapP50Mm;
	Out.VramPositionGapP95Mm = In.VramPositionGapP95Mm;
	Out.VramPositionGapMaxMm = In.VramPositionGapMaxMm;
	Out.VramNormalDivergenceP50Deg = In.VramNormalDivergenceP50Deg;
	Out.VramNormalDivergenceP95Deg = In.VramNormalDivergenceP95Deg;
	Out.VramNormalDivergenceMaxDeg = In.VramNormalDivergenceMaxDeg;
	Out.VramTangentDivergenceP95Deg = In.VramTangentDivergenceP95Deg;
	Out.SeamCentroidWorld = In.SeamCentroidWorld;
	Out.SeamSpanCm = In.SeamSpanCm;
	Out.WorstGapWorldLocation = In.WorstGapWorldLocation;
	Out.MaxSharedBoneDeltaMm = In.MaxSharedBoneDeltaMm;
	Out.MaxSharedBoneRotDeltaDeg = In.MaxSharedBoneRotDeltaDeg;
	Out.WorstSharedBoneName = In.WorstSharedBoneName;
	Out.bComponentACastsContactShadow = In.bComponentACastsContactShadow;
	Out.bComponentBCastsContactShadow = In.bComponentBCastsContactShadow;
	Out.SubsurfaceProfileNameA = In.SubsurfaceProfileNameA;
	Out.SubsurfaceProfileNameB = In.SubsurfaceProfileNameB;
	Out.bSubsurfaceProfilesMatch = In.bSubsurfaceProfilesMatch;
	Out.bComponentAUsesVirtualTextures = In.bComponentAUsesVirtualTextures;
	Out.bComponentBUsesVirtualTextures = In.bComponentBUsesVirtualTextures;
	Out.WorstLodIndex = In.WorstLodIndex;
	Out.WorstLodPositionGapP95Mm = In.WorstLodPositionGapP95Mm;
	Out.WorstLodNormalDivergenceP95Deg = In.WorstLodNormalDivergenceP95Deg;
	for (const ADO_NS::FModularSeamLodMetric& LM : In.LodMetrics)
	{
		FADOModularSeamLodMetric OLM;
		OLM.LodIndex = LM.LodIndex;
		OLM.PairedVertexCount = LM.PairedVertexCount;
		OLM.PositionGapP50Mm = LM.PositionGapP50Mm;
		OLM.PositionGapP95Mm = LM.PositionGapP95Mm;
		OLM.PositionGapMaxMm = LM.PositionGapMaxMm;
		OLM.NormalDivergenceP95Deg = LM.NormalDivergenceP95Deg;
		OLM.NormalDivergenceMaxDeg = LM.NormalDivergenceMaxDeg;
		OLM.TangentDivergenceP95Deg = LM.TangentDivergenceP95Deg;
		Out.LodMetrics.Add(OLM);
	}
	Out.EvaluatedViewCount = In.EvaluatedViewCount;
	Out.TotalBoundaryPixelCount = In.TotalBoundaryPixelCount;
	Out.BackgroundCrackPixelCount = In.BackgroundCrackPixelCount;
	Out.AovDepthStepP95Mm = In.AovDepthStepP95Mm;
	Out.AovNormalStepP95Deg = In.AovNormalStepP95Deg;
	Out.BaseColorStepP95 = In.BaseColorStepP95;
	Out.BaseColorSignedLumaBias = In.BaseColorSignedLumaBias;
	Out.LitBaselineStepP95 = In.LitBaselineStepP95;
	Out.ContactShadowContributionP95 = In.ContactShadowContributionP95;
	Out.SssContributionP95 = In.SssContributionP95;
	Out.SpecularContributionP95 = In.SpecularContributionP95;
	Out.WorstSeamViewName = In.WorstSeamViewName;
	Out.DiagnosticStripPngPath = In.DiagnosticStripPngPath;
	Out.SummaryLog = In.SummaryLog;
#else
	Out.PrimarySeamCause = TEXT("SEAM_DIFF_DISABLED");
	Out.FailureCodes.Add(TEXT("SEAM_DIFF_DISABLED"));
	Out.SummaryLog = TEXT("[AgentDataOptics — SeamDiff] Disabled (ADO_WITH_SEAM_DIFF=0).");
#endif
	return Out;
}

FADOModularSeamFixReport UAgentDataOpticsSubsystem::AutoFixModularCharacterSeams(
	USkeletalMeshComponent* BodyComponent,
	USkeletalMeshComponent* FaceComponent,
	bool bWeldGeometryAndNormalsAcrossLods,
	bool bCopySeamSkinWeights,
	bool bDisableContactShadows,
	bool bSyncTickGroupAndDisableURO,
	bool bUnifySubsurfaceProfile,
	float SeamPairMaxSearchMm,
	float PositionFeatherRadiusCm,
	bool bSaveModifiedAssets)
{
	FADOModularSeamFixReport Out;
	if (IsRejectedTemplateObject(BodyComponent) || IsRejectedTemplateObject(FaceComponent))
	{
		Out.SummaryLog = TEXT("[AgentDataOptics — SeamFix] Rejected invalid or CDO/Blueprint template component.");
		return Out;
	}
#if ADO_WITH_SEAM_DIFF
	const ADO_NS::FModularSeamFixReport In = ADO_NS::AutoFixModularCharacterSeams(
		BodyComponent,
		FaceComponent,
		bWeldGeometryAndNormalsAcrossLods,
		bCopySeamSkinWeights,
		bDisableContactShadows,
		bSyncTickGroupAndDisableURO,
		bUnifySubsurfaceProfile,
		SeamPairMaxSearchMm,
		PositionFeatherRadiusCm,
		bSaveModifiedAssets);
	Out.bSuccess = In.bSuccess;
	Out.WeldedLodCount = In.WeldedLodCount;
	Out.TotalWeldedBoundaryVertices = In.TotalWeldedBoundaryVertices;
	Out.TotalFeatheredInteriorVertices = In.TotalFeatheredInteriorVertices;
	Out.TotalCopiedSkinWeightVertices = In.TotalCopiedSkinWeightVertices;
	Out.MaxClosedPositionGapMm = In.MaxClosedPositionGapMm;
	Out.MaxPreWeldNormalDivergenceDeg = In.MaxPreWeldNormalDivergenceDeg;
	Out.bDisabledContactShadows = In.bDisabledContactShadows;
	Out.bSyncedTickGroupAndDisabledURO = In.bSyncedTickGroupAndDisabledURO;
	Out.bUnifiedSubsurfaceProfile = In.bUnifiedSubsurfaceProfile;
	Out.RebuiltGroomBindingCount = In.RebuiltGroomBindingCount;
	Out.InvalidatedGroomBindingNames = In.InvalidatedGroomBindingNames;
	Out.SummaryLog = In.SummaryLog;
#else
	Out.SummaryLog = TEXT("[AgentDataOptics — SeamFix] Disabled (ADO_WITH_SEAM_DIFF=0).");
#endif
	return Out;
}

FADOMetaHumanBakedTextureSeamReport UAgentDataOpticsSubsystem::AuditMetaHumanBakedTextureSeams(
	USkeletalMeshComponent* BodyComponent,
	USkeletalMeshComponent* FaceComponent,
	float MaxAllowedBlackGutterPercent,
	float MaxAllowedMicroTilingRatio)
{
	FADOMetaHumanBakedTextureSeamReport Out;
	if (IsRejectedTemplateObject(BodyComponent) || IsRejectedTemplateObject(FaceComponent))
	{
		Out.SummaryLog = TEXT("[AgentDataOptics — BakedSkinSeams] Rejected invalid or CDO/Blueprint template component.");
		return Out;
	}
#if ADO_WITH_SEAM_DIFF
	const ADO_NS::FMetaHumanBakedTextureSeamReport In = ADO_NS::AuditMetaHumanBakedTextureSeams(
		BodyComponent, FaceComponent, MaxAllowedBlackGutterPercent, MaxAllowedMicroTilingRatio);
	Out.bPassed = In.bPassed;
	Out.bFoundHeadBentNormalSwitch = In.bFoundHeadBentNormalSwitch;
	Out.bFoundBodyBentNormalSwitch = In.bFoundBodyBentNormalSwitch;
	Out.bHeadUseBentNormal = In.bHeadUseBentNormal;
	Out.bBodyUseBentNormal = In.bBodyUseBentNormal;
	Out.bFoundHeadMaterialAOSwitch = In.bFoundHeadMaterialAOSwitch;
	Out.bFoundBodyMaterialAOSwitch = In.bFoundBodyMaterialAOSwitch;
	Out.bHeadUseMaterialAO = In.bHeadUseMaterialAO;
	Out.bBodyUseMaterialAO = In.bBodyUseMaterialAO;
	Out.HeadMicroSkinTiling = In.HeadMicroSkinTiling;
	Out.BodyMicroSkinTiling = In.BodyMicroSkinTiling;
	Out.bIndirectLightingSwitchMismatch = In.bIndirectLightingSwitchMismatch;
	Out.bMicroTilingMismatch = In.bMicroTilingMismatch;
	Out.UnpaddedTextureCount = In.UnpaddedTextureCount;
	Out.MaxBlackGutterPercent = In.MaxBlackGutterPercent;
	Out.FailureCodes = In.FailureCodes;
	for (const ADO_NS::FMetaHumanBakedTextureSeamMetric& M : In.TextureMetrics)
	{
		FADOMetaHumanBakedTextureSeamMetric OM;
		OM.ComponentName = M.ComponentName;
		OM.MaterialName = M.MaterialName;
		OM.ParameterName = M.ParameterName;
		OM.TexturePath = M.TexturePath;
		OM.Width = M.Width;
		OM.Height = M.Height;
		OM.BlackGutterPercent = M.BlackGutterPercent;
		OM.BorderBlackAdjacentPixels = M.BorderBlackAdjacentPixels;
		OM.bVirtualTextured = M.bVirtualTextured;
		OM.bNeedsDilation = M.bNeedsDilation;
		Out.TextureMetrics.Add(MoveTemp(OM));
	}
	Out.SummaryLog = In.SummaryLog;
#else
	Out.FailureCodes.AddUnique(TEXT("SEAM_DIFF_DISABLED"));
	Out.SummaryLog = TEXT("[AgentDataOptics — BakedSkinSeams] Disabled (ADO_WITH_SEAM_DIFF=0).");
#endif
	return Out;
}

FADOMetaHumanBakedTextureSeamFixReport UAgentDataOpticsSubsystem::AutoFixMetaHumanBakedTextureSeams(
	USkeletalMeshComponent* BodyComponent,
	USkeletalMeshComponent* FaceComponent,
	bool bDilateBakedSkinTextures,
	int32 MaxDilationPasses,
	bool bHarmonizeIndirectLightingSwitches,
	bool bHarmonizeMicroSkinTiling,
	bool bAlsoRunGeometrySeamWeld,
	bool bSaveModifiedAssets)
{
	FADOMetaHumanBakedTextureSeamFixReport Out;
	if (IsRejectedTemplateObject(BodyComponent) || IsRejectedTemplateObject(FaceComponent))
	{
		Out.SummaryLog = TEXT("[AgentDataOptics — BakedSkinSeamFix] Rejected invalid or CDO/Blueprint template component.");
		return Out;
	}
#if ADO_WITH_SEAM_DIFF
	const ADO_NS::FMetaHumanBakedTextureSeamFixReport In = ADO_NS::AutoFixMetaHumanBakedTextureSeams(
		BodyComponent, FaceComponent, bDilateBakedSkinTextures, MaxDilationPasses,
		bHarmonizeIndirectLightingSwitches, bHarmonizeMicroSkinTiling, bAlsoRunGeometrySeamWeld, bSaveModifiedAssets);
	Out.bSuccess = In.bSuccess;
	Out.DilatedTextureCount = In.DilatedTextureCount;
	Out.TotalDilatedPixels = In.TotalDilatedPixels;
	Out.bHarmonizedIndirectSwitches = In.bHarmonizedIndirectSwitches;
	Out.bHarmonizedMicroSkinTiling = In.bHarmonizedMicroSkinTiling;
	Out.bRanGeometrySeamWeld = In.bRanGeometrySeamWeld;
	Out.SummaryLog = In.SummaryLog;
#else
	Out.SummaryLog = TEXT("[AgentDataOptics — BakedSkinSeamFix] Disabled (ADO_WITH_SEAM_DIFF=0).");
#endif
	return Out;
}

FADOSkeletalLodPoseParityReport UAgentDataOpticsSubsystem::AuditSkeletalMeshLodPoseParity(
	USkeletalMeshComponent* TargetComponent,
	UAnimSequenceBase* OptionalAnimationAsset,
	float SampleTimeSec,
	const FString& OptionalBonesToAuditCsv,
	FName ReferenceBoneName,
	float MaxAllowedDriftMm,
	const FString& OptionalDiagnosticStripPngPath,
	int32 Resolution)
{
	FADOSkeletalLodPoseParityReport Out;
	if (IsRejectedTemplateObject(TargetComponent))
	{
		Out.FailureCodes.AddUnique(TEXT("LOD_PARITY_INVALID_COMPONENT"));
		Out.SummaryLog = TEXT("[AgentDataOptics — LodPoseParity] Rejected invalid or CDO/Blueprint template component.");
		return Out;
	}
#if ADO_WITH_LOD_POSE_PARITY
	TArray<FName> ParsedBones;
	if (!OptionalBonesToAuditCsv.IsEmpty())
	{
		TArray<FString> Tokens;
		OptionalBonesToAuditCsv.ParseIntoArray(Tokens, TEXT(","), true);
		for (FString& Tok : Tokens)
		{
			Tok.TrimStartAndEndInline();
			if (!Tok.IsEmpty())
			{
				ParsedBones.AddUnique(FName(*Tok));
			}
		}
	}
	const ADO_NS::FSkeletalLodPoseParityReport In = ADO_NS::AuditSkeletalMeshLodPoseParity(
		TargetComponent, OptionalAnimationAsset, SampleTimeSec, ParsedBones,
		ReferenceBoneName, MaxAllowedDriftMm, OptionalDiagnosticStripPngPath, Resolution);
	Out.MeshName = In.MeshName;
	Out.ReferenceBoneName = In.ReferenceBoneName;
	Out.NumLods = In.NumLods;
	Out.bPassed = In.bPassed;
	Out.bUsedHardwareRhi = In.bUsedHardwareRhi;
	Out.WorstLodIndex = In.WorstLodIndex;
	Out.MaxBoneDriftMm = In.MaxBoneDriftMm;
	Out.MaxVerticalDriftMm = In.MaxVerticalDriftMm;
	Out.WorstBoneName = In.WorstBoneName;
	Out.StrippedBoneNames = In.StrippedBoneNames;
	Out.WeightDroppedLodsSummary = In.WeightDroppedLodsSummary;
	Out.bDetectedMeshDeformerLodDropOff = In.bDetectedMeshDeformerLodDropOff;
	Out.MeshDeformerDropOffLod = In.MeshDeformerDropOffLod;
	Out.FailureCodes = In.FailureCodes;
	for (const ADO_NS::FLodBoneDriftSample& S : In.Samples)
	{
		FADOLodBoneDriftSample OS;
		OS.LodIndex = S.LodIndex;
		OS.BoneName = S.BoneName;
		OS.bBonePresentInLod = S.bBonePresentInLod;
		OS.bListedInBonesToRemove = S.bListedInBonesToRemove;
		OS.WeightedVertexCountInLod = S.WeightedVertexCountInLod;
		OS.DeltaVsLod0Mm = S.DeltaVsLod0Mm;
		OS.VerticalDeltaVsLod0Mm = S.VerticalDeltaVsLod0Mm;
		OS.RelativePosToRefBoneCm = S.RelativePosToRefBoneCm;
		Out.Samples.Add(MoveTemp(OS));
	}
	Out.DiagnosticStripPngPath = In.DiagnosticStripPngPath;
	Out.SummaryLog = In.SummaryLog;
#else
	Out.FailureCodes.AddUnique(TEXT("LOD_POSE_PARITY_DISABLED"));
	Out.SummaryLog = TEXT("[AgentDataOptics — LodPoseParity] Disabled (ADO_WITH_LOD_POSE_PARITY=0).");
#endif
	return Out;
}

FADOMetaHumanBreastLodFixReport UAgentDataOpticsSubsystem::AutoFixMetaHumanBreastLodParity(
	USkeletalMeshComponent* TargetComponent,
	bool bRestorePectoralBonesInLodSettings,
	bool bTransferLod0PectoralSkinWeights,
	bool bClampStockRigLogicLodSyncToLod1,
	float MaxSkinWeightTransferRadiusCm,
	bool bSaveModifiedAssets)
{
	FADOMetaHumanBreastLodFixReport Out;
	if (IsRejectedTemplateObject(TargetComponent))
	{
		Out.SummaryLog = TEXT("[AgentDataOptics — BreastLodFix] Rejected invalid or CDO/Blueprint template component.");
		return Out;
	}
#if ADO_WITH_LOD_POSE_PARITY
	const ADO_NS::FMetaHumanBreastLodFixReport In = ADO_NS::AutoFixMetaHumanBreastLodParity(
		TargetComponent, bRestorePectoralBonesInLodSettings, bTransferLod0PectoralSkinWeights,
		bClampStockRigLogicLodSyncToLod1, MaxSkinWeightTransferRadiusCm, bSaveModifiedAssets);
	Out.bSuccess = In.bSuccess;
	Out.bClonedLocalLodSettings = In.bClonedLocalLodSettings;
	Out.RestoredBonesInLodInfoCount = In.RestoredBonesInLodInfoCount;
	Out.TransferredSkinWeightLodCount = In.TransferredSkinWeightLodCount;
	Out.TransferredSkinWeightVertexCount = In.TransferredSkinWeightVertexCount;
	Out.bPatchedLodSyncMapping = In.bPatchedLodSyncMapping;
	Out.bClampedHigherLodScreenSizes = In.bClampedHigherLodScreenSizes;
	Out.RecommendedMaxStockRigLogicLod = In.RecommendedMaxStockRigLogicLod;
	Out.SummaryLog = In.SummaryLog;
#else
	Out.SummaryLog = TEXT("[AgentDataOptics — BreastLodFix] Disabled (ADO_WITH_LOD_POSE_PARITY=0).");
#endif
	return Out;
}

FADONaniteOpticsAuditReport UAgentDataOpticsSubsystem::AuditNaniteAssemblyAndShadowVisibility(
	UObject* TargetWorldOrActorOrAsset)
{
	FADONaniteOpticsAuditReport Out;
	if (TargetWorldOrActorOrAsset != nullptr && IsRejectedTemplateObject(TargetWorldOrActorOrAsset))
	{
		Out.SummaryLog = TEXT("[AgentDataOptics — NaniteOptics] Rejected invalid or CDO/Blueprint template target.");
		return Out;
	}
#if ADO_WITH_NANITE_OPTICS
	const ADO_NS::FNaniteOpticsAuditReport In = ADO_NS::AuditNaniteAssemblyAndShadowVisibility(TargetWorldOrActorOrAsset);
	Out.bPassed = In.bPassed;
	Out.bVirtualShadowMapsEnabled = In.bVirtualShadowMapsEnabled;
	Out.InspectedStaticMeshCount = In.InspectedStaticMeshCount;
	Out.InspectedPrimitiveCount = In.InspectedPrimitiveCount;
	Out.NegativeScaleAssemblyPartCount = In.NegativeScaleAssemblyPartCount;
	Out.DroppedHiddenShadowPrimitiveCount = In.DroppedHiddenShadowPrimitiveCount;
	Out.FailureCodes = In.FailureCodes;
	for (const ADO_NS::FNaniteDefectEntry& D : In.Defects)
	{
		FADONaniteDefectEntry OD;
		OD.ActorOrAssetName = D.ActorOrAssetName;
		OD.ComponentName = D.ComponentName;
		OD.IssueCode = D.IssueCode;
		OD.Detail = D.Detail;
		OD.StockUE59Workaround = D.StockUE59Workaround;
		Out.Defects.Add(MoveTemp(OD));
	}
	Out.SummaryLog = In.SummaryLog;
#else
	Out.FailureCodes.AddUnique(TEXT("NANITE_OPTICS_DISABLED"));
	Out.SummaryLog = TEXT("[AgentDataOptics — NaniteOptics] Disabled (ADO_WITH_NANITE_OPTICS=0).");
#endif
	return Out;
}

#if ADO_WITH_UMG_HUD
static void CopyContrastSpots(const ADO_NS::FUmgHudOpticsReport& In, FADOUmgHudOpticsReport& Out)
{
	Out.bDetectedLowShapeContrast = In.bDetectedLowShapeContrast;
	Out.ShapeWcagContrastP10 = In.ShapeWcagContrastP10;
	for (const ADO_NS::FUmgHudContrastSpot& Spot : In.LowContrastSpots)
	{
		FADOUmgHudContrastSpot& To = Out.LowContrastSpots.AddDefaulted_GetRef();
		To.WidgetName = Spot.WidgetName;
		To.bIsText = Spot.bIsText;
		To.Contrast = Spot.Contrast;
		To.PositionPx = FVector2D(Spot.Rect.Min);
		To.SizePx = FVector2D(Spot.Rect.Size());
		To.Lighter = Spot.Lighter;
		To.Darker = Spot.Darker;
	}
}
#endif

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
	Out.bDetectedLowInternalTextContrast = In.bDetectedLowInternalTextContrast;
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
	Out.InternalEdgePixelCount = In.InternalEdgePixelCount;
	Out.InternalTextWcagContrastP10 = In.InternalTextWcagContrastP10;
	Out.HoverPixelDiffRatio = In.HoverPixelDiffRatio;
	Out.HoverCentroidShiftPx = In.HoverCentroidShiftPx;
	Out.DiagnosticStripPngPath = In.DiagnosticStripPngPath;
	Out.SummaryLog = In.SummaryLog;
	CopyContrastSpots(In, Out);
#else
	Out.FailureCode = TEXT("UMG_HUD_DISABLED");
	Out.SummaryLog = TEXT("[AgentDataOptics — UmgHud] Disabled (ADO_WITH_UMG_HUD=0).");
#endif
	return Out;
}

FADOUmgHudOpticsReport UAgentDataOpticsSubsystem::RunUmgWidgetDataOptics(
	UWidget* TargetWidget,
	int32 Width,
	int32 Height,
	float MaxAllowedOuterWingLeakRatio,
	float MinWcagContrastRatio,
	const FString& OptionalDiagnosticStripPngPath,
	bool bCheckOrganization,
	float MinTextPxAt1080p)
{
	FADOUmgHudOpticsReport Out;
#if ADO_WITH_UMG_HUD
	if (!IsValid(TargetWidget) || IsRejectedTemplateObject(TargetWidget))
	{
		Out.FailureCode = TEXT("HUD_NULL_WIDGET");
		Out.SummaryLog = TEXT("[AgentDataOptics — UmgHud] Failed: TargetWidget is null, invalid, a CDO/archetype/template, or owned by a UBlueprint/UClass WidgetTree asset.");
		return Out;
	}
	const bool bCanRender = !GUsingNullRHI && GDynamicRHI != nullptr && FApp::CanEverRender();
	const bool bHasSlate = FSlateApplication::IsInitialized() && FSlateApplication::Get().GetRenderer() != nullptr;
	auto FailWithoutRhi = [&Out]()
	{
		Out.FailureCode = TEXT("HUD_REQUIRES_HARDWARE_RHI");
		Out.SummaryLog = TEXT("[AgentDataOptics — UmgHud] Live UMG widget rendering requires hardware RHI (run with UnrealEditor.exe -RenderOffscreen -ExecutePythonScript=... or use RunUmgHudPngDataOptics).");
	};
	if (!bCanRender && !(bHasSlate && bCheckOrganization))
	{
		FailWithoutRhi();
		return Out;
	}
	if (!bHasSlate)
	{
		Out.FailureCode = TEXT("HUD_REQUIRES_SLATE_APPLICATION");
		Out.SummaryLog = TEXT("[AgentDataOptics — UmgHud] Live UWidget rendering requires an initialized Slate application (run via UnrealEditor.exe -RenderOffscreen -ExecutePythonScript=... or inside Editor/MCP; in headless UnrealEditor-Cmd.exe commandlets use RunUmgHudPngDataOptics).");
		return Out;
	}

	const int32 SafeW = FMath::Clamp(Width, 64, 7680);
	const int32 SafeH = FMath::Clamp(Height, 64, 4320);
	UWidget* WidgetToRender = TargetWidget;
#if WITH_EDITOR
	// When auditing unconstructed Blueprint UUserWidgets outside a live PIE/game world with no OwningPlayer,
	// audit a transient preview clone instead of mutating TargetWidget's DesignerFlags irreversibly (preserving
	// AIAccessMode="Read" and repeat audits!). Enable design-time preview flags (WITHOUT ShowOutline) ONLY on
	// uncached, non-EditorUtility Blueprint UUserWidgets in the clone so TakeWidget() runs PreConstruct(true) and
	// skips gameplay NativeConstruct()/runtime delegates. After TakeWidget(), re-apply each cloned widget's authored
	// backing UPROPERTY Visibility & bIsEnabled (NOT GetVisibility()/GetIsEnabled(), which UE 5.9 Widget.cpp:316-320,
	// 408-416 hijack to return SafeWidget's designer-forced values!), and collapse empty UNamedSlot / UNativeWidgetHost
	// designer placeholder chrome.
	TStrongObjectPtr<UWidget> TransientPreviewClone;
	TArray<TWeakObjectPtr<UUserWidget>> FlaggedBlueprintWidgets;
	TWeakObjectPtr<UWidget> WeakTargetWidget(TargetWidget);
	FByteProperty* DesignerFlagsProp = FindFProperty<FByteProperty>(UWidget::StaticClass(), TEXT("DesignerFlags"));
	bool bUsedInPlaceDesignPreview = false;
	TArray<TPair<TWeakObjectPtr<UWidget>, uint8>> SavedDesignerFlags;
	TMap<const UWidget*, uint8> SavedDesignerFlagsLookup;
	TSet<const UWidget*> PreCachedWidgets;
	auto EnqueueWidgetChildren = [](UWidget* Cur, TArray<UWidget*>& OutQueue, bool bIncludeDynamicEntries)
	{
		if (!IsValid(Cur)) return;
		if (UUserWidget* UW = Cast<UUserWidget>(Cur))
		{
			if (UW->WidgetTree)
			{
				UW->WidgetTree->ForEachWidget([&](UWidget* Child)
				{
					if (Child && Child != UW) OutQueue.Add(Child);
				});
			}
		}
		if (UPanelWidget* Panel = Cast<UPanelWidget>(Cur))
		{
			const int32 ChildCount = Panel->GetChildrenCount();
			for (int32 ci = 0; ci < ChildCount; ++ci)
			{
				if (UWidget* Child = Panel->GetChildAt(ci)) OutQueue.Add(Child);
			}
		}
		if (INamedSlotInterface* NamedIface = Cast<INamedSlotInterface>(Cur))
		{
			TArray<FName> SlotNames;
			NamedIface->GetSlotNames(SlotNames);
			for (FName SlotName : SlotNames)
			{
				if (UWidget* SlotContent = NamedIface->GetContentForSlot(SlotName))
				{
					OutQueue.Add(SlotContent);
				}
			}
		}
		if (bIncludeDynamicEntries)
		{
			if (UDynamicEntryBoxBase* EntryBox = Cast<UDynamicEntryBoxBase>(Cur))
			{
				for (UUserWidget* Entry : EntryBox->GetAllEntries())
				{
					if (Entry) OutQueue.Add(Entry);
				}
			}
			if (UListViewBase* ListView = Cast<UListViewBase>(Cur))
			{
				for (UUserWidget* Entry : ListView->GetDisplayedEntryWidgets())
				{
					if (Entry) OutQueue.Add(Entry);
				}
			}
		}
	};

	{
		const UWorld* RootWorld = TargetWidget->GetWorld();
		const bool bRootInGameWorld = (RootWorld != nullptr) && RootWorld->IsGameWorld();
		if (!bRootInGameWorld)
		{
			// Pass 1 (Read-only scan on TargetWidget): detect whether any uncached non-EditorUtility Blueprint UUserWidget exists.
			bool bNeedsDesignPreview = false;
			{
				TSet<UWidget*> Visited;
				TArray<UWidget*> Queue;
				Queue.Add(TargetWidget);
				while (Queue.Num() > 0 && !bNeedsDesignPreview)
				{
					UWidget* Cur = Queue.Pop(EAllowShrinking::No);
					if (!IsValid(Cur) || Visited.Contains(Cur)) continue;
					Visited.Add(Cur);
					if (Cur->GetCachedWidget().IsValid()) continue;

					if (UUserWidget* UW = Cast<UUserWidget>(Cur))
					{
						const UWorld* WWorld = UW->GetWorld();
						const bool bInGame = (WWorld != nullptr) && WWorld->IsGameWorld();
						const bool bIsBpUserWidget = (Cast<UWidgetBlueprintGeneratedClass>(UW->GetClass()) != nullptr);
						if (bIsBpUserWidget && !UW->IsEditorUtility() && !bInGame &&
							UW->GetOwningPlayer() == nullptr && !UW->IsDesignTime())
						{
							bNeedsDesignPreview = true;
							break;
						}
						if (!UW->IsEditorUtility() && !bInGame && UW->GetOwningPlayer() == nullptr)
						{
							EnqueueWidgetChildren(UW, Queue, /*bIncludeDynamicEntries=*/false);
						}
						continue;
					}
					EnqueueWidgetChildren(Cur, Queue, /*bIncludeDynamicEntries=*/false);
				}
			}

			// Pass 2: Isolate design-time preview cleanly without wiping UUserWidget::WidgetTree (DuplicateTransient)
			// or leaking DesignerFlags onto external-outer child widgets.
			//  - Case A: Virgin uninitialized root Blueprint UUserWidget with no NamedSlot content -> DuplicateObject clone
			//    leaves TargetWidget 100% untouched (failing cleanly if DuplicateObject returns nullptr).
			//  - Case B: Initialized UUserWidget (WidgetTree != nullptr), UPanelWidget hosting external-outer Blueprint
			//    UUserWidgets, or NamedSlotBindings -> snapshot exact DesignerFlags + uncached state across the entire
			//    subtree and restore both (including newly instantiated WidgetTree children) + ReleaseSlateResources in ON_SCOPE_EXIT.
			if (bNeedsDesignPreview)
			{
				UUserWidget* RootUW = Cast<UUserWidget>(TargetWidget);
				bool bRootHasNamedSlotContent = false;
				if (INamedSlotInterface* RootNamedIface = Cast<INamedSlotInterface>(TargetWidget))
				{
					TArray<FName> RootSlots;
					RootNamedIface->GetSlotNames(RootSlots);
					for (FName SlotName : RootSlots)
					{
						if (RootNamedIface->GetContentForSlot(SlotName) != nullptr)
						{
							bRootHasNamedSlotContent = true;
							break;
						}
					}
				}
				const bool bCanPureCloneRoot =
					(RootUW != nullptr) &&
					(Cast<UWidgetBlueprintGeneratedClass>(RootUW->GetClass()) != nullptr) &&
					!RootUW->IsEditorUtility() &&
					(RootUW->WidgetTree == nullptr) &&
					!RootUW->GetCachedWidget().IsValid() &&
					(RootUW->GetOwningPlayer() == nullptr) &&
					!RootUW->IsDesignTime() &&
					!bRootHasNamedSlotContent;

				if (bCanPureCloneRoot)
				{
					if (UWidget* ClonedRoot = DuplicateObject<UWidget>(TargetWidget, GetTransientPackage()))
					{
						TransientPreviewClone.Reset(ClonedRoot);
						WidgetToRender = ClonedRoot;
					}
				}
				if (!TransientPreviewClone.IsValid() && DesignerFlagsProp != nullptr)
				{
					bUsedInPlaceDesignPreview = true;
					// Snapshot every reachable widget's original DesignerFlags & pre-cached status BEFORE modifying any flag.
					TSet<UWidget*> SnapVisited;
					TArray<UWidget*> SnapQueue;
					SnapQueue.Add(TargetWidget);
					while (SnapQueue.Num() > 0)
					{
						UWidget* Cur = SnapQueue.Pop(EAllowShrinking::No);
						if (!IsValid(Cur) || SnapVisited.Contains(Cur)) continue;
						SnapVisited.Add(Cur);
						const uint8 OrigFlags = DesignerFlagsProp->GetPropertyValue_InContainer(Cur);
						SavedDesignerFlags.Emplace(Cur, OrigFlags);
						SavedDesignerFlagsLookup.Add(Cur, OrigFlags);
						if (Cur->GetCachedWidget().IsValid())
						{
							PreCachedWidgets.Add(Cur);
						}
						EnqueueWidgetChildren(Cur, SnapQueue, /*bIncludeDynamicEntries=*/true);
					}
				}

				if (TransientPreviewClone.IsValid() || bUsedInPlaceDesignPreview)
				{
					TSet<UWidget*> Visited;
					TArray<UWidget*> Queue;
					Queue.Add(WidgetToRender);
					while (Queue.Num() > 0)
					{
						UWidget* Cur = Queue.Pop(EAllowShrinking::No);
						if (!IsValid(Cur) || Visited.Contains(Cur)) continue;
						Visited.Add(Cur);
						if (Cur->GetCachedWidget().IsValid()) continue;

						if (UUserWidget* UW = Cast<UUserWidget>(Cur))
						{
							const UWorld* WWorld = UW->GetWorld();
							const bool bInGame = (WWorld != nullptr) && WWorld->IsGameWorld();
							const bool bIsBpUserWidget = (Cast<UWidgetBlueprintGeneratedClass>(UW->GetClass()) != nullptr);
							if (bIsBpUserWidget && !UW->IsEditorUtility() && !bInGame &&
								UW->GetOwningPlayer() == nullptr && !UW->IsDesignTime())
							{
								UW->SetDesignerFlags(EWidgetDesignFlags::Designing | EWidgetDesignFlags::ExecutePreConstruct);
								FlaggedBlueprintWidgets.Add(UW);
								// Also traverse NamedSlotBindings content widgets in case they are nested Blueprint UUserWidgets
								if (INamedSlotInterface* NamedIface = Cast<INamedSlotInterface>(UW))
								{
									TArray<FName> SlotNames;
									NamedIface->GetSlotNames(SlotNames);
									for (FName SlotName : SlotNames)
									{
										if (UWidget* SlotContent = NamedIface->GetContentForSlot(SlotName))
										{
											Queue.Add(SlotContent);
										}
									}
								}
							}
							else if (!UW->IsEditorUtility() && !bInGame && UW->GetOwningPlayer() == nullptr)
							{
								EnqueueWidgetChildren(UW, Queue, /*bIncludeDynamicEntries=*/false);
							}
							continue;
						}
						EnqueueWidgetChildren(Cur, Queue, /*bIncludeDynamicEntries=*/false);
					}
				}
			}
		}
	}
	ON_SCOPE_EXIT
	{
		if (TransientPreviewClone.IsValid())
		{
			TransientPreviewClone->ReleaseSlateResources(true);
		}
		else if (bUsedInPlaceDesignPreview && DesignerFlagsProp != nullptr)
		{
			// Restore exact DesignerFlags (note: UWidget::SetDesignerFlags bitwise-ORs, so calling it with None is a no-op!)
			// across both post-render reachable widgets (including newly instantiated WidgetTree children) and all snapshotted widgets.
			TSet<UWidget*> RestoredFlagSet;
			TArray<UWidget*> FlagQueue;
			if (UWidget* LiveRoot = WeakTargetWidget.Get(); IsValid(LiveRoot))
			{
				FlagQueue.Add(LiveRoot);
			}
			for (const TWeakObjectPtr<UUserWidget>& WeakUW : FlaggedBlueprintWidgets)
			{
				if (UUserWidget* UW = WeakUW.Get(); IsValid(UW))
				{
					FlagQueue.Add(UW);
				}
			}
			while (FlagQueue.Num() > 0)
			{
				UWidget* Cur = FlagQueue.Pop(EAllowShrinking::No);
				if (!IsValid(Cur) || RestoredFlagSet.Contains(Cur)) continue;
				RestoredFlagSet.Add(Cur);
				const uint8* OrigPtr = SavedDesignerFlagsLookup.Find(Cur);
				DesignerFlagsProp->SetPropertyValue_InContainer(Cur, OrigPtr ? *OrigPtr : static_cast<uint8>(0));
				EnqueueWidgetChildren(Cur, FlagQueue, /*bIncludeDynamicEntries=*/true);
			}
			for (const TPair<TWeakObjectPtr<UWidget>, uint8>& SavedEntry : SavedDesignerFlags)
			{
				if (UWidget* W = SavedEntry.Key.Get(); IsValid(W) && !RestoredFlagSet.Contains(W))
				{
					RestoredFlagSet.Add(W);
					DesignerFlagsProp->SetPropertyValue_InContainer(W, SavedEntry.Value);
				}
			}
			for (UWidget* W : RestoredFlagSet)
			{
				if (IsValid(W) && !PreCachedWidgets.Contains(W))
				{
					// Must pass bReleaseChildren=true so UPanelWidget::ReleaseSlateResources nulls raw FSlot*
					// pointers inside UCanvasPanelSlot / UVerticalBoxSlot / UWrapBoxSlot before SlateWidget frees them.
					W->ReleaseSlateResources(true);
				}
			}
		}
	};
#endif
	TSharedRef<SWidget> SlateWidget = WidgetToRender->TakeWidget();
#if WITH_EDITOR
	if (FlaggedBlueprintWidgets.Num() > 0)
	{
		TSet<UWidget*> RestoredWidgets;
		TArray<UWidget*> RestoreQueue;
		for (const TWeakObjectPtr<UUserWidget>& WeakUW : FlaggedBlueprintWidgets)
		{
			if (UUserWidget* UW = WeakUW.Get(); IsValid(UW))
			{
				RestoreQueue.Add(UW);
			}
		}
		auto RestoreRuntimeVisAndEnabled = [&](UWidget* W)
		{
			if (!IsValid(W) || RestoredWidgets.Contains(W)) return;
			RestoredWidgets.Add(W);
			// Read backing UPROPERTY Visibility & bIsEnabled directly — after TakeWidget(), GetVisibility() and
			// GetIsEnabled() read SafeWidget's designer-forced Slate values (Widget.cpp:316-320, 408-416)!
			PRAGMA_DISABLE_DEPRECATION_WARNINGS
			EVisibility RuntimeVis = UWidget::ConvertSerializedVisibilityToRuntime(W->Visibility);
			const bool bRuntimeEnabled = (W->bIsEnabled != 0);
			PRAGMA_ENABLE_DEPRECATION_WARNINGS

			// Collapse designer-only placeholder chrome emitted by empty UNamedSlot (NamedSlot.cpp:35-48)
			// and unpopulated UNativeWidgetHost (NativeWidgetHost.cpp:54-68) under IsDesignTime().
			if (UNamedSlot* NamedSlot = Cast<UNamedSlot>(W))
			{
				if (NamedSlot->GetChildrenCount() == 0 || !NamedSlot->GetContentSlot() || !NamedSlot->GetContentSlot()->Content)
				{
					RuntimeVis = EVisibility::Collapsed;
				}
			}
			else if (UNativeWidgetHost* NativeHost = Cast<UNativeWidgetHost>(W))
			{
				if (!NativeHost->GetContent().IsValid())
				{
					RuntimeVis = EVisibility::Collapsed;
				}
			}

			TSharedPtr<SWidget> Cached = W->GetCachedWidget();
			if (Cached.IsValid())
			{
				Cached->SetVisibility(RuntimeVis);
				Cached->SetEnabled(bRuntimeEnabled);
			}
			// UPanelWidget::RebuildDesignWidget wraps children in CreateDesignerOutline (SOverlay with Visible),
			// which sits in parent SBoxPanel slots; restore visibility/enabled on the outer wrapper too so
			// Collapsed panels release their Fill/padding layout space.
			if (TSharedPtr<SWidget> Wrapped = W->GetCachedWrappedWidget(); Wrapped.IsValid() && Wrapped != Cached)
			{
				Wrapped->SetVisibility(RuntimeVis);
				Wrapped->SetEnabled(bRuntimeEnabled);
			}
		};
		while (RestoreQueue.Num() > 0)
		{
			UWidget* Cur = RestoreQueue.Pop(EAllowShrinking::No);
			if (!IsValid(Cur) || RestoredWidgets.Contains(Cur)) continue;
			RestoreRuntimeVisAndEnabled(Cur);
			EnqueueWidgetChildren(Cur, RestoreQueue, /*bIncludeDynamicEntries=*/true);
		}
	}
#endif

	const UUserInterfaceSettings* UISettings = GetDefault<UUserInterfaceSettings>();
	const float DpiScale = UISettings ? FMath::Max(UISettings->GetDPIScaleBasedOnSize(FIntPoint(SafeW, SafeH)), 0.1f) : 1.0f;
	const TArray<ADO_NS::FUiLayoutElement> Elements = ADOUiLayout::Collect(SlateWidget, SafeW, SafeH, DpiScale);
	ADO_NS::FUiLayoutReport Layout;
	if (bCheckOrganization)
	{
		Layout = ADO_NS::RunUiLayoutOptics(Elements, SafeW, SafeH, MinTextPxAt1080p);
		Out.Organization = ADOUiLayout::ToReflected(Layout);
		if (Layout.bMeasured && !OptionalDiagnosticStripPngPath.IsEmpty())
		{
			const FString JsonPath = FPaths::ConvertRelativePathToFull(FPaths::Combine(
				FPaths::GetPath(OptionalDiagnosticStripPngPath), FPaths::GetBaseFilename(OptionalDiagnosticStripPngPath) + TEXT("_ui.json")));
			if (FFileHelper::SaveStringToFile(ADO_NS::SerializeUiLayoutReport(Layout), *JsonPath, FFileHelper::EEncodingOptions::ForceUTF8WithoutBOM))
			{
				Out.Organization.JsonPath = JsonPath;
			}
		}
	}
	if (!bCanRender)
	{
		FailWithoutRhi();
		Out.Width = SafeW;
		Out.Height = SafeH;
		if (!Out.Organization.SummaryLog.IsEmpty()) Out.SummaryLog += TEXT("\n") + Out.Organization.SummaryLog;
		return Out;
	}

	// FWidgetRenderer(true) applies sRGB gamma in SlateElementPixelShader.usf (SOURCE_IN_LINEAR_SPACE==1).
	// Create a UNORM render target (bInForceLinearGamma=true -> UTextureRenderTarget2D::IsSRGB()==false)
	// so the GPU ROP does NOT apply a second hardware Linear->sRGB curve (which FWidgetRenderer::CreateTargetFor(..., true)
	// triggers via DXGI_FORMAT_B8G8R8A8_UNORM_SRGB, corrupting pixels by x^(1/4.84)!).
	// Passing SetLinearToGamma(false) on ReadPixels then reads exact single-gamma sRGB premultiplied bytes.
	FWidgetRenderer* Renderer = new FWidgetRenderer(/*bUseGammaCorrection=*/true, /*bInClearTarget=*/true);
	const EPixelFormat SlateFormat = FSlateApplication::Get().GetRenderer()->GetSlateRecommendedColorFormat();
	TStrongObjectPtr<UTextureRenderTarget2D> RT(NewObject<UTextureRenderTarget2D>(GetTransientPackage(), NAME_None, RF_Transient));
	if (!RT.IsValid())
	{
		BeginCleanup(Renderer);
		Out.FailureCode = TEXT("HUD_RENDER_TARGET_FAILED");
		Out.SummaryLog = TEXT("[AgentDataOptics — UmgHud] Failed to allocate UTextureRenderTarget2D.");
		return Out;
	}
	RT->Filter = TF_Bilinear;
	RT->ClearColor = FLinearColor(0.0f, 0.0f, 0.0f, 0.0f);
	RT->SRGB = false;
	RT->TargetGamma = 1.0f;
	RT->InitCustomFormat(SafeW, SafeH, SlateFormat, /*bInForceLinearGamma=*/true);
	RT->UpdateResourceImmediate(true);
	// Verify the GPU render target resource initialized before calling DrawWidget (Slate3DRenderer.cpp:122 check(Context.RenderTarget))
	FTextureRenderTargetResource* Res = RT->GameThread_GetRenderTargetResource();
	if (!Res)
	{
		BeginCleanup(Renderer);
		RT->ReleaseResource();
		FlushRenderingCommands();
		Out.FailureCode = TEXT("HUD_RENDER_TARGET_FAILED");
		Out.SummaryLog = TEXT("[AgentDataOptics — UmgHud] Failed to initialize UTextureRenderTarget2D GPU resource.");
		return Out;
	}
	Renderer->DrawWidget(RT.Get(), SlateWidget, DpiScale, FVector2D(SafeW, SafeH), 0.0f, false);
	FlushRenderingCommands();

	TArray<FColor> Pixels;
	bool bReadOk = false;
	if (FTextureRenderTargetResource* ReadRes = RT->GameThread_GetRenderTargetResource())
	{
		FReadSurfaceDataFlags ReadFlags(RCM_UNorm, CubeFace_MAX);
		ReadFlags.SetLinearToGamma(false);
		bReadOk = ReadRes->ReadPixels(Pixels, ReadFlags);
	}
	BeginCleanup(Renderer);
	// Release transient GPU RT VRAM immediately instead of waiting for Editor GC (up to 132 MB at 7680x4320).
	RT->ReleaseResource();
	FlushRenderingCommands();

	if (!bReadOk || Pixels.Num() != SafeW * SafeH)
	{
		Out.FailureCode = TEXT("HUD_READBACK_FAILED");
		Out.SummaryLog = TEXT("[AgentDataOptics — UmgHud] Failed to read back rendered UUserWidget pixels.");
		return Out;
	}

	// A HUD that centers itself from the game window's size lands off center in a picture of another size.
	FVector2D GameWindow(SafeW, SafeH);
	const UWorld* GameWorld = TargetWidget->GetWorld();
	if (UGameViewportClient* Viewport = GameWorld && GameWorld->IsGameWorld() ? GameWorld->GetGameViewport() : nullptr)
	{
		Viewport->GetViewportSize(GameWindow);
		Out.bGameWindowSizeDiffers = !GameWindow.IsZero() && !GameWindow.Equals(FVector2D(SafeW, SafeH), 2.0);
	}
	// Without a text widget, such as a HUD that paints its own letters, the picture alone has to do.
	const TArray<ADO_NS::FUmgHudRegion> Regions = ADO_NS::FindContrastRegions(Elements, SafeW, SafeH);
	const bool bKnowsText = Regions.ContainsByPredicate([](const ADO_NS::FUmgHudRegion& R) { return R.bIsText; });
	const ADO_NS::FUmgHudOpticsReport In = ADO_NS::RunUmgHudBufferDataOptics(
		Pixels, SafeW, SafeH, nullptr, Out.bGameWindowSizeDiffers ? 1.0f : MaxAllowedOuterWingLeakRatio, MinWcagContrastRatio, 2.0f,
		OptionalDiagnosticStripPngPath, /*bPremultipliedAlpha=*/true, bKnowsText ? &Regions : nullptr);
	Out.bPassed = In.bPassed;
	Out.bIsUltrawideCanvas = In.bIsUltrawideCanvas;
	Out.bDetectedOuterWingSafeZoneLeak = In.bDetectedOuterWingSafeZoneLeak;
	Out.bDetectedLowContrastOnSnow = In.bDetectedLowContrastOnSnow;
	Out.bDetectedLowContrastOnDungeon = In.bDetectedLowContrastOnDungeon;
	Out.bDetectedLowInternalTextContrast = In.bDetectedLowInternalTextContrast;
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
	Out.InternalEdgePixelCount = In.InternalEdgePixelCount;
	Out.InternalTextWcagContrastP10 = In.InternalTextWcagContrastP10;
	Out.HoverPixelDiffRatio = In.HoverPixelDiffRatio;
	Out.HoverCentroidShiftPx = In.HoverCentroidShiftPx;
	Out.DiagnosticStripPngPath = In.DiagnosticStripPngPath;
	Out.SummaryLog = In.SummaryLog;
	CopyContrastSpots(In, Out);
	if (Out.bGameWindowSizeDiffers)
	{
		Out.SummaryLog += FString::Printf(TEXT("\n  Safe zone not judged: the game window is %.0fx%.0f, not %dx%d. Ask for that size, or resize the window to match."), GameWindow.X, GameWindow.Y, SafeW, SafeH);
	}
	if (Layout.bMeasured)
	{
		if (Out.bPassed && Layout.bPoorlyOrganized)
		{
			Out.bPassed = false;
			Out.FailureCode = TEXT("HUD_POORLY_ORGANIZED");
		}
		Out.SummaryLog += TEXT("\n") + Layout.SummaryLog;
		if (!OptionalDiagnosticStripPngPath.IsEmpty() && !Layout.Findings.IsEmpty())
		{
			// Premultiplied pixels over a dark backdrop, as the strip shows them.
			for (FColor& Px : Pixels)
			{
				const int32 Under = 255 - Px.A;
				Px = FColor(
					static_cast<uint8>(FMath::Min(255, Px.R + 26 * Under / 255)),
					static_cast<uint8>(FMath::Min(255, Px.G + 28 * Under / 255)),
					static_cast<uint8>(FMath::Min(255, Px.B + 34 * Under / 255)),
					255);
			}
			int32 PictureH = SafeH; // grows by the key drawn below the picture
			ADO_NS::DrawUiLayoutFindings(Pixels, SafeW, PictureH, Layout);
			const FString FindingsPath = FPaths::Combine(FPaths::GetPath(OptionalDiagnosticStripPngPath), FPaths::GetBaseFilename(OptionalDiagnosticStripPngPath) + TEXT("_findings.png"));
			if (ADO_NS::SaveColorBufferToPng(FindingsPath, SafeW, PictureH, Pixels))
			{
				Out.Organization.FindingsPngPath = FPaths::ConvertRelativePathToFull(FindingsPath);
			}
		}
	}
#else
	Out.FailureCode = TEXT("UMG_HUD_DISABLED");
	Out.SummaryLog = TEXT("[AgentDataOptics — UmgHud] Disabled (ADO_WITH_UMG_HUD=0).");
#endif
	return Out;
}

FADOUiCompareReport UAgentDataOpticsSubsystem::CompareUmgWidgetDataOptics(const FString& BeforeJsonPathOrJson, const FString& AfterJsonPathOrJson)
{
	FADOUiCompareReport Out;
#if ADO_WITH_UMG_HUD
	const ADO_NS::FUiLayoutDiff In = ADO_NS::CompareUiLayoutReports(BeforeJsonPathOrJson, AfterJsonPathOrJson);
	Out.bValid = In.bValid;
	Out.bChanged = In.bChanged;
	Out.Appeared = In.Appeared;
	Out.Disappeared = In.Disappeared;
	Out.TextChanged = In.TextChanged;
	Out.Moved = In.Moved;
	for (const ADO_NS::FUiScrollChange& S : In.Scrolled)
	{
		FADOUiScrollChange& To = Out.Scrolled.AddDefaulted_GetRef();
		To.WidgetName = S.WidgetName;
		To.Before = S.Before;
		To.After = S.After;
		To.End = S.End;
	}
	for (const ADO_NS::FUiListChange& L : In.Lists)
	{
		FADOUiListChange& To = Out.Lists.AddDefaulted_GetRef();
		To.WidgetName = L.WidgetName;
		To.RowsBefore = L.RowsBefore;
		To.RowsAfter = L.RowsAfter;
		To.AverageFindSecondsBefore = L.AverageFindSecondsBefore;
		To.AverageFindSecondsAfter = L.AverageFindSecondsAfter;
	}
	Out.FixedFindings = In.FixedFindings;
	Out.NewFindings = In.NewFindings;
	Out.RemainingFindings = In.RemainingFindings;
	Out.WordsBefore = In.WordsBefore;
	Out.WordsAfter = In.WordsAfter;
	Out.SummaryLog = In.SummaryLog;
#else
	Out.SummaryLog = TEXT("[AgentDataOptics — UmgHud] Disabled (ADO_WITH_UMG_HUD=0).");
#endif
	return Out;
}

/** The given world, or else the running game, or else the open level. Null when the given context leads to no world. */
static UWorld* ResolveSceneWorld(UObject* OptionalWorldContext)
{
	if (OptionalWorldContext)
	{
		if (!IsValid(OptionalWorldContext) || IsRejectedTemplateObject(OptionalWorldContext) || !GEngine) return nullptr;
		if (UWorld* World = Cast<UWorld>(OptionalWorldContext)) return World;
		return GEngine->GetWorldFromContextObject(OptionalWorldContext, EGetWorldErrorMode::ReturnNull);
	}
	if (!GEditor) return nullptr;
	return IsValid(GEditor->PlayWorld) ? GEditor->PlayWorld.Get() : GEditor->GetEditorWorldContext().World();
}

FADOHudCoverReport UAgentDataOpticsSubsystem::RunHudCoverDataOptics(const TArray<AActor*>& Actors, FName ActorTag, float MaxCoveredShare, UObject* OptionalWorldContext)
{
	FADOHudCoverReport Out;
#if ADO_WITH_UMG_HUD && ADO_WITH_SCENE_LABELS
	UWorld* World = ResolveSceneWorld(OptionalWorldContext);
	ADO_NS::FLabelView View;
	if (!World || !ADO_NS::GetPlayerView(World, View))
	{
		Out.FailureCode = TEXT("HUD_COVER_NO_VIEW");
		Out.SummaryLog = TEXT("[AgentDataOptics — HudCover] No player's view. The game has to be running, with a window.");
		return Out;
	}
	TArray<AActor*> Wanted;
	for (AActor* Actor : Actors)
	{
		if (IsValid(Actor) && Actor->GetWorld() == World) Wanted.AddUnique(Actor);
	}
	if (!ActorTag.IsNone())
	{
		for (TActorIterator<AActor> It(World); It; ++It)
		{
			if (It->ActorHasTag(ActorTag)) Wanted.AddUnique(*It);
		}
	}

	const TArray<ADO_NS::FHudPanel> Panels = ADOUiLayout::FindGameHudPanels(*World, View.Size);
	Out.ViewSizePx = FVector2D(View.Size);
	Out.ScreenCoveredShare = ADO_NS::HudCoverShare(Panels, FBox2f(FVector2f::ZeroVector, FVector2f(View.Size)), &Out.Panels);
	FString Lines;
	int32 Covered = 0;
	for (const ADO_NS::FHudCoveredActor& A : ADO_NS::FindActorsBehindHud(Wanted, Panels, View))
	{
		FADOHudCoveredActor& To = Out.Actors.AddDefaulted_GetRef();
		To.ActorLabel = A.ActorLabel;
		To.bOnScreen = A.bOnScreen;
		To.CoveredShare = A.CoveredShare;
		To.Panels = A.Panels;
		if (A.bOnScreen)
		{
			To.PositionPx = FVector2D(A.Rect.Min);
			To.SizePx = FVector2D(A.Rect.GetSize());
		}
		Covered += A.CoveredShare > MaxCoveredShare ? 1 : 0;
		if (A.CoveredShare > 0.0f) Lines += FString::Printf(TEXT("\n  %s is %.0f%% behind %s"), *A.ActorLabel, A.CoveredShare * 100.0f, *FString::Join(A.Panels, TEXT(", ")));
	}
	const bool bNoneFound = Wanted.IsEmpty() && (!Actors.IsEmpty() || !ActorTag.IsNone());
	Out.FailureCode = bNoneFound ? TEXT("HUD_COVER_NO_ACTORS") : Covered > 0 ? TEXT("HUD_COVERS_ACTOR") : TEXT("NONE");
	Out.bPassed = !bNoneFound && Covered == 0;
	Out.SummaryLog = FString::Printf(TEXT("[AgentDataOptics — HudCover] %s (%s) | HUD covers %.0f%% of %dx%d with %d panels | %d of %d actors more than %.0f%% covered%s"),
		Out.bPassed ? TEXT("PASS") : TEXT("FAIL"), *Out.FailureCode, Out.ScreenCoveredShare * 100.0f, View.Size.X, View.Size.Y, Panels.Num(), Covered, Wanted.Num(), MaxCoveredShare * 100.0f, *Lines);
#else
	Out.FailureCode = TEXT("UMG_HUD_DISABLED");
	Out.SummaryLog = TEXT("[AgentDataOptics — HudCover] Disabled (ADO_WITH_UMG_HUD=0 or ADO_WITH_SCENE_LABELS=0).");
#endif
	return Out;
}

FADOSceneLabelReport UAgentDataOpticsSubsystem::RunSceneLabelDataOptics(
	float SampleSeconds,
	int32 SampleCount,
	float MinTextPxAt1080p,
	float MinContrastRatio,
	AActor* OptionalCamera,
	const FString& OptionalPngPath,
	UObject* OptionalWorldContext)
{
	FADOSceneLabelReport Out;
#if ADO_WITH_UMG_HUD && ADO_WITH_SCENE_LABELS
	UWorld* World = ResolveSceneWorld(OptionalWorldContext ? OptionalWorldContext : OptionalCamera);
	ADO_NS::FSceneLabelConfig Config;
	Config.SampleSeconds = SampleSeconds;
	Config.SampleCount = SampleCount;
	Config.MinTextPxAt1080p = MinTextPxAt1080p;
	Config.MinContrast = MinContrastRatio;
	Config.OptionalPngPath = OptionalPngPath;
	TArray<ADO_NS::FHudPanel> HudPanels;
	if (IsValid(OptionalCamera))
	{
		const UCameraComponent* Camera = OptionalCamera->FindComponentByClass<UCameraComponent>();
		Config.bUseView = true;
		Config.View.Location = Camera ? Camera->GetComponentLocation() : OptionalCamera->GetActorLocation();
		Config.View.Rotation = Camera ? Camera->GetComponentRotation() : OptionalCamera->GetActorRotation();
		if (Camera) Config.View.FovDeg = Camera->FieldOfView;
	}
	else if (ADO_NS::FLabelView Player; World && ADO_NS::GetPlayerView(World, Player))
	{
		HudPanels = ADOUiLayout::FindGameHudPanels(*World, Player.Size);
	}
	const ADO_NS::FSceneLabelReport In = ADO_NS::RunSceneLabelOptics(World, World ? ADOUiLayout::GatherSceneLabels(*World) : TArray<ADO_NS::FSceneLabelInput>(), HudPanels, Config);
	Out.bPassed = In.bPassed;
	Out.bPictureMeasured = In.bPictureMeasured;
	Out.FailureCode = In.FailureCode;
	Out.FailureCodes = In.FailureCodes;
	Out.SampleCount = In.SampleCount;
	Out.ViewSizePx = FVector2D(In.ViewSize);
	Out.PngPath = In.PngPath;
	Out.SummaryLog = In.SummaryLog;
	for (const ADO_NS::FSceneLabelResult& L : In.Labels)
	{
		FADOSceneLabelResult& To = Out.Labels.AddDefaulted_GetRef();
		To.ActorLabel = L.ActorLabel;
		To.ComponentName = L.ComponentName;
		To.Text = L.Text;
		To.OnScreenSamples = L.OnScreenSamples;
		To.SmallestTextPxAt1080p = L.SmallestTextPxAt1080p;
		To.bContrastMeasured = L.bContrastMeasured;
		To.LowestContrast = L.LowestContrast;
		To.MostHiddenShare = L.MostHiddenShare;
		To.HiddenSampleShare = L.HiddenSampleShare;
		To.HiddenBy = L.HiddenBy;
		To.MostOverlapShare = L.MostOverlapShare;
		To.OverlapsWith = L.OverlapsWith;
		To.MostHudCoveredShare = L.MostHudCoveredShare;
		To.HudPanel = L.HudPanel;
		To.FailureCodes = L.FailureCodes;
	}
#else
	Out.FailureCode = TEXT("SCENE_LABELS_DISABLED");
	Out.SummaryLog = TEXT("[AgentDataOptics — SceneLabels] Disabled (ADO_WITH_UMG_HUD=0 or ADO_WITH_SCENE_LABELS=0).");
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
	if (IsRejectedTemplateObject(VfxComponent))
	{
		Out.FailureCode = TEXT("VFX_CAPTURE_FAILED");
		Out.SummaryLog = TEXT("[AgentDataOptics — NiagaraVfx] Rejected invalid or CDO/Blueprint template component.");
		return Out;
	}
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
#else
	Out.FailureCode = TEXT("NIAGARA_VFX_DISABLED");
	Out.SummaryLog = TEXT("[AgentDataOptics — NiagaraVfx] Disabled (ADO_WITH_NIAGARA_VFX=0).");
#endif
	return Out;
}

FADOMeshTopologyAuditReport UAgentDataOpticsSubsystem::AuditMeshOrGarmentTopology(
	UObject* TargetAsset,
	USkeletalMesh* OptionalReferenceBodyMesh,
	USkeletalMesh* OptionalCompanionHeadOrBodyMesh)
{
	FADOMeshTopologyAuditReport Out;
	if (IsRejectedTemplateObject(TargetAsset))
	{
		Out.FailureCode = TEXT("TOPO_INVALID_INPUT");
		Out.OverallGrade = TEXT("Invalid");
		Out.SummaryLog = TEXT("[AgentDataOptics — TopologyAudit] Rejected invalid or CDO/Blueprint template target.");
		return Out;
	}
#if ADO_WITH_TOPOLOGY_AUDIT
	const ADO_NS::FMeshTopologyAuditReport In = ADO_NS::AuditMeshOrGarmentTopology(
		TargetAsset,
		OptionalReferenceBodyMesh,
		OptionalCompanionHeadOrBodyMesh);
	Out.bSuccess = In.bSuccess;
	Out.bPassed = In.bPassed;
	Out.AssetPath = In.AssetPath;
	Out.OverallGrade = In.OverallGrade;
	Out.FailureCode = In.FailureCode;
	Out.TotalVertices = In.TotalVertices;
	Out.TotalTriangles = In.TotalTriangles;
	Out.LodCount = In.LodCount;
	Out.bIsDoubleWalledMesh = In.bIsDoubleWalledMesh;
	Out.DoubleWallInnerVertCount = In.DoubleWallInnerVertCount;
	Out.EstimatedWallThicknessCm = In.EstimatedWallThicknessCm;
	Out.RawOpenBoundaryEdgeCount = In.RawOpenBoundaryEdgeCount;
	Out.WatertightFoldRimEdgeCount = In.WatertightFoldRimEdgeCount;
	Out.WatertightFoldRimLoopCount = In.WatertightFoldRimLoopCount;
	Out.bHasWatertightFoldedRims = In.bHasWatertightFoldedRims;
	Out.OuterShellVertexRatio = In.OuterShellVertexRatio;
	Out.UnweldedPanelSeamVertCount = In.UnweldedPanelSeamVertCount;
	Out.DegenerateOrSliverTriCount = In.DegenerateOrSliverTriCount;
	Out.OuterMedianEdgeLengthCm = In.OuterMedianEdgeLengthCm;
	Out.OuterP95EdgeLengthCm = In.OuterP95EdgeLengthCm;
	Out.OuterMaxEdgeLengthCm = In.OuterMaxEdgeLengthCm;
	Out.BilateralAsymmetryRatio = In.BilateralAsymmetryRatio;
	Out.bIsUnstructuredDelaunay = In.bIsUnstructuredDelaunay;
	Out.SharpOuterCreaseEdgeCount = In.SharpOuterCreaseEdgeCount;
	Out.MaxOuterDihedralDeg = In.MaxOuterDihedralDeg;
	Out.bHasBoxyAuthoredCreases = In.bHasBoxyAuthoredCreases;
	Out.IsolatedSpikeVertCount = In.IsolatedSpikeVertCount;
	Out.ApexZoneMaxEdgeCm = In.ApexZoneMaxEdgeCm;
	Out.bCoarseBustOrApexMesh = In.bCoarseBustOrApexMesh;
	Out.InitialPenetrationVertCount = In.InitialPenetrationVertCount;
	Out.WorstInitialPenetrationMm = In.WorstInitialPenetrationMm;
	Out.bCrossesOpenBodySplitBoundary = In.bCrossesOpenBodySplitBoundary;
	Out.OpenSplitExposedVertCount = In.OpenSplitExposedVertCount;
	Out.bHasCompanionHeadMesh = In.bHasCompanionHeadMesh;
	Out.bHasConstantOrCollapsedUV0 = In.bHasConstantOrCollapsedUV0;
	Out.bHasInvertedSingleSidedWinding = In.bHasInvertedSingleSidedWinding;
	Out.InvertedWindingTriCount = In.InvertedWindingTriCount;
	Out.bNaniteEnabled = In.bNaniteEnabled;
	Out.bHasAggressiveHigherLodScreenSize = In.bHasAggressiveHigherLodScreenSize;
	Out.bHasReadOnlySkeletonBoneDesync = In.bHasReadOnlySkeletonBoneDesync;
	Out.MissingSkeletonBoneCount = In.MissingSkeletonBoneCount;
	Out.ClothFactoryRejectTriCount = In.ClothFactoryRejectTriCount;
	Out.bHasAccidentalLod0Reduction = In.bHasAccidentalLod0Reduction;
	Out.Lod0PercentTriangles = In.Lod0PercentTriangles;
	Out.MaxMicroTrisPer2Cm3Cell = In.MaxMicroTrisPer2Cm3Cell;
	Out.SeamTransitionSliverTriCount = In.SeamTransitionSliverTriCount;
	Out.bHasChaosClothLodSlotOrBoundsDesync = In.bHasChaosClothLodSlotOrBoundsDesync;
	Out.Findings = In.Findings;
	Out.SummaryJson = In.SummaryJson;
	Out.SummaryLog = In.SummaryLog;
#else
	Out.FailureCode = TEXT("TOPOLOGY_AUDIT_DISABLED");
	Out.OverallGrade = TEXT("Invalid");
	Out.Findings.Add(TEXT("TOPOLOGY_AUDIT_DISABLED"));
	Out.SummaryLog = TEXT("[AgentDataOptics — TopologyAudit] Disabled (ADO_WITH_TOPOLOGY_AUDIT=0).");
#endif
	return Out;
}

FADOAssetTopologyInspection UAgentDataOpticsSubsystem::InspectAssetTopology(UObject* TargetAsset)
{
	FADOAssetTopologyInspection Out;
	if (IsRejectedTemplateObject(TargetAsset))
	{
		Out.SummaryLog = TEXT("[AgentDataOptics — AssetInspect] Rejected invalid or CDO/Blueprint template target.");
		return Out;
	}
#if ADO_WITH_TOPOLOGY_AUDIT
	const ADO_NS::FAssetTopologyInspection In = ADO_NS::InspectAssetTopology(TargetAsset);
	Out.bValid = In.bValid;
	Out.AssetPath = In.AssetPath;
	Out.AssetClass = In.AssetClass;
	Out.EngineVersion = In.EngineVersion;
	Out.VertexCount = In.VertexCount;
	Out.TriangleCount = In.TriangleCount;
	Out.LodCount = In.LodCount;
	Out.StrandCount = In.StrandCount;
	Out.LocalBoundsCm = In.LocalBoundsCm;
	Out.BoneNames = In.BoneNames;
	Out.MaterialSlotNames = In.MaterialSlotNames;
	Out.FallbackMaterialSlotNames = In.FallbackMaterialSlotNames;
	Out.bHasPostProcessAnimBP = In.bHasPostProcessAnimBP;
	Out.BoundClothingAssetCount = In.BoundClothingAssetCount;
	Out.bNaniteEnabled = In.bNaniteEnabled;
	Out.SummaryJson = In.SummaryJson;
	Out.SummaryLog = In.SummaryLog;
#else
	Out.SummaryLog = TEXT("[AgentDataOptics — AssetInspect] Disabled (ADO_WITH_TOPOLOGY_AUDIT=0).");
#endif
	return Out;
}

FADODiagnosticViewsReport UAgentDataOpticsSubsystem::RenderAssetDiagnosticViews(
	UObject* TargetAssetOrActor,
	const FString& OutputDirectory,
	int32 Resolution)
{
	FADODiagnosticViewsReport Out;
	if (IsRejectedTemplateObject(TargetAssetOrActor))
	{
		Out.SummaryLog = TEXT("[AgentDataOptics — DiagnosticViews] Rejected invalid or CDO/Blueprint template target.");
		return Out;
	}
#if ADO_WITH_TOPOLOGY_AUDIT
	const ADO_NS::FDiagnosticViewsReport In = ADO_NS::RenderAssetDiagnosticViews(TargetAssetOrActor, OutputDirectory, Resolution);
	Out.bSuccess = In.bSuccess;
	Out.bUsedHardwareRhi = In.bUsedHardwareRhi;
	Out.FrontPngPath = In.FrontPngPath;
	Out.RightPngPath = In.RightPngPath;
	Out.BackPngPath = In.BackPngPath;
	Out.ThreeQuarterPngPath = In.ThreeQuarterPngPath;
	Out.CameraMetadataJson = In.CameraMetadataJson;
	Out.SummaryLog = In.SummaryLog;
#else
	Out.SummaryLog = TEXT("[AgentDataOptics — DiagnosticViews] Disabled (ADO_WITH_TOPOLOGY_AUDIT=0).");
#endif
	return Out;
}

FADOGeometryCacheRmseReport UAgentDataOpticsSubsystem::CompareMeshToGeometryCacheOptics(
	UPrimitiveComponent* TargetComponent,
	UObject* GroundTruthCache,
	int32 SampleIndex,
	float SampleTimeSec,
	int32 TrackIndex,
	bool bCachePositionsInComponentSpace,
	float MaxAllowedRmseMm,
	float MaxAllowedErrorMm,
	int32 Resolution,
	const FString& OptionalDiagnosticStripPngPath)
{
	FADOGeometryCacheRmseReport Out;
	if (IsRejectedTemplateObject(TargetComponent))
	{
		Out.FailureCode = TEXT("GEOCACHE_INVALID_INPUT");
		Out.SummaryLog = TEXT("[AgentDataOptics — GeometryCacheRMSE] Rejected invalid or CDO/Blueprint template component.");
		return Out;
	}
#if ADO_WITH_DEFORMATION_DIFF
	const ADO_NS::FGeometryCacheRmseReport In = ADO_NS::CompareMeshToGeometryCacheOptics(
		TargetComponent,
		GroundTruthCache,
		SampleIndex,
		SampleTimeSec,
		TrackIndex,
		bCachePositionsInComponentSpace,
		MaxAllowedRmseMm,
		MaxAllowedErrorMm,
		Resolution,
		OptionalDiagnosticStripPngPath);
	Out.ComponentName = In.ComponentName;
	Out.GeometryCacheName = In.GeometryCacheName;
	Out.bUsedHardwareRhi = In.bUsedHardwareRhi;
	Out.bPassed = In.bPassed;
	Out.bUsedExactVertexIndexMatch = In.bUsedExactVertexIndexMatch;
	Out.bVertexCountMismatch = In.bVertexCountMismatch;
	Out.FailureCode = In.FailureCode;
	Out.TrackIndex = In.TrackIndex;
	Out.SampleIndex = In.SampleIndex;
	Out.TargetVertexCount = In.TargetVertexCount;
	Out.CacheVertexCount = In.CacheVertexCount;
	Out.ComparedVertexCount = In.ComparedVertexCount;
	Out.RmseMm = In.RmseMm;
	Out.MeanErrorMm = In.MeanErrorMm;
	Out.P95ErrorMm = In.P95ErrorMm;
	Out.MaxErrorMm = In.MaxErrorMm;
	Out.WorstErrorWorldLocation = In.WorstErrorWorldLocation;
	Out.MeanNormalErrorDeg = In.MeanNormalErrorDeg;
	Out.MaxNormalErrorDeg = In.MaxNormalErrorDeg;
	Out.TopOffenders = ConvertOpticsOffenders(In.TopOffenders);
	Out.DiagnosticStripPngPath = In.DiagnosticStripPngPath;
	Out.SummaryJson = In.SummaryJson;
	Out.SummaryLog = In.SummaryLog;
#else
	Out.FailureCode = TEXT("GEOCACHE_DISABLED");
	Out.SummaryLog = TEXT("[AgentDataOptics — GeometryCacheRMSE] Disabled (ADO_WITH_DEFORMATION_DIFF=0).");
#endif
	return Out;
}

FADOSurfaceDeformationDiffReport UAgentDataOpticsSubsystem::CompareMeshSurfaceDeformationOptics(
	UObject* BaselineMeshOrComponent,
	UObject* DeformedMeshOrComponent,
	FVector OptionalFocusCenterWorld,
	float PinnedBorderOutsideRadiusCm,
	float MaxAllowedPinnedBorderDriftMm,
	float MinExpectedPeakDisplacementMm,
	int32 Resolution,
	const FString& OptionalDiagnosticStripPngPath)
{
	FADOSurfaceDeformationDiffReport Out;
	if (IsRejectedTemplateObject(BaselineMeshOrComponent) || IsRejectedTemplateObject(DeformedMeshOrComponent))
	{
		Out.FailureCode = TEXT("DEFORM_INVALID_INPUT");
		Out.SummaryLog = TEXT("[AgentDataOptics — SurfaceDeformationDiff] Rejected invalid or CDO/Blueprint template target.");
		return Out;
	}
#if ADO_WITH_DEFORMATION_DIFF
	const ADO_NS::FSurfaceDeformationDiffReport In = ADO_NS::CompareMeshSurfaceDeformationOptics(
		BaselineMeshOrComponent,
		DeformedMeshOrComponent,
		OptionalFocusCenterWorld,
		PinnedBorderOutsideRadiusCm,
		MaxAllowedPinnedBorderDriftMm,
		MinExpectedPeakDisplacementMm,
		Resolution,
		OptionalDiagnosticStripPngPath);
	Out.BaselineName = In.BaselineName;
	Out.DeformedName = In.DeformedName;
	Out.bUsedHardwareRhi = In.bUsedHardwareRhi;
	Out.bPassed = In.bPassed;
	Out.bFallbackMaterialDetected = In.bFallbackMaterialDetected;
	Out.FailureCode = In.FailureCode;
	Out.BaselineVertexCount = In.BaselineVertexCount;
	Out.DeformedVertexCount = In.DeformedVertexCount;
	Out.DisplacedVertexCount = In.DisplacedVertexCount;
	Out.PeakDisplacementMm = In.PeakDisplacementMm;
	Out.P95DisplacementMm = In.P95DisplacementMm;
	Out.MeanDisplacementMm = In.MeanDisplacementMm;
	Out.DisplacedVolumeCm3 = In.DisplacedVolumeCm3;
	Out.RimNormalTiltGainDeg = In.RimNormalTiltGainDeg;
	Out.PinnedBorderVertexCount = In.PinnedBorderVertexCount;
	Out.PinnedBorderMaxDriftMm = In.PinnedBorderMaxDriftMm;
	Out.FoldedOrDegenerateTriangleCount = In.FoldedOrDegenerateTriangleCount;
	Out.MaxRelativeUvAreaStretchRatio = In.MaxRelativeUvAreaStretchRatio;
	Out.P95RelativeUvAreaStretchRatio = In.P95RelativeUvAreaStretchRatio;
	Out.MaxRelativeUvAnisotropyRatio = In.MaxRelativeUvAnisotropyRatio;
	Out.BaseRoughnessMean = In.BaseRoughnessMean;
	Out.DeformedRoughnessMean = In.DeformedRoughnessMean;
	Out.RoughnessStrainDelta = In.RoughnessStrainDelta;
	Out.WorstDisplacementWorldLocation = In.WorstDisplacementWorldLocation;
	Out.TopOffenders = ConvertOpticsOffenders(In.TopOffenders);
	Out.DiagnosticStripPngPath = In.DiagnosticStripPngPath;
	Out.SummaryJson = In.SummaryJson;
	Out.SummaryLog = In.SummaryLog;
#else
	Out.FailureCode = TEXT("DEFORM_DISABLED");
	Out.SummaryLog = TEXT("[AgentDataOptics — DeformationDiff] Disabled (ADO_WITH_DEFORMATION_DIFF=0).");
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

	const FString CleanRoiDir = CanonicalizeBridgePath(RoiDirectory, /*bIsDirectory=*/true);
	if (RoiDirectory.TrimStartAndEnd().IsEmpty() || !IFileManager::Get().DirectoryExists(*CleanRoiDir))
	{
		Out.Status = TEXT("ERROR");
		Out.bPassed = false;
		Out.SummaryLog = FString::Printf(TEXT("[AgentDataOptics — Bridge] RoiDirectory is empty or does not exist: %s"), *CleanRoiDir);
		return Out;
	}
	const FString OutDir = OutputDirectory.IsEmpty()
		? CanonicalizeBridgePath(FPaths::Combine(CleanRoiDir, TEXT("learned_optics")), /*bIsDirectory=*/true)
		: CanonicalizeBridgePath(OutputDirectory, /*bIsDirectory=*/true);
	const FString JsonPath = FPaths::Combine(OutDir, TEXT("learned_optics_report.json"));
	Out.RawJsonPath = JsonPath;
	if (IFileManager::Get().FileExists(*JsonPath))
	{
		IFileManager::Get().Delete(*JsonPath, false, true);
	}

	FString Params = FString::Printf(
		TEXT("%s character --roi-dir=%s --style=%s --out-dir=%s"),
		*QuoteArg(ScriptPath), *QuoteArg(CleanRoiDir), *QuoteArg(Style.IsEmpty() ? TEXT("realistic") : Style), *QuoteArg(OutDir));
	if (!ReferenceFaceImagePath.IsEmpty())
	{
		Params += FString::Printf(TEXT(" --ref-face=%s"), *QuoteArg(CanonicalizeBridgePath(ReferenceFaceImagePath)));
	}
	if (!OptionalServerUrl.IsEmpty())
	{
		Params += FString::Printf(TEXT(" --server=%s"), *QuoteArg(OptionalServerUrl));
	}

	int32 ReturnCode = -1;
	FString StdOut, StdErr;
	const bool bRan = ExecProcessWithTimeout(ResolvePythonExe(PythonExecutable), Params, &ReturnCode, &StdOut, &StdErr, 180.0);
	Out.bExecuted = bRan;

	if (!bRan || (ReturnCode != 0 && ReturnCode != 1))
	{
		Out.Status = TEXT("ERROR");
		Out.bPassed = false;
		Out.SummaryLog = FString::Printf(TEXT("[AgentDataOptics — Bridge] Learned optics process failed (ran=%d, rc=%d): %s"),
			bRan ? 1 : 0, ReturnCode, *StdErr.Left(300));
		return Out;
	}

	FString JsonStr;
	if (!FFileHelper::LoadFileToString(JsonStr, *JsonPath))
	{
		Out.Status = TEXT("ERROR");
		Out.bPassed = false;
		Out.SummaryLog = FString::Printf(TEXT("[AgentDataOptics — Bridge] Learned optics did not write %s (rc=%d): %s"), *JsonPath, ReturnCode, *StdErr.Left(300));
		return Out;
	}

	TSharedPtr<FJsonObject> RootObj;
	const TSharedRef<TJsonReader<>> Reader = TJsonReaderFactory<>::Create(JsonStr);
	if (FJsonSerializer::Deserialize(Reader, RootObj) && RootObj.IsValid())
	{
		RootObj->TryGetStringField(TEXT("status"), Out.Status);
		Out.bPassed = Out.Status.Equals(TEXT("PASS"), ESearchCase::IgnoreCase) || Out.Status.Equals(TEXT("WARN"), ESearchCase::IgnoreCase);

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
	else
	{
		Out.Status = TEXT("ERROR");
		Out.bPassed = false;
		Out.SummaryLog = FString::Printf(TEXT("[AgentDataOptics — Bridge Learned] Failed to parse JSON from %s"), *JsonPath);
		return Out;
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

	const FString CleanOutDir = CanonicalizeBridgePath(
		OutputDirectory.IsEmpty()
			? FPaths::Combine(FPaths::ProjectSavedDir(), TEXT("AgentDataOptics/BlindCritic"))
			: OutputDirectory,
		/*bIsDirectory=*/true);
	const FString PacketDir = FPaths::Combine(CleanOutDir, TEXT("blind_critic_packet"));
	const FString ManifestPath = FPaths::Combine(PacketDir, TEXT("packet_manifest.json"));
	if (IFileManager::Get().FileExists(*ManifestPath))
	{
		IFileManager::Get().Delete(*ManifestPath, false, true);
	}

	FString TrimmedBrief = ArtBrief;
	TrimmedBrief.TrimStartAndEndInline();
	const FString CleanRefImg = CanonicalizeBridgePath(ReferenceImagePath);
	FString Params = FString::Printf(
		TEXT("%s --brief=%s --ref-image=%s --out-dir=%s --backend=packet"),
		*QuoteArg(ScriptPath), *QuoteArg(TrimmedBrief), *QuoteArg(CleanRefImg), *QuoteArg(CleanOutDir));
	for (const FString& Strip : StripPngPaths)
	{
		if (!Strip.IsEmpty())
		{
			Params += FString::Printf(TEXT(" --strip=%s"), *QuoteArg(CanonicalizeBridgePath(Strip)));
		}
	}

	int32 ReturnCode = -1;
	FString StdOut, StdErr;
	const bool bRan = ExecProcessWithTimeout(ResolvePythonExe(PythonExecutable), Params, &ReturnCode, &StdOut, &StdErr, 120.0);

	FString ManifestStr;
	if (bRan && ReturnCode == 0 && FFileHelper::LoadFileToString(ManifestStr, *ManifestPath))
	{
		TSharedPtr<FJsonObject> RootObj;
		const TSharedRef<TJsonReader<>> Reader = TJsonReaderFactory<>::Create(ManifestStr);
		if (FJsonSerializer::Deserialize(Reader, RootObj) && RootObj.IsValid())
		{
			RootObj->TryGetStringField(TEXT("packet_id"), Out.PacketId);
			Out.bSuccess = true;
			Out.PacketDirectory = FPaths::ConvertRelativePathToFull(PacketDir);
			Out.PromptFilePath = FPaths::Combine(Out.PacketDirectory, TEXT("prompt.md"));
			Out.VerdictSchemaPath = FPaths::Combine(Out.PacketDirectory, TEXT("verdict_schema.json"));
			Out.SummaryLog = FString::Printf(TEXT("[AgentDataOptics — Bridge CriticPacket] OK id=%s -> %s"), *Out.PacketId, *Out.PacketDirectory);
		}
		else
		{
			Out.bSuccess = false;
			Out.SummaryLog = FString::Printf(TEXT("[AgentDataOptics — Bridge CriticPacket] Failed to parse JSON manifest: %s"), *ManifestPath);
		}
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
	const FString& PythonExecutable,
	const FString& StateFilePath,
	int32 MaxFixIterations)
{
	FADOEscalationRouteReport Out;
	const FString ScriptPath = ResolveGameAssetPipelineScript(GameAssetPipelineRoot, TEXT("blind_critic.py"));
	if (!FPaths::FileExists(ScriptPath))
	{
		Out.SummaryLog = FString::Printf(TEXT("[AgentDataOptics — Bridge] Script not found: %s"), *ScriptPath);
		return Out;
	}

	const FString CleanOutJson = CanonicalizeBridgePath(OutputJsonPath);
	FString Params = FString::Printf(TEXT("%s route"), *QuoteArg(ScriptPath));
	for (const FString& Mp : MeshReportPaths)
	{
		if (!Mp.IsEmpty()) Params += FString::Printf(TEXT(" --mesh-report=%s"), *QuoteArg(CanonicalizeBridgePath(Mp)));
	}
	if (!UeReportPath.IsEmpty()) Params += FString::Printf(TEXT(" --ue-report=%s"), *QuoteArg(CanonicalizeBridgePath(UeReportPath)));
	if (!LearnedReportPath.IsEmpty()) Params += FString::Printf(TEXT(" --learned-report=%s"), *QuoteArg(CanonicalizeBridgePath(LearnedReportPath)));
	if (!CriticVerdictPath.IsEmpty()) Params += FString::Printf(TEXT(" --verdict=%s"), *QuoteArg(CanonicalizeBridgePath(CriticVerdictPath)));
	if (!CleanOutJson.IsEmpty()) Params += FString::Printf(TEXT(" --out=%s"), *QuoteArg(CleanOutJson));
	if (!StateFilePath.IsEmpty())
	{
		Params += FString::Printf(TEXT(" --state-file=%s --max-fix-iterations=%d"), *QuoteArg(CanonicalizeBridgePath(StateFilePath)), FMath::Max(1, MaxFixIterations));
	}

	if (!CleanOutJson.IsEmpty() && IFileManager::Get().FileExists(*CleanOutJson))
	{
		IFileManager::Get().Delete(*CleanOutJson, false, true);
	}

	int32 ReturnCode = -1;
	FString StdOut, StdErr;
	Out.bExecuted = ExecProcessWithTimeout(ResolvePythonExe(PythonExecutable), Params, &ReturnCode, &StdOut, &StdErr, 120.0);
	Out.ExitCode = ReturnCode;

	const bool bValidRouteExitCode = Out.bExecuted && (ReturnCode == 0 || ReturnCode == 1 || ReturnCode == 3 || ReturnCode == 4);
	if (!bValidRouteExitCode)
	{
		Out.Route = TEXT("ERROR");
		Out.SummaryLog = FString::Printf(
			TEXT("[AgentDataOptics — Bridge Route] Subprocess failed (ran=%d, rc=%d): %s"),
			Out.bExecuted ? 1 : 0, Out.ExitCode, *StdErr.Left(300));
		return Out;
	}

	FString JsonStr = StdOut;
	if (!CleanOutJson.IsEmpty() && FPaths::FileExists(CleanOutJson))
	{
		FFileHelper::LoadFileToString(JsonStr, *CleanOutJson);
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
	else
	{
		Out.Route = TEXT("ERROR");
		Out.bFinal = false;
		Out.SummaryLog = FString::Printf(TEXT("[AgentDataOptics — Bridge Route] Failed to parse JSON output (rc=%d)"), Out.ExitCode);
		return Out;
	}

	Out.SummaryLog = FString::Printf(
		TEXT("[AgentDataOptics — Bridge Route] route=%s final=%s needs_critic=%s rc=%d"),
		*Out.Route, Out.bFinal ? TEXT("true") : TEXT("false"), Out.bNeedsBlindCritic ? TEXT("true") : TEXT("false"), Out.ExitCode);
	return Out;
}

FADOPerfOpticsReport UAgentDataOpticsSubsystem::RunFramePerformanceDataOptics(
	int32 WarmupFrames,
	int32 SampleFrames,
	float MaxFrameTimeMs,
	bool bRunSubsystemAblation,
	const FString& OptionalDiagnosticStripPngPath,
	const FString& OptionalOutputJsonPath,
	int32 StripResolution,
	float MaxSinglePassDominancePct,
	float MaxShaderComplexityHotspotFraction,
	float MaxQuadOverdrawHotspotFraction,
	bool bUseExplicitCamera,
	FVector OptionalCameraLocation,
	FRotator OptionalCameraRotation,
	float CameraFovDeg,
	int32 WindowWidth,
	int32 WindowHeight,
	UObject* OptionalWorldContext)
{
	FADOPerfOpticsReport Out;
#if ADO_WITH_PERF_OPTICS
	if (IsRejectedTemplateObject(OptionalWorldContext))
	{
		Out.bPassed = false;
		Out.FailureCode = TEXT("PERF_INVALID_WORLD");
		Out.FailureCodes.Add(TEXT("PERF_INVALID_WORLD"));
		Out.SummaryLog = TEXT("[AgentDataOptics — PerfOptics] Rejected invalid or CDO/Blueprint template world context.");
		return Out;
	}

	UWorld* World = nullptr;
	if (OptionalWorldContext != nullptr)
	{
		World = IsValid(OptionalWorldContext) ? Cast<UWorld>(OptionalWorldContext) : nullptr;
		if (!IsValid(World) && IsValid(OptionalWorldContext) && GEngine)
		{
			World = GEngine->GetWorldFromContextObject(OptionalWorldContext, EGetWorldErrorMode::ReturnNull);
		}
		if (!IsValid(World))
		{
			Out.bPassed = false;
			Out.FailureCode = TEXT("PERF_INVALID_WORLD");
			Out.FailureCodes.Add(TEXT("PERF_INVALID_WORLD"));
			Out.SummaryLog = TEXT("[AgentDataOptics — PerfOptics] Failed: supplied OptionalWorldContext does not resolve to a valid UWorld.");
			return Out;
		}
	}
	else if (GEditor)
	{
		// When PIE is active and caller omitted world context, profile the live PIE world automatically.
		if (IsValid(GEditor->PlayWorld))
		{
			World = GEditor->PlayWorld;
		}
		else
		{
			World = GEditor->GetEditorWorldContext().World();
		}
	}

	ADO_NS::FPerfOpticsConfig Config;
	Config.WarmupFrames = WarmupFrames;
	Config.SampleFrames = SampleFrames;
	Config.MaxFrameTimeMs = MaxFrameTimeMs;
	Config.bRunSubsystemAblation = bRunSubsystemAblation;
	Config.OptionalDiagnosticStripPngPath = OptionalDiagnosticStripPngPath;
	Config.bCaptureDiagnosticStrip = !OptionalDiagnosticStripPngPath.IsEmpty();
	Config.OptionalOutputJsonPath = OptionalOutputJsonPath;
	Config.StripResolution = StripResolution;
	Config.MaxSinglePassDominancePct = MaxSinglePassDominancePct;
	Config.MaxShaderComplexityHotspotFraction = MaxShaderComplexityHotspotFraction;
	Config.MaxQuadOverdrawHotspotFraction = MaxQuadOverdrawHotspotFraction;
	Config.bHasExplicitCamera = bUseExplicitCamera;
	Config.CameraLocation = OptionalCameraLocation;
	Config.CameraRotation = OptionalCameraRotation;
	Config.CameraFovDeg = CameraFovDeg;
	Config.RequestedResolution = FIntPoint(WindowWidth, WindowHeight);

	const ADO_NS::FPerfOpticsReport In = ADO_NS::RunFramePerformanceDataOptics(World, Config);

	Out.bPassed = In.bPassed;
	Out.bUsedHardwareRhi = In.bUsedHardwareRhi;
	Out.ExecutionMode = In.ExecutionMode;
	Out.FailureCode = In.FailureCode;
	Out.FailureCodes = In.FailureCodes;
	Out.SampledFrameCount = In.SampledFrameCount;
	Out.MedianFrameMs = In.MedianFrameMs;
	Out.MeanFrameMs = In.MeanFrameMs;
	Out.P90FrameMs = In.P90FrameMs;
	Out.P99FrameMs = In.P99FrameMs;
	Out.MaxFrameMs = In.MaxFrameMs;
	Out.MedianFps = In.MedianFps;
	Out.HitchRatio = In.HitchRatio;
	Out.MedianGameThreadMs = In.MedianGameThreadMs;
	Out.MedianRenderThreadMs = In.MedianRenderThreadMs;
	Out.MedianStepMs = In.MedianStepMs;
	Out.MedianRhiThreadMs = In.MedianRhiThreadMs;
	Out.MedianGpuMs = In.MedianGpuMs;
	Out.GpuTimeSource = In.GpuTimeSource;
	Out.PrimaryBottleneckThread = In.PrimaryBottleneckThread;
	Out.TotalProfiledGpuMs = In.TotalProfiledGpuMs;
	Out.TopSelfPassName = In.TopSelfPassName;
	Out.TopSelfPassFullPath = In.TopSelfPassFullPath;
	Out.TopSelfPassMs = In.TopSelfPassMs;
	Out.TopSelfPassDominancePct = In.TopSelfPassDominancePct;
	Out.MaxPassDispatchesPerFrame = In.MaxPassDispatchesPerFrame;
	Out.MostDispatchedPassName = In.MostDispatchedPassName;
	for (const ADO_NS::FPerfGpuPassEntry& P : In.TopPasses)
	{
		FADOPerfGpuPassEntry OutP;
		OutP.EventName = P.EventName;
		OutP.FullPath = P.FullPath;
		OutP.Queue = P.Queue;
		OutP.Depth = P.Depth;
		OutP.InclusiveMs = P.InclusiveMs;
		OutP.ExclusiveSelfMs = P.ExclusiveSelfMs;
		OutP.MaxSingleDispatchMs = P.MaxSingleDispatchMs;
		OutP.WorstInstanceEventLabel = P.WorstInstanceEventLabel;
		OutP.DispatchCount = P.DispatchCount;
		OutP.ShareOfGpuPct = P.ShareOfGpuPct;
		Out.TopPasses.Add(MoveTemp(OutP));
	}
	Out.DrawCalls = In.DrawCalls;
	Out.Primitives = In.Primitives;
	Out.VramUsedMb = In.VramUsedMb;
	Out.VramBudgetMb = In.VramBudgetMb;
	Out.TextureStreamingPoolBudgetMb = In.TextureStreamingPoolBudgetMb;
	Out.TextureStreamingRequiredMb = In.TextureStreamingRequiredMb;
	Out.TextureStreamingOverBudgetMb = In.TextureStreamingOverBudgetMb;
	Out.PsoPrecompilesRemaining = In.PsoPrecompilesRemaining;
	Out.ShaderComplexityMeanNormalized = In.ShaderComplexityMeanNormalized;
	Out.ShaderComplexityHotspotFraction = In.ShaderComplexityHotspotFraction;
	Out.QuadOverdrawMean = In.QuadOverdrawMean;
	Out.QuadOverdrawHotspotFraction = In.QuadOverdrawHotspotFraction;
	Out.bShaderComplexityMeasured = In.bShaderComplexityMeasured;
	Out.bQuadOverdrawMeasured = In.bQuadOverdrawMeasured;
	Out.Warnings = In.Warnings;
	Out.TotalVisibleMeshComponents = In.TotalVisibleMeshComponents;
	Out.ActiveMeshDeformerCount = In.ActiveMeshDeformerCount;
	Out.ActiveMeshDeformerVertices = In.ActiveMeshDeformerVertices;
	Out.OffscreenActiveDeformerCount = In.OffscreenActiveDeformerCount;
	Out.OffscreenActiveDeformerVertices = In.OffscreenActiveDeformerVertices;
	Out.OffscreenActiveClothCount = In.OffscreenActiveClothCount;
	Out.OffscreenActiveGroomCount = In.OffscreenActiveGroomCount;
	Out.OffscreenActiveVfxCount = In.OffscreenActiveVfxCount;
	Out.OffscreenActiveShadowLightCount = In.OffscreenActiveShadowLightCount;
	Out.OffscreenActiveActorNames = In.OffscreenActiveActorNames;
	Out.HiddenSimulatingClothCount = In.HiddenSimulatingClothCount;
	Out.HiddenSimulatingActorNames = In.HiddenSimulatingActorNames;
	Out.ActiveSceneViewExtensionCount = In.ActiveSceneViewExtensionCount;
	Out.ActiveTickingComponentCount = In.ActiveTickingComponentCount;
	Out.TopTickingActorSummary = In.TopTickingActorSummary;
	Out.EmptySkyFrameMs = In.EmptySkyFrameMs;
	Out.EmptySkyGpuMs = In.EmptySkyGpuMs;
	Out.bRanSubsystemAblation = In.bRanSubsystemAblation;
	Out.TopAblationCulprit = In.TopAblationCulprit;
	Out.OffscreenAblationDeltaMs = In.OffscreenAblationDeltaMs;
	Out.OffscreenCostFraction = In.OffscreenCostFraction;
	for (const ADO_NS::FPerfSubsystemAblationEntry& A : In.AblationResults)
	{
		FADOPerfSubsystemAblationEntry OutA;
		OutA.BucketName = A.BucketName;
		OutA.AffectedComponentCount = A.AffectedComponentCount;
		OutA.BaselineMedianFrameMs = A.BaselineMedianFrameMs;
		OutA.AblatedMedianFrameMs = A.AblatedMedianFrameMs;
		OutA.DeltaFrameMs = A.DeltaFrameMs;
		OutA.DeltaGpuMs = A.DeltaGpuMs;
		OutA.DeltaGameThreadMs = A.DeltaGameThreadMs;
		OutA.CostSharePct = A.CostSharePct;
		Out.AblationResults.Add(MoveTemp(OutA));
	}
	for (const ADO_NS::FPerfSubsystemAblationEntry& A : In.TopActorCosts)
	{
		FADOPerfSubsystemAblationEntry OutA;
		OutA.BucketName = A.BucketName;
		OutA.AffectedComponentCount = A.AffectedComponentCount;
		OutA.BaselineMedianFrameMs = A.BaselineMedianFrameMs;
		OutA.AblatedMedianFrameMs = A.AblatedMedianFrameMs;
		OutA.DeltaFrameMs = A.DeltaFrameMs;
		OutA.DeltaGpuMs = A.DeltaGpuMs;
		OutA.DeltaGameThreadMs = A.DeltaGameThreadMs;
		OutA.CostSharePct = A.CostSharePct;
		Out.TopActorCosts.Add(MoveTemp(OutA));
	}
	Out.GpuAdapterName = In.GpuAdapterName;
	Out.ViewportResolution = In.ViewportResolution;
	Out.MapName = In.MapName;
	Out.CameraLocation = In.CameraLocation;
	Out.CameraRotation = In.CameraRotation;
	Out.CameraFovDeg = In.CameraFovDeg;
	Out.ScreenPercentage = In.ScreenPercentage;
	Out.bHwrtEnabled = In.bHwrtEnabled;
	Out.ScalabilitySummary = In.ScalabilitySummary;
	Out.DiagnosticStripPngPath = In.DiagnosticStripPngPath;
	Out.ReportJsonPath = In.ReportJsonPath;
	Out.ReportJson = In.ReportJson;
	Out.SummaryLog = In.SummaryLog;
#else
	Out.bPassed = false;
	Out.FailureCode = TEXT("PERF_INVALID_WORLD");
	Out.FailureCodes.Add(TEXT("PERF_INVALID_WORLD"));
	Out.SummaryLog = TEXT("[AgentDataOptics — PerfOptics] perf_optics slice disabled at compile time (ADO_WITH_PERF_OPTICS=0).");
#endif
	return Out;
}

FADOComponentPerfDeltaReport UAgentDataOpticsSubsystem::RunComponentVisibilityPerformanceDeltaOptics(
	UPrimitiveComponent* TargetComponent,
	int32 WarmupFrames,
	int32 SampleFrames,
	float MaxAllowedAddedFrameMs,
	float MaxAllowedAddedGpuMs,
	float MaxAllowedAddedGameThreadMs,
	float MinVisibleFpsFloor,
	bool bIsolateDeformerAndClothSubBuckets,
	bool bUseExplicitCamera,
	FVector OptionalCameraLocation,
	FRotator OptionalCameraRotation,
	float CameraFovDeg,
	int32 ProfileGpuPassSamples,
	bool bMeasureOffFrustumCost,
	float MaxAllowedOffFrustumAddedMs)
{
	FADOComponentPerfDeltaReport Out;
	if (IsRejectedTemplateObject(TargetComponent))
	{
		Out.FailureCode = TEXT("PERF_COMPONENT_INVALID_TARGET");
		Out.FailureCodes.Add(TEXT("PERF_COMPONENT_INVALID_TARGET"));
		Out.SummaryLog = TEXT("[AgentDataOptics — ComponentPerfDelta] Rejected invalid or CDO/Blueprint template TargetComponent.");
		return Out;
	}
#if ADO_WITH_PERF_OPTICS
	ADO_NS::FComponentPerfDeltaConfig Cfg;
	Cfg.WarmupFrames = WarmupFrames;
	Cfg.SampleFrames = SampleFrames;
	Cfg.MaxAllowedAddedFrameMs = MaxAllowedAddedFrameMs;
	Cfg.MaxAllowedAddedGpuMs = MaxAllowedAddedGpuMs;
	Cfg.MaxAllowedAddedGameThreadMs = MaxAllowedAddedGameThreadMs;
	Cfg.MinVisibleFpsFloor = MinVisibleFpsFloor;
	Cfg.bIsolateDeformerAndClothSubBuckets = bIsolateDeformerAndClothSubBuckets;
	Cfg.ProfileGpuPassSamples = ProfileGpuPassSamples;
	Cfg.bMeasureOffFrustumCost = bMeasureOffFrustumCost;
	Cfg.MaxAllowedOffFrustumAddedMs = MaxAllowedOffFrustumAddedMs;
	Cfg.bHasExplicitCamera = bUseExplicitCamera;
	Cfg.CameraLocation = OptionalCameraLocation;
	Cfg.CameraRotation = OptionalCameraRotation;
	Cfg.CameraFovDeg = CameraFovDeg;

	const ADO_NS::FComponentPerfDeltaReport In = ADO_NS::RunComponentVisibilityPerformanceDeltaOptics(TargetComponent, Cfg);
	Out.bPassed = In.bPassed;
	Out.bUsedHardwareRhi = In.bUsedHardwareRhi;
	Out.ExecutionMode = In.ExecutionMode;
	Out.TargetComponentName = In.TargetComponentName;
	Out.OwnerActorName = In.OwnerActorName;
	Out.FailureCode = In.FailureCode;
	Out.FailureCodes = In.FailureCodes;
	Out.VisibleMedianFrameMs = In.VisibleMedianFrameMs;
	Out.VisibleMedianFps = In.VisibleMedianFps;
	Out.VisibleMedianGpuMs = In.VisibleMedianGpuMs;
	Out.VisibleMedianGameThreadMs = In.VisibleMedianGameThreadMs;
	Out.VisibleMedianRenderThreadMs = In.VisibleMedianRenderThreadMs;
	Out.VisibleMedianStepMs = In.VisibleMedianStepMs;
	Out.VisibleDrawCalls = In.VisibleDrawCalls;
	Out.VisiblePrimitives = In.VisiblePrimitives;
	Out.HiddenMedianFrameMs = In.HiddenMedianFrameMs;
	Out.HiddenMedianFps = In.HiddenMedianFps;
	Out.HiddenMedianGpuMs = In.HiddenMedianGpuMs;
	Out.HiddenMedianGameThreadMs = In.HiddenMedianGameThreadMs;
	Out.HiddenMedianRenderThreadMs = In.HiddenMedianRenderThreadMs;
	Out.HiddenDrawCalls = In.HiddenDrawCalls;
	Out.HiddenPrimitives = In.HiddenPrimitives;
	Out.AddedFrameMs = In.AddedFrameMs;
	Out.AddedGpuMs = In.AddedGpuMs;
	Out.AddedGameThreadMs = In.AddedGameThreadMs;
	Out.AddedRenderThreadMs = In.AddedRenderThreadMs;
	Out.FpsDropFromHidden = In.FpsDropFromHidden;
	Out.AddedDrawCalls = In.AddedDrawCalls;
	Out.AddedPrimitives = In.AddedPrimitives;
	Out.bHasMeshDeformer = In.bHasMeshDeformer;
	Out.bHasActiveClothSim = In.bHasActiveClothSim;
	Out.DeformerOnlyDeltaFrameMs = In.DeformerOnlyDeltaFrameMs;
	Out.DeformerOnlyDeltaGpuMs = In.DeformerOnlyDeltaGpuMs;
	Out.ClothSimOnlyDeltaFrameMs = In.ClothSimOnlyDeltaFrameMs;
	Out.ClothSimOnlyDeltaGameThreadMs = In.ClothSimOnlyDeltaGameThreadMs;
	Out.ClothSimOnlyDeltaGpuMs = In.ClothSimOnlyDeltaGpuMs;
	Out.bMeasuredRayTracingOnly = In.bMeasuredRayTracingOnly;
	Out.RayTracingOnlyDeltaFrameMs = In.RayTracingOnlyDeltaFrameMs;
	Out.RayTracingOnlyDeltaGpuMs = In.RayTracingOnlyDeltaGpuMs;
	Out.bMeasuredShadowOnly = In.bMeasuredShadowOnly;
	Out.ShadowOnlyDeltaFrameMs = In.ShadowOnlyDeltaFrameMs;
	Out.ShadowOnlyDeltaGpuMs = In.ShadowOnlyDeltaGpuMs;
	Out.bSteppedTargetOutsidePie = In.bSteppedTargetOutsidePie;
	Out.bOffFrustumProbeValid = In.bOffFrustumProbeValid;
	Out.OffFrustumNote = In.OffFrustumNote;
	Out.OffFrustumEquippedMedianFrameMs = In.OffFrustumEquippedMedianFrameMs;
	Out.OffFrustumEquippedMedianStepMs = In.OffFrustumEquippedMedianStepMs;
	Out.OffFrustumHiddenMedianFrameMs = In.OffFrustumHiddenMedianFrameMs;
	Out.OffFrustumAddedFrameMs = In.OffFrustumAddedFrameMs;
	Out.OffFrustumAddedGpuMs = In.OffFrustumAddedGpuMs;
	Out.OffFrustumAddedGameThreadMs = In.OffFrustumAddedGameThreadMs;
	Out.OffFrustumClothSimDeltaGameThreadMs = In.OffFrustumClothSimDeltaGameThreadMs;
	Out.OffFrustumClothSimDeltaGpuMs = In.OffFrustumClothSimDeltaGpuMs;
	Out.OffFrustumRayTracingDeltaGpuMs = In.OffFrustumRayTracingDeltaGpuMs;
	Out.OffFrustumShadowDeltaGpuMs = In.OffFrustumShadowDeltaGpuMs;
	Out.OffFrustumCostBucket = In.OffFrustumCostBucket;
	Out.AddedSceneExtensionOrSkinCacheGpuMs = In.AddedSceneExtensionOrSkinCacheGpuMs;
	Out.ProfileGpuSampleCount = In.ProfileGpuSampleCount;
	Out.PrimaryCostBucket = In.PrimaryCostBucket;
	for (const ADO_NS::FPerfPassDeltaEntry& P : In.TopAddedGpuPasses)
	{
		FADOPerfPassDeltaEntry Dst;
		Dst.EventName = P.EventName;
		Dst.FullPath = P.FullPath;
		Dst.Queue = P.Queue;
		Dst.BaselineSelfMs = P.BaselineSelfMs;
		Dst.CurrentSelfMs = P.CurrentSelfMs;
		Dst.DeltaSelfMs = P.DeltaSelfMs;
		Dst.DeltaInclusiveMs = P.DeltaInclusiveMs;
		Dst.BaselineDispatchCount = P.BaselineDispatchCount;
		Dst.CurrentDispatchCount = P.CurrentDispatchCount;
		Out.TopAddedGpuPasses.Add(MoveTemp(Dst));
	}
	Out.SummaryJson = In.SummaryJson;
	Out.SummaryLog = In.SummaryLog;
#else
	Out.FailureCode = TEXT("PERF_COMPONENT_INVALID_TARGET");
	Out.FailureCodes.Add(TEXT("PERF_COMPONENT_INVALID_TARGET"));
	Out.SummaryLog = TEXT("[AgentDataOptics — ComponentPerfDelta] perf_optics slice disabled at compile time (ADO_WITH_PERF_OPTICS=0).");
#endif
	return Out;
}

FADOPerfOpticsDiffReport UAgentDataOpticsSubsystem::CompareFramePerformanceOptics(
	const FString& BaselineJsonPathOrJson,
	const FString& CurrentJsonPathOrJson,
	float RegressionThresholdPct)
{
	FADOPerfOpticsDiffReport Out;
#if ADO_WITH_PERF_OPTICS
	const ADO_NS::FPerfOpticsDiffReport In = ADO_NS::CompareFramePerformanceOptics(
		BaselineJsonPathOrJson,
		CurrentJsonPathOrJson,
		RegressionThresholdPct);

	Out.bValid = In.bValid;
	Out.bRegressed = In.bRegressed;
	Out.bLikeForLike = In.bLikeForLike;
	Out.SceneDifferences = In.SceneDifferences;
	Out.BaselineMedianFrameMs = In.BaselineMedianFrameMs;
	Out.CurrentMedianFrameMs = In.CurrentMedianFrameMs;
	Out.DeltaMedianFrameMs = In.DeltaMedianFrameMs;
	Out.BaselineMedianGpuMs = In.BaselineMedianGpuMs;
	Out.CurrentMedianGpuMs = In.CurrentMedianGpuMs;
	Out.DeltaMedianGpuMs = In.DeltaMedianGpuMs;
	Out.SpeedupFactor = In.SpeedupFactor;
	Out.DeltaDrawCalls = In.DeltaDrawCalls;
	Out.DeltaPrimitives = In.DeltaPrimitives;
	Out.DeltaActiveMeshDeformerCount = In.DeltaActiveMeshDeformerCount;
	Out.DeltaShaderComplexityHotspotFraction = In.DeltaShaderComplexityHotspotFraction;
	Out.DeltaQuadOverdrawHotspotFraction = In.DeltaQuadOverdrawHotspotFraction;
	auto CopyPassDelta = [](const ADO_NS::FPerfPassDeltaEntry& Src) -> FADOPerfPassDeltaEntry
	{
		FADOPerfPassDeltaEntry Dst;
		Dst.EventName = Src.EventName;
		Dst.FullPath = Src.FullPath;
		Dst.Queue = Src.Queue;
		Dst.BaselineSelfMs = Src.BaselineSelfMs;
		Dst.CurrentSelfMs = Src.CurrentSelfMs;
		Dst.DeltaSelfMs = Src.DeltaSelfMs;
		Dst.DeltaInclusiveMs = Src.DeltaInclusiveMs;
		Dst.BaselineDispatchCount = Src.BaselineDispatchCount;
		Dst.CurrentDispatchCount = Src.CurrentDispatchCount;
		return Dst;
	};
	for (const ADO_NS::FPerfPassDeltaEntry& P : In.TopImprovedPasses)
	{
		Out.TopImprovedPasses.Add(CopyPassDelta(P));
	}
	for (const ADO_NS::FPerfPassDeltaEntry& P : In.TopRegressedPasses)
	{
		Out.TopRegressedPasses.Add(CopyPassDelta(P));
	}
	Out.SummaryLog = In.SummaryLog;
#else
	Out.bValid = false;
	Out.SummaryLog = TEXT("[AgentDataOptics — PerfOptics Diff] perf_optics slice disabled at compile time (ADO_WITH_PERF_OPTICS=0).");
#endif
	return Out;
}

FADOSkinWeightOpticsReport UAgentDataOpticsSubsystem::AuditSkeletalSkinWeightsAndDeformationStages(
	UObject* TargetMeshOrComponent,
	UAnimSequenceBase* OptionalAnimationAsset,
	int32 ActiveLOD,
	bool bRunSyntheticStressPoses,
	float SampleTimeSec,
	float MinLeakWeight,
	float MaxAllowedEdgeStretchRatio,
	float MaxAllowedDihedralCreaseDeg,
	int32 MaxAllowedFoldedTriangles,
	const FString& OptionalDiagnosticStripPngPath,
	int32 StripResolution)
{
	FADOSkinWeightOpticsReport Out;
	Out.PrimaryDefectStage = TEXT("INVALID_INPUT");
#if ADO_WITH_SKIN_WEIGHT_OPTICS
	if (IsRejectedTemplateObject(TargetMeshOrComponent) ||
		(OptionalAnimationAsset != nullptr && IsRejectedTemplateObject(OptionalAnimationAsset)))
	{
		Out.bPassed = false;
		Out.FailureCode = TEXT("SKIN_WEIGHT_INVALID_TARGET");
		Out.FailureCodes.Add(TEXT("SKIN_WEIGHT_INVALID_TARGET"));
		Out.SummaryLog = TEXT("[AgentDataOptics — SkinWeightOptics] Rejected invalid or CDO/Blueprint template target.");
		return Out;
	}

	ADO_NS::FSkinWeightOpticsConfig Config;
	Config.ActiveLOD = ActiveLOD;
	Config.bRunSyntheticStressPoses = bRunSyntheticStressPoses;
	Config.SampleTimeSec = SampleTimeSec;
	Config.MinLeakWeight = MinLeakWeight;
	Config.MaxAllowedEdgeStretchRatio = MaxAllowedEdgeStretchRatio;
	Config.MaxAllowedDihedralCreaseDeg = MaxAllowedDihedralCreaseDeg;
	Config.MaxAllowedFoldedTriangles = MaxAllowedFoldedTriangles;
	Config.StripResolution = StripResolution;
	Config.OptionalDiagnosticStripPngPath = OptionalDiagnosticStripPngPath;

	const ADO_NS::FSkinWeightOpticsReport In = ADO_NS::AuditSkeletalSkinWeightsAndDeformationStages(
		TargetMeshOrComponent,
		OptionalAnimationAsset,
		Config);

	auto CopyStage = [](const ADO_NS::FDeformationStageMetrics& Src) -> FADODeformationStageMetrics
	{
		FADODeformationStageMetrics Dst;
		Dst.bEvaluated = Src.bEvaluated;
		Dst.StageLabel = Src.StageLabel;
		Dst.EvaluatedVertexCount = Src.EvaluatedVertexCount;
		Dst.EvaluatedTriangleCount = Src.EvaluatedTriangleCount;
		Dst.FoldedOrInvertedTriangleCount = Src.FoldedOrInvertedTriangleCount;
		Dst.MaxEdgeStretchRatio = Src.MaxEdgeStretchRatio;
		Dst.P99EdgeStretchRatio = Src.P99EdgeStretchRatio;
		Dst.MinEdgeCompressionRatio = Src.MinEdgeCompressionRatio;
		Dst.StretchedEdgeCount = Src.StretchedEdgeCount;
		Dst.MaxDihedralCreaseDeg = Src.MaxDihedralCreaseDeg;
		Dst.SharpCreaseEdgeCount = Src.SharpCreaseEdgeCount;
		Dst.WorstDefectLocationCm = Src.WorstDefectLocationCm;
		Dst.WorstDefectBonePair = Src.WorstDefectBonePair;
		return Dst;
	};

	Out.bPassed = In.bPassed;
	Out.bUsedHardwareRhi = In.bUsedHardwareRhi;
	Out.TargetName = In.TargetName;
	Out.EvaluatedLod = In.EvaluatedLod;
	Out.PrimaryDefectStage = In.PrimaryDefectStage;
	Out.FailureCode = In.FailureCode;
	Out.FailureCodes = In.FailureCodes;
	Out.TotalVertexCount = In.TotalVertexCount;
	Out.TotalTriangleCount = In.TotalTriangleCount;
	Out.BoneCount = In.BoneCount;
	Out.MaxInfluencesPerVertex = In.MaxInfluencesPerVertex;
	Out.ZeroOrUnnormalizedVertexCount = In.ZeroOrUnnormalizedVertexCount;
	Out.CrossRegionLeakVertexCount = In.CrossRegionLeakVertexCount;
	Out.MaxLeakedCrossRegionWeight = In.MaxLeakedCrossRegionWeight;
	Out.MaxHelperBoneScaleDivergence = In.MaxHelperBoneScaleDivergence;
	Out.HelperBoneScaleBuckleCount = In.HelperBoneScaleBuckleCount;
	Out.WorstHelperBoneScalePair = In.WorstHelperBoneScalePair;
	Out.TopBonePairOffenders.Reserve(In.TopBonePairOffenders.Num());
	for (const ADO_NS::FSkinWeightLeakOffender& Off : In.TopBonePairOffenders)
	{
		FADOSkinWeightLeakOffender Dst;
		Dst.HostBoneName = Off.HostBoneName;
		Dst.HostRegion = Off.HostRegion;
		Dst.LeakedBoneName = Off.LeakedBoneName;
		Dst.LeakedRegion = Off.LeakedRegion;
		Dst.AffectedVertexCount = Off.AffectedVertexCount;
		Dst.MaxLeakedWeight = Off.MaxLeakedWeight;
		Dst.MeanLeakedWeight = Off.MeanLeakedWeight;
		Dst.CentroidCm = Off.CentroidCm;
		Dst.bVerifiedByPoseStrain = Off.bVerifiedByPoseStrain;
		Dst.PeakPoseStretchRatio = Off.PeakPoseStretchRatio;
		Out.TopBonePairOffenders.Add(MoveTemp(Dst));
	}
	Out.StageA_RestPose = CopyStage(In.StageA_RestPose);
	Out.StageB_PosedLbs = CopyStage(In.StageB_PosedLbs);
	Out.StageC_LiveGpuOrSim = CopyStage(In.StageC_LiveGpuOrSim);
	Out.EvaluatedPoseNames = In.EvaluatedPoseNames;
	Out.DiagnosticStripPngPath = In.DiagnosticStripPngPath;
	Out.SummaryJson = In.SummaryJson;
	Out.SummaryLog = In.SummaryLog;
#else
	Out.bPassed = false;
	Out.FailureCode = TEXT("SKIN_WEIGHT_DISABLED");
	Out.FailureCodes.Add(TEXT("SKIN_WEIGHT_DISABLED"));
	Out.SummaryLog = TEXT("[AgentDataOptics — SkinWeightOptics] skin_weight_optics slice disabled at compile time (ADO_WITH_SKIN_WEIGHT_OPTICS=0).");
#endif
	return Out;
}

FADOPhysicsAssetOpticsReport UAgentDataOpticsSubsystem::AuditPhysicsAssetColliders(
	UObject* TargetMeshOrComponent,
	UPhysicsAsset* OptionalPhysicsAssetOverride,
	UPhysicsAsset* OptionalCompanionPhysicsAsset,
	UAnimSequenceBase* OptionalAnimationAsset,
	int32 ActiveLOD,
	int32 SampleFrameCount,
	float MaxAllowedProtrusionMm,
	float MaxAllowedUncoveredSkinMm,
	float MaxAllowedStepCliffMm,
	float MaxAllowedMotionMidAirMm,
	const FString& OptionalDiagnosticStripPngPath,
	int32 StripResolution,
	UObject* OptionalGarmentMeshOrComponent,
	float ClothCollisionThicknessCm,
	float MaxAllowedSternumBridgeAboveApertureMm)
{
	FADOPhysicsAssetOpticsReport Out;
	if (IsRejectedTemplateObject(TargetMeshOrComponent) ||
		IsRejectedTemplateObject(OptionalPhysicsAssetOverride) ||
		IsRejectedTemplateObject(OptionalCompanionPhysicsAsset) ||
		IsRejectedTemplateObject(OptionalAnimationAsset) ||
		IsRejectedTemplateObject(OptionalGarmentMeshOrComponent))
	{
		Out.bPassed = false;
		Out.FailureCode = TEXT("PHYSICS_ASSET_INVALID_TARGET");
		Out.FailureCodes.Add(TEXT("PHYSICS_ASSET_INVALID_TARGET"));
		Out.SummaryLog = TEXT("[AgentDataOptics — PhysicsAssetOptics] Rejected invalid or CDO/Blueprint template input.");
		return Out;
	}
#if ADO_WITH_PHYSICS_ASSET_OPTICS
	ADO_NS::FPhysicsAssetOpticsConfig Cfg;
	Cfg.ActiveLOD = ActiveLOD;
	Cfg.SampleFrameCount = SampleFrameCount;
	Cfg.MaxAllowedProtrusionMm = MaxAllowedProtrusionMm;
	Cfg.MaxAllowedUncoveredSkinMm = MaxAllowedUncoveredSkinMm;
	Cfg.MaxAllowedStepCliffMm = MaxAllowedStepCliffMm;
	Cfg.MaxAllowedMotionMidAirMm = MaxAllowedMotionMidAirMm;
	Cfg.ClothCollisionThicknessCm = ClothCollisionThicknessCm;
	Cfg.MaxAllowedSternumBridgeAboveApertureMm = MaxAllowedSternumBridgeAboveApertureMm;
	Cfg.OptionalDiagnosticStripPngPath = OptionalDiagnosticStripPngPath;
	Cfg.StripResolution = StripResolution;

	const ADO_NS::FPhysicsAssetOpticsReport In = ADO_NS::AuditPhysicsAssetColliders(
		TargetMeshOrComponent,
		OptionalPhysicsAssetOverride,
		OptionalCompanionPhysicsAsset,
		OptionalAnimationAsset,
		Cfg,
		OptionalGarmentMeshOrComponent);

	Out.bPassed = In.bPassed;
	Out.TargetName = In.TargetName;
	Out.PhysicsAssetName = In.PhysicsAssetName;
	Out.CompanionPhysicsAssetName = In.CompanionPhysicsAssetName;
	Out.FailureCode = In.FailureCode;
	Out.FailureCodes = In.FailureCodes;
	Out.bUsedHardwareRhi = In.bUsedHardwareRhi;
	Out.bAppliedActiveMorphTargets = In.bAppliedActiveMorphTargets;
	Out.GarmentTargetName = In.GarmentTargetName;
	Out.EvaluatedLod = In.EvaluatedLod;
	Out.AuditedBodySetupCount = In.AuditedBodySetupCount;
	Out.AuditedPrimitiveCount = In.AuditedPrimitiveCount;
	Out.CompanionPrimitiveCount = In.CompanionPrimitiveCount;
	Out.EvaluatedFrameCount = In.EvaluatedFrameCount;
	Out.WorstColliderSkinProtrusionMm = In.WorstColliderSkinProtrusionMm;
	Out.P95ColliderSkinProtrusionMm = In.P95ColliderSkinProtrusionMm;
	Out.OvershootPrimitiveCount = In.OvershootPrimitiveCount;
	Out.WorstOvershootBoneName = In.WorstOvershootBoneName;
	Out.WorstUncoveredSkinMm = In.WorstUncoveredSkinMm;
	Out.UncoveredSkinVertexCount = In.UncoveredSkinVertexCount;
	Out.WorstUncoveredBoneName = In.WorstUncoveredBoneName;
	Out.WorstLongitudinalStepCliffMm = In.WorstLongitudinalStepCliffMm;
	Out.StepCliffCount = In.StepCliffCount;
	Out.WorstStepCliffBoneName = In.WorstStepCliffBoneName;
	Out.DuplicateColliderPairCount = In.DuplicateColliderPairCount;
	Out.GuillotineTruncatedTaperedCapsuleCount = In.GuillotineTruncatedTaperedCapsuleCount;
	Out.CenterOutsideGarmentPrimitiveCount = In.CenterOutsideGarmentPrimitiveCount;
	Out.CrossBonePinchPairCount = In.CrossBonePinchPairCount;
	Out.TrappedInsideGarmentPrimitiveCount = In.TrappedInsideGarmentPrimitiveCount;
	Out.ConcavityBridgeExemptSampleCount = In.ConcavityBridgeExemptSampleCount;
	Out.OutOfGarmentExcludedSkinVertexCount = In.OutOfGarmentExcludedSkinVertexCount;
	Out.bDetectedAnteriorNecklineAperture = In.bDetectedAnteriorNecklineAperture;
	Out.DetectedAnteriorNecklineApertureZCm = In.DetectedAnteriorNecklineApertureZCm;
	Out.SternumBridgeExposedAboveApertureMm = In.SternumBridgeExposedAboveApertureMm;
	Out.SternumBridgeExposedPrimitiveCount = In.SternumBridgeExposedPrimitiveCount;
	Out.WorstMotionMidAirGapMm = In.WorstMotionMidAirGapMm;
	Out.WorstMotionFrameTimeSec = In.WorstMotionFrameTimeSec;
	Out.MotionMidAirPrimitiveCount = In.MotionMidAirPrimitiveCount;
	Out.WorstMotionBoneName = In.WorstMotionBoneName;
	Out.TopOffenders.Reserve(In.TopOffenders.Num());
	for (const ADO_NS::FPhysicsAssetColliderOffender& Src : In.TopOffenders)
	{
		FADOPhysicsAssetColliderOffender Dst;
		Dst.BoneName = Src.BoneName;
		Dst.PrimitiveType = Src.PrimitiveType;
		Dst.PrimitiveIndex = Src.PrimitiveIndex;
		Dst.SourceAssetName = Src.SourceAssetName;
		Dst.IssueType = Src.IssueType;
		Dst.SeverityMm = Src.SeverityMm;
		Dst.WorstTimeSec = Src.WorstTimeSec;
		Dst.LocationCm = Src.LocationCm;
		Dst.Detail = Src.Detail;
		Out.TopOffenders.Add(MoveTemp(Dst));
	}
	Out.DiagnosticStripPngPath = In.DiagnosticStripPngPath;
	Out.SummaryJson = In.SummaryJson;
	Out.SummaryLog = In.SummaryLog;
#else
	Out.bPassed = false;
	Out.FailureCode = TEXT("PHYSICS_ASSET_DISABLED");
	Out.FailureCodes.Add(TEXT("PHYSICS_ASSET_DISABLED"));
	Out.SummaryLog = TEXT("[AgentDataOptics — PhysicsAssetOptics] physics_asset_optics slice disabled at compile time (ADO_WITH_PHYSICS_ASSET_OPTICS=0).");
#endif
	return Out;
}

FADOSilhouetteAndTrimReport UAgentDataOpticsSubsystem::AuditSilhouetteAndTrimFidelity(
	UObject* TargetMeshOrComponent,
	UObject* OptionalReferenceUnalteredMeshOrComponent,
	int32 ActiveLOD,
	float MaxAllowedShelfStepMm,
	float MinRippleAmplitudeMm,
	int32 MinRippleAlternations,
	float MaxAllowedNecklineWidthDriftRatio,
	float MaxAllowedHemSnagArchMm,
	const FString& OptionalDiagnosticStripPngPath,
	int32 StripResolution)
{
	FADOSilhouetteAndTrimReport Out;
	if (IsRejectedTemplateObject(TargetMeshOrComponent))
	{
		Out.bPassed = false;
		Out.FailureCode = TEXT("SILHOUETTE_INVALID_TARGET");
		Out.FailureCodes.Add(TEXT("SILHOUETTE_INVALID_TARGET"));
		Out.SummaryLog = TEXT("[AgentDataOptics — SilhouetteTrim] Rejected invalid or CDO/Blueprint template target.");
		return Out;
	}
	if (OptionalReferenceUnalteredMeshOrComponent != nullptr &&
		IsRejectedTemplateObject(OptionalReferenceUnalteredMeshOrComponent))
	{
		Out.bPassed = false;
		Out.FailureCode = TEXT("SILHOUETTE_UNREADABLE_REFERENCE");
		Out.FailureCodes.Add(TEXT("SILHOUETTE_UNREADABLE_REFERENCE"));
		Out.SummaryLog = TEXT("[AgentDataOptics — SilhouetteTrim] Rejected invalid or CDO/Blueprint template reference mesh.");
		return Out;
	}
#if ADO_WITH_SILHOUETTE_TRIM_OPTICS
	ADO_NS::FSilhouetteAndTrimConfig Cfg;
	Cfg.ActiveLOD = ActiveLOD;
	Cfg.MaxAllowedShelfStepMm = MaxAllowedShelfStepMm;
	Cfg.MinRippleAmplitudeMm = MinRippleAmplitudeMm;
	Cfg.MinRippleAlternations = MinRippleAlternations;
	Cfg.MaxAllowedNecklineWidthDriftRatio = MaxAllowedNecklineWidthDriftRatio;
	Cfg.MaxAllowedHemSnagArchMm = MaxAllowedHemSnagArchMm;
	Cfg.OptionalDiagnosticStripPngPath = OptionalDiagnosticStripPngPath;
	Cfg.StripResolution = StripResolution;

	const ADO_NS::FSilhouetteAndTrimReport In = ADO_NS::AuditSilhouetteAndTrimFidelity(
		TargetMeshOrComponent,
		OptionalReferenceUnalteredMeshOrComponent,
		Cfg);

	Out.bPassed = In.bPassed;
	Out.bUsedHardwareRhi = In.bUsedHardwareRhi;
	Out.TargetName = In.TargetName;
	Out.ReferenceName = In.ReferenceName;
	Out.FailureCode = In.FailureCode;
	Out.FailureCodes = In.FailureCodes;
	Out.EvaluatedLod = In.EvaluatedLod;
	Out.OuterVertexCount = In.OuterVertexCount;
	Out.EvaluatedBandCount = In.EvaluatedBandCount;
	Out.bIsDoubleWalledMesh = In.bIsDoubleWalledMesh;
	Out.DetectedRimLoopCount = In.DetectedRimLoopCount;
	Out.WorstShelfStepMm = In.WorstShelfStepMm;
	Out.WorstShelfProfileName = In.WorstShelfProfileName;
	Out.WorstShelfHeightZCm = In.WorstShelfHeightZCm;
	Out.ShelfDefectCount = In.ShelfDefectCount;
	Out.WorstRippleAlternationCount = In.WorstRippleAlternationCount;
	Out.WorstRippleAmplitudeMm = In.WorstRippleAmplitudeMm;
	Out.WorstRippleProfileName = In.WorstRippleProfileName;
	Out.bDetectedNecklineLoop = In.bDetectedNecklineLoop;
	Out.NecklineOpeningWidthCm = In.NecklineOpeningWidthCm;
	Out.ReferenceNecklineWidthCm = In.ReferenceNecklineWidthCm;
	Out.NecklineWidthDriftRatio = In.NecklineWidthDriftRatio;
	Out.NecklineCrossoverCount = In.NecklineCrossoverCount;
	Out.bDetectedHemLoop = In.bDetectedHemLoop;
	Out.HemLocalizedSnagArchMm = In.HemLocalizedSnagArchMm;
	Out.HemTotalLevelDropMm = In.HemTotalLevelDropMm;
	Out.HemMaxBackRollCurlDeg = In.HemMaxBackRollCurlDeg;
	Out.DetachedLimbContourExcludedBandCount = In.DetachedLimbContourExcludedBandCount;
	Out.MaxBilateralWingOutlierMm = In.MaxBilateralWingOutlierMm;
	Out.BilateralWingOutlierBandCount = In.BilateralWingOutlierBandCount;
	Out.MaxRimSawtoothStepMm = In.MaxRimSawtoothStepMm;
	Out.ProfileBands.Reserve(In.ProfileBands.Num());
	for (const ADO_NS::FSilhouetteBandSample& S : In.ProfileBands)
	{
		FADOSilhouetteBandSample Dst;
		Dst.HeightZCm = S.HeightZCm;
		Dst.NormalizedHeight = S.NormalizedHeight;
		Dst.LeftExtentCm = S.LeftExtentCm;
		Dst.RightExtentCm = S.RightExtentCm;
		Dst.FrontExtentCm = S.FrontExtentCm;
		Dst.BackExtentCm = S.BackExtentCm;
		Dst.BilateralExtentDiffMm = S.BilateralExtentDiffMm;
		Out.ProfileBands.Add(MoveTemp(Dst));
	}
	Out.RimLoops.Reserve(In.RimLoops.Num());
	for (const ADO_NS::FTrimRimLoopSummary& L : In.RimLoops)
	{
		FADOTrimRimLoopSummary Dst;
		Dst.LoopRole = L.LoopRole;
		Dst.RimKind = L.RimKind;
		Dst.EdgeCount = L.EdgeCount;
		Dst.bIsClosedLoop = L.bIsClosedLoop;
		Dst.MeanHeightZCm = L.MeanHeightZCm;
		Dst.OpeningWidthCm = L.OpeningWidthCm;
		Dst.OpeningDepthCm = L.OpeningDepthCm;
		Dst.HeightSpanCm = L.HeightSpanCm;
		Dst.LocalizedSnagArchMm = L.LocalizedSnagArchMm;
		Dst.MidlineCrossoverCount = L.MidlineCrossoverCount;
		Dst.MaxBackRollCurlDeg = L.MaxBackRollCurlDeg;
		Dst.MaxRimSawtoothStepMm = L.MaxRimSawtoothStepMm;
		Dst.SawtoothNotchVertexCount = L.SawtoothNotchVertexCount;
		Out.RimLoops.Add(MoveTemp(Dst));
	}
	Out.DiagnosticStripPngPath = In.DiagnosticStripPngPath;
	Out.SummaryJson = In.SummaryJson;
	Out.SummaryLog = In.SummaryLog;
#else
	Out.bPassed = false;
	Out.FailureCode = TEXT("SILHOUETTE_TRIM_DISABLED");
	Out.FailureCodes.Add(TEXT("SILHOUETTE_TRIM_DISABLED"));
	Out.SummaryLog = TEXT("[AgentDataOptics — SilhouetteTrim] silhouette_trim_optics slice disabled at compile time (ADO_WITH_SILHOUETTE_TRIM_OPTICS=0).");
#endif
	return Out;
}

FADOClothSolverOpticsReport UAgentDataOpticsSubsystem::AuditClothSolverAndSubClothSlip(
	UObject* TargetClothMeshOrComponent,
	UObject* OptionalUnderlyingBodyComponent,
	UAnimSequenceBase* OptionalAnimationAsset,
	int32 ActiveLOD,
	float MaxAllowedLimbTetherRatio,
	float MaxAllowedDoubleWallPinDesyncRatio,
	float MaxAllowedDynamicTissueFriction,
	float MaxAllowedSelfFoldCreaseDeg,
	float MinExpectedSubClothSlipRatio,
	const FString& OptionalDiagnosticStripPngPath,
	int32 StripResolution,
	bool bStepLiveClothForAnimation,
	bool bFlagDynamicExternalClothColliders,
	float LowFpsStressTargetFps,
	float MaxAllowedLowFpsSubstepTravelCm)
{
	FADOClothSolverOpticsReport Out;
	if (IsRejectedTemplateObject(TargetClothMeshOrComponent) ||
		IsRejectedTemplateObject(OptionalUnderlyingBodyComponent) ||
		IsRejectedTemplateObject(OptionalAnimationAsset))
	{
		Out.bPassed = false;
		Out.FailureCode = TEXT("CLOTH_SOLVER_INVALID_TARGET");
		Out.FailureCodes.Add(TEXT("CLOTH_SOLVER_INVALID_TARGET"));
		Out.SummaryLog = TEXT("[AgentDataOptics — ClothSolverOptics] Rejected invalid or CDO/Blueprint template input.");
		return Out;
	}
#if ADO_WITH_CLOTH_SOLVER_OPTICS
	ADO_NS::FClothSolverOpticsConfig Cfg;
	Cfg.ActiveLOD = ActiveLOD;
	Cfg.MaxAllowedLimbTetherRatio = MaxAllowedLimbTetherRatio;
	Cfg.MaxAllowedDoubleWallPinDesyncRatio = MaxAllowedDoubleWallPinDesyncRatio;
	Cfg.MaxAllowedDynamicTissueFriction = MaxAllowedDynamicTissueFriction;
	Cfg.MaxAllowedSelfFoldCreaseDeg = MaxAllowedSelfFoldCreaseDeg;
	Cfg.MinExpectedSubClothSlipRatio = MinExpectedSubClothSlipRatio;
	Cfg.bStepLiveClothForAnimation = bStepLiveClothForAnimation;
	Cfg.bFlagDynamicExternalClothColliders = bFlagDynamicExternalClothColliders;
	Cfg.LowFpsStressTargetFps = LowFpsStressTargetFps;
	Cfg.MaxAllowedLowFpsSubstepTravelCm = MaxAllowedLowFpsSubstepTravelCm;
	Cfg.OptionalDiagnosticStripPngPath = OptionalDiagnosticStripPngPath;
	Cfg.StripResolution = StripResolution;

	const ADO_NS::FClothSolverOpticsReport In = ADO_NS::AuditClothSolverAndSubClothSlip(
		TargetClothMeshOrComponent,
		OptionalUnderlyingBodyComponent,
		OptionalAnimationAsset,
		Cfg);

	Out.bPassed = In.bPassed;
	Out.bUsedHardwareRhi = In.bUsedHardwareRhi;
	Out.bReadLiveClothSimData = In.bReadLiveClothSimData;
	Out.TargetName = In.TargetName;
	Out.UnderlyingBodyName = In.UnderlyingBodyName;
	Out.FailureCode = In.FailureCode;
	Out.FailureCodes = In.FailureCodes;
	Out.EvaluatedLod = In.EvaluatedLod;
	Out.AuditedClothingAssetCount = In.AuditedClothingAssetCount;
	Out.SimVertexCount = In.SimVertexCount;
	Out.KinematicVertexCount = In.KinematicVertexCount;
	Out.DynamicVertexCount = In.DynamicVertexCount;
	Out.AuditedTorsoSkirtTetherCount = In.AuditedTorsoSkirtTetherCount;
	Out.LimbAnchoredTetherCount = In.LimbAnchoredTetherCount;
	Out.LimbAnchoredTetherRatio = In.LimbAnchoredTetherRatio;
	Out.WorstLimbAnchorBoneName = In.WorstLimbAnchorBoneName;
	Out.PairedDoubleWallVertCount = In.PairedDoubleWallVertCount;
	Out.DoubleWallPinDesyncCount = In.DoubleWallPinDesyncCount;
	Out.DoubleWallPinDesyncRatio = In.DoubleWallPinDesyncRatio;
	Out.bReflectedChaosConfig = In.bReflectedChaosConfig;
	Out.ReflectedFrictionCoefficient = In.ReflectedFrictionCoefficient;
	Out.ReflectedCollisionThicknessCm = In.ReflectedCollisionThicknessCm;
	Out.ReflectedTetherScaleLow = In.ReflectedTetherScaleLow;
	Out.ReflectedTetherStiffnessLow = In.ReflectedTetherStiffnessLow;
	Out.ReflectedFlatnessRatioLow = In.ReflectedFlatnessRatioLow;
	Out.bReflectedUseSelfCollisions = In.bReflectedUseSelfCollisions;
	Out.bReflectedUseSelfIntersections = In.bReflectedUseSelfIntersections;
	Out.bReflectedUseCCD = In.bReflectedUseCCD;
	Out.ReflectedSolverIterationCount = In.ReflectedSolverIterationCount;
	Out.ReflectedSolverMaxIterationCount = In.ReflectedSolverMaxIterationCount;
	Out.ReflectedSolverSubdivisionCount = In.ReflectedSolverSubdivisionCount;
	Out.SimToRenderVertexRatio = In.SimToRenderVertexRatio;
	Out.bHiddenComponentSimulatingLeak = In.bHiddenComponentSimulatingLeak;
	Out.ZeroSlackDynamicTissueVertCount = In.ZeroSlackDynamicTissueVertCount;
	Out.ReflectedEffectiveEdgeStiffnessMin = In.ReflectedEffectiveEdgeStiffnessMin;
	Out.ReflectedEffectiveAreaStiffnessMin = In.ReflectedEffectiveAreaStiffnessMin;
	Out.ReflectedEffectiveTetherStiffnessMin = In.ReflectedEffectiveTetherStiffnessMin;
	Out.ReflectedEffectiveAnimDriveStiffnessMax = In.ReflectedEffectiveAnimDriveStiffnessMax;
	Out.ExpStiffnessDeadZoneConstraintCount = In.ExpStiffnessDeadZoneConstraintCount;
	Out.SwayContaminatedBoneWeightVertCount = In.SwayContaminatedBoneWeightVertCount;
	Out.MaxSwayContaminantBoneWeight = In.MaxSwayContaminantBoneWeight;
	Out.InducedAnimDriveSwayMm = In.InducedAnimDriveSwayMm;
	Out.WorstSwayContaminantBoneName = In.WorstSwayContaminantBoneName;
	Out.AuditedMappedRenderVertexCount = In.AuditedMappedRenderVertexCount;
	Out.CausticMappingVertexCount = In.CausticMappingVertexCount;
	Out.MaxMappingBarycentricAbs = In.MaxMappingBarycentricAbs;
	Out.MaxMappingNormalDistCm = In.MaxMappingNormalDistCm;
	Out.UnweldedSeamTearPairCount = In.UnweldedSeamTearPairCount;
	Out.MaxSeamMappingDriverJumpCm = In.MaxSeamMappingDriverJumpCm;
	Out.IsolatedStaticPinVertexCount = In.IsolatedStaticPinVertexCount;
	Out.AbruptKinematicCliffEdgeCount = In.AbruptKinematicCliffEdgeCount;
	Out.PostBindDriftVertexCount = In.PostBindDriftVertexCount;
	Out.MaxPostBindRestDriftMm = In.MaxPostBindRestDriftMm;
	Out.InvertedMappingNormalVertexCount = In.InvertedMappingNormalVertexCount;
	Out.WorstSelfFoldCreaseDeg = In.WorstSelfFoldCreaseDeg;
	Out.SelfFoldGashEdgeCount = In.SelfFoldGashEdgeCount;
	Out.bMeasuredSubClothSlip = In.bMeasuredSubClothSlip;
	Out.MedianBodyTangentialDispCm = In.MedianBodyTangentialDispCm;
	Out.SubClothTangentialSlipRatio = In.SubClothTangentialSlipRatio;
	Out.ExternalCollisionSourceCount = In.ExternalCollisionSourceCount;
	Out.ExternalCollisionPrimitiveCount = In.ExternalCollisionPrimitiveCount;
	Out.ExternalDynamicBoneCollisionCount = In.ExternalDynamicBoneCollisionCount;
	Out.WorstExternalColliderSkinOvershootMm = In.WorstExternalColliderSkinOvershootMm;
	Out.WorstExternalColliderBoneName = In.WorstExternalColliderBoneName;
	Out.PeakAnimatedLimbSpeedCmPerSec = In.PeakAnimatedLimbSpeedCmPerSec;
	Out.EstimatedLowFpsTravelPerSubstepCm = In.EstimatedLowFpsTravelPerSubstepCm;
	Out.TopOffenders.Reserve(In.TopOffenders.Num());
	for (const ADO_NS::FClothSolverOffender& Src : In.TopOffenders)
	{
		FADOClothSolverOffender Dst;
		Dst.AssetOrSectionName = Src.AssetOrSectionName;
		Dst.IssueType = Src.IssueType;
		Dst.BoneName = Src.BoneName;
		Dst.SeverityValue = Src.SeverityValue;
		Dst.LocationCm = Src.LocationCm;
		Dst.Detail = Src.Detail;
		Out.TopOffenders.Add(MoveTemp(Dst));
	}
	Out.DiagnosticStripPngPath = In.DiagnosticStripPngPath;
	Out.SummaryJson = In.SummaryJson;
	Out.SummaryLog = In.SummaryLog;
#else
	Out.bPassed = false;
	Out.FailureCode = TEXT("CLOTH_SOLVER_DISABLED");
	Out.FailureCodes.Add(TEXT("CLOTH_SOLVER_DISABLED"));
	Out.SummaryLog = TEXT("[AgentDataOptics — ClothSolverOptics] cloth_solver_optics slice disabled at compile time (ADO_WITH_CLOTH_SOLVER_OPTICS=0).");
#endif
	return Out;
}

FADODrapeAndLayeringReport UAgentDataOpticsSubsystem::RunDrapeAndLayeringDataOptics(
	UPrimitiveComponent* BodyComponent,
	UPrimitiveComponent* GarmentComponent,
	UPrimitiveComponent* OptionalCinchBeltComponent,
	UAnimSequenceBase* OptionalStrideAnimation,
	float StrideSampleTimeSec,
	const FString& OptionalDiagnosticStripPngPath,
	int32 Resolution,
	float MaxAllowedInterThighConcavityMm,
	float MinExpectedWovenSternumBridgeRatio,
	float MaxAllowedSternumBridgeSpanRatio,
	float MaxAllowedSternumBridgeOutwardBowMm,
	float MaxAllowedUnbeltedLipDepartureDeg,
	float MaxAllowedBodiceLateralDragRatio,
	float MaxAllowedCinchHorizonGapP90Mm,
	float MaxAllowedWaistPouchBulgeMm,
	float MaxAllowedWaistPouchLipDeg,
	float MinExpectedLocalBustSwayReliefMm,
	float MaxAllowedSubApexOverextensionMm,
	float MaxAllowedSubApexBreakCornerDeg,
	float MinExpectedDrapePointTrackingRatio)
{
	FADODrapeAndLayeringReport Out;
	if (IsRejectedTemplateObject(BodyComponent) ||
		IsRejectedTemplateObject(GarmentComponent) ||
		IsRejectedTemplateObject(OptionalCinchBeltComponent) ||
		IsRejectedTemplateObject(OptionalStrideAnimation))
	{
		Out.FailureCode = TEXT("DRAPE_INVALID_INPUT");
		Out.FailureCodes.Add(TEXT("DRAPE_INVALID_INPUT"));
		Out.SummaryLog = TEXT("[AgentDataOptics — DrapeAndLayering] Rejected invalid or CDO/Blueprint template input.");
		return Out;
	}
#if ADO_WITH_DRAPE_AND_LAYERING
	ADO_NS::FDrapeAndLayeringConfig Cfg;
	Cfg.StrideSampleTimeSec = StrideSampleTimeSec;
	Cfg.OptionalDiagnosticStripPngPath = OptionalDiagnosticStripPngPath;
	Cfg.Resolution = Resolution;
	Cfg.MaxAllowedInterThighConcavityMm = MaxAllowedInterThighConcavityMm;
	Cfg.MinExpectedWovenSternumBridgeRatio = MinExpectedWovenSternumBridgeRatio;
	Cfg.MaxAllowedSternumBridgeSpanRatio = MaxAllowedSternumBridgeSpanRatio;
	Cfg.MaxAllowedSternumBridgeOutwardBowMm = MaxAllowedSternumBridgeOutwardBowMm;
	Cfg.MaxAllowedUnbeltedLipDepartureDeg = MaxAllowedUnbeltedLipDepartureDeg;
	Cfg.MaxAllowedBodiceLateralDragRatio = MaxAllowedBodiceLateralDragRatio;
	Cfg.MaxAllowedCinchHorizonGapP90Mm = MaxAllowedCinchHorizonGapP90Mm;
	Cfg.MaxAllowedWaistPouchBulgeMm = MaxAllowedWaistPouchBulgeMm;
	Cfg.MaxAllowedWaistPouchLipDeg = MaxAllowedWaistPouchLipDeg;
	Cfg.MinExpectedLocalBustSwayReliefMm = MinExpectedLocalBustSwayReliefMm;
	Cfg.MaxAllowedSubApexOverextensionMm = MaxAllowedSubApexOverextensionMm;
	Cfg.MaxAllowedSubApexBreakCornerDeg = MaxAllowedSubApexBreakCornerDeg;
	Cfg.MinExpectedDrapePointTrackingRatio = MinExpectedDrapePointTrackingRatio;

	const ADO_NS::FDrapeAndLayeringReport In = ADO_NS::RunDrapeAndLayeringDataOptics(
		BodyComponent,
		GarmentComponent,
		OptionalCinchBeltComponent,
		OptionalStrideAnimation,
		Cfg);

	Out.bSuccess = In.bSuccess;
	Out.bPassed = In.bPassed;
	Out.bUsedHardwareRhi = In.bUsedHardwareRhi;
	Out.BodyComponentName = In.BodyComponentName;
	Out.GarmentComponentName = In.GarmentComponentName;
	Out.CinchBeltComponentName = In.CinchBeltComponentName;
	Out.FailureCode = In.FailureCode;
	Out.FailureCodes = In.FailureCodes;
	Out.InterThighInwardConcavityMm = In.InterThighInwardConcavityMm;
	Out.SternumBridgeSpanRatio = In.SternumBridgeSpanRatio;
	Out.SternumBridgeOutwardBowMm = In.SternumBridgeOutwardBowMm;
	Out.SternumBridgeMidSaddleMm = In.SternumBridgeMidSaddleMm;
	Out.UnderbustLipDepartureDeg = In.UnderbustLipDepartureDeg;
	Out.GoreFluteConvexityScore = In.GoreFluteConvexityScore;
	Out.BreastLateralSwayExcursionMm = In.BreastLateralSwayExcursionMm;
	Out.BodiceLateralDragMm = In.BodiceLateralDragMm;
	Out.BodiceLateralDragRatio = In.BodiceLateralDragRatio;
	Out.LocalBustMoundReliefExcursionMm = In.LocalBustMoundReliefExcursionMm;
	Out.LocalBustMoundReliefRatio = In.LocalBustMoundReliefRatio;
	Out.bWaistPouchMeasured = In.bWaistPouchMeasured;
	Out.WaistPouchOutwardBulgeMm = In.WaistPouchOutwardBulgeMm;
	Out.WaistPouchBottomLipDeg = In.WaistPouchBottomLipDeg;
	Out.WaistPouchFoldTriCount = In.WaistPouchFoldTriCount;
	Out.SubApexForwardOverextensionMm = In.SubApexForwardOverextensionMm;
	Out.SubApexWedgeStandoffRampMm = In.SubApexWedgeStandoffRampMm;
	Out.SubApexBreakOffCornerDeg = In.SubApexBreakOffCornerDeg;
	Out.UpperBustSilhouetteFacetMaxDeg = In.UpperBustSilhouetteFacetMaxDeg;
	Out.BreastApexDynamicExcursionMm = In.BreastApexDynamicExcursionMm;
	Out.ClothDrapePointTravelMm = In.ClothDrapePointTravelMm;
	Out.DrapePointTrackingRatio = In.DrapePointTrackingRatio;
	Out.PeakDrapePointLagMm = In.PeakDrapePointLagMm;
	Out.CinchHorizonGapP90Mm = In.CinchHorizonGapP90Mm;
	Out.CinchInnerPokeVertexCount = In.CinchInnerPokeVertexCount;
	Out.BodyPokeThroughVertexCount = In.BodyPokeThroughVertexCount;
	Out.bDetectedBifurcatedLowerGarment = In.bDetectedBifurcatedLowerGarment;
	Out.bDetectedOpenVerticalFront = In.bDetectedOpenVerticalFront;
	Out.TopOffenders = ConvertOpticsOffenders(In.TopOffenders);
	Out.DiagnosticStripPngPath = In.DiagnosticStripPngPath;
	Out.SummaryJson = In.SummaryJson;
	Out.SummaryLog = In.SummaryLog;
#else
	Out.FailureCode = TEXT("DRAPE_DISABLED");
	Out.FailureCodes.Add(TEXT("DRAPE_DISABLED"));
	Out.SummaryLog = TEXT("[AgentDataOptics — DrapeAndLayering] drape_and_layering slice disabled at compile time (ADO_WITH_DRAPE_AND_LAYERING=0).");
#endif
	return Out;
}

FADOMorphologyOpticsReport UAgentDataOpticsSubsystem::AuditAnatomicalCrossSectionsAndContinuumOptics(
	UObject* TargetMeshOrComponent,
	int32 ActiveLOD,
	float OptionalApexElevationCm,
	const FString& OptionalOrderedMorphTiersCsv,
	float MaxAllowedApexSplayDeg,
	float MaxAllowedBottomFlatPlankMm,
	float MaxAllowedUpperPecKinkDeg,
	float MinAllowedApexIncludedAngleDeg,
	float MaxAllowedIntraMoundDentMm,
	const FString& OptionalDiagnosticStripPngPath,
	int32 StripResolution,
	float MaxAllowedUpperPoleFraction,
	float MaxAllowedUpperPoleShelfBulgeMm)
{
	FADOMorphologyOpticsReport Out;
	if (IsRejectedTemplateObject(TargetMeshOrComponent))
	{
		Out.FailureCode = TEXT("MORPH_OPTICS_INVALID_TARGET");
		Out.FailureCodes.Add(TEXT("MORPH_OPTICS_INVALID_TARGET"));
		Out.SummaryLog = TEXT("[AgentDataOptics — MorphologyOptics] Rejected invalid or CDO/Blueprint template input.");
		return Out;
	}
#if ADO_WITH_MORPHOLOGY_OPTICS
	ADO_NS::FMorphologyOpticsConfig Cfg;
	Cfg.ActiveLOD = ActiveLOD;
	Cfg.OptionalApexElevationCm = OptionalApexElevationCm;
	Cfg.OptionalOrderedMorphTiersCsv = OptionalOrderedMorphTiersCsv;
	Cfg.MaxAllowedApexSplayDeg = MaxAllowedApexSplayDeg;
	Cfg.MaxAllowedBottomFlatPlankMm = MaxAllowedBottomFlatPlankMm;
	Cfg.MaxAllowedUpperPecKinkDeg = MaxAllowedUpperPecKinkDeg;
	Cfg.MinAllowedApexIncludedAngleDeg = MinAllowedApexIncludedAngleDeg;
	Cfg.MaxAllowedIntraMoundDentMm = MaxAllowedIntraMoundDentMm;
	Cfg.MaxAllowedUpperPoleFraction = MaxAllowedUpperPoleFraction;
	Cfg.MaxAllowedUpperPoleShelfBulgeMm = MaxAllowedUpperPoleShelfBulgeMm;
	Cfg.OptionalDiagnosticStripPngPath = OptionalDiagnosticStripPngPath;
	Cfg.StripResolution = StripResolution;

	const ADO_NS::FMorphologyOpticsReport In = ADO_NS::AuditAnatomicalCrossSectionsAndContinuumOptics(TargetMeshOrComponent, Cfg);
	Out.bPassed = In.bPassed;
	Out.bUsedHardwareRhi = In.bUsedHardwareRhi;
	Out.TargetName = In.TargetName;
	Out.EvaluatedLod = In.EvaluatedLod;
	Out.FailureCode = In.FailureCode;
	Out.FailureCodes = In.FailureCodes;
	Out.ArmExcludedTriangleCount = In.ArmExcludedTriangleCount;
	Out.HorizontalLoopSegmentCount = In.HorizontalLoopSegmentCount;
	Out.LeftSagittalSegmentCount = In.LeftSagittalSegmentCount;
	Out.RightSagittalSegmentCount = In.RightSagittalSegmentCount;
	Out.SliceApexElevationCm = In.SliceApexElevationCm;
	Out.BilateralApexSplayAngleDeg = In.BilateralApexSplayAngleDeg;
	Out.IntraMoundConcaveDentMm = In.IntraMoundConcaveDentMm;
	Out.PeripheralGhostHaloInflectionCount = In.PeripheralGhostHaloInflectionCount;
	Out.LateralWallFlatnessRatio = In.LateralWallFlatnessRatio;
	Out.BottomFlatPlankSpanMm = In.BottomFlatPlankSpanMm;
	Out.UpperBoundaryC1KinkDeg = In.UpperBoundaryC1KinkDeg;
	Out.ApexSagittalBeakAngleDeg = In.ApexSagittalBeakAngleDeg;
	Out.ImfOverhangDropCm = In.ImfOverhangDropCm;
	Out.InferolateralImfCornerSharpnessDeg = In.InferolateralImfCornerSharpnessDeg;
	Out.TotalMoundVolumeMl = In.TotalMoundVolumeMl;
	Out.LeftMoundVolumeMl = In.LeftMoundVolumeMl;
	Out.RightMoundVolumeMl = In.RightMoundVolumeMl;
	Out.MeanSingleMoundVolumeMl = In.MeanSingleMoundVolumeMl;
	Out.UpperPoleFraction = In.UpperPoleFraction;
	Out.UpperPoleShelfBulgeMm = In.UpperPoleShelfBulgeMm;
	Out.BaseFootprintWidthCm = In.BaseFootprintWidthCm;
	Out.LateralSidewinderReachRatio = In.LateralSidewinderReachRatio;
	Out.bContinuumMonotonic = In.bContinuumMonotonic;
	Out.ContinuumTiers.Reserve(In.ContinuumTiers.Num());
	for (const ADO_NS::FMorphContinuumTierSample& S : In.ContinuumTiers)
	{
		FADOMorphContinuumTierSample Dst;
		Dst.TierLabel = S.TierLabel;
		Dst.AppliedWeight = S.AppliedWeight;
		Dst.TotalMoundVolumeMl = S.TotalMoundVolumeMl;
		Dst.LeftMoundVolumeMl = S.LeftMoundVolumeMl;
		Dst.RightMoundVolumeMl = S.RightMoundVolumeMl;
		Dst.BilateralApexSplayAngleDeg = S.BilateralApexSplayAngleDeg;
		Dst.BottomFlatPlankSpanMm = S.BottomFlatPlankSpanMm;
		Dst.ImfOverhangDropCm = S.ImfOverhangDropCm;
		Dst.AnteriorProjectionCm = S.AnteriorProjectionCm;
		Dst.UpperPoleFraction = S.UpperPoleFraction;
		Dst.UpperPoleShelfBulgeMm = S.UpperPoleShelfBulgeMm;
		Dst.BaseFootprintWidthCm = S.BaseFootprintWidthCm;
		Dst.LateralSidewinderReachRatio = S.LateralSidewinderReachRatio;
		Out.ContinuumTiers.Add(MoveTemp(Dst));
	}
	Out.TopOffenders = ConvertOpticsOffenders(In.TopOffenders);
	Out.DiagnosticStripPngPath = In.DiagnosticStripPngPath;
	Out.SummaryJson = In.SummaryJson;
	Out.SummaryLog = In.SummaryLog;
#else
	Out.FailureCode = TEXT("MORPH_OPTICS_DISABLED");
	Out.FailureCodes.Add(TEXT("MORPH_OPTICS_DISABLED"));
	Out.SummaryLog = TEXT("[AgentDataOptics — MorphologyOptics] morphology_optics slice disabled at compile time (ADO_WITH_MORPHOLOGY_OPTICS=0).");
#endif
	return Out;
}

FADOAnatomicalPoseDeltaReport UAgentDataOpticsSubsystem::AuditAnatomicalPoseDeltaOptics(
	UObject* NeutralTargetMeshOrComponent,
	UObject* OptionalPosedTargetMeshOrComponent,
	UAnimSequenceBase* OptionalPoseAnimation,
	int32 ActiveLOD,
	const FString& PoseEvalMode,
	float NeutralTimeSec,
	float PosedTimeSec,
	float SyntheticArmRaiseDeg,
	float MinExpectedApexShiftMm,
	float MaxAllowedApexShiftMm,
	float MaxAllowedBilateralAsymmetryMm,
	bool bRestoreStateOnExit,
	const FString& OptionalDiagnosticStripPngPath,
	int32 StripResolution)
{
	FADOAnatomicalPoseDeltaReport Out;
	if (IsRejectedTemplateObject(NeutralTargetMeshOrComponent) ||
		IsRejectedTemplateObject(OptionalPosedTargetMeshOrComponent) ||
		IsRejectedTemplateObject(OptionalPoseAnimation))
	{
		Out.FailureCode = TEXT("POSE_DELTA_INVALID_INPUT");
		Out.FailureCodes.Add(TEXT("POSE_DELTA_INVALID_INPUT"));
		Out.SummaryLog = TEXT("[AgentDataOptics — AnatomicalPoseDelta] Rejected invalid or CDO/Blueprint template input.");
		return Out;
	}
#if ADO_WITH_MORPHOLOGY_OPTICS
	ADO_NS::FAnatomicalPoseDeltaConfig Cfg;
	Cfg.ActiveLOD = ActiveLOD;
	Cfg.PoseEvalMode = PoseEvalMode;
	Cfg.NeutralTimeSec = NeutralTimeSec;
	Cfg.PosedTimeSec = PosedTimeSec;
	Cfg.SyntheticArmRaiseDeg = SyntheticArmRaiseDeg;
	Cfg.MinExpectedApexShiftMm = MinExpectedApexShiftMm;
	Cfg.MaxAllowedApexShiftMm = MaxAllowedApexShiftMm;
	Cfg.MaxAllowedBilateralAsymmetryMm = MaxAllowedBilateralAsymmetryMm;
	Cfg.bRestoreStateOnExit = bRestoreStateOnExit;
	Cfg.OptionalDiagnosticStripPngPath = OptionalDiagnosticStripPngPath;
	Cfg.StripResolution = StripResolution;

	const ADO_NS::FAnatomicalPoseDeltaReport In = ADO_NS::AuditAnatomicalPoseDeltaOptics(
		NeutralTargetMeshOrComponent, OptionalPosedTargetMeshOrComponent, OptionalPoseAnimation, Cfg);
	Out.bPassed = In.bPassed;
	Out.bUsedHardwareRhi = In.bUsedHardwareRhi;
	Out.NeutralTargetName = In.NeutralTargetName;
	Out.PosedTargetName = In.PosedTargetName;
	Out.AppliedPoseDeltaMode = In.AppliedPoseDeltaMode;
	Out.EvaluatedLod = In.EvaluatedLod;
	Out.FailureCode = In.FailureCode;
	Out.FailureCodes = In.FailureCodes;
	Out.DetectedArmRaiseDeltaDeg = In.DetectedArmRaiseDeltaDeg;
	Out.DetectedTorsoPitchDeltaDeg = In.DetectedTorsoPitchDeltaDeg;
	Out.EvaluatedPosedTimeSec = In.EvaluatedPosedTimeSec;
	Out.LeftApexLiftMm = In.LeftApexLiftMm;
	Out.RightApexLiftMm = In.RightApexLiftMm;
	Out.MeanApexLiftMm = In.MeanApexLiftMm;
	Out.LeftApexAnteriorPendulationMm = In.LeftApexAnteriorPendulationMm;
	Out.RightApexAnteriorPendulationMm = In.RightApexAnteriorPendulationMm;
	Out.MeanApexAnteriorPendulationMm = In.MeanApexAnteriorPendulationMm;
	Out.LeftApexLateralShiftMm = In.LeftApexLateralShiftMm;
	Out.RightApexLateralShiftMm = In.RightApexLateralShiftMm;
	Out.MeanApexLateralShiftMm = In.MeanApexLateralShiftMm;
	Out.MeanApexTotalShiftMm = In.MeanApexTotalShiftMm;
	Out.MeanImfVerticalShiftMm = In.MeanImfVerticalShiftMm;
	Out.UpperPoleStretchRatio = In.UpperPoleStretchRatio;
	Out.BilateralApexShiftAsymmetryMm = In.BilateralApexShiftAsymmetryMm;
	Out.TopOffenders = ConvertOpticsOffenders(In.TopOffenders);
	Out.DiagnosticStripPngPath = In.DiagnosticStripPngPath;
	Out.SummaryJson = In.SummaryJson;
	Out.SummaryLog = In.SummaryLog;
#else
	Out.FailureCode = TEXT("MORPH_OPTICS_DISABLED");
	Out.FailureCodes.Add(TEXT("MORPH_OPTICS_DISABLED"));
	Out.SummaryLog = TEXT("[AgentDataOptics — AnatomicalPoseDelta] morphology_optics slice disabled at compile time (ADO_WITH_MORPHOLOGY_OPTICS=0).");
#endif
	return Out;
}

FADOShapeDescriptionReport UAgentDataOpticsSubsystem::DescribeMorphShape(
	UObject* TargetMeshOrComponent,
	const FString& OrderedMorphTiersCsv,
	const FString& ReferenceMorph,
	const FString& MarkerPoints,
	UObject* OptionalReferenceMesh,
	UObject* OptionalEarlierMesh,
	int32 ActiveLOD)
{
	FADOShapeDescriptionReport Out;
	if (IsRejectedTemplateObject(TargetMeshOrComponent) ||
		(OptionalReferenceMesh != nullptr && IsRejectedTemplateObject(OptionalReferenceMesh)) ||
		(OptionalEarlierMesh != nullptr && IsRejectedTemplateObject(OptionalEarlierMesh)))
	{
		Out.FailureCode = TEXT("SHAPE_INVALID_TARGET");
		Out.SummaryLog = TEXT("[AgentDataOptics — ShapeDescription] Rejected invalid or CDO/Blueprint template input.");
		return Out;
	}
#if ADO_WITH_MORPHOLOGY_OPTICS
	ADO_NS::FShapeDescriptionConfig Cfg;
	Cfg.OrderedMorphTiersCsv = OrderedMorphTiersCsv;
	Cfg.ReferenceMorph = ReferenceMorph;
	Cfg.MarkerPoints = MarkerPoints;
	Cfg.OptionalReferenceMesh = OptionalReferenceMesh;
	Cfg.OptionalEarlierMesh = OptionalEarlierMesh;
	Cfg.ActiveLOD = ActiveLOD;

	const ADO_NS::FShapeDescriptionReport In = ADO_NS::DescribeMorphShape(TargetMeshOrComponent, Cfg);
	Out.bPassed = In.bPassed;
	Out.TargetName = In.TargetName;
	Out.FailureCode = In.FailureCode;
	Out.Regions.Reserve(In.Regions.Num());
	for (const ADO_NS::FShapeRegionSample& S : In.Regions)
	{
		FADOShapeRegionSample& Dst = Out.Regions.AddDefaulted_GetRef();
		Dst.TierLabel = S.TierLabel;
		Dst.Side = S.Side;
		Dst.VolumeMl = S.VolumeMl;
		Dst.DepthCm = S.DepthCm;
		Dst.InnerReachCm = S.InnerReachCm;
		Dst.OuterReachCm = S.OuterReachCm;
		Dst.UpperReachCm = S.UpperReachCm;
		Dst.LowerReachCm = S.LowerReachCm;
		Dst.OuterVolumeShare = S.OuterVolumeShare;
		Dst.UpperVolumeShare = S.UpperVolumeShare;
		Dst.FacingOutwardDeg = S.FacingOutwardDeg;
		Dst.TopOffsetOutCm = S.TopOffsetOutCm;
		Dst.TopOffsetUpCm = S.TopOffsetUpCm;
		Dst.FrontHalfOffsetOutCm = S.FrontHalfOffsetOutCm;
		Dst.FrontHalfOffsetUpCm = S.FrontHalfOffsetUpCm;
		Dst.LowerFoldDeg = S.LowerFoldDeg;
		Dst.HangCm = S.HangCm;
		Dst.RaisedHeightCm = S.RaisedHeightCm;
		Dst.RaisedWidthCm = S.RaisedWidthCm;
		Dst.SharpBendDeg = S.SharpBendDeg;
		Dst.CreaseDeg = S.CreaseDeg;
		Dst.FoldedFaces = S.FoldedFaces;
		Dst.bHasFold = S.bHasFold;
		Dst.FoldInnerEndCm = S.FoldInnerEndCm;
		Dst.FoldOuterEndCm = S.FoldOuterEndCm;
		Dst.FoldInnerDropCm = S.FoldInnerDropCm;
		Dst.ChannelDepthCm = S.ChannelDepthCm;
		Dst.ChannelGapMm = S.ChannelGapMm;
		Dst.bHasBridge = S.bHasBridge;
		Dst.BridgeCm = S.BridgeCm;
		Dst.EdgeSlopeDeg = S.EdgeSlopeDeg;
		Dst.InnerLedgeShare = S.InnerLedgeShare;
		Dst.Sentences = S.Sentences;
	}
	Out.Notes.Reserve(In.Notes.Num());
	for (const ADO_NS::FShapeNote& N : In.Notes)
	{
		FADOShapeNote& Dst = Out.Notes.AddDefaulted_GetRef();
		Dst.Code = N.Code;
		Dst.TierLabel = N.TierLabel;
		Dst.Side = N.Side;
		Dst.Text = N.Text;
	}
	Out.Growth = In.Growth;
	Out.ChangesFromEarlier = In.ChangesFromEarlier;
	Out.Description = In.Description;
	Out.SummaryJson = In.SummaryJson;
	Out.SummaryLog = In.SummaryLog;
#else
	Out.FailureCode = TEXT("MORPH_OPTICS_DISABLED");
	Out.SummaryLog = TEXT("[AgentDataOptics — ShapeDescription] morphology_optics slice disabled at compile time (ADO_WITH_MORPHOLOGY_OPTICS=0).");
#endif
	return Out;
}

FADOBareSkinOpticsReport UAgentDataOpticsSubsystem::AuditCharacterBareSkinAndTexturePurity(
	UObject* TargetActorOrComponent,
	int32 Resolution,
	float MinAllowedPelvisToSkinChromaRatio,
	float MaxAllowedPelvisToSkinAlbedoDelta,
	float MaxAllowedGarmentHorizonNormalStepDeg,
	float MaxAllowedGarmentHorizonRoughnessStep,
	float MaxAllowedSubZoneNormalStuccoDeg,
	const FString& OptionalDiagnosticStripPngPath)
{
	FADOBareSkinOpticsReport Out;
	if (IsRejectedTemplateObject(TargetActorOrComponent))
	{
		Out.FailureCode = TEXT("BARE_SKIN_INVALID_TARGET");
		Out.FailureCodes.Add(TEXT("BARE_SKIN_INVALID_TARGET"));
		Out.SummaryLog = TEXT("[AgentDataOptics — BareSkinOptics] Rejected invalid or CDO/Blueprint template input.");
		return Out;
	}
#if ADO_WITH_BARE_SKIN_OPTICS
	ADO_NS::FBareSkinOpticsConfig Cfg;
	Cfg.Resolution = Resolution;
	Cfg.MinAllowedPelvisToSkinChromaRatio = MinAllowedPelvisToSkinChromaRatio;
	Cfg.MaxAllowedPelvisToSkinAlbedoDelta = MaxAllowedPelvisToSkinAlbedoDelta;
	Cfg.MaxAllowedGarmentHorizonNormalStepDeg = MaxAllowedGarmentHorizonNormalStepDeg;
	Cfg.MaxAllowedGarmentHorizonRoughnessStep = MaxAllowedGarmentHorizonRoughnessStep;
	Cfg.MaxAllowedSubZoneNormalStuccoDeg = MaxAllowedSubZoneNormalStuccoDeg;
	Cfg.OptionalDiagnosticStripPngPath = OptionalDiagnosticStripPngPath;

	const ADO_NS::FBareSkinOpticsReport In = ADO_NS::AuditCharacterBareSkinAndTexturePurity(TargetActorOrComponent, Cfg);
	Out.bPassed = In.bPassed;
	Out.bUsedHardwareRhi = In.bUsedHardwareRhi;
	Out.TargetName = In.TargetName;
	Out.InspectedSkinComponentCount = In.InspectedSkinComponentCount;
	Out.InspectedMaterialSlotCount = In.InspectedMaterialSlotCount;
	Out.FailureCode = In.FailureCode;
	Out.FailureCodes = In.FailureCodes;
	Out.ActiveUnderwearOrBodyHiderParams = In.ActiveUnderwearOrBodyHiderParams;
	Out.ReferenceSkinChroma = In.ReferenceSkinChroma;
	Out.PelvisZoneChroma = In.PelvisZoneChroma;
	Out.PelvisToSkinChromaRatio = In.PelvisToSkinChromaRatio;
	Out.PelvisToSkinAlbedoDelta = In.PelvisToSkinAlbedoDelta;
	Out.MaxGarmentHorizonNormalStepDeg = In.MaxGarmentHorizonNormalStepDeg;
	Out.MaxGarmentHorizonRoughnessStep = In.MaxGarmentHorizonRoughnessStep;
	Out.WorstGarmentImpressionHorizon = In.WorstGarmentImpressionHorizon;
	Out.MedianSubZoneNormalRoughnessDeg = In.MedianSubZoneNormalRoughnessDeg;
	Out.MaxSubZoneNormalStuccoDeg = In.MaxSubZoneNormalStuccoDeg;
	Out.WorstStuccoSubZoneLabel = In.WorstStuccoSubZoneLabel;
	Out.ZoneMetrics.Reserve(In.ZoneMetrics.Num());
	for (const ADO_NS::FBareSkinZoneMetric& S : In.ZoneMetrics)
	{
		FADOBareSkinZoneMetric Dst;
		Dst.ZoneName = S.ZoneName;
		Dst.SampleCount = S.SampleCount;
		Dst.MeanLinearLuminance = S.MeanLinearLuminance;
		Dst.MeanHsvChroma = S.MeanHsvChroma;
		Dst.MeanRoughness = S.MeanRoughness;
		Dst.MicroNormalRoughnessDeg = S.MicroNormalRoughnessDeg;
		Out.ZoneMetrics.Add(MoveTemp(Dst));
	}
	Out.TopOffenders = ConvertOpticsOffenders(In.TopOffenders);
	Out.DiagnosticStripPngPath = In.DiagnosticStripPngPath;
	Out.SummaryJson = In.SummaryJson;
	Out.SummaryLog = In.SummaryLog;
#else
	Out.FailureCode = TEXT("BARE_SKIN_DISABLED");
	Out.FailureCodes.Add(TEXT("BARE_SKIN_DISABLED"));
	Out.SummaryLog = TEXT("[AgentDataOptics — BareSkinOptics] bare_skin_optics slice disabled at compile time (ADO_WITH_BARE_SKIN_OPTICS=0).");
#endif
	return Out;
}

FADOBodyGloveOpticsReport UAgentDataOpticsSubsystem::RunTransitionalGarmentConformityOptics(
	UObject* BodyMeshOrComponent,
	UObject* OptionalGarmentMeshOrComponent,
	UObject* OptionalStateBGarmentOverride,
	FName OptionalTransitionMorphName,
	float StateBMorphWeight,
	FName OptionalFocusBoneName,
	FVector FocusCenterWorld,
	float FocusRadiusCm,
	float MaxAllowedRadialSlackAmplitudeMm,
	float MaxAllowedTipAirPocketMm,
	float MaxAllowedPigmentToSulcusDriftMm,
	int32 Resolution,
	const FString& OptionalDiagnosticStripPngPath)
{
	FADOBodyGloveOpticsReport Out;
	if (IsRejectedTemplateObject(BodyMeshOrComponent) ||
		IsRejectedTemplateObject(OptionalGarmentMeshOrComponent) ||
		IsRejectedTemplateObject(OptionalStateBGarmentOverride))
	{
		Out.FailureCode = TEXT("CONFORM_INVALID_INPUT");
		Out.FailureCodes.Add(TEXT("CONFORM_INVALID_INPUT"));
		Out.SummaryLog = TEXT("[AgentDataOptics — BodyGloveOptics] Rejected invalid or CDO/Blueprint template input.");
		return Out;
	}
#if ADO_WITH_BODY_GLOVE_OPTICS
	ADO_NS::FBodyGloveOpticsConfig Cfg;
	Cfg.OptionalTransitionMorphName = OptionalTransitionMorphName;
	Cfg.StateBMorphWeight = StateBMorphWeight;
	Cfg.OptionalFocusBoneName = OptionalFocusBoneName;
	Cfg.FocusCenterWorld = FocusCenterWorld;
	Cfg.FocusRadiusCm = FocusRadiusCm;
	Cfg.MaxAllowedRadialSlackAmplitudeMm = MaxAllowedRadialSlackAmplitudeMm;
	Cfg.MaxAllowedTipAirPocketMm = MaxAllowedTipAirPocketMm;
	Cfg.MaxAllowedPigmentToSulcusDriftMm = MaxAllowedPigmentToSulcusDriftMm;
	Cfg.Resolution = Resolution;
	Cfg.OptionalDiagnosticStripPngPath = OptionalDiagnosticStripPngPath;

	const ADO_NS::FBodyGloveOpticsReport In = ADO_NS::RunTransitionalGarmentConformityOptics(
		BodyMeshOrComponent,
		OptionalGarmentMeshOrComponent,
		OptionalStateBGarmentOverride,
		Cfg);

	Out.bPassed = In.bPassed;
	Out.bUsedHardwareRhi = In.bUsedHardwareRhi;
	Out.BodyTargetName = In.BodyTargetName;
	Out.GarmentTargetName = In.GarmentTargetName;
	Out.EvaluatedApexWorld = In.EvaluatedApexWorld;
	Out.DetectedApexRadiusCm = In.DetectedApexRadiusCm;
	Out.FailureCode = In.FailureCode;
	Out.FailureCodes = In.FailureCodes;
	Out.StateBApexReliefGainMm = In.StateBApexReliefGainMm;
	Out.RadialSlackWedgeWaveCount = In.RadialSlackWedgeWaveCount;
	Out.MaxRadialSlackAmplitudeMm = In.MaxRadialSlackAmplitudeMm;
	Out.TipAirPocketGapMm = In.TipAirPocketGapMm;
	Out.MedialOverhangLedgeSlopeDeg = In.MedialOverhangLedgeSlopeDeg;
	Out.CrownPlateauFlatnessRatio = In.CrownPlateauFlatnessRatio;
	Out.ApexSpanningEdgeCount = In.ApexSpanningEdgeCount;
	Out.MaxBaseUndercutAngleDeg = In.MaxBaseUndercutAngleDeg;
	Out.GeometricSlopeGainDeg = In.GeometricSlopeGainDeg;
	Out.ShadingNormalTiltGainDeg = In.ShadingNormalTiltGainDeg;
	Out.NormalToGeoTiltGainRatio = In.NormalToGeoTiltGainRatio;
	Out.CollapsedOrExplodedMorphLodCount = In.CollapsedOrExplodedMorphLodCount;
	Out.PigmentToSulcusDriftMm = In.PigmentToSulcusDriftMm;
	Out.TopOffenders = ConvertOpticsOffenders(In.TopOffenders);
	Out.DiagnosticStripPngPath = In.DiagnosticStripPngPath;
	Out.SummaryJson = In.SummaryJson;
	Out.SummaryLog = In.SummaryLog;
#else
	Out.FailureCode = TEXT("BODY_GLOVE_DISABLED");
	Out.FailureCodes.Add(TEXT("BODY_GLOVE_DISABLED"));
	Out.SummaryLog = TEXT("[AgentDataOptics — BodyGloveOptics] body_glove_optics slice disabled at compile time (ADO_WITH_BODY_GLOVE_OPTICS=0).");
#endif
	return Out;
}

FADODressedProtrusionPreservationReport UAgentDataOpticsSubsystem::AuditDressedProtrusionAndAnatomyPreservation(
	UObject* BodyMeshOrComponent,
	UObject* GarmentMeshOrComponent,
	FName StateBControlName,
	float StateAValue,
	float StateBValue,
	FName OptionalFocusBoneName,
	FVector FocusCenterWorld,
	float FocusRadiusCm,
	float ExpectedFabricProtrusionResistance,
	bool bExpectRigidShellSuppression,
	float MinExpectedBareBodyReliefGainMm,
	float MinExpectedGarmentPrintingGainMm,
	int32 SettleSubsteps,
	int32 Resolution,
	const FString& OptionalDiagnosticStripPngPath)
{
	FADODressedProtrusionPreservationReport Out;
	if (IsRejectedTemplateObject(BodyMeshOrComponent) ||
		IsRejectedTemplateObject(GarmentMeshOrComponent))
	{
		Out.FailureCode = TEXT("PROTRUSION_INVALID_INPUT");
		Out.FailureCodes.Add(TEXT("PROTRUSION_INVALID_INPUT"));
		Out.SummaryLog = TEXT("[AgentDataOptics — DressedProtrusion] Rejected invalid or CDO/Blueprint template input.");
		return Out;
	}
#if ADO_WITH_BODY_GLOVE_OPTICS
	ADO_NS::FDressedProtrusionPreservationConfig Cfg;
	Cfg.StateBControlName = StateBControlName;
	Cfg.StateAValue = StateAValue;
	Cfg.StateBValue = StateBValue;
	Cfg.OptionalFocusBoneName = OptionalFocusBoneName;
	Cfg.FocusCenterWorld = FocusCenterWorld;
	Cfg.FocusRadiusCm = FocusRadiusCm;
	Cfg.ExpectedFabricProtrusionResistance = ExpectedFabricProtrusionResistance;
	Cfg.bExpectRigidShellSuppression = bExpectRigidShellSuppression;
	Cfg.MinExpectedBareBodyReliefGainMm = MinExpectedBareBodyReliefGainMm;
	Cfg.MinExpectedGarmentPrintingGainMm = MinExpectedGarmentPrintingGainMm;
	Cfg.SettleSubsteps = SettleSubsteps;
	Cfg.Resolution = Resolution;
	Cfg.OptionalDiagnosticStripPngPath = OptionalDiagnosticStripPngPath;

	const ADO_NS::FDressedProtrusionPreservationReport In = ADO_NS::AuditDressedProtrusionAndAnatomyPreservation(
		BodyMeshOrComponent,
		GarmentMeshOrComponent,
		Cfg);

	Out.bPassed = In.bPassed;
	Out.bUsedHardwareRhi = In.bUsedHardwareRhi;
	Out.bToggledStateViaMorph = In.bToggledStateViaMorph;
	Out.bToggledStateViaComponentReflection = In.bToggledStateViaComponentReflection;
	Out.BodyTargetName = In.BodyTargetName;
	Out.GarmentTargetName = In.GarmentTargetName;
	Out.StateBControlName = In.StateBControlName;
	Out.EvaluatedApexWorld = In.EvaluatedApexWorld;
	Out.FailureCode = In.FailureCode;
	Out.FailureCodes = In.FailureCodes;
	Out.BodyStateBApexReliefGainMm = In.BodyStateBApexReliefGainMm;
	Out.BodyStaticApexProminenceMm = In.BodyStaticApexProminenceMm;
	Out.GarmentStateBPrintingGainMm = In.GarmentStateBPrintingGainMm;
	Out.GarmentStateBNormalTiltGainDeg = In.GarmentStateBNormalTiltGainDeg;
	Out.ExpectedMinGarmentPrintingMm = In.ExpectedMinGarmentPrintingMm;
	Out.StateBMinClearanceMm = In.StateBMinClearanceMm;
	Out.StateBApexPokeVertexCount = In.StateBApexPokeVertexCount;
	Out.TopOffenders = ConvertOpticsOffenders(In.TopOffenders);
	Out.DiagnosticStripPngPath = In.DiagnosticStripPngPath;
	Out.SummaryJson = In.SummaryJson;
	Out.SummaryLog = In.SummaryLog;
#else
	Out.FailureCode = TEXT("BODY_GLOVE_DISABLED");
	Out.FailureCodes.Add(TEXT("BODY_GLOVE_DISABLED"));
	Out.SummaryLog = TEXT("[AgentDataOptics — DressedProtrusion] body_glove_optics slice disabled at compile time (ADO_WITH_BODY_GLOVE_OPTICS=0).");
#endif
	return Out;
}

FADOAnimPipelineOpticsReport UAgentDataOpticsSubsystem::AuditAnimBlueprintAndCorrectivePipelineOptics(
	UObject* TargetActorMeshOrComponent,
	UPoseAsset* OptionalPoseAsset,
	bool bRunSyntheticRomSweep,
	float MaxAllowedTwistBoneCounterRotDeg,
	float MaxAllowedShoulderPlungeTorsoRatio,
	float MaxAllowedBilateralPecSkewMm,
	const FString& OptionalDiagnosticStripPngPath,
	int32 StripResolution)
{
	FADOAnimPipelineOpticsReport Out;
	if (IsRejectedTemplateObject(TargetActorMeshOrComponent) ||
		IsRejectedTemplateObject(OptionalPoseAsset))
	{
		Out.FailureCode = TEXT("ANIM_PIPELINE_INVALID_TARGET");
		Out.FailureCodes.Add(TEXT("ANIM_PIPELINE_INVALID_TARGET"));
		Out.SummaryLog = TEXT("[AgentDataOptics — AnimPipelineOptics] Rejected invalid or CDO/Blueprint template input.");
		return Out;
	}
#if ADO_WITH_ANIM_PIPELINE_OPTICS
	ADO_NS::FAnimPipelineOpticsConfig Cfg;
	Cfg.OptionalPoseAsset = OptionalPoseAsset;
	Cfg.bRunSyntheticRomSweep = bRunSyntheticRomSweep;
	Cfg.MaxAllowedTwistBoneCounterRotDeg = MaxAllowedTwistBoneCounterRotDeg;
	Cfg.MaxAllowedShoulderPlungeTorsoRatio = MaxAllowedShoulderPlungeTorsoRatio;
	Cfg.MaxAllowedBilateralPecSkewMm = MaxAllowedBilateralPecSkewMm;
	Cfg.OptionalDiagnosticStripPngPath = OptionalDiagnosticStripPngPath;
	Cfg.StripResolution = StripResolution;

	const ADO_NS::FAnimPipelineOpticsReport In = ADO_NS::AuditAnimBlueprintAndCorrectivePipelineOptics(
		TargetActorMeshOrComponent,
		Cfg);

	Out.bPassed = In.bPassed;
	Out.TargetName = In.TargetName;
	Out.MainAnimClassName = In.MainAnimClassName;
	Out.PostProcessAnimClassName = In.PostProcessAnimClassName;
	Out.FailureCode = In.FailureCode;
	Out.FailureCodes = In.FailureCodes;
	Out.bHasMainAnimInstance = In.bHasMainAnimInstance;
	Out.bHasPostProcessAnimBlueprint = In.bHasPostProcessAnimBlueprint;
	Out.bPostProcessInstanceActive = In.bPostProcessInstanceActive;
	Out.bPostProcessSkeletonMismatch = In.bPostProcessSkeletonMismatch;
	Out.InspectedAnimNodeCount = In.InspectedAnimNodeCount;
	Out.InspectedLinkedGraphNodeCount = In.InspectedLinkedGraphNodeCount;
	Out.ClobberedLinkedGraphPinCount = In.ClobberedLinkedGraphPinCount;
	Out.ClobberedLinkedGraphPins = In.ClobberedLinkedGraphPins;
	Out.StarvedSkeletonRetargetBoneCount = In.StarvedSkeletonRetargetBoneCount;
	Out.StarvedSkeletonRetargetBoneNames = In.StarvedSkeletonRetargetBoneNames;
	Out.DiscoveredPoseAssetCount = In.DiscoveredPoseAssetCount;
	Out.TotalCorrectivePoseCount = In.TotalCorrectivePoseCount;
	Out.ActiveCorrectivePoseCountInRom = In.ActiveCorrectivePoseCountInRom;
	Out.MaxCorrectiveRomDisplacementMm = In.MaxCorrectiveRomDisplacementMm;
	Out.MaxTwistBoneCounterRotDeg = In.MaxTwistBoneCounterRotDeg;
	Out.WorstTwistBonePair = In.WorstTwistBonePair;
	Out.ShoulderGirdleVerticalPlungeMm = In.ShoulderGirdleVerticalPlungeMm;
	Out.ShoulderGirdlePlungeTorsoRatio = In.ShoulderGirdlePlungeTorsoRatio;
	Out.NeckSegmentLengthRatio = In.NeckSegmentLengthRatio;
	Out.BilateralPecAsymmetryMm = In.BilateralPecAsymmetryMm;
	Out.DiagnosticStripPngPath = In.DiagnosticStripPngPath;
	Out.SummaryLog = In.SummaryLog;
#else
	Out.FailureCode = TEXT("ANIM_PIPELINE_DISABLED");
	Out.FailureCodes.Add(TEXT("ANIM_PIPELINE_DISABLED"));
	Out.SummaryLog = TEXT("[AgentDataOptics — AnimPipelineOptics] anim_pipeline_optics slice disabled at compile time (ADO_WITH_ANIM_PIPELINE_OPTICS=0).");
#endif
	return Out;
}

FADOIntraMeshDynamicsReport UAgentDataOpticsSubsystem::AuditIntraMeshCollisionAndTissueDynamicsOptics(
	UObject* TargetMeshOrComponent,
	UAnimSequenceBase* OptionalAnimationAsset,
	int32 ActiveLOD,
	int32 TemporalSubsteps,
	float MinPenetrationAlertMm,
	float MaxAllowedExcursionToReliefRatio,
	float MinAllowedDampingRatioZeta,
	float MaxAllowedPeripheralBlisterShearDeg,
	float MaxAllowedFlushPanelFlapMm,
	const FString& OptionalDiagnosticStripPngPath,
	int32 StripResolution)
{
	FADOIntraMeshDynamicsReport Out;
	if (IsRejectedTemplateObject(TargetMeshOrComponent) ||
		IsRejectedTemplateObject(OptionalAnimationAsset))
	{
		Out.FailureCode = TEXT("INTRAMESH_INVALID_TARGET");
		Out.FailureCodes.Add(TEXT("INTRAMESH_INVALID_TARGET"));
		Out.SummaryLog = TEXT("[AgentDataOptics — IntraMeshDynamics] Rejected invalid or CDO/Blueprint template input.");
		return Out;
	}
#if ADO_WITH_INTRAMESH_DYNAMICS_OPTICS
	ADO_NS::FIntraMeshDynamicsConfig Cfg;
	Cfg.ActiveLOD = ActiveLOD;
	Cfg.TemporalSubsteps = TemporalSubsteps;
	Cfg.MinPenetrationAlertMm = MinPenetrationAlertMm;
	Cfg.MaxAllowedExcursionToReliefRatio = MaxAllowedExcursionToReliefRatio;
	Cfg.MinAllowedDampingRatioZeta = MinAllowedDampingRatioZeta;
	Cfg.MaxAllowedPeripheralBlisterShearDeg = MaxAllowedPeripheralBlisterShearDeg;
	Cfg.MaxAllowedFlushPanelFlapMm = MaxAllowedFlushPanelFlapMm;
	Cfg.OptionalDiagnosticStripPngPath = OptionalDiagnosticStripPngPath;
	Cfg.StripResolution = StripResolution;

	const ADO_NS::FIntraMeshDynamicsReport In = ADO_NS::AuditIntraMeshCollisionAndTissueDynamicsOptics(
		TargetMeshOrComponent,
		OptionalAnimationAsset,
		Cfg);

	Out.bPassed = In.bPassed;
	Out.bUsedHardwareRhi = In.bUsedHardwareRhi;
	Out.TargetName = In.TargetName;
	Out.EvaluatedLod = In.EvaluatedLod;
	Out.FailureCode = In.FailureCode;
	Out.FailureCodes = In.FailureCodes;
	Out.CoreBodyVertexCount = In.CoreBodyVertexCount;
	Out.AuxiliaryChainVertexCount = In.AuxiliaryChainVertexCount;
	Out.AuxiliaryChainBoneCount = In.AuxiliaryChainBoneCount;
	Out.DetectedAuxiliaryRootBones = In.DetectedAuxiliaryRootBones;
	Out.EmbeddedClothSectionCount = In.EmbeddedClothSectionCount;
	Out.PairedDoubleWallVertexCount = In.PairedDoubleWallVertexCount;
	Out.AuxChainPenetratingVertexCount = In.AuxChainPenetratingVertexCount;
	Out.MaxAuxChainPenetrationMm = In.MaxAuxChainPenetrationMm;
	Out.WorstAuxChainBoneName = In.WorstAuxChainBoneName;
	Out.EmbeddedClothPenetratingVertexCount = In.EmbeddedClothPenetratingVertexCount;
	Out.MaxEmbeddedClothPenetrationMm = In.MaxEmbeddedClothPenetrationMm;
	Out.DoubleWallBleedVertexCount = In.DoubleWallBleedVertexCount;
	Out.MaxDoubleWallBleedMm = In.MaxDoubleWallBleedMm;
	Out.EvaluatedTemporalFrames = In.EvaluatedTemporalFrames;
	Out.PeakParentLocalExcursionMm = In.PeakParentLocalExcursionMm;
	Out.MeasuredAnatomicalRestReliefMm = In.MeasuredAnatomicalRestReliefMm;
	Out.ExcursionToRestReliefRatio = In.ExcursionToRestReliefRatio;
	Out.PostImpulseRingCycles = In.PostImpulseRingCycles;
	Out.EstimatedDampingRatioZeta = In.EstimatedDampingRatioZeta;
	Out.IdleRespiratoryFrequencyHz = In.IdleRespiratoryFrequencyHz;
	Out.IdleHeaveAmplitudeMm = In.IdleHeaveAmplitudeMm;
	Out.CoreToPeripheryCohesionRatio = In.CoreToPeripheryCohesionRatio;
	Out.MaxPeripheralBlisterShearDeg = In.MaxPeripheralBlisterShearDeg;
	Out.MaxFlushGarmentPanelFlapMm = In.MaxFlushGarmentPanelFlapMm;
	Out.TopOffenders = ConvertOpticsOffenders(In.TopOffenders);
	Out.DiagnosticStripPngPath = In.DiagnosticStripPngPath;
	Out.SummaryJson = In.SummaryJson;
	Out.SummaryLog = In.SummaryLog;
#else
	Out.FailureCode = TEXT("INTRAMESH_DISABLED");
	Out.FailureCodes.Add(TEXT("INTRAMESH_DISABLED"));
	Out.SummaryLog = TEXT("[AgentDataOptics — IntraMeshDynamics] intramesh_dynamics_optics slice disabled at compile time (ADO_WITH_INTRAMESH_DYNAMICS_OPTICS=0).");
#endif
	return Out;
}

FADOPieLifecycleReadinessReport UAgentDataOpticsSubsystem::AuditPieLifecycleAndPackageSyncOptics(
	AActor* OptionalTargetActor,
	const FString& OptionalVerificationArtifactDir,
	bool bFailOnDirtyReferencedPackages,
	UObject* OptionalWorldContext)
{
	FADOPieLifecycleReadinessReport Out;
	if (IsRejectedTemplateObject(OptionalTargetActor) ||
		IsRejectedTemplateObject(OptionalWorldContext))
	{
		Out.FailureCode = TEXT("PIE_SYNC_INVALID_WORLD_OR_TARGET");
		Out.FailureCodes.Add(TEXT("PIE_SYNC_INVALID_WORLD_OR_TARGET"));
		Out.SummaryLog = TEXT("[AgentDataOptics — PieLifecycleSync] Rejected invalid or CDO/Blueprint template input.");
		return Out;
	}
#if ADO_WITH_INTRAMESH_DYNAMICS_OPTICS
	const ADO_NS::FPieLifecycleReadinessReport In = ADO_NS::AuditPieLifecycleAndPackageSyncOptics(
		OptionalTargetActor,
		OptionalVerificationArtifactDir,
		bFailOnDirtyReferencedPackages,
		OptionalWorldContext);

	Out.bPassed = In.bPassed;
	Out.TargetScopeName = In.TargetScopeName;
	Out.FailureCode = In.FailureCode;
	Out.FailureCodes = In.FailureCodes;
	Out.InspectedActorCount = In.InspectedActorCount;
	Out.InspectedGamePackageCount = In.InspectedGamePackageCount;
	Out.DirtyUnsavedPackageCount = In.DirtyUnsavedPackageCount;
	Out.DirtyUnsavedPackageNames = In.DirtyUnsavedPackageNames;
	Out.StaleVerificationFileCount = In.StaleVerificationFileCount;
	Out.StaleVerificationFiles = In.StaleVerificationFiles;
	Out.DuplicateRigArtifactCount = In.DuplicateRigArtifactCount;
	Out.DuplicateRigArtifacts = In.DuplicateRigArtifacts;
	Out.UnsyncedFollowerComponentCount = In.UnsyncedFollowerComponentCount;
	Out.UnsyncedFollowerComponents = In.UnsyncedFollowerComponents;
	Out.LockedInputControllerCount = In.LockedInputControllerCount;
	Out.ControllerInputWarnings = In.ControllerInputWarnings;
	Out.SummaryJson = In.SummaryJson;
	Out.SummaryLog = In.SummaryLog;
#else
	Out.FailureCode = TEXT("PIE_SYNC_DISABLED");
	Out.FailureCodes.Add(TEXT("PIE_SYNC_DISABLED"));
	Out.SummaryLog = TEXT("[AgentDataOptics — PieLifecycleSync] intramesh_dynamics_optics slice disabled at compile time (ADO_WITH_INTRAMESH_DYNAMICS_OPTICS=0).");
#endif
	return Out;
}

FADOClothMorphTransientReport UAgentDataOpticsSubsystem::RunMorphExpansionClothTransientOptics(
	UObject* BodyMeshOrComponent,
	UObject* ClothGarmentMeshOrComponent,
	UPhysicsAsset* OptionalExpandedPhysicsAssetOverride,
	FName OptionalTargetMorphName,
	float BaseMorphWeight,
	float TargetMorphWeight,
	int32 ActiveLOD,
	int32 ColliderRampSubsteps,
	float EarlyTransientSettleSec,
	float FullSettleDurationSec,
	float SubstepHz,
	float MaxAllowedPokeDepthMm,
	bool bRestoreStateOnExit,
	const FString& OptionalDiagnosticStripPngPath,
	int32 StripResolution)
{
	FADOClothMorphTransientReport Out;
	if (IsRejectedTemplateObject(BodyMeshOrComponent) ||
		IsRejectedTemplateObject(ClothGarmentMeshOrComponent) ||
		IsRejectedTemplateObject(OptionalExpandedPhysicsAssetOverride))
	{
		Out.FailureCode = TEXT("CLOTH_MORPH_INVALID_INPUT");
		Out.FailureCodes.Add(TEXT("CLOTH_MORPH_INVALID_INPUT"));
		Out.SummaryLog = TEXT("[AgentDataOptics — ClothMorphTransient] Rejected invalid or CDO/Blueprint template input.");
		return Out;
	}
#if ADO_WITH_CLOTH_MORPH_TRANSIENT_OPTICS
	ADO_NS::FClothMorphTransientConfig Cfg;
	Cfg.ActiveLOD = ActiveLOD;
	Cfg.OptionalTargetMorphName = OptionalTargetMorphName;
	Cfg.BaseMorphWeight = BaseMorphWeight;
	Cfg.TargetMorphWeight = TargetMorphWeight;
	Cfg.ColliderRampSubsteps = ColliderRampSubsteps;
	Cfg.EarlyTransientSettleSec = EarlyTransientSettleSec;
	Cfg.FullSettleDurationSec = FullSettleDurationSec;
	Cfg.SubstepHz = SubstepHz;
	Cfg.MaxAllowedPokeDepthMm = MaxAllowedPokeDepthMm;
	Cfg.bRestoreStateOnExit = bRestoreStateOnExit;
	Cfg.OptionalDiagnosticStripPngPath = OptionalDiagnosticStripPngPath;
	Cfg.StripResolution = StripResolution;

	const ADO_NS::FClothMorphTransientReport In = ADO_NS::RunMorphExpansionClothTransientOptics(
		BodyMeshOrComponent,
		ClothGarmentMeshOrComponent,
		OptionalExpandedPhysicsAssetOverride,
		Cfg);

	Out.bPassed = In.bPassed;
	Out.bUsedHardwareRhi = In.bUsedHardwareRhi;
	Out.bRanLiveTransientSimulation = In.bRanLiveTransientSimulation;
	Out.bUsedGpuVramCheckpoints = In.bUsedGpuVramCheckpoints;
	Out.BodyTargetName = In.BodyTargetName;
	Out.ClothTargetName = In.ClothTargetName;
	Out.EvaluatedMorphName = In.EvaluatedMorphName;
	Out.FailureCode = In.FailureCode;
	Out.FailureCodes = In.FailureCodes;
	Out.EvaluatedLod = In.EvaluatedLod;
	Out.ExpandingRegionClothVertexCount = In.ExpandingRegionClothVertexCount;
	Out.PeakMorphOutwardExpansionMm = In.PeakMorphOutwardExpansionMm;
	Out.EffectiveCollisionThicknessCm = In.EffectiveCollisionThicknessCm;
	Out.SphereCenterInversionVertexCount = In.SphereCenterInversionVertexCount;
	Out.MaxDistanceSkinChokeVertexCount = In.MaxDistanceSkinChokeVertexCount;
	Out.WorstMaxDistanceShortfallMm = In.WorstMaxDistanceShortfallMm;
	Out.RecommendedMinMaxDistanceCm = In.RecommendedMinMaxDistanceCm;
	Out.RequiredMeridianArcRatio = In.RequiredMeridianArcRatio;
	Out.AvailableTetherScaleMax = In.AvailableTetherScaleMax;
	Out.MinRequiredAntiTunnelSubsteps = In.MinRequiredAntiTunnelSubsteps;
	Out.EvaluatedSurfaceStepPerSubstepCm = In.EvaluatedSurfaceStepPerSubstepCm;
	Out.EarlyTransientPokeVertexCount = In.EarlyTransientPokeVertexCount;
	Out.EarlyWorstPokeDepthMm = In.EarlyWorstPokeDepthMm;
	Out.SettledPokeVertexCount = In.SettledPokeVertexCount;
	Out.SettledWorstPokeDepthMm = In.SettledWorstPokeDepthMm;
	Out.SettledCraterInversionVertexCount = In.SettledCraterInversionVertexCount;
	Out.TrajectorySamples.Reserve(In.TrajectorySamples.Num());
	for (const ADO_NS::FMorphTransientTrajectorySample& S : In.TrajectorySamples)
	{
		FADOMorphTransientTrajectorySample Dst;
		Dst.TimeSec = S.TimeSec;
		Dst.MorphedSkinApexProjCm = S.MorphedSkinApexProjCm;
		Dst.MaxDistanceHorizonProjCm = S.MaxDistanceHorizonProjCm;
		Dst.ClothFrontProjCm = S.ClothFrontProjCm;
		Dst.PokeVertexCount = S.PokeVertexCount;
		Out.TrajectorySamples.Add(Dst);
	}
	Out.DiagnosticStripPngPath = In.DiagnosticStripPngPath;
	Out.SummaryJson = In.SummaryJson;
	Out.SummaryLog = In.SummaryLog;
#else
	Out.FailureCode = TEXT("CLOTH_MORPH_DISABLED");
	Out.FailureCodes.Add(TEXT("CLOTH_MORPH_DISABLED"));
	Out.SummaryLog = TEXT("[AgentDataOptics — ClothMorphTransient] cloth_morph_transient slice disabled at compile time (ADO_WITH_CLOTH_MORPH_TRANSIENT_OPTICS=0).");
#endif
	return Out;
}

FADOStrideRatchetOpticsReport UAgentDataOpticsSubsystem::RunMultiStrideGarmentRatchetOptics(
	UObject* BodyMeshOrComponent,
	UObject* GarmentMeshOrComponent,
	UAnimSequenceBase* LocomotionAnimation,
	int32 ActiveLOD,
	float InitialSettleSec,
	float TotalWalkDurationSec,
	float SubstepHz,
	int32 CheckpointCount,
	float FloorElevationOffsetCm,
	float MaxAllowedNetHemRiseMm,
	float MaxAllowedFloorSubmergenceMm,
	float MinAllowedBellWidthRetentionRatio,
	float MaxAllowedShinWrapArcFraction,
	bool bRestoreStateOnExit,
	const FString& OptionalDiagnosticStripPngPath,
	int32 StripResolution,
	bool bEnablePieHitchStressProfile,
	float TargetPieFps,
	bool bUseGpuVramReadback,
	float MaxAllowedAnteriorHemRiseMm,
	float MinAllowedHemGirthToStrideRatio,
	float MaxAllowedWalkWaistPouchMm,
	bool bStepRealPlay,
	float PlayFps)
{
	FADOStrideRatchetOpticsReport Out;
	if (IsRejectedTemplateObject(BodyMeshOrComponent) ||
		IsRejectedTemplateObject(GarmentMeshOrComponent) ||
		IsRejectedTemplateObject(LocomotionAnimation))
	{
		Out.FailureCode = TEXT("STRIDE_RATCHET_INVALID_INPUT");
		Out.FailureCodes.Add(TEXT("STRIDE_RATCHET_INVALID_INPUT"));
		Out.SummaryLog = TEXT("[AgentDataOptics — StrideRatchet] Rejected invalid or CDO/Blueprint template input.");
		return Out;
	}
#if ADO_WITH_STRIDE_RATCHET_OPTICS
	ADO_NS::FStrideRatchetOpticsConfig Cfg;
	Cfg.ActiveLOD = ActiveLOD;
	Cfg.bStepRealPlay = bStepRealPlay;
	Cfg.PlayFps = PlayFps;
	Cfg.InitialSettleSec = InitialSettleSec;
	Cfg.TotalWalkDurationSec = TotalWalkDurationSec;
	Cfg.SubstepHz = SubstepHz;
	Cfg.bEnablePieHitchStressProfile = bEnablePieHitchStressProfile;
	Cfg.TargetPieFps = TargetPieFps;
	Cfg.bUseGpuVramReadback = bUseGpuVramReadback;
	Cfg.CheckpointCount = CheckpointCount;
	Cfg.FloorElevationOffsetCm = FloorElevationOffsetCm;
	Cfg.MaxAllowedNetHemRiseMm = MaxAllowedNetHemRiseMm;
	Cfg.MaxAllowedAnteriorHemRiseMm = MaxAllowedAnteriorHemRiseMm;
	Cfg.MaxAllowedFloorSubmergenceMm = MaxAllowedFloorSubmergenceMm;
	Cfg.MinAllowedBellWidthRetentionRatio = MinAllowedBellWidthRetentionRatio;
	Cfg.MaxAllowedShinWrapArcFraction = MaxAllowedShinWrapArcFraction;
	Cfg.MinAllowedHemGirthToStrideRatio = MinAllowedHemGirthToStrideRatio;
	Cfg.MaxAllowedWalkWaistPouchMm = MaxAllowedWalkWaistPouchMm;
	Cfg.bRestoreStateOnExit = bRestoreStateOnExit;
	Cfg.OptionalDiagnosticStripPngPath = OptionalDiagnosticStripPngPath;
	Cfg.StripResolution = StripResolution;

	const ADO_NS::FStrideRatchetOpticsReport In = ADO_NS::RunMultiStrideGarmentRatchetOptics(
		BodyMeshOrComponent,
		GarmentMeshOrComponent,
		LocomotionAnimation,
		Cfg);

	Out.bPassed = In.bPassed;
	Out.bUsedHardwareRhi = In.bUsedHardwareRhi;
	Out.bSteppedLiveClothSimulation = In.bSteppedLiveClothSimulation;
	Out.bUsedGpuVramCheckpoints = In.bUsedGpuVramCheckpoints;
	Out.bUsedPieHitchProfile = In.bUsedPieHitchProfile;
	Out.bDetectedBifurcatedTrousers = In.bDetectedBifurcatedTrousers;
	Out.bSteppedRealPlay = In.Play.bSteppedRealPlay;
	Out.PlayFrameCount = In.Play.FrameCount;
	Out.PlayOffCameraFrameCount = In.Play.OffCameraFrameCount;
	Out.PlayMotionMismatchFrameCount = In.Play.MotionMismatchFrameCount;
	Out.PlayNote = In.Play.Note;
	Out.BodyTargetName = In.BodyTargetName;
	Out.GarmentTargetName = In.GarmentTargetName;
	Out.AnimationName = In.AnimationName;
	Out.FailureCode = In.FailureCode;
	Out.FailureCodes = In.FailureCodes;
	Out.EvaluatedCheckpointCount = In.EvaluatedCheckpointCount;
	Out.TotalSimulatedSubsteps = In.TotalSimulatedSubsteps;
	Out.DetectedFloorZCm = In.DetectedFloorZCm;
	Out.BaselineHemMeanAboveFloorCm = In.BaselineHemMeanAboveFloorCm;
	Out.BaselineHemLateralWidthCm = In.BaselineHemLateralWidthCm;
	Out.NetHemRatchetRiseMm = In.NetHemRatchetRiseMm;
	Out.AnteriorSectorNetHemRiseMm = In.AnteriorSectorNetHemRiseMm;
	Out.MeasuredHemCircumferenceCm = In.MeasuredHemCircumferenceCm;
	Out.PeakKneeStrideSepCm = In.PeakKneeStrideSepCm;
	Out.PeakAnkleStrideSepCm = In.PeakAnkleStrideSepCm;
	Out.HemGirthToStrideEnvelopeRatio = In.HemGirthToStrideEnvelopeRatio;
	Out.PeakWalkWaistPouchBulgeMm = In.PeakWalkWaistPouchBulgeMm;
	Out.WaistPouchBuckledCheckpointCount = In.WaistPouchBuckledCheckpointCount;
	Out.HemElevationSlopeMmPerSec = In.HemElevationSlopeMmPerSec;
	Out.WorstFloorSubmergenceMm = In.WorstFloorSubmergenceMm;
	Out.MinLateBellWidthRetentionRatio = In.MinLateBellWidthRetentionRatio;
	Out.PeakShinWrapArcFraction = In.PeakShinWrapArcFraction;
	Out.PeakLowerLegTunnelingVertexCount = In.PeakLowerLegTunnelingVertexCount;
	Out.Checkpoints.Reserve(In.Checkpoints.Num());
	for (const ADO_NS::FStrideRatchetCheckpointSample& C : In.Checkpoints)
	{
		FADOStrideRatchetCheckpointSample Dst;
		Dst.TimeSec = C.TimeSec;
		Dst.PelvisCompensatedHemMeanZCm = C.PelvisCompensatedHemMeanZCm;
		Dst.PelvisCompensatedAnteriorHemZCm = C.PelvisCompensatedAnteriorHemZCm;
		Dst.WaistPouchBulgeMm = C.WaistPouchBulgeMm;
		Dst.RawHemP05AboveFloorCm = C.RawHemP05AboveFloorCm;
		Dst.HemLateralWidthCm = C.HemLateralWidthCm;
		Dst.BellWidthRetentionRatio = C.BellWidthRetentionRatio;
		Dst.PeakShinWrapArcFraction = C.PeakShinWrapArcFraction;
		Dst.LowerLegTunnelingVertexCount = C.LowerLegTunnelingVertexCount;
		Out.Checkpoints.Add(Dst);
	}
	Out.TopOffenders = ConvertOpticsOffenders(In.TopOffenders);
	Out.DiagnosticStripPngPath = In.DiagnosticStripPngPath;
	Out.SummaryJson = In.SummaryJson;
	Out.SummaryLog = In.SummaryLog;
#else
	Out.FailureCode = TEXT("STRIDE_RATCHET_DISABLED");
	Out.FailureCodes.Add(TEXT("STRIDE_RATCHET_DISABLED"));
	Out.SummaryLog = TEXT("[AgentDataOptics — StrideRatchet] stride_ratchet_optics slice disabled at compile time (ADO_WITH_STRIDE_RATCHET_OPTICS=0).");
#endif
	return Out;
}

FADOGarmentDeformerAblationReport UAgentDataOpticsSubsystem::RunGarmentDeformerAblationOptics(
	UPrimitiveComponent* BodyComponent,
	UPrimitiveComponent* GarmentComponent,
	const FString& OptionalDiagnosticStripPngPath,
	int32 Resolution,
	float MaxAllowedDeformerPushMm,
	float MaxAllowedNormalFlipDeg,
	float MaxAllowedRescuePostClearanceMm,
	float MaxAllowedCollarRimOverPushMm)
{
	FADOGarmentDeformerAblationReport Out;
	if (IsRejectedTemplateObject(BodyComponent) || IsRejectedTemplateObject(GarmentComponent))
	{
		Out.FailureCode = TEXT("DEFORMER_ABLATION_INVALID_INPUT");
		Out.SummaryLog = TEXT("[AgentDataOptics — DeformerAblation] Rejected invalid or CDO/Blueprint template component.");
		return Out;
	}
	const ADO_NS::FGarmentDeformerAblationReport In = ADO_NS::RunGarmentDeformerAblationOptics(
		BodyComponent, GarmentComponent, OptionalDiagnosticStripPngPath, Resolution, MaxAllowedDeformerPushMm, MaxAllowedNormalFlipDeg, MaxAllowedRescuePostClearanceMm, MaxAllowedCollarRimOverPushMm);
	Out.BodyComponentName = In.BodyComponentName;
	Out.GarmentComponentName = In.GarmentComponentName;
	Out.bUsedHardwareRhi = In.bUsedHardwareRhi;
	Out.bDetectedActiveGpuDeformer = In.bDetectedActiveGpuDeformer;
	Out.bPassed = In.bPassed;
	Out.FailureCode = In.FailureCode;
	Out.ComparedVertexCount = In.ComparedVertexCount;
	Out.DeformedVertexCount = In.DeformedVertexCount;
	Out.MaxDeformerDisplacementMm = In.MaxDeformerDisplacementMm;
	Out.P95DeformerDisplacementMm = In.P95DeformerDisplacementMm;
	Out.MaxAirGapOverPushMm = In.MaxAirGapOverPushMm;
	Out.MaxBurialRescueDisplacementMm = In.MaxBurialRescueDisplacementMm;
	Out.BurialRescueVertexCount = In.BurialRescueVertexCount;
	Out.AirGapOverPushVertexCount = In.AirGapOverPushVertexCount;
	Out.MaxCollarRimOverPushMm = In.MaxCollarRimOverPushMm;
	Out.CollarRimOverPushVertexCount = In.CollarRimOverPushVertexCount;
	Out.BustApexPreDeformerGapMm = In.BustApexPreDeformerGapMm;
	Out.BustApexPostDeformerGapMm = In.BustApexPostDeformerGapMm;
	Out.PreDeformerPokeVertexCount = In.PreDeformerPokeVertexCount;
	Out.PostDeformerPokeVertexCount = In.PostDeformerPokeVertexCount;
	Out.MaxDeformerNormalFlipDeg = In.MaxDeformerNormalFlipDeg;
	Out.DeformerInvertedNormalCount = In.DeformerInvertedNormalCount;
	Out.TopOffenders = ConvertOpticsOffenders(In.TopOffenders);
	Out.DiagnosticStripPngPath = In.DiagnosticStripPngPath;
	Out.SummaryJson = In.SummaryJson;
	Out.SummaryLog = In.SummaryLog;
	return Out;
}

FADOClothTemporalJitterReport UAgentDataOpticsSubsystem::RunClothTemporalJitterOptics(
	UObject* BodyMeshOrComponent,
	UObject* GarmentMeshOrComponent,
	UAnimSequenceBase* OptionalAnimationAsset,
	int32 ActiveLOD,
	float WarmupSettleSec,
	int32 MeasuredFrameCount,
	float TargetFps,
	bool bEnablePieHitchSpikes,
	bool bPreserveTimeStepSmoothing,
	float MaxAllowedBustRmsJitterMm,
	float MaxAllowedPeakFrameSnapMm,
	float MaxAllowedNormalFlickerP95Deg,
	bool bRestoreStateOnExit,
	const FString& OptionalDiagnosticStripPngPath,
	int32 StripResolution,
	bool bEnableConversationDistanceGate,
	float ConversationCameraDistanceCm,
	float ConversationCameraFovDeg,
	int32 ConversationViewportHeightPx,
	float MaxAllowedConversationBustRmsMm,
	float MaxAllowedConversationPixelShimmerPx,
	float TimeDilation,
	float MaxAllowedGlobalRmsJitterMm,
	float MaxAllowedGlobalPeakSnapMm,
	float MaxAllowedGlobalP95ForPeakGateMm,
	bool bEnableLowFreqWobble,
	float LowFreqWindowSec,
	float MaxAllowedLowFreqNormalWobbleMm,
	float MaxAllowedLowFreqTangentialWobbleMm,
	bool bStepRealPlay)
{
	FADOClothTemporalJitterReport Out;
	if (IsRejectedTemplateObject(BodyMeshOrComponent) ||
		IsRejectedTemplateObject(GarmentMeshOrComponent) ||
		IsRejectedTemplateObject(OptionalAnimationAsset))
	{
		Out.FailureCode = TEXT("JITTER_INVALID_INPUT");
		Out.FailureCodes.Add(TEXT("JITTER_INVALID_INPUT"));
		Out.SummaryLog = TEXT("[AgentDataOptics — ClothTemporalJitter] Rejected invalid or CDO/Blueprint template input.");
		return Out;
	}
#if ADO_WITH_CLOTH_TEMPORAL_JITTER
	ADO_NS::FClothTemporalJitterConfig Cfg;
	Cfg.ActiveLOD = ActiveLOD;
	Cfg.bStepRealPlay = bStepRealPlay;
	Cfg.WarmupSettleSec = WarmupSettleSec;
	Cfg.MeasuredFrameCount = MeasuredFrameCount;
	Cfg.TargetFps = TargetFps;
	Cfg.TimeDilation = TimeDilation;
	Cfg.bEnablePieHitchSpikes = bEnablePieHitchSpikes;
	Cfg.bPreserveTimeStepSmoothing = bPreserveTimeStepSmoothing;
	Cfg.MaxAllowedBustRmsJitterMm = MaxAllowedBustRmsJitterMm;
	Cfg.MaxAllowedPeakFrameSnapMm = MaxAllowedPeakFrameSnapMm;
	Cfg.MaxAllowedGlobalRmsJitterMm = MaxAllowedGlobalRmsJitterMm;
	Cfg.MaxAllowedGlobalPeakSnapMm = MaxAllowedGlobalPeakSnapMm;
	Cfg.MaxAllowedGlobalP95ForPeakGateMm = MaxAllowedGlobalP95ForPeakGateMm;
	Cfg.bEnableLowFreqWobble = bEnableLowFreqWobble;
	Cfg.LowFreqWindowSec = LowFreqWindowSec;
	Cfg.MaxAllowedLowFreqNormalWobbleMm = MaxAllowedLowFreqNormalWobbleMm;
	Cfg.MaxAllowedLowFreqTangentialWobbleMm = MaxAllowedLowFreqTangentialWobbleMm;
	Cfg.MaxAllowedNormalFlickerP95Deg = MaxAllowedNormalFlickerP95Deg;
	Cfg.bEnableConversationDistanceGate = bEnableConversationDistanceGate;
	Cfg.ConversationCameraDistanceCm = ConversationCameraDistanceCm;
	Cfg.ConversationCameraFovDeg = ConversationCameraFovDeg;
	Cfg.ConversationViewportHeightPx = ConversationViewportHeightPx;
	Cfg.MaxAllowedConversationBustRmsMm = MaxAllowedConversationBustRmsMm;
	Cfg.MaxAllowedConversationPixelShimmerPx = MaxAllowedConversationPixelShimmerPx;
	Cfg.bRestoreStateOnExit = bRestoreStateOnExit;
	Cfg.OptionalDiagnosticStripPngPath = OptionalDiagnosticStripPngPath;
	Cfg.StripResolution = StripResolution;

	const ADO_NS::FClothTemporalJitterReport In = ADO_NS::RunClothTemporalJitterOptics(
		BodyMeshOrComponent, GarmentMeshOrComponent, OptionalAnimationAsset, Cfg);

	Out.bPassed = In.bPassed;
	Out.bUsedHardwareRhi = In.bUsedHardwareRhi;
	Out.bSteppedLiveClothSimulation = In.bSteppedLiveClothSimulation;
	Out.bReadPostDeformerGpuVram = In.bReadPostDeformerGpuVram;
	Out.bSteppedRealPlay = In.Play.bSteppedRealPlay;
	Out.PlayFrameCount = In.Play.FrameCount;
	Out.PlayOffCameraFrameCount = In.Play.OffCameraFrameCount;
	Out.PlayMotionMismatchFrameCount = In.Play.MotionMismatchFrameCount;
	Out.PlayNote = In.Play.Note;
	Out.BodyTargetName = In.BodyTargetName;
	Out.GarmentTargetName = In.GarmentTargetName;
	Out.AnimationName = In.AnimationName;
	Out.FailureCode = In.FailureCode;
	Out.FailureCodes = In.FailureCodes;
	Out.EvaluatedFrameCount = In.EvaluatedFrameCount;
	Out.AuditedVertexCount = In.AuditedVertexCount;
	Out.BustRoiVertexCount = In.BustRoiVertexCount;
	Out.AppliedTimeDilation = In.AppliedTimeDilation;
	Out.GlobalRmsJitterMm = In.GlobalRmsJitterMm;
	Out.GlobalP95JitterMm = In.GlobalP95JitterMm;
	Out.GlobalPeakSnapMm = In.GlobalPeakSnapMm;
	Out.BustRmsJitterMm = In.BustRmsJitterMm;
	Out.BustP95JitterMm = In.BustP95JitterMm;
	Out.BustPeakSnapMm = In.BustPeakSnapMm;
	Out.BustSignFlipChatterRate = In.BustSignFlipChatterRate;
	Out.BodyBustRmsJitterMm = In.BodyBustRmsJitterMm;
	Out.BodyBustP95JitterMm = In.BodyBustP95JitterMm;
	Out.BodyBustPeakSnapMm = In.BodyBustPeakSnapMm;
	Out.BodyBustSignFlipChatterRate = In.BodyBustSignFlipChatterRate;
	Out.ConversationBustPixelShimmerPx = In.ConversationBustPixelShimmerPx;
	Out.BustGpuContactToggleCount = In.BustGpuContactToggleCount;
	Out.PreDeformerBustRmsJitterMm = In.PreDeformerBustRmsJitterMm;
	Out.PreDeformerBustPeakSnapMm = In.PreDeformerBustPeakSnapMm;
	Out.PostDeformerBustRmsJitterMm = In.PostDeformerBustRmsJitterMm;
	Out.PostDeformerBustPeakSnapMm = In.PostDeformerBustPeakSnapMm;
	Out.GpuDeformerAddedJitterMm = In.GpuDeformerAddedJitterMm;
	Out.PrimaryJitterSource = In.PrimaryJitterSource;
	Out.BustPrimaryJitterSource = In.BustPrimaryJitterSource;
	Out.BustNormalFlickerP95Deg = In.BustNormalFlickerP95Deg;
	Out.BustPeakNormalFlickerDeg = In.BustPeakNormalFlickerDeg;
	Out.PeakNormalFlickerDeg = In.PeakNormalFlickerDeg;
	Out.bLowFreqWobbleEvaluated = In.LowFreqWobble.bEvaluated;
	Out.bLowFreqWobbleGateApplied = In.LowFreqWobble.bGateApplied;
	Out.LowFreqWobbleNote = In.LowFreqWobble.Note;
	Out.LowFreqWindowSec = In.LowFreqWobble.WindowSec;
	Out.LowFreqSupportedVertexCount = In.LowFreqWobble.SupportedVertexCount;
	Out.LowFreqHangingVertexCount = In.LowFreqWobble.HangingVertexCount;
	Out.WorstLowFreqNormalWobbleMm = In.LowFreqWobble.WorstNormalWobbleMm;
	Out.WorstLowFreqTangentialWobbleMm = In.LowFreqWobble.WorstTangentialWobbleMm;
	Out.P95LowFreqNormalWobbleMm = In.LowFreqWobble.P95NormalWobbleMm;
	Out.P95LowFreqTangentialWobbleMm = In.LowFreqWobble.P95TangentialWobbleMm;
	Out.CpuLowFreqNormalWobbleMm = In.LowFreqWobble.CpuNormalWobbleMm;
	Out.CpuLowFreqTangentialWobbleMm = In.LowFreqWobble.CpuTangentialWobbleMm;
	Out.LowFreqDriftP95Mm = In.LowFreqWobble.P95DriftMm;
	Out.LowFreqBodyTravelP95Mm = In.LowFreqWobble.P95BodyTravelMm;
	Out.LowFreqWobbleSource = In.LowFreqWobble.Source;
	Out.LowFreqWorstLocationBone = In.LowFreqWobble.WorstLocationBone;
	Out.LowFreqWorstLocationCm = In.LowFreqWobble.WorstLocationCm;
	Out.WorstJitterRegion = In.WorstJitterRegion;
	Out.FrameBustSnapTraceMm = In.FrameBustSnapTraceMm;
	Out.FramePreDeformerBustSnapTraceMm = In.FramePreDeformerBustSnapTraceMm;
	Out.TopOffenders = ConvertOpticsOffenders(In.TopOffenders);
	Out.DiagnosticStripPngPath = In.DiagnosticStripPngPath;
	Out.SummaryJson = In.SummaryJson;
	Out.SummaryLog = In.SummaryLog;
#else
	Out.FailureCode = TEXT("CLOTH_JITTER_DISABLED");
	Out.FailureCodes.Add(TEXT("CLOTH_JITTER_DISABLED"));
	Out.SummaryLog = TEXT("[AgentDataOptics — ClothTemporalJitter] cloth_temporal_jitter slice disabled at compile time (ADO_WITH_CLOTH_TEMPORAL_JITTER=0).");
#endif
	return Out;
}

FADOExtremePoseOpticsReport UAgentDataOpticsSubsystem::RunExtremePoseClothAndFloorOptics(
	UObject* BodyMeshOrComponent,
	UObject* GarmentMeshOrComponent,
	UAnimSequenceBase* ExtremePoseAnimation,
	int32 ActiveLOD,
	const FString& GarmentStyle,
	float InitialSettleSec,
	float SubstepHz,
	int32 CheckpointCount,
	bool bUseGpuVramReadback,
	float FloorElevationOffsetCm,
	float MinTorsoPitchForGravityTentDeg,
	float MinExpectedLooseGravityTentMm,
	float MinExpectedRearHemDropDeg,
	float MaxAllowedPelvisBalloonDeltaMm,
	float MaxAllowedFloorSubmergenceMm,
	float MaxAllowedStandUpSnapMm,
	float MaxAllowedPostStandUpResidualRiseMm,
	bool bRestoreStateOnExit,
	const FString& OptionalDiagnosticStripPngPath,
	int32 StripResolution,
	float MaxAllowedPosteriorPelvisShelfMm,
	float MaxAllowedQuadrupedHandFloorGapMm,
	float MaxAllowedQuadrupedThumbBelowPalmMm,
	int32 MaxAllowedFloorHemSelfIntersectionCount,
	float MaxAllowedUpwardSurfaceLoftMm,
	bool bStepRealPlay,
	float PlayFps,
	float MaxAllowedRawInsidePct,
	int32 MaxAllowedBodyPokeVertCount,
	bool bCheckOpenNeckline,
	float MinTorsoPitchForGapeDeg,
	float MaxAllowedShoulderSaddleGapMm,
	float MinExpectedAnteriorGapeMm,
	float MaxAllowedRimSingleStepSnapMm,
	float MaxAllowedRimSnagKinkDeg,
	int32 MaxAllowedRimEdgePierceCount)
{
	FADOExtremePoseOpticsReport Out;
	if (IsRejectedTemplateObject(BodyMeshOrComponent) ||
		IsRejectedTemplateObject(GarmentMeshOrComponent) ||
		IsRejectedTemplateObject(ExtremePoseAnimation))
	{
		Out.FailureCode = TEXT("EXTREME_POSE_INVALID_INPUT");
		Out.FailureCodes.Add(TEXT("EXTREME_POSE_INVALID_INPUT"));
		Out.SummaryLog = TEXT("[AgentDataOptics — ExtremePose] Rejected invalid or CDO/Blueprint template input.");
		return Out;
	}
#if ADO_WITH_EXTREME_POSE_OPTICS
	ADO_NS::FExtremePoseOpticsConfig Cfg;
	Cfg.ActiveLOD = ActiveLOD;
	Cfg.bStepRealPlay = bStepRealPlay;
	Cfg.PlayFps = PlayFps;
	Cfg.MaxAllowedRawInsidePct = MaxAllowedRawInsidePct;
	Cfg.MaxAllowedBodyPokeVertCount = MaxAllowedBodyPokeVertCount;
	Cfg.Neckline.bEnabled = bCheckOpenNeckline;
	Cfg.Neckline.MinTorsoPitchForGapeDeg = MinTorsoPitchForGapeDeg;
	Cfg.Neckline.MaxAllowedShoulderSaddleGapMm = MaxAllowedShoulderSaddleGapMm;
	Cfg.Neckline.MinExpectedAnteriorGapeMm = MinExpectedAnteriorGapeMm;
	Cfg.Neckline.MaxAllowedRimSingleStepSnapMm = MaxAllowedRimSingleStepSnapMm;
	Cfg.Neckline.MaxAllowedRimSnagKinkDeg = MaxAllowedRimSnagKinkDeg;
	Cfg.Neckline.MaxAllowedRimEdgePierceCount = MaxAllowedRimEdgePierceCount;
	Cfg.GarmentStyle = GarmentStyle;
	Cfg.InitialSettleSec = InitialSettleSec;
	Cfg.SubstepHz = SubstepHz;
	Cfg.CheckpointCount = CheckpointCount;
	Cfg.bUseGpuVramReadback = bUseGpuVramReadback;
	Cfg.FloorElevationOffsetCm = FloorElevationOffsetCm;
	Cfg.MinTorsoPitchForGravityTentDeg = MinTorsoPitchForGravityTentDeg;
	Cfg.MinExpectedLooseGravityTentMm = MinExpectedLooseGravityTentMm;
	Cfg.MinExpectedRearHemDropDeg = MinExpectedRearHemDropDeg;
	Cfg.MaxAllowedPelvisBalloonDeltaMm = MaxAllowedPelvisBalloonDeltaMm;
	Cfg.MaxAllowedPosteriorPelvisShelfMm = MaxAllowedPosteriorPelvisShelfMm;
	Cfg.MaxAllowedFloorSubmergenceMm = MaxAllowedFloorSubmergenceMm;
	Cfg.MaxAllowedStandUpSnapMm = MaxAllowedStandUpSnapMm;
	Cfg.MaxAllowedPostStandUpResidualRiseMm = MaxAllowedPostStandUpResidualRiseMm;
	Cfg.MaxAllowedQuadrupedHandFloorGapMm = MaxAllowedQuadrupedHandFloorGapMm;
	Cfg.MaxAllowedQuadrupedThumbBelowPalmMm = MaxAllowedQuadrupedThumbBelowPalmMm;
	Cfg.MaxAllowedFloorHemSelfIntersectionCount = MaxAllowedFloorHemSelfIntersectionCount;
	Cfg.MaxAllowedUpwardSurfaceLoftMm = MaxAllowedUpwardSurfaceLoftMm;
	Cfg.bRestoreStateOnExit = bRestoreStateOnExit;
	Cfg.OptionalDiagnosticStripPngPath = OptionalDiagnosticStripPngPath;
	Cfg.StripResolution = StripResolution;

	const ADO_NS::FExtremePoseOpticsReport In = ADO_NS::RunExtremePoseClothAndFloorOptics(
		BodyMeshOrComponent, GarmentMeshOrComponent, ExtremePoseAnimation, Cfg);

	Out.bPassed = In.bPassed;
	Out.bUsedHardwareRhi = In.bUsedHardwareRhi;
	Out.bSteppedLiveClothSimulation = In.bSteppedLiveClothSimulation;
	Out.bUsedGpuVramCheckpoints = In.bUsedGpuVramCheckpoints;
	Out.bSteppedRealPlay = In.Play.bSteppedRealPlay;
	Out.PlayFrameCount = In.Play.FrameCount;
	Out.PlayOffCameraFrameCount = In.Play.OffCameraFrameCount;
	Out.PlayMotionMismatchFrameCount = In.Play.MotionMismatchFrameCount;
	Out.PlayNote = In.Play.Note;
	Out.BodyTargetName = In.BodyTargetName;
	Out.GarmentTargetName = In.GarmentTargetName;
	Out.AnimationName = In.AnimationName;
	Out.AppliedGarmentStyle = In.AppliedGarmentStyle;
	Out.FailureCode = In.FailureCode;
	Out.FailureCodes = In.FailureCodes;
	Out.EvaluatedCheckpointCount = In.EvaluatedCheckpointCount;
	Out.TotalSimulatedSubsteps = In.TotalSimulatedSubsteps;
	Out.DetectedFloorZCm = In.DetectedFloorZCm;
	Out.BaselinePelvisHeightCm = In.BaselinePelvisHeightCm;
	Out.BaselineHemAboveFloorCm = In.BaselineHemAboveFloorCm;
	Out.PeakTorsoPitchFromUpDeg = In.PeakTorsoPitchFromUpDeg;
	Out.PeakHipFlexionDeg = In.PeakHipFlexionDeg;
	Out.PeakKneeFlexionDeg = In.PeakKneeFlexionDeg;
	Out.bReachedGravityInvertedPhase = In.bReachedGravityInvertedPhase;
	Out.bReachedFloorContactKneelPhase = In.bReachedFloorContactKneelPhase;
	Out.bReachedQuadrupedHandSupportPhase = In.bReachedQuadrupedHandSupportPhase;
	Out.bReachedStandUpRecoveryPhase = In.bReachedStandUpRecoveryPhase;
	Out.PeakBodiceGravityTentDropMm = In.PeakBodiceGravityTentDropMm;
	Out.MinRearHemGravityDropDeg = In.MinRearHemGravityDropDeg;
	Out.PeakInformationalRearSkirtExposureMm = In.PeakInformationalRearSkirtExposureMm;
	Out.PeakPelvisFoldBalloonDeltaMm = In.PeakPelvisFoldBalloonDeltaMm;
	Out.PeakPosteriorPelvisShelfMm = In.PeakPosteriorPelvisShelfMm;
	Out.SustainedUpwardSurfaceLoftMm = In.SustainedUpwardSurfaceLoftMm;
	Out.PeakUpwardSurfaceLoftMm = In.PeakUpwardSurfaceLoftMm;
	Out.PeakUpwardSurfaceLoftP90Mm = In.PeakUpwardSurfaceLoftP90Mm;
	Out.WorstUpwardLoftNearestBone = In.WorstUpwardLoftNearestBone;
	Out.bRawClothDepthEvaluated = In.bRawClothDepthEvaluated;
	Out.RawClothDepthNote = In.RawClothDepthNote;
	Out.SustainedRawInsidePct = In.SustainedRawInsidePct;
	Out.PeakRawInsidePointCount = In.PeakRawInsidePointCount;
	Out.PeakRawInsideDepthMm = In.PeakRawInsideDepthMm;
	Out.PeakRenderedInsideDepthMm = In.PeakRenderedInsideDepthMm;
	Out.DeepestRawNearestBone = In.DeepestRawNearestBone;
	Out.DeepestRawCheckpoint = In.DeepestRawCheckpoint;
	Out.WorstUpwardLoftCheckpoint = In.WorstUpwardLoftCheckpoint;
	Out.WorstFloorSubmergenceMm = In.WorstFloorSubmergenceMm;
	Out.PeakFloorPoolSpreadCm = In.PeakFloorPoolSpreadCm;
	Out.PeakBodyPokeVertCount = In.PeakBodyPokeVertCount;
	Out.DeepestPokeMm = In.DeepestPokeMm;
	Out.DeepestPokeNearestBone = In.DeepestPokeNearestBone;
	Out.StandUpPeakHemSnapMm = In.StandUpPeakHemSnapMm;
	Out.PostStandUpResidualHemRiseMm = In.PostStandUpResidualHemRiseMm;
	Out.PeakQuadrupedHandFloorGapMm = In.PeakQuadrupedHandFloorGapMm;
	Out.PeakQuadrupedThumbBelowPalmMm = In.PeakQuadrupedThumbBelowPalmMm;
	Out.PeakFloorHemSelfIntersectionCount = In.PeakFloorHemSelfIntersectionCount;
	Out.Checkpoints.Reserve(In.Checkpoints.Num());
	for (const ADO_NS::FExtremePoseCheckpointSample& C : In.Checkpoints)
	{
		FADOExtremePoseCheckpointSample Dst;
		Dst.TimeSec = C.TimeSec;
		Dst.TorsoPitchFromUpDeg = C.TorsoPitchFromUpDeg;
		Dst.bTorsoFacingDown = C.bTorsoFacingDown;
		Dst.MaxHipFlexionDeg = C.MaxHipFlexionDeg;
		Dst.MaxKneeFlexionDeg = C.MaxKneeFlexionDeg;
		Dst.PelvisHeightAboveFloorCm = C.PelvisHeightAboveFloorCm;
		Dst.BodiceGravityTentDropMm = C.BodiceGravityTentDropMm;
		Dst.RearHemGravityDropDeg = C.RearHemGravityDropDeg;
		Dst.RearSkirtExposureRiseMm = C.RearSkirtExposureRiseMm;
		Dst.PelvisFoldBalloonDeltaMm = C.PelvisFoldBalloonDeltaMm;
		Dst.PelvisGravityDrapeDropMm = C.PelvisGravityDrapeDropMm;
		Dst.PosteriorPelvisShelfOverhangMm = C.PosteriorPelvisShelfOverhangMm;
		Dst.FloorSubmergenceMm = C.FloorSubmergenceMm;
		Dst.FloorPoolSpreadCm = C.FloorPoolSpreadCm;
		Dst.HemMeanAboveFloorCm = C.HemMeanAboveFloorCm;
		Dst.BodyPokeVertCount = C.BodyPokeVertCount;
		Dst.DeepestPokeMm = C.DeepestPokeMm;
		Dst.DeepestPokeNearestBone = C.DeepestPokeNearestBone;
		Dst.HemTransitionSnapMm = C.HemTransitionSnapMm;
		Dst.bQuadrupedHandsLowered = C.bQuadrupedHandsLowered;
		Dst.QuadrupedHandFloorGapMm = C.QuadrupedHandFloorGapMm;
		Dst.QuadrupedThumbBelowPalmMm = C.QuadrupedThumbBelowPalmMm;
		Dst.FloorHemSelfIntersectionCount = C.FloorHemSelfIntersectionCount;
		Dst.UpwardSurfaceLoftMm = C.UpwardLoft.WorstPatchLoftMm;
		Dst.UpwardSurfaceRawGapMm = C.UpwardLoft.WorstPatchRawGapMm;
		Dst.UpwardSurfaceSampleCount = C.UpwardLoft.SampleCount;
		Dst.UpwardLoftNearestBone = C.UpwardLoftNearestBone;
		Dst.RawInsidePointCount = C.RawDepth.InsidePointCount;
		Dst.RawInsidePct = C.RawDepth.InsidePct;
		Dst.RawInsideDepthMm = C.RawDepth.DeepestMm;
		Dst.RenderedInsideDepthMm = C.RawDepth.RenderedDeepestMm;
		Out.Checkpoints.Add(Dst);
	}
	Out.Neckline.bEvaluated = In.Neckline.bEvaluated;
	Out.Neckline.bPassed = In.Neckline.bPassed;
	Out.Neckline.FailureCodes = In.Neckline.FailureCodes;
	Out.Neckline.DetectedNecklineRimVertexCount = In.Neckline.DetectedNecklineRimVertexCount;
	Out.Neckline.AnteriorRimVertexCount = In.Neckline.AnteriorRimVertexCount;
	Out.Neckline.ShoulderSaddleVertexCount = In.Neckline.ShoulderSaddleVertexCount;
	Out.Neckline.PeakTorsoPitchFromUpDeg = In.Neckline.PeakTorsoPitchFromUpDeg;
	Out.Neckline.PeakTorsoAxialTwistDeg = In.Neckline.PeakTorsoAxialTwistDeg;
	Out.Neckline.bReachedForwardLeanPhase = In.Neckline.bReachedForwardLeanPhase;
	Out.Neckline.bReachedStandUpRecoveryPhase = In.Neckline.bReachedStandUpRecoveryPhase;
	Out.Neckline.PeakShoulderSaddleGapP90Mm = In.Neckline.PeakShoulderSaddleGapP90Mm;
	Out.Neckline.PeakAnteriorNecklineGapeMm = In.Neckline.PeakAnteriorNecklineGapeMm;
	Out.Neckline.MinRimToApexMarginMm = In.Neckline.MinRimToApexMarginMm;
	Out.Neckline.PeakRimSingleStepSnapMm = In.Neckline.PeakRimSingleStepSnapMm;
	Out.Neckline.PeakRimApexSnagKinkDeg = In.Neckline.PeakRimApexSnagKinkDeg;
	Out.Neckline.PeakRimEdgeBreastPierceCount = In.Neckline.PeakRimEdgeBreastPierceCount;
	Out.Neckline.WorstRimEdgePierceDepthMm = In.Neckline.WorstRimEdgePierceDepthMm;
	Out.Neckline.bDetectedApexGrazing = In.Neckline.bDetectedApexGrazing;
	Out.Neckline.bDetectedRimSlippedPastApex = In.Neckline.bDetectedRimSlippedPastApex;
	Out.Neckline.bRecoveredCleanlyOnStandUp = In.Neckline.bRecoveredCleanlyOnStandUp;
	Out.Neckline.bHonestlyCaughtUnderBustOnStandUp = In.Neckline.bHonestlyCaughtUnderBustOnStandUp;
	Out.Neckline.Checkpoints.Reserve(In.Neckline.Checkpoints.Num());
	for (const ADO_NS::FNecklineCheckpointSample& C : In.Neckline.Checkpoints)
	{
		FADONecklineCheckpointSample Dst;
		Dst.TimeSec = C.TimeSec;
		Dst.TorsoPitchFromUpDeg = C.TorsoPitchFromUpDeg;
		Dst.bTorsoFacingDown = C.bTorsoFacingDown;
		Dst.TorsoAxialTwistDeg = C.TorsoAxialTwistDeg;
		Dst.ShoulderSaddleGapP90Mm = C.ShoulderSaddleGapP90Mm;
		Dst.AnteriorNecklineGapeMm = C.AnteriorNecklineGapeMm;
		Dst.LeftRimToApexMarginMm = C.LeftRimToApexMarginMm;
		Dst.RightRimToApexMarginMm = C.RightRimToApexMarginMm;
		Dst.RimSingleStepSnapMm = C.RimSingleStepSnapMm;
		Dst.RimApexSnagKinkDeg = C.RimApexSnagKinkDeg;
		Dst.RimEdgeBreastPierceCount = C.RimEdgeBreastPierceCount;
		Dst.WorstRimEdgePierceDepthMm = C.WorstRimEdgePierceDepthMm;
		Dst.bAnySideGrazingApex = C.bAnySideGrazingApex;
		Dst.bAnySideSlippedPastApex = C.bAnySideSlippedPastApex;
		Out.Neckline.Checkpoints.Add(Dst);
	}
	Out.Neckline.DiagnosticStripPngPath = In.Neckline.DiagnosticStripPngPath;
	Out.TopOffenders = ConvertOpticsOffenders(In.TopOffenders);
	Out.DiagnosticStripPngPath = In.DiagnosticStripPngPath;
	Out.SummaryJson = In.SummaryJson;
	Out.SummaryLog = In.SummaryLog;
#else
	Out.FailureCode = TEXT("EXTREME_POSE_DISABLED");
	Out.FailureCodes.Add(TEXT("EXTREME_POSE_DISABLED"));
	Out.SummaryLog = TEXT("[AgentDataOptics — ExtremePose] extreme_pose_optics slice disabled at compile time (ADO_WITH_EXTREME_POSE_OPTICS=0).");
#endif
	return Out;
}

FString UAgentDataOpticsSubsystem::GetAgentCapabilitiesJson() const
{
	TSharedRef<FJsonObject> Root = MakeShared<FJsonObject>();
	Root->SetStringField(TEXT("plugin"), TEXT("AgentDataOptics"));
	Root->SetStringField(TEXT("subsystem_python"), TEXT("unreal.get_editor_subsystem(unreal.AgentDataOpticsSubsystem)"));
	Root->SetStringField(TEXT("engine_version"), FEngineVersion::Current().ToString(EVersionComponent::Patch));
	const bool bHasGpuRhi = (!GUsingNullRHI && GDynamicRHI != nullptr && FApp::CanEverRender());
	Root->SetBoolField(TEXT("using_null_rhi"), GUsingNullRHI);
	Root->SetBoolField(TEXT("hardware_rhi_available"), bHasGpuRhi);
	Root->SetStringField(TEXT("rhi_name"), (GDynamicRHI != nullptr) ? FString(GDynamicRHI->GetName()) : TEXT("NullRHI"));

	const bool bGroomActive = ADO_NS::IsGroomBackendAvailable();
	const bool bGeoCacheActive = ADO_NS::IsGeoCacheBackendAvailable();
	const bool bChaosClothAssetEnabled = IPluginManager::Get().FindEnabledPlugin(TEXT("ChaosClothAsset")).IsValid();

	TSharedRef<FJsonObject> Slices = MakeShared<FJsonObject>();
	Slices->SetBoolField(TEXT("core"), true);
	Slices->SetBoolField(TEXT("multicomp"), true);
	Slices->SetBoolField(TEXT("garment"), true);
	Slices->SetBoolField(TEXT("contour"), true);
	Slices->SetBoolField(TEXT("chaos_cloth"), ADO_WITH_CHAOS_CLOTH != 0);
	Slices->SetBoolField(TEXT("groom"), bGroomActive);
	Slices->SetBoolField(TEXT("destructible"), ADO_WITH_GEOMETRY_COLLECTION != 0);
	Slices->SetBoolField(TEXT("level_grounding"), ADO_WITH_LEVEL_GROUNDING != 0);
	Slices->SetBoolField(TEXT("locomotion_vat"), ADO_WITH_LOCOMOTION_VAT != 0);
	Slices->SetBoolField(TEXT("lumen_lookdev"), ADO_WITH_LUMEN_LOOKDEV != 0);
	Slices->SetBoolField(TEXT("umg_hud"), ADO_WITH_UMG_HUD != 0);
#if ADO_WITH_UMG_HUD
	Slices->SetBoolField(TEXT("scene_labels"), ADO_WITH_SCENE_LABELS != 0);
#endif
	Slices->SetBoolField(TEXT("niagara_vfx"), ADO_WITH_NIAGARA_VFX != 0);
	Slices->SetBoolField(TEXT("seam_diff"), ADO_WITH_SEAM_DIFF != 0);
	Slices->SetBoolField(TEXT("lod_pose_parity"), ADO_WITH_LOD_POSE_PARITY != 0);
	Slices->SetBoolField(TEXT("nanite_optics"), ADO_WITH_NANITE_OPTICS != 0);
	Slices->SetBoolField(TEXT("pose_integrity"), ADO_WITH_POSE_INTEGRITY != 0);
	Slices->SetBoolField(TEXT("topology_audit"), ADO_WITH_TOPOLOGY_AUDIT != 0);
	Slices->SetBoolField(TEXT("deformation_diff"), ADO_WITH_DEFORMATION_DIFF != 0);
	Slices->SetBoolField(TEXT("perf_optics"), ADO_WITH_PERF_OPTICS != 0);
	Slices->SetBoolField(TEXT("skin_weight_optics"), ADO_WITH_SKIN_WEIGHT_OPTICS != 0);
	Slices->SetBoolField(TEXT("physics_asset_optics"), ADO_WITH_PHYSICS_ASSET_OPTICS != 0);
	Slices->SetBoolField(TEXT("silhouette_trim_optics"), ADO_WITH_SILHOUETTE_TRIM_OPTICS != 0);
	Slices->SetBoolField(TEXT("cloth_solver_optics"), ADO_WITH_CLOTH_SOLVER_OPTICS != 0);
	Slices->SetBoolField(TEXT("drape_and_layering"), ADO_WITH_DRAPE_AND_LAYERING != 0);
	Slices->SetBoolField(TEXT("morphology_optics"), ADO_WITH_MORPHOLOGY_OPTICS != 0);
	Slices->SetBoolField(TEXT("bare_skin_optics"), ADO_WITH_BARE_SKIN_OPTICS != 0);
	Slices->SetBoolField(TEXT("body_glove_optics"), ADO_WITH_BODY_GLOVE_OPTICS != 0);
	Slices->SetBoolField(TEXT("anim_pipeline_optics"), ADO_WITH_ANIM_PIPELINE_OPTICS != 0);
	Slices->SetBoolField(TEXT("intramesh_dynamics_optics"), ADO_WITH_INTRAMESH_DYNAMICS_OPTICS != 0);
	Slices->SetBoolField(TEXT("cloth_morph_transient"), ADO_WITH_CLOTH_MORPH_TRANSIENT_OPTICS != 0);
	Slices->SetBoolField(TEXT("stride_ratchet_optics"), ADO_WITH_STRIDE_RATCHET_OPTICS != 0);
	Slices->SetBoolField(TEXT("cloth_temporal_jitter"), ADO_WITH_CLOTH_TEMPORAL_JITTER != 0);
	Slices->SetBoolField(TEXT("extreme_pose_optics"), ADO_WITH_EXTREME_POSE_OPTICS != 0);
	Slices->SetBoolField(TEXT("geometry_cache"), bGeoCacheActive);
	Slices->SetBoolField(TEXT("python_bridge"), true);
	Root->SetObjectField(TEXT("compiled_slices"), Slices);

	TSharedRef<FJsonObject> OptionalPlugins = MakeShared<FJsonObject>();
	OptionalPlugins->SetBoolField(TEXT("hair_strands_enabled"), bGroomActive);
	OptionalPlugins->SetBoolField(TEXT("geometry_cache_enabled"), bGeoCacheActive);
	OptionalPlugins->SetBoolField(TEXT("chaos_cloth_asset_enabled"), bChaosClothAssetEnabled);
	OptionalPlugins->SetStringField(TEXT("note"), TEXT("Zero required UE plugins. HairStrands and GeometryCache adapters auto-activate only when enabled in the project; Destructible uses core Engine GeometryCollectionEngine; ChaosClothAsset & Niagara use zero-link reflection."));
	Root->SetObjectField(TEXT("optional_plugins"), OptionalPlugins);

	TSharedRef<FJsonObject> NativeMcp = MakeShared<FJsonObject>();
	NativeMcp->SetStringField(TEXT("toolset_name"), TEXT("AgentDataOpticsEditor.AgentDataOpticsSubsystem"));
	NativeMcp->SetStringField(TEXT("skill_key"), TEXT("/Skills/AgentDataOptics"));
	NativeMcp->SetBoolField(TEXT("toolset_registered"), ToolsetRegistration.IsValid() && ToolsetRegistration->IsRegistered());
	Root->SetObjectField(TEXT("native_ue59_mcp"), NativeMcp);

	TArray<TSharedPtr<FJsonValue>> Quirks;
	Quirks.Add(MakeShared<FJsonValueString>(TEXT("UE Python strips leading 'b' from BOTH C++ bool UPROPERTYs and bool UFUNCTION parameters: read report.passed (not b_passed), pass save_modified_assets=True (not b_save_modified_assets).")));
	Quirks.Add(MakeShared<FJsonValueString>(TEXT("Use forward slashes inside UnrealEditor-Cmd.exe -script=\"C:/path/to/ue_script.py\" so \\u is not parsed as a Unicode escape.")));
	Quirks.Add(MakeShared<FJsonValueString>(TEXT("Pass -AllowCommandletRendering (or -ExecutePythonScript) for live GPU D3D12/Metal captures; -NullRHI runs CPU software fallbacks.")));
	Quirks.Add(MakeShared<FJsonValueString>(TEXT("Signed clearance sign convention (mm): negative (< -0.25 or < -1.0 mm) = skin poke-through; positive above support bound = floating/hovering garment.")));
	Root->SetArrayField(TEXT("python_and_rhi_quirks"), Quirks);

	auto MakeLens = [](const TCHAR* PyMethod, const TCHAR* Purpose, const TCHAR* Units, const TCHAR* FailureCodes)
	{
		TSharedRef<FJsonObject> Obj = MakeShared<FJsonObject>();
		Obj->SetStringField(TEXT("python_method"), PyMethod);
		Obj->SetStringField(TEXT("purpose"), Purpose);
		Obj->SetStringField(TEXT("units"), Units);
		Obj->SetStringField(TEXT("failure_codes"), FailureCodes);
		return MakeShared<FJsonValueObject>(Obj);
	};

	TArray<TSharedPtr<FJsonValue>> Lenses;
	Lenses.Add(MakeLens(TEXT("run_mesh_data_optics"), TEXT("Single-component GPU SkinCache VRAM + G-Buffer fold/divergence/UV-welded dihedral crease/2x2 UV0 Jacobian texel stretch & anisotropy/G-Buffer Roughness & SSS luminance/translucent depth-proxy merge/signed-winding interior poke confirmation/open-collar ROI exclusion/frame-border crop guard/WorldGrid check (+ optional_focus_bone_name) + TopOffenders + SummaryJson"), TEXT("cm focus, mm divergence/prominence, deg creases/micro-normals, 0..1 roughness"), TEXT("Check gbuffer_fallback_material_detected, gpu_folded_or_degenerate_triangle_count, gpu_poke_through_vertex_count, max_uv_area_stretch_ratio, max_uv_anisotropy_ratio, roi_cropped_at_frame_border, gbuffer_roughness_mean, gbuffer_background_pinhole_pixel_count")));
	Lenses.Add(MakeLens(TEXT("render_data_optics_diagnostic_strip"), TEXT("Renders a standalone 4-panel diagnostic PNG strip (Lit, Unlit G-Buffer Clay, GPU Strain/Fold/Poke, Excursion/Relief mm) for a single component from an explicit camera"), TEXT("cm focus, px resolution"), TEXT("Returns true if PNG written")));
	Lenses.Add(MakeLens(TEXT("capture_full_detail_showcase_screenshot"), TEXT("Captures a full-detail showcase PNG after synchronous PSO/shader compilation flush and measured Virtual Texture Laplacian sharpness convergence"), TEXT("deg FOV, px width/height, EV bias"), TEXT("Returns true if PNG written")));
	Lenses.Add(MakeLens(TEXT("run_mesh_four_angle_data_optics"), TEXT("One-call 4-angle (Front, Side, Overhead -75 deg, UnderView +60 deg) intrinsic-frame 4-panel Lit/Clay/Strain/Relief strips with translucent depth-proxy merge eliminating shadow camouflage + static multi-view RDG deformer idempotence + 2x2 UV0 stretch/anisotropy + ROI crop guard (+ optional_focus_bone_name) + TopOffenders + SummaryJson"), TEXT("cm focus, mm clearance/drift, deg creases/normals"), TEXT("MESH_EMPTY_OR_NOT_VISIBLE, WORLD_GRID_FALLBACK_MATERIAL, MESH_GARMENT_POKE_THROUGH, MESH_FOLDED_OR_DEGENERATE_TRIANGLES, MESH_INVERTED_OR_STALE_SHADING_NORMALS, MESH_NON_FINITE_METRICS, DEFORMER_NON_IDEMPOTENT_MULTI_VIEW_ACCUMULATION, MESH_ROI_CROPPED_OR_OUT_OF_FRAME, MESH_UV_TEXEL_STRETCH_EXCESSIVE, MESH_UV_ANISOTROPIC_OVAL_WARP, MESH_SURFACE_PINHOLES")));
	Lenses.Add(MakeLens(TEXT("run_animation_data_optics"), TEXT("Time-sweep GPU SkinCache validation with 120 Hz physics sub-stepping, follower/sibling refresh, bone-local vertex jump/speed (mm, cm/s), worst-keyframe strips & full-detail showcase captures + TopOffenders + SummaryJson"), TEXT("sec time, mm local jump, cm/s speed"), TEXT("Check total_folded_triangle_frames, total_poke_through_frames, peak_local_vertex_jump_mm, peak_dihedral_crease_deg")));
	Lenses.Add(MakeLens(TEXT("run_actor_multi_component_data_optics"), TEXT("8-angle full sphere (Front/45L/45R/Left/Right/Back/Overhead/UnderView) deep 25cm Z-stack poke-through + hover + seam + dithered-masked VRAM depth + bare-hand vs 3D limb-hook disambiguation + TwoSided through-garment slit detection + whole-actor WorldGridMaterial fallback sweep with automatic worst-offender strip & zoom PNG surfacing"), TEXT("cm search depth, mm signed clearance"), TEXT("WORLD_GRID_FALLBACK_MATERIAL, GARMENT_EXTREMITY_HOOK_OR_INTERSECTION, GARMENT_THROUGH_HOLE_OR_INNER_BACKFACE_SLIT, MULTI_COMPONENT_POKE_THROUGH, MULTI_COMPONENT_MODULAR_SEAM_CRACK")));
	Lenses.Add(MakeLens(TEXT("run_modular_seam_differential_optics"), TEXT("MetaHuman/modular seam differential kit: 3D VRAM open-boundary pairing across paired LODs (incl. 8-LOD Face / 4-LOD Body) + 4-angle zoomed AOV shading-stage toggle matrix (BaseColor, Normal, ContactShadows ON/OFF, SSS ON/OFF, Specular ON/OFF)"), TEXT("mm gap/bone delta, deg normal/tangent, 0..1 RGB shading step"), TEXT("INVALID_INPUT, GEOMETRY_READBACK_FAILED, SEAM_NO_PAIRED_BOUNDARY_VERTICES, SEAM_NO_VISIBLE_BOUNDARY_PIXELS, SEAM_POSE_OR_BONE_DESYNC, SEAM_GEOMETRY_CRACK, SEAM_LOD_TOPOLOGY_DIVERGENCE, SEAM_NORMAL_DISCONTINUITY, SEAM_TANGENT_FRAME_TWIST, SEAM_BASECOLOR_OR_VT_MISMATCH, SEAM_CONTACT_SHADOW_LINE, SEAM_SSS_PROFILE_OR_BLEED, SEAM_SPECULAR_ROUGHNESS_STEP")));
	Lenses.Add(MakeLens(TEXT("auto_fix_modular_character_seams"), TEXT("One-call MetaHuman/modular Body<->Face seam repair: welds open-boundary positions + cross-mesh area-weighted smooth normals across LODs (incl. 8-LOD Face / 4-LOD Body), locks bRecomputeNormals=false, copies seam skin weights, disables Contact Shadows, syncs TickGroup/URO, and unifies SubsurfaceProfile"), TEXT("mm search/gap, cm feather radius, deg pre-weld divergence"), TEXT("Returns success, welded_lod_count, max_closed_position_gap_mm, max_pre_weld_normal_divergence_deg")));
	Lenses.Add(MakeLens(TEXT("audit_meta_human_baked_texture_seams"), TEXT("Audits MetaHuman baked skin textures and MICs for UE 5.9 indirect-lighting / UV-gutter seams (PR #15584): #000000 UV-gutter bleed on Virtual Textures, Head vs Body Use Bent Normal / Use Material AO mismatch, and Micro Skin Tiling mismatch"), TEXT("% black gutter, tiling ratio"), TEXT("BAKED_SEAM_INVALID_COMPONENTS, METAHUMAN_BAKED_UV_GUTTER_BLACK_BLEED, METAHUMAN_BAKED_SKIN_TEXTURES_UNINSPECTABLE, METAHUMAN_HEAD_BODY_INDIRECT_AO_MISMATCH, METAHUMAN_HEAD_BODY_MICRO_TILING_MISMATCH")));
	Lenses.Add(MakeLens(TEXT("auto_fix_meta_human_baked_texture_seams"), TEXT("Stock-UE-5.9 one-call fix for MetaHuman baked skin texture seams (PR #15584): O(N) UV0-masked frontier-BFS UV-gutter dilation on character-owned /Game/ baked skin textures (max_dilation_passes=0 flood-fills all mips while preserving interior dark features), Head/Body BentNormal/MaterialAO & Micro Skin Tiling harmonization, optional geometry weld"), TEXT("px dilated, passes"), TEXT("Returns success, dilated_texture_count, total_dilated_pixels, harmonized_indirect_switches, harmonized_micro_skin_tiling")));
	Lenses.Add(MakeLens(TEXT("audit_skeletal_mesh_lod_pose_parity"), TEXT("Audits SkeletalMesh corrective-bone pose & skin-weight parity across LOD 0..N-1 (detects UE 5.9 MetaHuman breast LOD height drift & stripped clavicle_pec_l/r; PR #15585)"), TEXT("mm drift, sec sample time"), TEXT("LOD_PARITY_INVALID_COMPONENT, LOD_PARITY_NO_AUDITED_BONES, METAHUMAN_BREAST_LOD_POSE_DRIFT, METAHUMAN_BREAST_LOD_WEIGHTS_DROPPED, SKELETAL_LOD_BONE_STRIPPED, SKELETAL_LOD_CORRECTIVE_DRIFT")));
	Lenses.Add(MakeLens(TEXT("auto_fix_meta_human_breast_lod_parity"), TEXT("Stock-UE-5.9 one-call workaround for MetaHuman breast LOD drift (PR #15585): clones local LODSettings preserving clavicle_pec_l/r & latissimus, transfers LOD0 pectoral skin weights to LOD1..N-1, and clamps owner ULODSyncComponent Body mapping <= LOD1"), TEXT("cm transfer radius, LOD indices"), TEXT("Returns success, cloned_local_lod_settings, restored_bones_in_lod_info_count, transferred_skin_weight_vertex_count, patched_lod_sync_mapping")));
	Lenses.Add(MakeLens(TEXT("audit_nanite_assembly_and_shadow_visibility"), TEXT("Audits UStaticMesh/USkeletalMesh/UPrimitiveComponent/AActor/UWorld for UE 5.9 Nanite bugs: negative-scale Nanite Assembly inverted back-faces (PR #15583) and Nanite bOwnerNoSee/bOnlyOwnerSee + bCastHiddenShadow VSM shadow drops (PR #15582)"), TEXT("determinant, counts"), TEXT("NANITE_ASSEMBLY_NEGATIVE_SCALE_INVERTED_WINDING, NANITE_OWNERSHIP_HIDDEN_SHADOW_DROPPED, NANITE_OPTICS_INVALID_TARGET")));
	Lenses.Add(MakeLens(TEXT("run_garment_fit_data_optics"), TEXT("Two-sided 7-zone 3D garment clearance + auto companion Face discovery on headless bodies + 13-point sub-triangle chord poke sampling + tight anterior bust-apex contact cap (GARMENT_BUST_APEX_AIR_BUFFER) + convex-crest bust air-bubble halo / tabletop shelf / underbust & waist folded pouch-lip flaps / hip saddlebag / Flat phantom-cup checks + open collar-rim loop + GarmentStyle presets (fitted|tunic|robe|cape|custom) + 4-panel Tailor's Cutaway PNG"), TEXT("mm signed clearance, deg shelf slope"), TEXT("INVALID_INPUT, GARMENT_NO_EVALUATED_GEOMETRY, GARMENT_FLOATING_AND_POKE_THROUGH, GARMENT_FLOATING_SUPPORT_ZONE, GARMENT_BODY_POKE_THROUGH, GARMENT_TRIANGLE_CHORD_POKE_THROUGH, GARMENT_BUST_APEX_AIR_BUFFER, GARMENT_BUST_AIR_BUBBLE_HALO, GARMENT_UPPER_BUST_TABLETOP_SHELF, CLOTH_BUCKLED_OR_FOLDED, GARMENT_FLAT_MORPH_PHANTOM_CUP_TENTPOLE, GARMENT_SKIRT_LAMPSHADE_BALLOON, PASS")));
	Lenses.Add(MakeLens(TEXT("run_garment_deformer_ablation_optics"), TEXT("Single-call CPU pre-deformer vs live GPU FGPUSkinCache post-deformer ablation diff (covering any UMeshDeformer or FSceneViewExtension with zero manual CVar toggles, priming cold SkinCache automatically, preserving SkinCache via SetForceRenderedLOD, excluding MetaHuman M_Hide/internal Face slots, and dispatching Body+Face strictly before Garment): peak/P95 GPU push (mm), burial-rescue vs air-gap over-push separation, collar/neckline rim bevel over-push (DEFORMER_COLLAR_RIM_OVERPUSH), normal flip/inversion, pre-vs-post poke & bust-apex gap + 4-panel diff PNG"), TEXT("mm push/collar/gap, deg normal flip, counts"), TEXT("DEFORMER_ABLATION_INVALID_INPUT, DEFORMER_ABLATION_UNREADABLE_GEOMETRY, DEFORMER_RESIDUAL_POKE_THROUGH, DEFORMER_SHADING_NORMAL_INVERSION, DEFORMER_EXCESSIVE_GPU_PUSH_OFFSET, DEFORMER_COLLAR_RIM_OVERPUSH, NONE")));
	Lenses.Add(MakeLens(TEXT("run_multi_layer_garment_fit_data_optics"), TEXT("Multi-layer 3D garment clearance measuring an outer garment (coat/bodice/armor) against the union of body + inner garment support components"), TEXT("mm signed clearance"), TEXT("INVALID_INPUT, GARMENT_NO_EVALUATED_GEOMETRY, GARMENT_FLOATING_AND_POKE_THROUGH, GARMENT_FLOATING_SUPPORT_ZONE, GARMENT_BODY_POKE_THROUGH, GARMENT_SKIRT_LAMPSHADE_BALLOON, PASS")));
	Lenses.Add(MakeLens(TEXT("run_cloth_settle_delta_optics"), TEXT("Pre-sim vs post-sim Chaos Cloth collider inflation hover & frozen cloth check + TopOffenders + SummaryJson"), TEXT("mm delta, substeps"), TEXT("INVALID_INPUT, COLLIDER_CAPSULE_INFLATION_HOVER, FROZEN_RIGID_CLOTH_SIM, GARMENT_NO_EVALUATED_GEOMETRY, GARMENT_FLOATING_SUPPORT_ZONE, GARMENT_BODY_POKE_THROUGH, GARMENT_SKIRT_LAMPSHADE_BALLOON, GARMENT_FLOATING_AND_POKE_THROUGH, PASS")));
	Lenses.Add(MakeLens(TEXT("run_contour_and_symmetry_data_optics"), TEXT("Skeleton-anchored intrinsic-frame horizontal cross-section peak/central-ridge/flat-shelf Pass-1 sanity bands (works on headless modular bodies & rotated rigs), localized 8x8 bilateral normal asymmetry patch scan, vertical weight-cliff step, silhouette peaks, true 3D mirrored-surface asymmetry, Face Laplacian lumpiness, translucent depth-proxy merge, TopOffenders, SummaryJson & 512px Face ROI Glossy Matcap strip"), TEXT("cm heights/widths, mm 3D asymmetry/cliff/roughness, deg normal patch"), TEXT("Check pass1_visual_sanity_clean, detected_sanity_anomalies (incl. LOCALIZED_SHADING_NORMAL_ASYMMETRY), max_localized_normal_asymmetry_patch_deg, face3d_mirror_asymmetry_p95_mm, face_laplacian_roughness_p90_mm, bilateral_silhouette_overlap_iou")));
	Lenses.Add(MakeLens(TEXT("audit_mesh_or_garment_topology"), TEXT("Read-only Stage-0 onboarding topology audit on raw USkeletalMesh/UStaticMesh: double walls, unwelded seams, slivers, ClothingAssetFactory collinear-tri pre-flight, read-only USkeleton bone desync, accidental LOD0 reduction, >500 micro-tris/2cm^3 clusters, ChaosClothAsset multi-LOD parity, Delaunay asymmetry, sharp boxy creases, isolated spikes, UV0 collapse, inverted single-sided winding, Nanite/LODs, initial body penetration & open split-body voids"), TEXT("cm edges/thickness, mm penetration, deg dihedral"), TEXT("TOPO_INVALID_TARGET, TOPO_MISSING_MESH_DESCRIPTION, TOPO_COLLAPSED_UV0, TOPO_INVERTED_SINGLE_SIDED_WINDING, TOPO_READONLY_SKELETON_BONE_DESYNC, TOPO_CLOTH_FACTORY_REJECT_DEGENERATE_TRIS, TOPO_ACCIDENTAL_LOD0_REDUCTION, TOPO_EXTREME_MICRO_TRIANGLE_CLUSTER, TOPO_CHAOS_CLOTH_LOD_PARITY_DESYNC, TOPO_ISOLATED_SPIKES, TOPO_BOXY_CREASES, TOPO_OPEN_BODY_SPLIT_VOID, TOPO_INITIAL_PENETRATION, TOPO_SLIVER_TRIANGLES, TOPO_NANITE_ENABLED_ON_SKELMESH, TOPO_UNWELDED_SEAMS, TOPO_DOUBLE_WALLED, TOPO_UNSTRUCTURED_DELAUNAY, TOPO_COARSE_APEX_MESH, TOPO_AGGRESSIVE_LOD_SCREENSIZE")));
	Lenses.Add(MakeLens(TEXT("inspect_asset_topology"), TEXT("Zero-spawn raw asset metadata & fallback-material-slot inspector for USkeletalMesh, UStaticMesh, UGroomAsset, UGeometryCollection & UChaosClothAssetBase"), TEXT("cm bounds, counts, JSON"), TEXT("Check fallback_material_slot_names, valid")));
	Lenses.Add(MakeLens(TEXT("render_asset_diagnostic_views"), TEXT("Zero-spawn 4-view orthographic diagnostic PNG renderer (Front, Right, Back, ThreeQuarter + camera JSON) directly from a raw asset, component, or actor"), TEXT("px resolution, cm ortho width"), TEXT("Returns success + 4 PNG paths")));
	Lenses.Add(MakeLens(TEXT("compare_mesh_to_geometry_cache_optics"), TEXT("Live GPU mesh vs ground-truth UGeometryCache RMSE, P95, Max error (mm) & normal error (deg) for ML Deformer, MorphTarget, LOD bake & Alembic parity (opt-in: auto-activates when GeometryCache plugin is enabled) + TopOffenders + SummaryJson"), TEXT("mm RMSE/Max, deg normal error"), TEXT("GEOCACHE_PLUGIN_NOT_ENABLED, GEOCACHE_INVALID_OR_EMPTY, GEOCACHE_NON_FINITE_VERTICES, GEOCACHE_RMSE_EXCEEDED, GEOCACHE_MAX_ERROR_EXCEEDED")));
	Lenses.Add(MakeLens(TEXT("compare_mesh_surface_deformation_optics"), TEXT("Pre-vs-Post surface deformation diff (denting, muscle bulge, morph sculpt, incl. Dataflow UChaosClothComponent): peak/P95 displacement (mm), area-weighted displaced volume (cm^3), rim normal tilt gain (deg), relative area stretch & anisotropy, G-Buffer Roughness strain delta, translucent depth-proxy merge, folded tris & pinned-border drift (mm) + TopOffenders + SummaryJson"), TEXT("mm displacement/drift, cm^3 volume, deg rim tilt, 0..1 roughness"), TEXT("DEFORM_INVALID_INPUT, WORLD_GRID_FALLBACK_MATERIAL, DEFORM_PINNED_BORDER_DRIFT, DEFORM_FOLDED_TRIANGLES, DEFORM_NO_DISPLACEMENT_DETECTED")));
	Lenses.Add(MakeLens(TEXT("inspect_groom_data_optics"), TEXT("Niagara HairStrands VRAM control points + intrinsic-frame differential close/wide-shot hair passes + pre-tonemap linear HDR specular blowout check (GROOM_HAIR_SPECULAR_BLOWOUT) + translucent visor depth-proxy merge + zero-RBF GlobalInterpolation D3D12 RDG crash guard + cross-mesh GetSourceSkeletalMesh offset + cranium/ear SDF penetration + scalp root detachment + headgear dome/chinstrap/seating/rim-kink/updo-mullet/card-poke checks + TopOffenders + SummaryJson + 4-angle defect-highlighted strip PNG"), TEXT("cm step, mm poke/penetration/offset/compression, 0..1 specular blowout fraction, linear HDR luma"), TEXT("GROOM_PLUGIN_NOT_ENABLED, GROOM_INVALID_COMPONENT, GROOM_GLOBAL_INTERP_ZERO_RBF_RDG_CRASH_HAZARD, GROOM_CROSS_MESH_BINDING_REFPOSE_OFFSET, GROOM_STRANDS_LOD_EXCEEDS_COOKED_CLUSTER_MAXLOD, GROOM_BOUND_ZERO_VISIBLE_PIXELS, GROOM_DISTANCE_LOD_BALD_COLLAPSE, GROOM_HAIR_SPECULAR_BLOWOUT, GROOM_HEADGEAR_CARD_LOD_POKE_DESYNC, GROOM_SCALP_ROOT_DETACHMENT, GROOM_INTERIOR_SKULL_OR_EAR_PENETRATION, GROOM_HEADGEAR_STRAP_INTERPENETRATION, HEADGEAR_FLOATING_OR_MISSCALED, HEADGEAR_OCCLUDES_EYES, HEADGEAR_CRANIUM_OR_EAR_CLIP, GROOM_RIM_SHELF_KINK, GROOM_UPDO_MULLET_DIRECTION_INVERSION, WORLD_GRID_FALLBACK_MATERIAL, GROOM_EXPLODED_STRANDS, GROOM_HEADGEAR_POKE_THROUGH")));
	Lenses.Add(MakeLens(TEXT("audit_groom_card_binding_and_rbf_health"), TEXT("Audits Medium-Quality MetaHuman Hair Cards & Groom Binding RBF health (UE 5.9 Known Issue #1): zero-RBF GlobalInterpolation D3D12 RDG crash hazard across all LODs, collapsed Generated guides via CurveDecimation<=0.01, degenerate/coplanar RBF samples (<4 or <0.5 cm via 3x3 Jacobi eigensolver), and >=16 Card guides bottlenecked onto 1 sim guide"), TEXT("0..1 decimation, cm RBF thickness, sample counts"), TEXT("GROOM_PLUGIN_NOT_ENABLED, GROOM_BINDING_INVALID_COMPONENT, GROOM_GLOBAL_INTERP_ZERO_RBF_RDG_CRASH_HAZARD, GROOM_GENERATED_GUIDES_COLLAPSED_BY_DECIMATION, GROOM_RBF_INSUFFICIENT_OR_COPLANAR_SAMPLES, GROOM_CARDS_SINGLE_GUIDE_BOTTLENECK")));
	Lenses.Add(MakeLens(TEXT("auto_fix_meta_human_medium_groom_card_binding"), TEXT("Stock-UE-5.9 one-call AutoFix for Medium-Quality MetaHuman Hair Cards not following head: restores CurveDecimation>=0.25 & VertexDecimation=1.0 + rebuilds binding (Path 1), or disables GlobalInterpolation on Card/Mesh LODs when HairDescription is stripped (Path 2)"), TEXT("guide & RBF sample counts"), TEXT("Returns success, fixed_group_count, disabled_global_interp_fallback, rebuilt_binding, before_min_sim_guides, after_min_sim_guides, before_min_rbf_samples, after_min_rbf_samples")));
	Lenses.Add(MakeLens(TEXT("audit_groom_gravity_drape_optics"), TEXT("Animated gravity-inversion Groom drape & stand-up recovery audit across upright-settled (UprightSettleWarmupSec) -> head-bowed / all-fours poses (with non-SceneCapture ProcessGuideInterpolation for RBF-bound simulated grooms, Continuous Hair AutoLOD lock, Current->Previous guide buffer mirroring, anim RateScale parity, M_Hide/internal Face exclusion, auto-scaled Panel-4 tip-shift graph, and fail-closed GROOM_GRAVITY_NO_HEAD_PITCH / zero-strand / NaN detection): catches frozen rigid hair refusing to cascade under world -Z gravity (GROOM_GRAVITY_FROZEN_RIGID_LACQUER), dynamic skull/face/neck interior strand penetration (GROOM_DYNAMIC_HEAD_OR_BODY_PENETRATION), post-standup face entanglement (GROOM_STANDUP_RECOVERY_ENTANGLEMENT), exploded/NaN strands, zero valid strands (GROOM_GRAVITY_NO_VALID_STRANDS), and scalp root detachment + 4-panel PNG"), TEXT("cm length, mm tip shift/penetration/root drift, deg pitch, sec warmup, 0..1 ratios"), TEXT("GROOM_PLUGIN_NOT_ENABLED, GROOM_INVALID_COMPONENT, GROOM_GRAVITY_INVALID_INPUT, GROOM_GRAVITY_NO_HEAD_PITCH, GROOM_GRAVITY_NO_VALID_STRANDS, GROOM_GRAVITY_FROZEN_RIGID_LACQUER, GROOM_DYNAMIC_HEAD_OR_BODY_PENETRATION, GROOM_STANDUP_RECOVERY_ENTANGLEMENT, GROOM_EXPLODED_STRANDS, GROOM_SCALP_ROOT_DETACHMENT")));
	Lenses.Add(MakeLens(TEXT("audit_meta_human_face_body_pose_drift"), TEXT("Audits MetaHuman Body vs Face RefSkeleton & live head/neck pose drift + CopyPoseFromMesh / RigLogic reflection wiring (UE 5.9 Known Issue #3; zero RigLogic dep)"), TEXT("mm head/bone shift & neck shear, deg rotation drift"), TEXT("HEAD_POSE_INVALID_COMPONENTS, METAHUMAN_WHOLE_RIG_HEAD_DRIVEN_BY_UNMATCHED_BODY, METAHUMAN_HEAD_BODY_REFSKELETON_MISMATCH, METAHUMAN_FACE_NECK_STRETCH_FROM_BODY_COPY, METAHUMAN_FACE_SPURIOUS_RBF_DRIVER_OFFSET")));
	Lenses.Add(MakeLens(TEXT("auto_fix_meta_human_whole_rig_head_pose"), TEXT("Stock-UE-5.9 static-pose/lookdev workaround for Whole-Rig MetaHuman Head Pose driven by unmatched Body: detaches/re-parents Face off Body matching Body world transform (preserving child Grooms), clears CopyPoseFromMesh main AnimBP, forces InitAnim(true) back to neutral DNA RefPose (note: stops ABP_Face_PostProcess CopyPoseFromMesh body-motion and body-sourced facial curve handoff)"), TEXT("mm before/after head shift & neck shear"), TEXT("Returns success, detached_face_from_body, cleared_copy_pose_main_anim_bp, reinitialized_face_anim, before_head_shift_mm, after_head_shift_mm")));
	Lenses.Add(MakeLens(TEXT("audit_uaf_meta_human_editor_pose"), TEXT("Zero-link reflection audit for UE 5.9 UAF / AnimNext MetaHuman Face deformation on Editor drop (Known Issue #2): bEnableAnimation, UAF UAssetUserData, bHasValidBoneTransform flag, neutral FACIAL_* drift, Body<->Face neck desync, unbound mesh vars, stale /MetaHumanCharacter/Animation/UAF/ override paths & ControlRig RefPose sync"), TEXT("mm face drift & head/neck desync"), TEXT("UAF_METAHUMAN_INVALID_ACTOR, UAF_FACE_INVALID_BONE_TRANSFORM_FLAG, UAF_BODY_INVALID_BONE_TRANSFORM_FLAG, UAF_METAHUMAN_FACE_EDITOR_POSE_DEFORMED, UAF_METAHUMAN_BODY_FACE_NECK_DESYNC, UAF_METAHUMAN_UNBOUND_EDITOR_MESH_VARS, UAF_METAHUMAN_STALE_OVERRIDE_VARIABLES_PATH, UAF_CONTROLRIG_MISSING_REFPOSE_SYNC")));
	Lenses.Add(MakeLens(TEXT("auto_fix_uaf_meta_human_editor_pose"), TEXT("Stock-UE-5.9 one-call AutoFix for UAF MetaHuman Editor pose deformation: finalizes Face & Body bone transforms, aligns Face structural bones to Body while preserving neutral DNA FACIAL_* joints, and safely binds unbound UAF mesh vars via reflection"), TEXT("mm before/after face drift & desync"), TEXT("Returns success, finalized_face_bone_transforms, finalized_body_bone_transforms, aligned_face_structural_bones, bound_uaf_variables")));
	Lenses.Add(MakeLens(TEXT("audit_skeletal_bone_stretch_and_proportions"), TEXT("Compares live evaluated bone-to-parent segment lengths vs RefSkeleton bind lengths to catch ControlRig / Preview stretched or compressed limbs (UE 5.9 Known Issue #4)"), TEXT("length ratio (1.0=bind), cm segment lengths"), TEXT("SKELETAL_BONE_STRETCH_INVALID_COMPONENT, SKELETAL_POSE_BONE_STRETCH_DETECTED, SKELETAL_POSE_BONE_COMPRESSION_DETECTED")));
	Lenses.Add(MakeLens(TEXT("inspect_destructible_data_optics"), TEXT("GeometryCollection intact RootProxy pinhole, depth pop & internal fracture fallback material check"), TEXT("mm pop, cm dispersion"), TEXT("Check success, intact_root_proxy_pinhole_pixels, root_proxy_to_collection_surface_pop_mm, internal_fracture_face_fallback_detected, fallback_material_detected")));
	Lenses.Add(MakeLens(TEXT("run_level_grounding_data_optics"), TEXT("Multi-footprint raycast + software triangle fallback detecting floating, sunk, or unsupported props (trailing optional_world_context defaults to None, resolving from target_actors or active Editor world)"), TEXT("mm gap (+ floating, - sunk), deg slope"), TEXT("Check passed, floating_actor_count, sunk_actor_count, unsupported_actor_count, worst_floating_gap_mm, worst_sunk_depth_mm, worst_actor_name")));
	Lenses.Add(MakeLens(TEXT("run_locomotion_vat_data_optics"), TEXT("Per-foot planted stance skate (foot_l/foot_r bones or L/R clusters), frozen motion & skinning/VAT spikes"), TEXT("cm disp, mm jump, cm/s foot slide"), TEXT("SKINNING_OR_VAT_SPIKE_EXPLOSION, FROZEN_LOCOMOTION_OR_VAT, FOOT_SKATE_SLIP")));
	Lenses.Add(MakeLens(TEXT("run_lumen_lookdev_data_optics"), TEXT("4-angle polar-included orbit (0/120/240 deg + Overhead -65 deg) HDR NaN fireflies, coal/snow albedo traps, HDR clipping, grazing Fresnel glare, normal-vs-depth reflection black spots (UE-350323: NegativeNoVRatio & SubGeometricReflectionBlackSpotRatio), optional crushed-shadow darkening bound, and nearby unlit/image-plane backdrop CastShadow/DFAO audit (UE 5.9 Known Issue #5)"), TEXT("0..1 ratios, EV dynamic range, backdrop count"), TEXT("LUMEN_CAPTURE_FAILED, LUMEN_NO_FOREGROUND_PIXELS, LUMEN_NAN_OR_INF_FIREFLIES, WORLD_GRID_FALLBACK_MATERIAL, LOOKDEV_UNLIT_BACKDROP_CASTS_SHADOW, LOOKDEV_UNLIT_BACKDROP_IN_DISTANCE_FIELD, LUMEN_CRUSHED_SHADOWS_DARKENING, LUMEN_REFLECTION_NEGATIVE_NOV_NAN_RISK, LUMEN_REFLECTION_SUBGEOMETRIC_BLACK_SPOTS, LUMEN_GRAZING_FRESNEL_GLARE, LUMEN_HDR_HIGHLIGHT_CLIPPING, LUMEN_COAL_ALBEDO_TRAP, LUMEN_SNOW_ALBEDO_TRAP")));
	Lenses.Add(MakeLens(TEXT("audit_lumen_and_ray_tracing_scene_hazards"), TEXT("Scene-wide Light Director / Lumen / VSM / Local Exposure / HWRT / Classic RT Shadows / DFAO / HZB / Groom RDG / Material-Usage hazard audit (works under GPU & -NullRHI, zero extra UE plugin deps): UE-313528 Nanite CPD Card Sharing, HWRT masked refraction phantom ray / 2x sky, Classic RT capsule SourceLength leak, UE-347428 masked Landscape VertexMask=0, Niagara HWRT MeshCards aliasing, unlit/floating-text shadow casters, UE-328823 Nanite Skinned Rigid VSM thrash, UE-384626 Non-Nanite VSM ghost shadows, UE-351204 distant PointLight VSM thrash, UE-327117 Local Exposure PreExposure swings, UE-263190 HWRT TextureCubeArray Sample opcode error, UE-238815 WaterBody static shadows, UE-261854 Non-Lumen DFAO velocity UV offset, UE-347709/UE-347065 HZB occlusion flush/stereo culling, zero-RBF GlobalInterpolation Groom D3D12 RDG crash, Skinned-Nanite+Masked+Morph RHIThread crash, dynamic masked follower HWRT SBT crash, read-only GetUsageByFlag missing EMaterialUsage, and VSM <5mm conformal follower self-shadow diamonds"), TEXT("counts, lists, recommended actions"), TEXT("LUMEN_HAZARDS_INVALID_TARGET, LUMEN_CARD_SHARING_CPD_COLLISION, LUMEN_HWRT_MASKED_REFRACTION_PHANTOM_RAY_RISK, RT_SHADOWS_CAPSULE_SOURCE_LENGTH_LEAK_RISK, LUMEN_HWRT_MASKED_LANDSCAPE_SHADOW_BLOCK, LUMEN_DYNAMIC_RT_NIAGARA_MESHCARDS_ALIAS_RISK, LOOKDEV_UNLIT_BACKDROP_CASTS_SHADOW, LOOKDEV_UNLIT_BACKDROP_IN_DISTANCE_FIELD, FLOATING_DEBUG_TEXT_OR_WIDGET_CASTS_SHADOW, VSM_NANITE_SKINNED_RIGID_INVALIDATION_RISK, VSM_NONNANITE_UNREFERENCED_GHOST_SHADOW_RISK, VSM_DISTANT_POINT_LIGHT_CACHE_THRASH_RISK, VSM_CONFORMAL_FOLLOWER_SELF_SHADOW_DIAMOND_RISK, LOCAL_EXPOSURE_PREEXPOSURE_SWING_RISK, HWRT_TEXTURE_CUBE_ARRAY_SAMPLE_OPCODE_ERROR, HWRT_SKINNED_NANITE_MASKED_MORPHTARGET_CRASH_RISK, HWRT_DYNAMIC_MASKED_FOLLOWER_SBT_RISK, MATERIAL_MISSING_REQUIRED_USAGE_FLAG, WATER_BODY_STATIC_SHADOW_BAKE_RISK, DFAO_HISTORY_VELOCITY_UV_OFFSET_RISK, HZB_OCCLUSION_FLUSH_OR_STEREO_RISK, GROOM_GLOBAL_INTERP_ZERO_RBF_RDG_CRASH_HAZARD")));
	Lenses.Add(MakeLens(TEXT("auto_fix_lumen_card_sharing_for_custom_primitive_data"), TEXT("Stock-UE-5.9 one-call AutoFix for UE-313528 (Nanite Custom Primitive Data Lumen Card Sharing collisions): injects an idempotent zero-shader-cost disconnected ActorPositionWS node into offending user materials (dead-code-eliminated by HLSL compiler while disabling card sharing ONLY for CPD materials), or toggles r.LumenScene.SurfaceCache.DetectCardSharingCompatibility=0 when use_global_cvar_fallback=True"), TEXT("before/after collision counts, fixed materials"), TEXT("Returns success, before_collision_count, after_collision_count, fixed_material_count, skipped_read_only_engine_material_count")));
	Lenses.Add(MakeLens(TEXT("run_umg_hud_png_data_optics"), TEXT("Ultrawide 32:9 centered 16:9 safe-zone, Snow/Dungeon WCAG, local internal panel-vs-text WCAG p10 & hover jitter"), TEXT("px shift, 0..1 leak ratio, WCAG ratio"), TEXT("HUD_PNG_LOAD_FAILED, HUD_HOVER_PNG_LOAD_FAILED, HUD_HOVER_DIMENSION_MISMATCH, HUD_INVALID_BUFFER, HUD_EMPTY_TRANSPARENT_CANVAS, ULTRAWIDE_OUTER_WING_SAFEZONE_LEAK, HUD_HOVER_LAYOUT_JITTER, HUD_LOW_INTERNAL_TEXT_CONTRAST, HUD_LOW_WCAG_CONTRAST")));
	Lenses.Add(MakeLens(TEXT("run_umg_widget_data_optics"), TEXT("Live offscreen FWidgetRenderer capture of any UWidget (UUserWidget, UCanvasPanel, UBorder, etc.) -> full UMG/HUD optics check (requires hardware RHI + initialized Slate), plus Organization: names the widgets that make the screen hard to read or search (long, wordy, ragged or hidden lists, small/cut-off/overlapping text, crowding, focus order) with a rough time to find an item"), TEXT("px width/height, WCAG ratio"), TEXT("HUD_NULL_WIDGET, HUD_REQUIRES_HARDWARE_RHI, HUD_REQUIRES_SLATE_APPLICATION, HUD_RENDER_TARGET_FAILED, HUD_READBACK_FAILED, HUD_INVALID_BUFFER, HUD_EMPTY_TRANSPARENT_CANVAS, ULTRAWIDE_OUTER_WING_SAFEZONE_LEAK, HUD_LOW_INTERNAL_TEXT_CONTRAST, HUD_LOW_SHAPE_CONTRAST, HUD_LOW_WCAG_CONTRAST, HUD_POORLY_ORGANIZED")));
	Lenses.Add(MakeLens(TEXT("compare_umg_widget_data_optics"), TEXT("What changed between two screens judged by run_umg_widget_data_optics (organization.json_path of each): widgets that appeared, disappeared, changed text, moved or scrolled, list rows and find times, findings fixed/new/remaining. For checking a click in a script, or comparing two versions of a screen"), TEXT("px moved, scroll units, s to find an item"), TEXT("Returns valid, changed, appeared, disappeared, text_changed, moved, scrolled, lists, fixed_findings, new_findings")));
	Lenses.Add(MakeLens(TEXT("run_hud_cover_data_optics"), TEXT("In a running game: share of the screen the HUD covers, and which given or tagged actors sit behind HUD panels in the player's view, with the panel's name"), TEXT("0..1 share covered, px"), TEXT("HUD_COVER_NO_VIEW, HUD_COVER_NO_ACTORS, HUD_COVERS_ACTOR")));
	Lenses.Add(MakeLens(TEXT("run_scene_label_data_optics"), TEXT("Readability of text placed in the 3D world (text render components, world-space widgets) from the player's view or a camera actor, sampled over a few seconds of play and reported at its worst: letter height, contrast with what is behind it, share hidden by objects and by which, overlap with other labels, share behind the HUD"), TEXT("px letter height at 1080p, WCAG ratio, 0..1 shares"), TEXT("LABEL_TOO_SMALL, LABEL_LOW_CONTRAST, LABEL_HIDDEN_BY_OBJECT, LABELS_OVERLAP, LABEL_BEHIND_HUD, LABELS_NONE_FOUND, LABELS_NONE_ON_SCREEN, LABELS_NO_VIEW, LABELS_INVALID_WORLD, LABELS_REQUIRES_HARDWARE_RHI, PLAY_STOPPED_EARLY")));
	Lenses.Add(MakeLens(TEXT("run_niagara_vfx_data_optics"), TEXT("Differential HDR VFX visible vs hidden audit (NaN shader explosions, bounds blowouts, dead emitters, bloom)"), TEXT("cm bounds, linear HDR lum"), TEXT("VFX_CAPTURE_FAILED, VFX_NAN_OR_INF_SHADER_EXPLOSION, VFX_BOUNDS_EXPLOSION, VFX_INVISIBLE_OR_DEAD_EMITTER, VFX_HDR_BLOOM_BLOWOUT, VFX_NIAGARA_DISABLED_IN_COMMANDLET")));
	Lenses.Add(MakeLens(TEXT("run_frame_performance_data_optics"), TEXT("Deterministic frame performance & frame-drop metrology across PIE, Editor viewport, and headless -RenderOffscreen (clean -NullRHI CPU/inventory fallback): unclamped Frame/Game/Render/RHI/GPU timings, hierarchical UE 5.9 ProfileGPU inclusive & exclusive self-time pass trees + per-instance MaxSingleDispatchMs skew, hidden unsuspended cloth leak scan, active ISceneViewExtension & ticking-actor/GameThread attribution, 180-deg empty-sky frustum-cull probe, opt-in reversible subsystem & per-actor ablation, and 4-panel Perf Optics strip PNG"), TEXT("ms frame/thread/GPU, FPS, 0..100% dominance, 0..1 hotspots, MB memory"), TEXT("PERF_INVALID_WORLD, PERF_GPU_FRAME_BUDGET_EXCEEDED, PERF_GAME_THREAD_BOUND, PERF_RENDER_THREAD_BOUND, PERF_FRAME_HITCH_SPIKE, PERF_SINGLE_PASS_DOMINANCE, PERF_OFFSCREEN_ACTOR_COST_LEAK, PERF_HIDDEN_COMPONENT_SIMULATION_LEAK, PERF_UNFRUSTUM_CULLED_COMPUTE_DISPATCH, PERF_TEXTURE_STREAMING_OVER_BUDGET, PERF_SHADER_COMPLEXITY_HOTSPOT, PERF_QUAD_OVERDRAW_HOTSPOT, PERF_PSO_COMPILES_PENDING")));
	Lenses.Add(MakeLens(TEXT("compare_frame_performance_optics"), TEXT("Wave-to-wave before/after comparison of two RunFramePerformanceDataOptics JSON reports (file paths or inline JSON), returning speedup factor, frame/GPU/draw/deformer deltas, top improved/regressed GPU self-time passes, and regression flag"), TEXT("ms deltas, speedup ratio, counts"), TEXT("Returns valid, regressed, speedup_factor, top_improved_passes, top_regressed_passes")));
	Lenses.Add(MakeLens(TEXT("run_component_visibility_performance_delta_optics"), TEXT("Single-call reversible A/B performance delta gate for a specific outfit/garment/hero UPrimitiveComponent: compares Visible+Active vs Hidden+ClothSuspended (plus automatic MeshDeformer-only and ChaosCloth-sim-only sub-bucket isolation and untruncated multi-frame median ProfileGPU pass diffs), attributing FPS drops to MeshDeformer vs ClothGpuOrPostDeformer (FSceneViewExtension/SkinCache/post-cloth GPU compute) vs ChaosClothCpu (GameThread) vs RayTracing vs Shadow vs ShaderOrGeometry vs GameThreadHelper; also turns the camera away to measure what the component still costs while not visible (OffFrustumCostBucket)"), TEXT("ms frame/GPU/GameThread/RenderThread/SceneExt/off-frustum deltas, FPS drop, draw/prim/sample counts"), TEXT("PERF_COMPONENT_INVALID_TARGET, PERF_COMPONENT_FRAME_COST_EXCEEDED, PERF_COMPONENT_GPU_COST_EXCEEDED, PERF_COMPONENT_GAMETHREAD_COST_EXCEEDED, PERF_COMPONENT_FPS_FLOOR_BREACHED, PERF_COMPONENT_OFFSCREEN_EQUIPPED_COST_LEAK")));
	Lenses.Add(MakeLens(TEXT("audit_skeletal_skin_weights_and_deformation_stages"), TEXT("3-Stage Deformation Attribution (Stage A RestPose vs Stage B PosedLBS via live/anim/synthetic stress poses ArmsDown_Idle/ArmsOverhead/Stride vs Stage C LiveGPU/Cloth/Deformer VRAM) + cross-region skin-weight contamination + posed co-weighted parent/child helper bone scale buckling + pure-C++ 4-panel orthographic diagnostic strip PNG"), TEXT("0..1 weights, stretch/scale ratio, deg creases, cm centroids"), TEXT("SKIN_WEIGHT_INVALID_TARGET, SKIN_WEIGHT_UNREADABLE_DATA, STAGE_A_REST_POSE_DEFECT, SKIN_WEIGHT_UNNORMALIZED_OR_ZERO, SKIN_WEIGHT_CROSS_REGION_LEAK, SKIN_WEIGHT_HELPER_BONE_SCALE_BUCKLE, STAGE_B_LBS_FOLD_OR_STRETCH_SPIKE, STAGE_C_SIM_OR_DEFORMER_FOLD_OR_STRETCH_SPIKE")));
	Lenses.Add(MakeLens(TEXT("audit_physics_asset_colliders"), TEXT("3D UPhysicsAsset collider-vs-skin (incl. active MorphTargets & live GPU SkinCache VRAM) & motion envelope audit across Sphere/Sphyl/TaperedCapsule (exact UE 5.9 FTaperedCapsule guillotine check)/Box/Convex primitives (+ optional companion PA & Frame-0 garment traps): detects oversized protruding capsules, uncovered skin gaps, longitudinal step cliffs, stacked duplicate overlaps, mid-air motion protrusion, collider centers outside rest garments, cross-bone pinch valleys, distal arm/hand capsules trapped inside garment cones, and anterior-medial sternum concavity bridges exposed above a low-cut garment's open 3D neckline aperture (COLLIDER_STERNUM_BRIDGE_EXPOSED_ABOVE_APERTURE) + pure-C++ 4-panel orthographic strip PNG"), TEXT("mm protrusion/uncovered/step/midair/bridge-above-aperture, cm thickness/locations/aperture Z, sec time"), TEXT("PHYSICS_ASSET_INVALID_TARGET, PHYSICS_ASSET_MISSING, PHYSICS_ASSET_EMPTY, PHYSICS_ASSET_UNREADABLE_MESH, PHYSICS_ASSET_UNREADABLE_ANIMATION, COLLIDER_TAPERED_CAPSULE_GUILLOTINE_TRUNCATION, COLLIDER_CENTER_OUTSIDE_REST_GARMENT_NORMAL_FLIP, COLLIDER_CROSS_BONE_PINCH_TRAP, COLLIDER_TRAPPED_INSIDE_GARMENT_AT_FRAME0, COLLIDER_STERNUM_BRIDGE_EXPOSED_ABOVE_APERTURE, COLLIDER_SKIN_OVERSHOOT_BULGE, COLLIDER_UNCOVERED_LIMB_GAP, COLLIDER_LONGITUDINAL_STEP_CLIFF, COLLIDER_DUPLICATE_OVERLAP, COLLIDER_MIDAIR_PROTRUSION_IN_MOTION")));
	Lenses.Add(MakeLens(TEXT("audit_silhouette_and_trim_fidelity"), TEXT("Vertical outer silhouette continuity (R_left(Z), R_right(Z), Y_front(Z), Y_back(Z)) + asymmetric one-sided lateral wing/spike outlier scan + opening/trim/armhole/hem rim loop audit across BOTH single-walled 1-manifold borders AND watertight double-walled 155..180 deg fold rims (incl. 1D rim sawtooth/V-notch jaggedness) + pure-C++ 4-panel strip PNG"), TEXT("mm shelf/ripple/snag/wing/sawtooth, cm widths/heights, deg curl, 0..1 drift"), TEXT("SILHOUETTE_INVALID_TARGET, SILHOUETTE_UNREADABLE_MESH, SILHOUETTE_UNREADABLE_REFERENCE, SILHOUETTE_SLOPE_REVERSAL_SHELF, SILHOUETTE_ASYMMETRIC_WING_OR_SPIKE, SILHOUETTE_LIMB_RIPPLE_OSCILLATION, TRIM_OPENING_WIDTH_DRIFT_OR_CROSSOVER, TRIM_SAWTOOTH_OR_V_NOTCH_JAGGEDNESS, HEM_LEVELNESS_OR_SNAG_ARCH")));
	Lenses.Add(MakeLens(TEXT("audit_cloth_solver_and_sub_cloth_slip"), TEXT("Compiled UClothingAssetCommon & UE 5.9 Dataflow UChaosClothComponent weight-map, Geodesic/Euclidean tether graph, FPBDStiffness (1000^x-1)/999 exponential stiffness dead-zone, BoneData soft-body/pectoral-RBF sway contamination, FMeshToMeshVertData (ClothMappingDataLODs), zero-link reflected ChaosClothConfig & SharedSimConfig, UE 5.9 AddClothCollisionSource dynamic-bone zero-substep-interp & runtime skin-overshoot audit, low-FPS fixed-substep tunneling risk, AND live stepped FClothSimulData / Dataflow self-fold gash, and decoupled tangential slip audit + pure-C++ 3-panel strip PNG"), TEXT("0..1 ratios & effective stiffness, deg crease, mm drift/sway/overshoot, cm substep travel"), TEXT("CLOTH_SOLVER_INVALID_TARGET, CLOTH_SOLVER_NO_CLOTH_DATA, CLOTH_SOLVER_UNREADABLE_ANIMATION, CLOTH_CAUSTIC_MESH_TO_MESH_BARYCENTRICS, CLOTH_MAPPING_INVERTED_SIM_NORMAL_SIGN, CLOTH_POST_BIND_REST_TO_PROXY_DRIFT, CLOTH_MAPPING_UNWELDED_SEAM_TEAR_RISK, CLOTH_MAPPING_ISOLATED_STATIC_PIN_PUCKER, CLOTH_MAPPING_ABRUPT_KINEMATIC_TRANSITION_CLIFF, CLOTH_HIDDEN_COMPONENT_SIMULATING_LEAK, CLOTH_UNPROXIED_HIGH_POLY_SIM_MESH, CLOTH_EXP_STIFFNESS_DEAD_ZONE, CLOTH_ANIM_DRIVE_BONE_SWAY_CONTAMINATION, CLOTH_SELF_COLLISION_DISABLED_ON_FREE_SKIRT, CLOTH_EXTERNAL_COLLIDER_NO_SUBSTEP_INTERP, CLOTH_FIXED_SUBSTEPS_LOW_FPS_TUNNEL_RISK, CLOTH_TETHER_ANCHORED_TO_LIMB, CLOTH_DOUBLE_WALL_PIN_DESYNC, CLOTH_ZERO_SLACK_OVER_DYNAMIC_TISSUE, CLOTH_SELF_FOLD_GASH_OR_HEM_CURL, CLOTH_SUBCLOTH_SLIP_GLUED")));
	Lenses.Add(MakeLens(TEXT("run_drape_and_layering_data_optics"), TEXT("Woven garment drape, two-sided sternum bridge (vacuum cleft < 0.25 AND outward convex bow > 1.04 / +3.0 mm), unbelted underbust drape-lip departure angle, sub-apex flat overextension wedges & break-off corners (SUB_APEX_FLAT_WEDGE_OVEREXTENSION), dynamic animation drape-point tracking (STATIC_DRAPE_POINT_PINNED_TO_SPINE), multi-phase walking/standing anterior waist/abdomen pouch buckle & lower fold-lip overhang, cloth pulled in between the legs (three heights down the thigh, every stride), azimuthal gore-flute convexity, rigid-bodice-subtracted 120 Hz walk-cycle Medieval Sway (catching BOTH glued bodice drag AND dead/frozen mid-air bust pockets), translucent depth-proxy merge, and cinch-belt waist hoop flushness/poke + TopOffenders + SummaryJson + 4-panel Polar Slice & Sagittal Cutaway PNG"), TEXT("mm concavity/bow/sub-apex overextension/waist pouch/sway/local relief/cinch gap, 0..1+ span/tracking/convexity/drag ratios, deg lip/break/facet"), TEXT("DRAPE_INVALID_INPUT, DRAPE_COMPONENT_DESTROYED, GARMENT_BODY_POKE_THROUGH, CINCH_INNER_POKE_THROUGH, CINCH_FLOATING_BAND, CLOTH_PULLED_BETWEEN_LEGS, WOVEN_BUST_VACUUM_CLEFT, STERNUM_BRIDGE_OUTWARD_BOW, UNBELTED_IMF_SHRINK_WRAP, CLOTH_BUCKLED_OR_FOLDED, SUB_APEX_FLAT_WEDGE_OVEREXTENSION, STATIC_DRAPE_POINT_PINNED_TO_SPINE, BODICE_LATERAL_SWAY_GLUE, CLOTH_NOT_MOVING_FREELY")));
	Lenses.Add(MakeLens(TEXT("audit_anatomical_cross_sections_and_continuum_optics"), TEXT("Skeleton-anchored exact 3D triangle-plane arm-free horizontal torso loops + double-valued overhang sagittal meridian chains (tucked IMF overhangs invisible to front depth buffers, works on headless modular bodies) + clinical Upper-Pole fraction UP/(UP+LP) & upper-pole shelf bulge (optional MORPH_UPPER_POLE_IMPLANT_SHELF_RATIO gate), caliper base footprint width (cm), lateral sidewinder reach ratio, per-breast mL volumes + single-session MorphTarget continuum enclosed mL prism volume monotonicity sweep + TopOffenders + SummaryJson + pure-C++ 4-panel scientific cross-section overlay PNG"), TEXT("deg splay/kink/beak/IMF corner, mm bottom plank/dent/upper-pole shelf bulge, cm overhang/elevation/base footprint width, 0..1 UP:LP & flatness, mL==cm^3 total/left/right/mean-single volume"), TEXT("MORPH_OPTICS_INVALID_TARGET, MORPH_OPTICS_NO_TORSO_CONTOUR, MORPH_EXCESSIVE_LATERAL_APEX_SPLAY, MORPH_FLAT_HORIZONTAL_UNDERSIDE_PLANK, MORPH_UPPER_PECTORAL_C1_SLOPE_KINK, MORPH_UPPER_POLE_IMPLANT_SHELF_RATIO, MORPH_SAGITTAL_SKI_RAMP_BEAK, MORPH_INTRA_MOUND_CONCAVE_SADDLE_DENT, MORPH_PERIPHERAL_SIDE_CURVE_DEFLATION, MORPH_TORPEDO_FLAT_SIDE_WALLS, MORPH_CONTINUUM_VOLUME_NON_MONOTONIC")));
	Lenses.Add(MakeLens(TEXT("describe_morph_shape"), TEXT("Describes what morph targets do to any surface in numbers and sentences, without rendering: volume, reach, highest point and middle of the form against an optional marker, level and upright outlines in words, edge and inner shelves, bumps, sharp bends and creases, pinched faces, fold ends, skin that joins a pair, growth between sizes, and changes from an earlier mesh. Read description first; notes say what to expect where and are not a pass or fail"), TEXT("cm, mL, deg, mm bumps/hollows, 0..1 shares"), TEXT("Notes: SHAPE_EDGE_OUTLINE, SHAPE_INNER_LEDGE, SHAPE_MARKER_OFF_TOP, SHAPE_MASS_OFF_MARKER, SHAPE_SECOND_CORNER, SHAPE_RIDGE, SHAPE_HOLLOW, SHAPE_LOCAL_BUMP, SHAPE_STRAIGHT_EDGE, SHAPE_SECOND_LEVEL, SHAPE_TALL, SHAPE_SHARP_BEND, SHAPE_BRIDGE, SHAPE_FOLD_WRAP, SHAPE_SHARP_CREASE, SHAPE_FOLDED_SKIN, SHAPE_GROWTH_OUT_OF_ORDER. Failures: SHAPE_INVALID_TARGET, SHAPE_NO_TIERS, SHAPE_TOPOLOGY_MISMATCH, SHAPE_MARKER_NOT_FOUND, SHAPE_NOTHING_MOVES, MORPH_OPTICS_DISABLED")));
	Lenses.Add(MakeLens(TEXT("audit_anatomical_pose_delta_optics"), TEXT("Same-woman / same-character 1G pose-delta biomechanics ruler (Neutral -> ArmsOverhead or ForwardLean): aligns paired 3D scans (two UStaticMesh/USkeletalMesh) OR live rigged characters (animation peak or synthetic 140-deg arm raise) into an invariant ribcage-local frame to measure torso-local apex lift (+ upward mm), anterior gravity pendulation (+ forward mm), lateral shift (mm), IMF vertical shift (mm), upper-pole fascia stretch ratio, and bilateral L/R symmetry + TopOffenders + SummaryJson + 4-panel Neutral-vs-Posed overlay PNG"), TEXT("mm apex lift/pendulation/lateral/total shift/IMF shift/asymmetry, deg arm raise & torso pitch deltas, ratio upper-pole stretch"), TEXT("POSE_DELTA_INVALID_INPUT, POSE_DELTA_UNREADABLE_GEOMETRY, POSE_DELTA_FROZEN_RIGID_TISSUE, POSE_DELTA_EXCESSIVE_TISSUE_EXPLOSION, POSE_DELTA_BILATERAL_ASYMMETRY, MORPH_OPTICS_DISABLED")));
	Lenses.Add(MakeLens(TEXT("audit_character_bare_skin_and_texture_purity"), TEXT("5-zone skeleton-derived intrinsic-frame bare-skin texture & G-Buffer purity audit (UpperChestShoulders, UnderbustMidriff, PelvisGroinGlutes, UpperThighs, MidBack): catches baked MetaHuman grey underwear albedo, baked tank-top/bra/waistband normal & SRMF roughness impressions along smooth mesh horizons, active Underwear_Mask / Use Body Hider parameters, and localized 8x8 normal stucco hotspots + TopOffenders + SummaryJson + 4-panel PNG"), TEXT("0..1 HSV chroma/roughness/RGB delta, deg horizon normal step & stucco roughness"), TEXT("BARE_SKIN_INVALID_TARGET, WORLD_GRID_FALLBACK_MATERIAL, SKIN_ACTIVE_UNDERWEAR_MASK_OR_BODY_HIDER, SKIN_BAKED_GREY_UNDERWEAR_ALBEDO, SKIN_BAKED_GARMENT_NORMAL_OR_ROUGHNESS_IMPRESSION, SKIN_LOCALIZED_NORMAL_STUCCO_HOTSPOT")));
	Lenses.Add(MakeLens(TEXT("run_transitional_garment_conformity_optics"), TEXT("Dual-state (State A <-> State B) skin-tight garment / body-glove macro conformity (with signed-winding interior confirmation & skeleton-anchored ROI) & Panel-4 Digital Sheer X-Ray cutaway (renders opaque fabric semi-translucently over underlying body clay): radial slack-wedge bunching, tip air-pockets & medial ledges, bottle-cap plateaus, <4-edge origami faceting, >75-deg vacuum-button base undercuts, unrotated LBS shading normals, cross-LOD MorphLODModels survival, and BaseColor pigment-to-sulcus drift + TopOffenders + SummaryJson"), TEXT("mm relief/slack/air-gap/pigment drift, cm radius, deg ledge/undercut/slope/normal tilt, 0..1 plateau/tilt ratios"), TEXT("CONFORM_INVALID_INPUT, CONFORM_RADIAL_SLACK_WEDGE_BUNCHING, CONFORM_APEX_TIP_AIR_POCKET_OR_LEDGE, CONFORM_BOTTLE_CAP_CROWN_PLATEAU, CONFORM_COARSE_ORIGAMI_APEX_FACETING, CONFORM_VACUUM_BUTTON_BASE_UNDERCUT, CONFORM_UNROTATED_SHADING_NORMALS, CONFORM_MORPH_LOD_REMAP_COLLAPSE, CONFORM_PIGMENT_TO_SULCUS_DRIFT")));
	Lenses.Add(MakeLens(TEXT("audit_dressed_protrusion_and_anatomy_preservation"), TEXT("Dual-state (Warm/Relaxed <-> Vasoconstriction/Erect) bare-body anatomy preservation & fabric-resistance-scaled soft cloth printing audit underneath a dressed garment (toggles MorphTargets or reflected ActorComponent float/bool properties/setters and restores on exit): catches illegal bare-body anatomy suppression under non-rigid garments (GARMENT_ILLEGAL_BARE_BODY_ANATOMY_SUPPRESSION), unresponsive thin/sheer cloth printing (GARMENT_NIPPLE_PRINTING_UNRESPONSIVE), and erect apex poke-through (GARMENT_PROTRUSION_POKE_THROUGH) + Digital Sheer X-Ray 4-panel PNG"), TEXT("mm relief/printing/clearance, cm focus, deg normal tilt, 0..1 resistance"), TEXT("PROTRUSION_INVALID_INPUT, PROTRUSION_UNREADABLE_GEOMETRY, GARMENT_ILLEGAL_BARE_BODY_ANATOMY_SUPPRESSION, GARMENT_NIPPLE_PRINTING_UNRESPONSIVE, GARMENT_PROTRUSION_POKE_THROUGH, BODY_GLOVE_DISABLED")));
	Lenses.Add(MakeLens(TEXT("audit_anim_blueprint_and_corrective_pipeline_optics"), TEXT("Zero-link reflection audit of AnimScriptInstance, PostProcessAnimInstance, and FAnimNode_CustomProperty / FAnimNode_LinkedAnimGraph sub-instances: catches UE 5.9 CDO zero-pin clobbering, PostProcess USkeleton mismatches, EBoneTranslationRetargetingMode::Skeleton corrective translation starvation, dead RBF/UPoseAsset correctives in a synthetic limb ROM sweep, twist-bone counter-rotation creases, and downward shoulder-girdle clavicle plunge ('giraffe neck' at 1.00x neck bone length) + 4-panel PNG"), TEXT("deg twist jump, mm girdle plunge/pec skew/ROM disp, ratios"), TEXT("ANIM_PIPELINE_INVALID_TARGET, ANIM_POSTPROCESS_SKELETON_MISMATCH, ANIM_LINKED_GRAPH_CDO_ZERO_PIN_CLOBBER, ANIM_SKELETON_RETARGET_STARVES_CORRECTIVE_TRANSLATION, ANIM_CORRECTIVE_RBF_OR_POSE_DEAD_IN_ROM, ANIM_TWIST_BONE_COUNTER_ROTATION_COLLAPSE, ANIM_SHOULDER_GIRDLE_PLUNGE_OR_PEC_SKEW")));
	Lenses.Add(MakeLens(TEXT("audit_intra_mesh_collision_and_tissue_dynamics_optics"), TEXT("Partitions a single monolithic USkinnedMeshComponent (incl. UE 5.9 Dataflow UChaosClothComponent) into Core Body Hull, Auxiliary Dangling Bone-Chains (ribbons/sashes/tails), Embedded Cloth Sections, and Paired Double-Wall Shells to catch intra-component stabs & live inner-lining bleed, plus runs a 120 Hz soft-tissue temporal sweep measuring excursion-to-rest-relief, damping ratio zeta, respiratory heave, core-vs-periphery blister shear, and flush panel flapping + TopOffenders + SummaryJson + 4-panel PNG"), TEXT("mm penetration/bleed/excursion/relief/flap, ratios, deg blister shear, Hz heave"), TEXT("INTRAMESH_INVALID_TARGET, INTRAMESH_UNREADABLE_MESH, INTRAMESH_AUX_CHAIN_BODY_PENETRATION, INTRAMESH_EMBEDDED_CLOTH_BODY_PENETRATION, INTRAMESH_DOUBLE_WALL_INNER_LINING_BLEED, TISSUE_EXCURSION_EXCEEDS_ANATOMICAL_RELIEF, TISSUE_UNDERDAMPED_OSCILLATION_JIGGLE, TISSUE_BLISTER_SHEAR_CORE_DECOHESION, TISSUE_FLUSH_PANEL_FLAPPING")));
	Lenses.Add(MakeLens(TEXT("audit_pie_lifecycle_and_package_sync_optics"), TEXT("Pre-PIE / live-PIE package & lifecycle hygiene audit: dirty unsaved /Game/ packages, stale cached .png/.json verification artifacts older than modified on-disk .uasset timestamps, non-idempotent double-rigging accumulation (duplicate pp_* bones/morphs/components), modular follower missing LeaderPoseComponent or inverted tick order, and AController IgnoreLookInput / IgnoreMoveInput counter leaks + SummaryJson"), TEXT("counts, package/file/component/controller lists"), TEXT("PIE_SYNC_INVALID_WORLD_OR_TARGET, PIE_DIRTY_UNSAVED_GAME_PACKAGES, PIE_STALE_VERIFICATION_ARTIFACTS, PIE_NON_IDEMPOTENT_DUPLICATE_RIG_ARTIFACTS, PIE_FOLLOWER_MISSING_LEADER_POSE_SYNC, PIE_CONTROLLER_INPUT_LOCK_LEAK")));
	Lenses.Add(MakeLens(TEXT("run_morph_expansion_cloth_transient_optics"), TEXT("Dynamic MorphTarget volume expansion (e.g. 360 mL -> 1450 mL bust scaling, muscle flex, heavy-build morphs) vs Chaos Cloth (legacy UClothingAssetCommon & UE 5.9 Dataflow UChaosClothComponent) MaxDistance sphere-center volcano-crater inversion, 3D meridian over-apex TetherScale choke, per-substep collider-ramp anti-tunneling speed vs 0.90*CollisionThickness, and 120 Hz two-stage live transient simulation (83 ms early morph-snap lag poke + 1.2 s settled crater/poke) + pure-C++ 4-panel strip PNG"), TEXT("mm expansion/shortfall/poke, cm thickness/recommended MaxDistance/substep travel, >=1.0 arc & tether ratios, sec durations"), TEXT("CLOTH_MORPH_INVALID_INPUT, CLOTH_MORPH_NO_CLOTH_DATA, CLOTH_MAXDISTANCE_BEHIND_EXPANDED_COLLIDER_CENTER, CLOTH_MAXDISTANCE_CHOKES_MORPH_EXPANSION, CLOTH_TETHER_CHOKES_MORPH_EXPANSION, CLOTH_COLLIDER_RAMP_TUNNELING_SPEED, CLOTH_MORPH_TRANSIENT_EARLY_POKE, CLOTH_MORPH_SETTLED_POKE_OR_CRATER, CLOTH_MORPH_DISABLED")));
	Lenses.Add(MakeLens(TEXT("run_multi_stride_garment_ratchet_optics"), TEXT("Continuous multi-stride locomotion walk audit (legacy SkeletalMesh & UE 5.9 Dataflow UChaosClothComponent, zero mid-walk cloth resets, equilibrium gravity warmup, GPU VRAM checkpoints, optional PIE variable-dt hitch profile preserving UseTimeStepSmoothing=1) catching irreversible 360-deg & anterior-sector hem ratcheting, rest-mesh hem girth narrower than stride envelope, gravity floor-sag step-over, 3-slice 12-sector lower-leg shin wrapping & bell collapse, body-subtracted below-underbust walking waist pouch buckle (CLOTH_BUCKLED_OR_FOLDED), and uncovered shin/instep tunneling + TopOffenders + 4-panel strip PNG. In a running Play world steps the whole game on the same clip every run."), TEXT("mm net/anterior ratchet rise/floor submergence/waist pouch, mm/sec drift slope, cm floor/hem height/width/girth, 0..1 width retention & shin wrap"), TEXT("STRIDE_RATCHET_INVALID_INPUT, STRIDE_RATCHET_UNREADABLE_GEOMETRY, GARMENT_HEM_FLOOR_SAG_STEP_OVER, GARMENT_STRIDE_HEM_RIDEUP_RATCHET, GARMENT_HEM_GIRTH_TOO_NARROW_FOR_STRIDE, GARMENT_LOWER_LEG_WRAP_COLLAPSE, GARMENT_BODY_POKE_THROUGH, CLOTH_BUCKLED_OR_FOLDED, PLAY_STOPPED_EARLY, PLAY_MOTION_OVERRIDDEN, STRIDE_RATCHET_DISABLED")));
	Lenses.Add(MakeLens(TEXT("run_cloth_temporal_jitter_optics"), TEXT("Consecutive rendered-frame live GPU VRAM + CPU Chaos Cloth + bare-body bust temporal jitter, NPC conversation-distance shimmer & shading-normal flicker audit (honoring anim RateScale, slow-mo TimeDilation e.g. 0.40/0.20/0.08, companion Face sync, multi-zone UpperTorso/Pelvis/Root reference frames eliminating spine_04 lever-arm projection onto ankle hems, and decoupled global gates) deterministically separating bare-body SBP breast oscillation (BodyDriven / CLOTH_BODY_TISSUE_DRIVEN_JITTER) vs CPU Chaos Cloth solver vs GPU UMeshDeformer snapping, plus slow (~0.5-4 Hz) idle cloth-vs-skin wobble over the whole garment with body motion subtracted + TopOffenders + 4-panel Heatmap & Waveform PNG. In a running Play world steps the whole game on the same clip every run."), TEXT("mm RMS/P95/peak jitter, mm peak-to-peak slow wobble & GPU/Body jitter, px conversation shimmer, deg normal flicker, 0..1 chatter rate, Hz FPS, TimeDilation"), TEXT("JITTER_INVALID_INPUT, JITTER_UNREADABLE_GEOMETRY, CLOTH_GPU_DEFORMER_TEMPORAL_JITTER, CLOTH_CPU_SOLVER_TEMPORAL_JITTER, CLOTH_BODY_TISSUE_DRIVEN_JITTER, CLOTH_UNATTRIBUTED_TEMPORAL_JITTER, CLOTH_CONVERSATION_DISTANCE_BUST_JITTER, CLOTH_SHADING_NORMAL_FLICKER_JITTER, CLOTH_LOW_FREQ_WOBBLE_NORMAL, CLOTH_LOW_FREQ_WOBBLE_TANGENTIAL, PLAY_STOPPED_EARLY, PLAY_MOTION_OVERRIDDEN, CLOTH_JITTER_DISABLED")));
	Lenses.Add(MakeLens(TEXT("run_extreme_pose_cloth_and_floor_optics"), TEXT("Continuous extreme-pose gravity-inversion, 90-deg hip-flexion, kneeling floor-pooling, quadruped hand support & stand-up recovery cloth audit (clean t=0 reset before warmup, honoring anim RateScale & companion Face sync, zero mid-clip resets) separating honest short-skirt ride-up and downward gravity drape of loose tunics from genuine solver errors: AnimDrive gravity-tenting freeze, stiff rear-hem board hover, rigid posterior rear-glute horizontal shelf overhang (EXTREME_POSE_REAR_PELVIS_SHELF_OVERHANG), skin poking through the cloth with the nearest bone (excluding bare feet extending past open hems), groin collider ballooning, floor-pool tunneling, floor-pooled hem self-intersection (EXTREME_POSE_FLOOR_HEM_SELF_INTERSECTION), quadruped floating palms / thumb kickstands (EXTREME_POSE_FLOATING_HANDS_GAP), and stand-up snags; in every pose also measures cloth floating above any upward-facing skin on any body part (EXTREME_POSE_UPWARD_SURFACE_GRAVITY_LOFT), and raw cloth simulation points inside the body before a GPU clean-up hides them (CLOTH_SOLVER_INSIDE_BODY) + TopOffenders + 4-panel PNG. check_open_neckline=True also follows the edge of a low-cut or oversized neckline through a 30-60 deg lean and back up: shoulder hover, a front that does not hang free, jumps, snags, and edges cutting through the chest, while honest slip and catch never fail (neckline sub-result + _neckline.png). In a running Play world steps the whole game on the same clip every run."), TEXT("deg pitch/flexion/drop, mm tent drop/rear shelf/upward-surface loft/balloon/floor submergence/hand gap/thumb drop/snap/rise, cm floor Z/pool spread, crossing count, % and mm raw cloth inside body"), TEXT("EXTREME_POSE_INVALID_INPUT, EXTREME_POSE_UNREADABLE_GEOMETRY, CLOTH_NOT_MOVING_FREELY, SKIRT_STIFF_BOARD_GRAVITY_DEFY, EXTREME_POSE_REAR_PELVIS_SHELF_OVERHANG, EXTREME_POSE_UPWARD_SURFACE_GRAVITY_LOFT, GARMENT_BODY_POKE_THROUGH, EXTREME_POSE_PELVIS_COLLIDER_BALLOON, GARMENT_FLOOR_POOL_TUNNELING, EXTREME_POSE_FLOOR_HEM_SELF_INTERSECTION, EXTREME_POSE_FLOATING_HANDS_GAP, GARMENT_STANDUP_HEM_SNAG_EXPLOSION, CLOTH_SOLVER_INSIDE_BODY, PLAY_STOPPED_EARLY, PLAY_MOTION_OVERRIDDEN, OPEN_NECKLINE_NO_RIM_LOOP_FOUND, GARMENT_FLOATING_SUPPORT_ZONE, NECKLINE_RIM_DEFORMER_TELEPORT_SNAP, NECKLINE_RIM_APEX_VHOOK_SNAG, NECKLINE_RIM_BREAST_PHASE_THROUGH, NECKLINE_RIM_STANDUP_PHASE_THROUGH, EXTREME_POSE_DISABLED")));
	Lenses.Add(MakeLens(TEXT("run_external_learned_character_optics"), TEXT("Optional GameAssetPipeline Tier-2 bridge (InsightFace + DINOv2 + LPIPS + DSINE + MediaPipe Hands)"), TEXT("cosine, deg, ratios"), TEXT("FACE_DETECTION_COLLAPSE, FACE_IDENTITY_DRIFT, FACE_NORMAL_RELIEF_CAMOUFLAGE, HAND_ANATOMY_COLLAPSE")));
	Lenses.Add(MakeLens(TEXT("build_blind_critic_packet"), TEXT("Optional GameAssetPipeline Tier-3 sanitized neutral packet builder (zero filename/verdict leaks)"), TEXT("max 4 strips <= 2048px"), TEXT("Returns success, packet_id, packet_directory, prompt_file_path, verdict_schema_path")));
	Lenses.Add(MakeLens(TEXT("route_data_optics_escalation"), TEXT("Optional Upstream-vs-Downstream router with deterministic max-2-iteration Stop Polishing Garbage gate"), TEXT("exit codes: 0 SHIP, 1 FIX_DOWNSTREAM, 3 REJECT_UPSTREAM_REROLL, 4 ESCALATE_BLIND_CRITIC"), TEXT("SHIP, FIX_DOWNSTREAM, REJECT_UPSTREAM_REROLL, ESCALATE_BLIND_CRITIC")));
	Root->SetArrayField(TEXT("lenses"), Lenses);

	FString OutStr;
	const TSharedRef<TJsonWriter<>> Writer = TJsonWriterFactory<>::Create(&OutStr);
	FJsonSerializer::Serialize(Root, Writer);
	return OutStr;
}

FString UAgentDataOpticsSubsystem::GetAgentQuickstartGuide() const
{
	return FString::Printf(
		TEXT("# AgentDataOptics Quickstart (UE %s | RHI=%s)\n")
		TEXT("1. Subsystem: `ado = unreal.get_editor_subsystem(unreal.AgentDataOpticsSubsystem)`\n")
		TEXT("2. Inspect live JSON capabilities: `ado.get_agent_capabilities_json()`\n")
		TEXT("3. Garment Fit + Cutaway PNG (GarmentStyle: 'fitted'|'tunic'|'robe'|'cape'|'custom'):\n")
		TEXT("   `rep = ado.run_garment_fit_data_optics(body_comp, garment_comp, 'C:/out/cutaway.png', 384, 18.0, 14.0, 22.0, 28.0, -1.0, 'tunic')`\n")
		TEXT("   Multi-layer (coat over shirt + body): `ado.run_multi_layer_garment_fit_data_optics(body_comp, coat_comp, [shirt_comp], 'C:/out/multi.png', 384, 'fitted')`\n")
		TEXT("   Check `rep.passed`, `rep.failure_code`, `rep.collar_rim_gap_p90_mm`, `rep.underbust_drape_p50_mm`, `rep.skirt_lampshade_p90_mm`, `rep.total_support_hover_vertex_count`, `rep.total_poke_through_vertex_count`.\n")
		TEXT("4. Cloth Settle (collider hover / frozen sim): `ado.run_cloth_settle_delta_optics(body_comp, cloth_comp)`\n")
		TEXT("5. Face Symmetry, Pass-1 Contour Bands & Glossy Matcap Strip: `ado.run_contour_and_symmetry_data_optics(actor, 384, 'C:/out/contour.png', 'C:/out/face_matcap.png', 512)` (check `pass1_visual_sanity_clean`, `detected_sanity_anomalies`, `cross_section_bands`, `max_vertical_weight_cliff_step_mm`)\n")
		TEXT("6. Stage-0 Raw Asset Inspection & Topology Audit (no actor spawn needed):\n")
		TEXT("   - `ado.audit_mesh_or_garment_topology(mesh_asset, optional_body_mesh)` (double walls, unwelded seams, slivers, creases, spikes, UV0, Nanite/LODs)\n")
		TEXT("   - `ado.inspect_asset_topology(asset)` & `ado.render_asset_diagnostic_views(asset, 'C:/out/views', 512)`\n")
		TEXT("7. Ground-Truth GeometryCache RMSE & Pre-vs-Post Surface Deformation Diff:\n")
		TEXT("   - `ado.compare_mesh_to_geometry_cache_optics(skel_comp, geocache_asset, 0, 0.0, 0, True, 3.0, 12.0, 384, 'C:/out/gc_rmse.png')`\n")
		TEXT("   - `ado.compare_mesh_surface_deformation_optics(base_mesh_or_comp, deformed_mesh_or_comp, focus_world, pinned_rad_cm, 1.0, 0.0, 384, 'C:/out/deform.png')`\n")
		TEXT("8. Level Grounding: `ado.run_level_grounding_data_optics(actors, 15.0, 25.0, 200.0, 'C:/out/ground.png')` (optional trailing `optional_world_context=None` resolves from `actors` or active Editor world)\n")
		TEXT("9. Locomotion / Lookdev / HUD / VFX / SeamDiff / 4-Angle Mesh:\n")
		TEXT("   - `ado.run_mesh_four_angle_data_optics(comp, focus_pt, fwd, 16.0, 'C:/out', 'hero')` (Front/Side/Overhead/UnderView clay+strain strips)\n")
		TEXT("   - `ado.run_modular_seam_differential_optics(body_comp, face_comp, 384, 'C:/out/seam_diff.png', True)` (VRAM LOD0..3 + ContactShadow/SSS/Spec/BC/Normal attribution)\n")
		TEXT("   - `ado.auto_fix_modular_character_seams(body_comp, face_comp)` (one-call MetaHuman/modular seam weld + smooth normals + bRecomputeNormals=false lock + ContactShadow/Tick/SSS fix; pass `save_modified_assets=True` to persist)\n")
		TEXT("   - `ado.audit_meta_human_baked_texture_seams(body_comp, face_comp)` & `ado.auto_fix_meta_human_baked_texture_seams(body_comp, face_comp)` (UV-gutter dilation + BentNormal/MaterialAO/MicroSkinTiling parity; PR #15584)\n")
		TEXT("   - `ado.audit_skeletal_mesh_lod_pose_parity(body_comp, anim_seq, 0.0)` & `ado.auto_fix_meta_human_breast_lod_parity(body_comp)` (MetaHuman breast LOD drift fix; PR #15585)\n")
		TEXT("   - `ado.audit_nanite_assembly_and_shadow_visibility(world_or_actor_or_mesh)` (negative-scale Nanite Assembly PR #15583 + hidden-shadow VSM drop PR #15582)\n")
		TEXT("   - `ado.audit_groom_card_binding_and_rbf_health(groom_comp)` & `ado.auto_fix_meta_human_medium_groom_card_binding(groom_comp)` (Medium-quality MetaHuman card groom RBF & decimation fix; UE 5.9 Known Issue #1)\n")
		TEXT("   - `ado.audit_meta_human_face_body_pose_drift(body_comp, face_comp)` & `ado.auto_fix_meta_human_whole_rig_head_pose(body_comp, face_comp)` (Whole-rig head pose driven by unmatched body static-pose/lookdev workaround; UE 5.9 Known Issue #3)\n")
		TEXT("   - `ado.audit_uaf_meta_human_editor_pose(actor)` & `ado.auto_fix_uaf_meta_human_editor_pose(actor)` (UAF MetaHuman Face editor-drop pose & bone-transform finalization fix; UE 5.9 Known Issue #2)\n")
		TEXT("   - `ado.audit_skeletal_bone_stretch_and_proportions(skel_comp, 1.05, 0.95)` (ControlRig/Preview stretched limb detector; UE 5.9 Known Issue #4)\n")
		TEXT("   - `ado.run_locomotion_vat_data_optics(skel_comp, anim_seq)`\n")
		TEXT("   - `ado.run_lumen_lookdev_data_optics(actor)` (4-angle polar orbit + NaN firefly + UE-350323 negative-NoV/sub-geo reflection black-spot detector + unlit backdrop CastShadow/DFAO leak + optional crushed-shadow darkening bound; UE 5.9 Known Issue #5)\n")
		TEXT("   - `ado.audit_lumen_and_ray_tracing_scene_hazards(world_or_actor_or_mat)` & `ado.auto_fix_lumen_card_sharing_for_custom_primitive_data(world_or_actor_or_mat)` (UE-313528 CPD Card Sharing audit & AutoFix + HWRT masked refraction + RT capsule leak + UE-347428 landscape + Niagara HWRT + UE-328823/UE-384626/UE-351204 VSM + UE-327117 LocalExposure + UE-263190 CubeArray HWRT + UE-238815 Water + UE-261854 DFAO + UE-347709/UE-347065 HZB)\n")
		TEXT("   - `ado.run_umg_widget_data_optics(widget, 3840, 1080)` or `ado.run_umg_hud_png_data_optics(png_path)`\n")
		TEXT("   - `ado.compare_umg_widget_data_optics(before.organization.json_path, after.organization.json_path)` (what a click or a new version changed)\n")
		TEXT("   - `ado.run_hud_cover_data_optics([], 'Objective')` (running game: what the HUD hides) & `ado.run_scene_label_data_optics(3.0, 8)` (can 3D text be read from the camera)\n")
		TEXT("   - `ado.run_niagara_vfx_data_optics(vfx_comp)`\n")
		TEXT("10. Frame Performance, Bottleneck Isolation & Wave Diffs:\n")
		TEXT("   - `rep = ado.run_frame_performance_data_optics(4, 12, 33.333, False, 'C:/out/perf_strip.png', 'C:/out/perf_base.json')` (pass `run_subsystem_ablation=True` for reversible OutOfFrustum/MeshDeformers/Cloth/Grooms/VFX/Lights ablation)\n")
		TEXT("   - `diff = ado.compare_frame_performance_optics('C:/out/perf_base.json', 'C:/out/perf_after.json')` (check `regressed`, `speedup_factor`, `top_improved_passes`, `top_regressed_passes`)\n")
		TEXT("   - `cdelta = ado.run_component_visibility_performance_delta_optics(garment_comp)` (1-call Visible vs Hidden + MeshDeformer-only + ChaosCloth-only outfit FPS/GPU/GT cost delta & ProfileGPU pass attribution)\n")
		TEXT("11. Skin-Weight Contamination & 3-Stage Deformation Attribution (Stage A RestPose vs Stage B PosedLBS vs Stage C LiveGPU/Cloth/Deformer):\n")
		TEXT("   - `sw = ado.audit_skeletal_skin_weights_and_deformation_stages(skel_mesh_or_comp, optional_anim_seq, 0, True, 0.0, 0.05, 1.65, 115.0, 0, 'C:/out/skin_weights.png', 384)` (check `passed`, `primary_defect_stage`, `failure_code`, `cross_region_leak_vertex_count`, `top_bone_pair_offenders`)\n")
		TEXT("12. PhysicsAsset Collider-vs-Skin & Motion Envelope Audit (Sphere/Sphyl/TaperedCapsule/Box/Convex + optional Companion PA & Animation):\n")
		TEXT("   - `pa = ado.audit_physics_asset_colliders(skel_mesh_or_comp, None, optional_companion_pa, optional_anim_seq, 0, 5, 15.0, 20.0, 18.0, 35.0, 'C:/out/pa_colliders.png', 384)` (check `passed`, `failure_code`, `worst_collider_skin_protrusion_mm`, `worst_uncovered_skin_mm`, `worst_longitudinal_step_cliff_mm`, `duplicate_collider_pair_count`, `worst_motion_mid_air_gap_mm`)\n")
		TEXT("13. Vertical Silhouette Continuity & Garment Trim / Hem / Watertight Fold-Rim Audit (single-wall & double-wall garments):\n")
		TEXT("   - `sil = ado.audit_silhouette_and_trim_fidelity(garment_or_comp, optional_ref_mesh, 0, 18.0, 8.0, 3, 0.25, 35.0, 'C:/out/silhouette_trim.png', 384)` (check `passed`, `failure_code`, `worst_shelf_step_mm`, `worst_ripple_alternation_count`, `neckline_width_drift_ratio`, `neckline_crossover_count`, `hem_localized_snag_arch_mm`)\n")
		TEXT("14. Chaos Cloth Weight-Map / Tether Graph, Self-Fold Gash & Sub-Cloth Slip Audit:\n")
		TEXT("   - `cs = ado.audit_cloth_solver_and_sub_cloth_slip(cloth_mesh_or_comp, optional_body_comp, optional_anim_seq, 0, 0.05, 0.05, 0.90, 135.0, 0.10, 'C:/out/cloth_solver.png', 384)` (check `passed`, `failure_code`, `limb_anchored_tether_ratio`, `double_wall_pin_desync_ratio`, `worst_self_fold_crease_deg`, `sub_cloth_tangential_slip_ratio`)\n")
		TEXT("15. Drape & Layering, Exact 3D Morphology Cross-Sections, Bare-Skin Purity, Body-Glove X-Ray, AnimPipeline, IntraMesh & PIE Readiness:\n")
		TEXT("   - `ado.run_drape_and_layering_data_optics(body_comp, garment_comp, opt_cinch_comp, opt_stride_anim, -1.0, 'C:/out/drape.png')` (two-sided sternum bridge cleft/bow, underbust lip, gore flutes, 120Hz bodice sway slip, cinch belt)\n")
		TEXT("   - `ado.audit_anatomical_cross_sections_and_continuum_optics(mesh_or_comp, 0, -1000.0, 'Flat,Small,Medium,Large,ExtraLarge', 38.0, 28.0, 26.0, 72.0, 2.5, 'C:/out/morph.png')` (arm-free horizontal loops + double-valued IMF overhang sagittal chains + UP:LP upper-pole fraction/shelf bulge, base footprint width, sidewinder reach & mL volume monotonicity)\n")
		TEXT("   - `ado.describe_morph_shape(mesh_or_comp, 'Small,Medium,Large', '', '8.5 14 125; -8.5 14 125')` (the shape in words before you open any picture: read `description`)\n")
		TEXT("   - `ado.audit_anatomical_pose_delta_optics(neutral_mesh_or_comp, optional_posed_mesh_or_comp, optional_pose_anim)` (same-woman/character 1G Neutral->ArmsOverhead/ForwardLean torso-local apex lift, anterior gravity pendulation, IMF shift & upper-pole fascia stretch)\n")
		TEXT("   - `ado.audit_character_bare_skin_and_texture_purity(actor_or_comp, 384, 0.48, 0.22, 14.0, 0.18, 6.5, 'C:/out/skin_purity.png')` (baked grey underwear albedo, waistband/bra normal & SRMF impressions, Underwear_Mask switches, 8x8 stucco)\n")
		TEXT("   - `ado.run_transitional_garment_conformity_optics(body_comp, garment_comp, None, 'ColdMorph', 1.0, 'None', unreal.Vector(0,0,0), 8.0, 1.2, 2.2, 3.0, 384, 'C:/out/xray.png')` (State A<->B radial slack, tip air-pockets, plateaus, <4-edge faceting, Panel-4 Digital Sheer X-Ray)\n")
		TEXT("   - `ado.audit_anim_blueprint_and_corrective_pipeline_optics(actor_or_comp, opt_pose_asset, True, 105.0, 0.045, 12.0, 'C:/out/anim_pipe.png')` (FAnimNode_LinkedAnimGraph CDO zero-pin clobber, Skeleton retarget starvation, RBF ROM liveness, twist collapse, girdle plunge)\n")
		TEXT("   - `ado.audit_intra_mesh_collision_and_tissue_dynamics_optics(mesh_or_comp, opt_anim, 0, 48, 2.5, 0.85, 0.18, 42.0, 18.0, 'C:/out/intramesh.png')` (aux ribbon/cloth stabs, double-wall bleed, 120Hz excursion/relief, damping zeta, blister shear)\n")
		TEXT("   - `ado.audit_pie_lifecycle_and_package_sync_optics(opt_actor, 'C:/out/verify_dir', True)` (dirty /Game/ packages, stale PNGs, duplicate pp_* rig artifacts, missing LeaderPoseComponent, AController input locks)\n")
		TEXT("   - `ado.run_morph_expansion_cloth_transient_optics(body_comp, cloth_comp, opt_expanded_pa, 'BustExtraLarge', 0.0, 1.0, 0, 0, 0.0833, 1.20, 120.0, 0.5, True, 'C:/out/morph_cloth.png')` (MaxDistance volcano-crater inversion, meridian TetherScale choke, ramp anti-tunneling substeps, 83ms early vs 1.2s settled poke)\n")
		TEXT("   - `ado.run_multi_stride_garment_ratchet_optics(body_comp, garment_comp, walk_anim, 0, 0.65, 0.0, 120.0, 8, 0.0, 45.0, 18.0, 0.62, 0.68, True, 'C:/out/stride_ratchet.png', 384, True, 45.0)` (equilibrium warmup, anterior knee-snag ratchet, hem girth vs stride envelope, PIE 45 FPS hitch stress, GPU VRAM checkpoints)\n")
		TEXT("   - `ado.run_garment_deformer_ablation_optics(body_comp, garment_comp, 'C:/out/deformer_ablation.png')` (1-call CPU Chaos Cloth vs live GPU VRAM deformer diff without CVar toggling)\n")
		TEXT("   - `ado.run_cloth_temporal_jitter_optics(body_comp, garment_comp, walk_anim, 0, 0.35, 30, 45.0, True, True, 1.25, 3.5, 12.0, True, 'C:/out/cloth_jitter.png')` (consecutive rendered-frame GPU vs CPU cloth jitter, NPC conversation-distance shimmer & normal-flicker attribution)\n")
		TEXT("   - `ado.audit_dressed_protrusion_and_anatomy_preservation(body_comp, garment_comp, 'Vasoconstriction', 0.0, 1.0)` (bare-body anatomy preservation & fabric-resistance-scaled soft cloth printing underneath a dressed garment + Digital Sheer X-Ray PNG)\n")
		TEXT("   - `ado.run_extreme_pose_cloth_and_floor_optics(body_comp, garment_comp, extreme_pose_anim, 0, 'tunic')` (All-Fours gravity-inverted bodice tenting, 90-deg hip-flexion rear-hem drop vs honest short-skirt ride-up telemetry, kneeling floor pooling & stand-up recovery; add `check_open_neckline=True` for a low-cut or oversized top)\n")
		TEXT("   - `ado.audit_groom_gravity_drape_optics(groom_comp, body_comp, extreme_pose_anim)` (animated long-hair gravity cascade, dynamic head/body penetration & stand-up face recovery)\n")
		TEXT("Note: UE Python strips leading 'b' from BOTH C++ bool properties (`bPassed` -> `passed`) and bool parameters (`bSaveModifiedAssets` -> `save_modified_assets`). Always pass forward slashes in `-script=\"C:/.../script.py\"`."),
		*FEngineVersion::Current().ToString(EVersionComponent::Patch),
		(!GUsingNullRHI && GDynamicRHI != nullptr) ? GDynamicRHI->GetName() : TEXT("NullRHI"));
}
