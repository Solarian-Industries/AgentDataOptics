// Copyright 2026 Solarian Industries LLC. All Rights Reserved.
// Pure C++ Data Optics data structures (ZERO UHT macros, ZERO UObject types).
// Safe to vendor directly into any UE plugin under a custom ADO_NS namespace.

#pragma once

#include "CoreMinimal.h"
#include "ADO/ADO_Config.h"

namespace ADO_NS
{
	struct FActualGpuMeshReadbackData
	{
		bool bReadFromGpuVram = false;
		bool bVerticesInRenderOrder = true; // false when extracted from FMeshDescription fallback (DCC FVertexID order)
		int32 ActiveLOD = 0;
		TArray<FVector> WorldPositions;
		TArray<FVector> WorldNormals;
		TArray<FVector> WorldTangents;
		TArray<float> WorldBinormalSigns; // +1.0 or -1.0 tangent-basis handedness (flipped when component determinant < 0)
		TArray<FVector2f> UVs0;           // Per-vertex UV0 when bVerticesInRenderOrder is true
		TArray<FVector2f> CornerUVs0;     // Per-index-corner UV0 (Indices.Num()) when extracted from FMeshDescription fallback
		TArray<uint32> Indices;
		TArray<bool> ValidSectionVertexMask;
		bool bHasSingleSidedSections = false;
		TBitArray<> TriangleTwoSidedMask; // Optional per-triangle two-sided flag when bHasSingleSidedSections is true
	};

	struct FActualGpuGroomReadbackData
	{
		bool bReadFromGpuVram = false;
		int32 GroupCount = 0;
		TArray<FVector> WorldPoints;
		TArray<uint8> PointTypes;   // 0=Inside, 1=Start (HAIR_CONTROLPOINT_START), 2=End
		TArray<uint8> PointUCoords; // 0..255 root->tip
	};

	struct FBaseColorStats
	{
		float MeanLuminance = 0.0f;
		float DarkCoalRatio = 0.0f;
		float BlownWhiteRatio = 0.0f;
		float CheckerboardScore = 0.0f;
		bool bFallbackDetected = false;
		float HdrClippedRatio = 0.0f;
	};

	struct FAovFrame
	{
		int32 Width = 0;
		int32 Height = 0;
		bool bOrthographic = false;
		float OrthoWidth = 100.0f;
		float FovDeg = 28.0f;
		FVector CamLoc = FVector::ZeroVector;
		FRotator CamRot = FRotator::ZeroRotator;
		TArray<FLinearColor> DepthPixels;     // R = SceneDepth (cm)
		TArray<FLinearColor> NormalPixels;    // RGB = WorldNormal
		TArray<FLinearColor> BaseColorPixels; // RGB = Linear BaseColor
		TArray<FLinearColor> HdrColorPixels;  // RGB = Linear SceneColorHDR
	};

	struct FOpticsVertexOffender
	{
		int32 VertexIndex = INDEX_NONE;
		int32 FrameIndex = -1;
		FString IssueType;
		FString RegionName;
		FString BoneName;
		FVector LocationCm = FVector::ZeroVector;
		float SeverityMm = 0.0f;
		float SecondaryMetricMm = 0.0f;
		bool bIsBurialRescue = false;
		FString Detail;
	};

	struct FMeshValidationStamp
	{
		bool bReadActualGpuSkinCacheVram = false;
		bool bCapturedGbufferAovs = false;
		int32 ActiveRenderedLOD = 0;
		int32 RenderedVertexCount = 0;
		int32 RenderedTriangleCount = 0;
		int32 FocusRegionVertexCount = 0;
		FVector GpuApexWorldLocation = FVector::ZeroVector;
		float MaxCpuBoneOnlyVsGpuMm = 0.0f;
		float MaxCpuFullVsGpuMm = 0.0f;
		int32 GpuFoldedOrDegenerateTriangleCount = 0;
		float GpuMaxDihedralCreaseDeg = 0.0f;
		float GpuMaxGeometricFaceSlopeDeg = 0.0f;
		float GpuMaxShadingNormalTiltDeg = 0.0f;
		int32 GpuInvertedVertexNormalCount = 0;
		float GpuShadingVsSmoothGeoNormalP95Deg = 0.0f;
		float GpuMaxEdgeStretchRatio = 1.0f;
		float GpuMinEdgeCompressionRatio = 1.0f;
		float GpuLocalApexProminenceMm = 0.0f;
		float GpuMinGarmentToBodyClearanceMm = 0.0f;
		bool bMeasuredGarmentBodyClearance = false;
		int32 GpuPokeThroughVertexCount = 0;
		int32 GbufferTargetForegroundPixelCount = 0;
		int32 GbufferBackgroundPinholePixelCount = 0;
		float GbufferLocalApexProminenceMm = 0.0f;
		float GbufferMaxWorldNormalTiltDeg = 0.0f;
		float GbufferMicroNormalRoughnessDeg = 0.0f;
		float GbufferMaxAdjacentNormalStepDeg = 0.0f;
		float GbufferBaseColorMeanLuminance = 0.0f;
		float GbufferBaseColorDarkCoalRatio = 0.0f;
		float GbufferBaseColorBlownWhiteRatio = 0.0f;
		float GbufferHdrClippedPixelRatio = 0.0f;
		float GbufferFallbackCheckerboardScore = 0.0f;
		bool bGbufferFallbackMaterialDetected = false;
		float MaxUvAreaStretchRatio = 1.0f;
		float P95UvAreaStretchRatio = 1.0f;
		float MaxUvAnisotropyRatio = 1.0f;
		float P95UvAnisotropyRatio = 1.0f;
		float MicroSkinTilingParameter = 0.0f;
		float GbufferRoughnessMean = -1.0f;
		float GbufferRoughnessP10 = -1.0f;
		float GbufferSubsurfaceLuminanceRatio = 0.0f;
		int32 OpenBoundaryExcludedPokeCount = 0;
		bool bRoiCroppedAtFrameBorder = false;
		TArray<FOpticsVertexOffender> TopOffenders;
		FString DiagnosticStripPngPath;
		FString SummaryJson;
		FString SummaryLog;
	};

	struct FFourAngleMeshReport
	{
		FString ComponentName;
		bool bUsedHardwareRhi = false;
		bool bPassed = false;
		FString FailureCode;
		int32 EvaluatedViewCount = 0;
		int32 WorstFoldedTriangleCount = 0;
		int32 WorstInvertedVertexNormalCount = 0;
		float WorstShadingVsSmoothGeoNormalP95Deg = 0.0f;
		float WorstDihedralCreaseDeg = 0.0f;
		float WorstEdgeStretchRatio = 1.0f;
		float MinEdgeCompressionRatio = 1.0f;
		float MinGarmentToBodyClearanceMm = 9999.0f;
		int32 TotalPokeThroughVertexCount = 0;
		int32 TotalBackgroundPinholePixels = 0;
		bool bFallbackMaterialDetected = false;
		float MaxMultiViewStaticDriftMm = 0.0f;
		int32 FlippedTangentHandednessVertexCount = 0;
		bool bDetectedNonIdempotentDeformer = false;
		FString WorstViewName;
		FString FrontStripPngPath;
		FString SideStripPngPath;
		FString OverheadStripPngPath;
		FString UnderViewStripPngPath;
		TArray<FMeshValidationStamp> ViewStamps;
		TArray<FOpticsVertexOffender> TopOffenders;
		FString SummaryJson;
		FString SummaryLog;
	};

	struct FAnimationFrameStamp
	{
		float TimeSec = 0.0f;
		FVector FocusWorldLocation = FVector::ZeroVector;
		float LocalMaxVertexJumpMm = 0.0f;
		float LocalMaxVertexSpeedCmPerSec = 0.0f;
		FMeshValidationStamp MeshStamp;
	};

	struct FAnimationValidationReport
	{
		FString ComponentName;
		FString AnimationAssetName;
		int32 SampledFrameCount = 0;
		int32 TotalFoldedTriangleFrames = 0;
		int32 PeakFoldedTriangleCount = 0;
		float WorstFoldedFrameTimeSec = 0.0f;
		float PeakDihedralCreaseDeg = 0.0f;
		float WorstDihedralFrameTimeSec = 0.0f;
		float PeakEdgeStretchRatio = 1.0f;
		float WorstEdgeStretchFrameTimeSec = 0.0f;
		float MinEdgeCompressionRatio = 1.0f;
		float WorstEdgeCompressionFrameTimeSec = 0.0f;
		float PeakLocalVertexJumpMm = 0.0f;
		float WorstJumpFrameTimeSec = 0.0f;
		int32 TotalPokeThroughFrames = 0;
		TArray<FAnimationFrameStamp> FrameStamps;
		TArray<FString> SavedKeyframePaths;
		TArray<FString> SavedDataOpticsStripPaths;
		TArray<FOpticsVertexOffender> TopOffenders;
		FString SummaryJson;
		FString SummaryLog;
	};

	struct FLayerPairMetric
	{
		FString InnerComponentName;
		FString OuterComponentName;
		int32 OverlappingPixelCount = 0;
		int32 PokeThroughPixelCount = 0;
		int32 CoplanarZFightPixelCount = 0;
		int32 HoveringFloatingPixelCount = 0;
		float MinScreenSpaceClearanceMm = 0.0f;
		float P50ScreenSpaceClearanceMm = 0.0f;
		float P90ScreenSpaceClearanceMm = 0.0f;
		float P95ScreenSpaceClearanceMm = 0.0f;
		float MaxScreenSpaceClearanceMm = 0.0f;
		FVector WorstPokeWorldLocation = FVector::ZeroVector;
		FVector WorstFloatingWorldLocation = FVector::ZeroVector;
	};

	struct FModularSeamMetric
	{
		FString ComponentA;
		FString ComponentB;
		int32 BoundaryPixelCount = 0;
		int32 BackgroundCrackPixelCount = 0;
		float MaxDepthStepMm = 0.0f;
		float P95DepthStepMm = 0.0f;
		float MaxNormalDiscontinuityDeg = 0.0f;
		float MeanNormalDiscontinuityDeg = 0.0f;
		FVector WorstSeamWorldLocation = FVector::ZeroVector;
	};

	struct FActorMultiComponentReport
	{
		FString ActorName;
		bool bUsedHardwareRhi = false;
		int32 VisibleComponentCount = 0;
		int32 EvaluatedViewCount = 0;
		int32 TotalPokeThroughPixels = 0;
		int32 TotalCoplanarZFightPixels = 0;
		int32 TotalHoveringFloatingPixels = 0;
		float WorstScreenSpaceClearanceMm = 9999.0f;
		float WorstP95HoverClearanceMm = 0.0f;
		int32 TotalModularSeamCrackPixels = 0;
		float WorstModularSeamStepMm = 0.0f;
		int32 FallbackMaterialComponentCount = 0;
		TArray<FString> FallbackMaterialComponentNames;
		int32 IntentionalForegroundLimbPixels = 0;
		int32 ExtremityHookIntersectionCount = 0;
		int32 ThroughHoleBackfaceSlitPixels = 0;
		int32 DitheredMaskedComponentCount = 0;
		TArray<FString> FailureCodes;
		TArray<FLayerPairMetric> LayerPairMetrics;
		TArray<FModularSeamMetric> ModularSeamMetrics;
		FString WorstDefectViewName;
		int32 WorstDefectViewScore = 0;
		FVector WorstDefectWorldLocation = FVector::ZeroVector;
		FString DiagnosticStripPngPath;
		FString WorstDefectStripPngPath;
		FString WorstDefectZoomPngPath;
		FString SummaryLog;
	};

	struct FGarmentZoneFitMetric
	{
		FString ZoneName;
		bool bIsSupportZone = false;
		int32 SampleVertexCount = 0;
		float MinClearanceMm = 0.0f;
		float P10ClearanceMm = 0.0f;
		float P50ClearanceMm = 0.0f;
		float P90ClearanceMm = 0.0f;
		float MaxClearanceMm = 0.0f;
		int32 PokeThroughVertexCount = 0;
		int32 HoveringVertexCount = 0;
		float UpperP90ThresholdMm = 0.0f;
		bool bFailedPokeThrough = false;
		bool bFailedHover = false;
	};

	struct FGarmentFitReport
	{
		FString BodyComponentName;
		FString GarmentComponentName;
		FString AppliedGarmentStyle = TEXT("custom");
		int32 SupportSurfaceComponentCount = 1;
		bool bAutoIncludedCompanionFace = false;
		bool bUsedHardwareRhi = false;
		bool bPassed = false;
		bool bDetectedFloatingGarment = false;
		bool bDetectedUnderbustShrinkWrap = false;
		bool bDetectedSkirtLampshade = false;
		/** True when torso pitches >= 45 deg downward (e.g. All-Fours / deep bow); standing chest-hover gates defer to ExtremePoseOptics on loose styles. */
		bool bDetectedGravityInvertedPose = false;
		float DetectedTorsoPitchFromUpDeg = 0.0f;
		FString FailureCode;
		float CollarRimGapP90Mm = 0.0f;
		float ShoulderSupportP90Mm = 0.0f;
		float UpperBackP90Mm = 0.0f;
		float UpperChestP90Mm = 0.0f;
		float UnderbustDrapeP50Mm = 0.0f;
		float SkirtLampshadeP90Mm = 0.0f;
		int32 TotalPokeThroughVertexCount = 0;
		int32 TotalSupportHoverVertexCount = 0;
		int32 SubTriangleChordPokeCount = 0;
		float WorstChordPokeMm = 0.0f;
		float BustConvexCrestGapP90Mm = 0.0f;
		float BustApexCapGapP50Mm = 0.0f;
		float BustApexCapGapP90Mm = 0.0f;
		float UpperBustSlopeShelfDeg = 0.0f;
		int32 UnderbustFoldedFlapCount = 0;
		int32 WaistFoldedFlapCount = 0;
		bool bWaistPouchMeasured = false;
		float WaistPouchBulgeMm = 0.0f;
		float WaistPouchLipDeg = 0.0f;
		float HipTrochanterGapP90Mm = 0.0f;
		bool bDetectedFlatMorphPhantomCup = false;
		TArray<FGarmentZoneFitMetric> ZoneMetrics;
		TArray<FOpticsVertexOffender> TopOffenders;
		FString CutawayStripPngPath;
		FString SummaryJson;
		FString SummaryLog;
	};

	struct FGarmentDeformerAblationReport
	{
		FString BodyComponentName;
		FString GarmentComponentName;
		bool bUsedHardwareRhi = false;
		bool bDetectedActiveGpuDeformer = false;
		bool bPassed = false;
		FString FailureCode = TEXT("NONE");
		int32 ComparedVertexCount = 0;
		int32 DeformedVertexCount = 0;
		float MaxDeformerDisplacementMm = 0.0f;
		float P95DeformerDisplacementMm = 0.0f;
		float MaxAirGapOverPushMm = 0.0f;
		float MaxBurialRescueDisplacementMm = 0.0f;
		int32 BurialRescueVertexCount = 0;
		int32 AirGapOverPushVertexCount = 0;
		/** Peak non-burial-rescue GPU displacement (mm) on collar/neckline rim and its 1-ring bevel (catches collapsed V-neck shading wedges). */
		float MaxCollarRimOverPushMm = 0.0f;
		int32 CollarRimOverPushVertexCount = 0;
		float BustApexPreDeformerGapMm = 0.0f;
		float BustApexPostDeformerGapMm = 0.0f;
		int32 PreDeformerPokeVertexCount = 0;
		int32 PostDeformerPokeVertexCount = 0;
		float MaxDeformerNormalFlipDeg = 0.0f;
		int32 DeformerInvertedNormalCount = 0;
		TArray<FOpticsVertexOffender> TopOffenders;
		FString DiagnosticStripPngPath;
		FString SummaryJson;
		FString SummaryLog;
	};

	struct FClothSettleDeltaReport
	{
		FString ClothComponentName;
		bool bPassed = false;
		bool bDetectedColliderInflationHover = false;
		bool bDetectedFrozenRigidCloth = false;
		FString FailureCode;
		int32 SimulatedSubsteps = 0;
		float PreSimSupportClearanceP50Mm = 0.0f;
		float PostSimSupportClearanceP50Mm = 0.0f;
		float SupportZoneClearanceDeltaMm = 0.0f;
		float FreeDrapeSagDeltaMm = 0.0f;
		TArray<FOpticsVertexOffender> TopOffenders;
		FString SummaryJson;
		FString SummaryLog;
	};

	struct FContourCrossSectionBand
	{
		FName BandName = NAME_None;
		float NormalizedHeightPct = 0.0f;
		float WorldZCm = 0.0f;
		int32 ValidSampleCount = 0;
		int32 DetectedProminentPeakCount = 0;
		float CentralValleyDepthMm = 0.0f;
		float FlatShelfSpanRatio = 0.0f;
		bool bCentralRidgeAnomaly = false;
		bool bFlatBoxShelfAnomaly = false;
	};

	struct FContourAndSymmetryReport
	{
		bool bUsedHardwareRhi = false;
		float TotalHeightCm = 0.0f;
		float ShoulderPeakWidthCm = 0.0f;
		float BustPeakDepthCm = 0.0f;
		float WaistMinWidthCm = 0.0f;
		float HipPeakWidthCm = 0.0f;
		float NeckMinWidthCm = 0.0f;
		float BilateralDepthAsymmetryRmsMm = 0.0f;
		float BilateralDepthAsymmetryP95Mm = 0.0f;
		float BilateralDepthMaxAsymmetryMm = 0.0f;
		float BilateralNormalAsymmetryMeanDeg = 0.0f;
		float BilateralNormalAsymmetryP95Deg = 0.0f;
		float MaxLocalizedNormalAsymmetryPatchDeg = 0.0f;
		float BilateralSilhouetteOverlapIoU = 0.0f;
		float MaxVerticalWeightCliffStepMm = 0.0f;
		float Surface3DMirrorAsymmetryRmsMm = 0.0f;
		float Surface3DMirrorAsymmetryP95Mm = 0.0f;
		float Face3DMirrorAsymmetryP95Mm = 0.0f;
		float FaceLaplacianRoughnessP90Mm = 0.0f;
		bool bPass1VisualSanityClean = false;
		TArray<FString> DetectedSanityAnomalies;
		TArray<FContourCrossSectionBand> CrossSectionBands;
		TArray<float> FrontWidthProfileCm;
		TArray<float> SideDepthProfileCm;
		TArray<FOpticsVertexOffender> TopOffenders;
		FString DiagnosticStripPngPath;
		FString FaceRoiMatcapStripPngPath;
		FString SummaryJson;
		FString SummaryLog;
	};

	struct FGroomValidationReport
	{
		bool bPassed = false;
		TArray<FString> FailureCodes;
		bool bReadActualGpuStrandVram = false;
		bool bReadDifferentialHairPass = false;
		int32 EvaluatedGroupCount = 0;
		int32 TotalGpuControlPointCount = 0;
		FBox GpuStrandsWorldBounds = FBox(ForceInit);
		float MaxStrandStepLengthCm = 0.0f;
		int32 ExplodedStrandSegmentCount = 0;
		int32 DifferentialHairPixelCount = 0;
		bool bHairMaterialValid = true;
		int32 HeadgearExteriorPokeThroughPointCount = 0;
		float MaxHeadgearPokeThroughMm = 0.0f;
		float HairCrownCompressionMm = 0.0f;
		float CrossMeshBindingRefPoseOffsetMm = 0.0f;
		int32 DetachedScalpRootCount = 0;
		float MaxScalpRootDistanceMm = 0.0f;
		int32 InteriorSkullPenetratingPointCount = 0;
		float MaxInteriorSkullPenetrationMm = 0.0f;
		int32 HeadgearStrapPenetratingPointCount = 0;
		int32 RimShelfKinkStrandCount = 0;
		int32 InvertedDirectionStrandCount = 0;
		int32 UncookedStrandsLodMismatchCount = 0;
		int32 CardLodHeadgearPokeVertexCount = 0;
		int32 WideShotHairPixelCount = 0;
		/** Fraction (0..1) of foreground hair-owned pixels exceeding exposure-invariant specular blowout floor max(3.0 linear, 10x median lit head radiance). */
		float BlownSpecularHairPixelFraction = 0.0f;
		/** Peak linear HDR luminance observed on visible differential hair pixels. */
		float PeakHairLinearLuminance = 0.0f;
		TArray<FOpticsVertexOffender> TopOffenders;
		FString DiagnosticStripPngPath;
		FString SummaryJson;
		FString SummaryLog;
	};

	struct FGroomGroupBindingHealth
	{
		int32 GroupIndex = 0;
		FString GuideTypeName;
		float CurveDecimation = 1.0f;
		float VertexDecimation = 1.0f;
		int32 SourceStrandCurveCount = 0;
		int32 SimGuideCurveCount = 0;
		int32 SimGuideVertexCount = 0;
		bool bHasVisibleCardsLod = false;
		bool bGlobalInterpolationEnabled = false;
		int32 MinRbfSampleCount = 0;
		float MinRbfThicknessCm = 0.0f;
		int32 CardGuideCount = 0;
		int32 DistinctCardSimCurveCount = 0;
		bool bCollapsedByDecimation = false;
		bool bDegenerateRbf = false;
		bool bSingleGuideBottleneck = false;
	};

	struct FGroomBindingAuditReport
	{
		FString GroomName;
		FString BindingName;
		int32 GroupCount = 0;
		bool bPassed = false;
		bool bUsedHardwareRhi = false;
		int32 AffectedGroupCount = 0;
		TArray<FString> FailureCodes;
		TArray<FGroomGroupBindingHealth> Groups;
		FString DiagnosticStripPngPath;
		FString SummaryLog;
	};

	struct FGroomBindingAutoFixReport
	{
		bool bSuccess = false;
		int32 FixedGroupCount = 0;
		bool bDisabledGlobalInterpFallback = false;
		bool bRebuiltBinding = false;
		bool bSavedAssets = false;
		int32 BeforeMinSimGuides = 0;
		int32 AfterMinSimGuides = 0;
		int32 BeforeMinRbfSamples = 0;
		int32 AfterMinRbfSamples = 0;
		FString SummaryLog;
	};

	struct FGroomGravityDrapeConfig
	{
		/** Number of evenly-spaced checkpoints across the animation clip (4..24, default 10). */
		int32 CheckpointCount = 10;
		/** Physics sub-stepping rate (Hz) between checkpoints (default 60.0 Hz). */
		float SubstepHz = 60.0f;
		/** Upright gravity-settle warmup duration (sec) at t = 0 before recording cp = 0 baseline tips so Frame-0 rest drop does not inflate GravityTipShiftMm (default 0.35s). */
		float UprightSettleWarmupSec = 0.35f;
		/** When false (default), missing/unpitched animations that never reach MinHeadPitchForGravityCheckDeg fail closed with GROOM_GRAVITY_NO_HEAD_PITCH instead of silently passing static LivePose. */
		bool bAllowStaticLivePose = false;
		/** Minimum head pitch down from upright (deg) required to enforce free-strand gravity cascade (default 40.0 deg). */
		float MinHeadPitchForGravityCheckDeg = 40.0f;
		/** Minimum free strand length (cm) required before expecting visible gravity drape shift (default 10.0 cm). */
		float MinFreeStrandLengthCm = 10.0f;
		/** Minimum head-local downward gravity tip shift (mm) expected when head pitches >= MinHeadPitchForGravityCheckDeg before flagging GROOM_GRAVITY_FROZEN_RIGID_LACQUER (default 8.0 mm; <= 0 disables). */
		float MinExpectedGravityTipShiftMm = 8.0f;
		/** Maximum allowed fraction (0..1) of audited strand points penetrating interior skull/face/neck/shoulder geometry before flagging GROOM_DYNAMIC_HEAD_OR_BODY_PENETRATION (default 0.015). */
		float MaxAllowedDynamicPenetrationRatio = 0.015f;
		/** Maximum allowed post-standup residual anterior face-zone strand fraction delta above upright baseline before flagging GROOM_STANDUP_RECOVERY_ENTANGLEMENT (default 0.18). */
		float MaxAllowedStandUpResidualFaceFractionDelta = 0.18f;
		/** Whether to restore animation and groom state on exit (default true). */
		bool bRestoreStateOnExit = true;
		/** Optional output path for a pure-C++ 4-panel gravity-inversion groom diagnostic strip PNG. */
		FString OptionalDiagnosticStripPngPath;
		/** Per-panel square pixel resolution for the diagnostic strip PNG (default 384). */
		int32 StripResolution = 384;
		/** Optional external IKRetarget / CopyPoseFromMesh animation driver USkeletalMeshComponent (auto-discovered when null). */
		class USkeletalMeshComponent* OptionalAnimationDriverComponent = nullptr;
	};

	struct FGroomGravityDrapeReport
	{
		bool bPassed = false;
		bool bUsedHardwareRhi = false;
		bool bReadActualGpuStrandVram = false;
		FString GroomTargetName;
		FString BodyTargetName;
		FString AnimationName;
		/** Primary failure code (or NONE): GROOM_PLUGIN_NOT_ENABLED, GROOM_INVALID_COMPONENT, GROOM_GRAVITY_INVALID_INPUT, GROOM_GRAVITY_NO_HEAD_PITCH, GROOM_GRAVITY_NO_VALID_STRANDS, GROOM_GRAVITY_FROZEN_RIGID_LACQUER, GROOM_DYNAMIC_HEAD_OR_BODY_PENETRATION, GROOM_STANDUP_RECOVERY_ENTANGLEMENT, GROOM_EXPLODED_STRANDS, GROOM_SCALP_ROOT_DETACHMENT. */
		FString FailureCode = TEXT("NONE");
		TArray<FString> FailureCodes;

		int32 EvaluatedCheckpointCount = 0;
		int32 AuditedStrandCount = 0;
		float MeanFreeStrandLengthCm = 0.0f;
		float PeakHeadPitchDownDeg = 0.0f;
		float PeakHeadPitchTimeSec = 0.0f;
		bool bReachedGravityInversionPhase = false;
		bool bDetectedStandUpRecoveryPhase = false;

		/** Head-local tip shift (mm) toward world -Z at peak head pitch (low shift despite >=40 deg bow & >=10 cm hair = frozen rigid lacquer). */
		float PeakGravityTipShiftMm = 0.0f;
		/** Fraction of free strand tips aligned within 55 deg of world -Z at peak head pitch (0..1). */
		float PeakGravityAlignmentRatio = 0.0f;

		/** Dynamic skull/face/neck/shoulder interior penetration across all checkpoints. */
		int32 PeakDynamicPenetratingPointCount = 0;
		float PeakDynamicPenetratingRatio = 0.0f;
		float WorstDynamicPenetrationMm = 0.0f;
		float WorstPenetrationTimeSec = 0.0f;

		/** Exploded strand segments & scalp root detachment across all checkpoints. */
		int32 PeakExplodedStrandSegmentCount = 0;
		float MaxScalpRootDetachmentMm = 0.0f;

		/** Post-standup anterior face-zone strand fraction delta above upright baseline (catches permanent face entanglement). */
		float BaselineAnteriorFaceStrandFraction = 0.0f;
		float PostStandUpAnteriorFaceStrandFraction = 0.0f;
		float StandUpResidualFaceDelta = 0.0f;

		TArray<FOpticsVertexOffender> TopOffenders;
		FString DiagnosticStripPngPath;
		FString SummaryJson;
		FString SummaryLog;
	};

	struct FDestructibleValidationReport
	{
		bool bSuccess = false;
		bool bUsedHardwareRhi = false;
		int32 IntactRootProxyPinholePixels = 0;
		float RootProxyToCollectionSurfacePopMm = 0.0f;
		bool bInternalFractureFaceFallbackDetected = false;
		bool bFallbackMaterialDetected = false;
		float FracturedShardDispersionSpanCm = 0.0f;
		FString DiagnosticStripPngPath;
		FString SummaryLog;
	};
}
