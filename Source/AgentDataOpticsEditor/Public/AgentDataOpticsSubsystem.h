// Copyright Solarian Industries LLC. MIT License.

#pragma once

#include "CoreMinimal.h"
#include "EditorSubsystem.h"
#include "AgentDataOpticsTypes.h"
#include "AgentDataOpticsSubsystem.generated.h"

class AActor;
class UAnimSequenceBase;
class UGroomComponent;
class UPrimitiveComponent;
class USkeletalMeshComponent;

/**
 * Editor Subsystem exposing Agent Data Optics (deterministic VRAM, G-Buffer,
 * two-sided garment fit, 3D symmetry, Groom, and Destructible metrology)
 * to Blueprint, UE Python, MCP bridges, and C++.
 */
UCLASS()
class AGENTDATAOPTICSEDITOR_API UAgentDataOpticsSubsystem : public UEditorSubsystem
{
	GENERATED_BODY()

public:
	UFUNCTION(BlueprintCallable, Category = "AgentDataOptics|Mesh")
	FADOMeshValidationStamp RunMeshDataOptics(
		UPrimitiveComponent* TargetComponent,
		FVector WorldFocusPoint,
		FVector ExpectedOutwardNormal,
		float FocusRadiusCm = 12.0f,
		const FString& OptionalDiagnosticStripPngPath = TEXT(""),
		FVector OptionalCameraLocation = FVector::ZeroVector,
		FRotator OptionalCameraRotation = FRotator::ZeroRotator,
		float CameraFovDeg = 28.0f,
		UPrimitiveComponent* OptionalUnderlyingBodyComponent = nullptr,
		int32 Resolution = 256);

	UFUNCTION(BlueprintCallable, Category = "AgentDataOptics|Animation")
	FADOAnimationValidationReport RunAnimationDataOptics(
		USkeletalMeshComponent* TargetComponent,
		UAnimSequenceBase* AnimationAsset,
		FName FocusSocketOrBoneName = NAME_None,
		float FocusRadiusCm = 15.0f,
		int32 NumTimeSamples = 12,
		float StartTimeSec = 0.0f,
		float EndTimeSec = -1.0f,
		bool bRenderWorstKeyframeScreenshots = false,
		const FString& OutputDirectory = TEXT(""),
		UPrimitiveComponent* OptionalUnderlyingBodyComponent = nullptr);

	UFUNCTION(BlueprintCallable, Category = "AgentDataOptics|Visual")
	bool RenderDataOpticsDiagnosticStrip(
		UPrimitiveComponent* TargetComponent,
		const FString& OutputPngPath,
		FVector FocusPointWorld,
		float FocusRadiusCm = 12.0f,
		FVector CameraLocation = FVector::ZeroVector,
		FRotator CameraRotation = FRotator::ZeroRotator,
		float CameraFovDeg = 28.0f,
		UPrimitiveComponent* OptionalUnderlyingBodyComponent = nullptr,
		int32 Resolution = 256);

	UFUNCTION(BlueprintCallable, Category = "AgentDataOptics|Visual", meta = (WorldContext = "WorldContextObject"))
	bool CaptureFullDetailShowcaseScreenshot(
		UObject* WorldContextObject,
		const FString& OutputPngPath,
		FVector CameraLocation,
		FRotator CameraRotation,
		float FovDegrees = 35.0f,
		int32 Width = 1920,
		int32 Height = 1080,
		int32 WarmupFrames = 12,
		float ExposureBias = 0.0f);

	UFUNCTION(BlueprintCallable, Category = "AgentDataOptics|MultiComponent")
	FADOActorMultiComponentReport RunActorMultiComponentDataOptics(
		AActor* TargetActor,
		int32 Resolution = 384,
		bool bIncludeFourCanonicalViews = true,
		const FString& OptionalDiagnosticStripPngPath = TEXT(""),
		float MaxLayerSearchDepthCm = 25.0f,
		float HoverAlertThresholdMm = 22.0f);

	UFUNCTION(BlueprintCallable, Category = "AgentDataOptics|Garment")
	FADOGarmentFitReport RunGarmentFitDataOptics(
		UPrimitiveComponent* BodyComponent,
		UPrimitiveComponent* GarmentComponent,
		const FString& OptionalCutawayStripPngPath = TEXT(""),
		int32 Resolution = 384,
		float CollarMaxP90Mm = 18.0f,
		float ShoulderMaxP90Mm = 14.0f,
		float UpperBackMaxP90Mm = 22.0f,
		float UpperChestMaxP90Mm = 28.0f,
		float PokeThroughFloorMm = -1.0f);

	UFUNCTION(BlueprintCallable, Category = "AgentDataOptics|Garment")
	FADOClothSettleDeltaReport RunClothSettleDeltaOptics(
		UPrimitiveComponent* BodyComponent,
		UPrimitiveComponent* ClothComponent,
		int32 PreSettleSubsteps = 30,
		float StepDeltaSec = 0.0166667f,
		float MaxAllowedInflationHoverDeltaMm = 8.0f,
		float MinExpectedFreeDrapeSagMm = 2.0f);

	UFUNCTION(BlueprintCallable, Category = "AgentDataOptics|Contour")
	FADOContourAndSymmetryReport RunContourAndSymmetryDataOptics(
		UObject* TargetActorOrComponentOrAsset,
		int32 Resolution = 384,
		const FString& OptionalDiagnosticStripPngPath = TEXT(""),
		const FString& OptionalFaceRoiMatcapPngPath = TEXT(""),
		int32 FaceRoiResolution = 512);

	UFUNCTION(BlueprintCallable, Category = "AgentDataOptics|Groom")
	FADOGroomValidationReport InspectGroomDataOptics(
		UGroomComponent* GroomComponent,
		UPrimitiveComponent* OptionalHeadgearComponent = nullptr,
		int32 Resolution = 384,
		const FString& OptionalDiagnosticStripPngPath = TEXT(""));

	UFUNCTION(BlueprintCallable, Category = "AgentDataOptics|Destructible")
	FADODestructibleValidationReport InspectDestructibleDataOptics(
		UObject* TargetGeometryCollectionOrComponent,
		int32 Resolution = 384,
		const FString& OptionalDiagnosticStripPngPath = TEXT(""));

	UFUNCTION(BlueprintCallable, Category = "AgentDataOptics|LevelGrounding", meta = (WorldContext = "WorldContextObject"))
	FADOLevelGroundingReport RunLevelGroundingDataOptics(
		UObject* WorldContextObject,
		const TArray<AActor*>& TargetActors,
		float MaxAllowedHoverMm = 15.0f,
		float MaxAllowedSinkMm = 25.0f,
		float TraceSearchDistanceCm = 200.0f,
		const FString& OptionalDiagnosticStripPngPath = TEXT(""));

	UFUNCTION(BlueprintCallable, Category = "AgentDataOptics|LocomotionVat")
	FADOLocomotionVatReport RunLocomotionVatDataOptics(
		UPrimitiveComponent* TargetComponent,
		UAnimSequenceBase* OptionalAnimationAsset = nullptr,
		int32 NumPhases = 8,
		float DurationSec = 1.0f,
		float MinExpectedMotionCm = 0.5f,
		float MaxAllowedJumpMm = 120.0f,
		float MaxAllowedFootSlideCmPerSec = 45.0f,
		const FString& OptionalDiagnosticStripPngPath = TEXT(""));

	UFUNCTION(BlueprintCallable, Category = "AgentDataOptics|LumenLookdev")
	FADOLumenLookdevReport RunLumenLookdevDataOptics(
		AActor* TargetActor,
		int32 Resolution = 384,
		float MaxAllowedCoalRatio = 0.20f,
		float MaxAllowedSnowRatio = 0.15f,
		float MaxAllowedHdrClipRatio = 0.05f,
		float MaxAllowedGrazingGlareRatio = 0.12f,
		const FString& OptionalDiagnosticStripPngPath = TEXT(""));

	UFUNCTION(BlueprintCallable, Category = "AgentDataOptics|UmgHud")
	FADOUmgHudOpticsReport RunUmgHudPngDataOptics(
		const FString& HudPngPath,
		const FString& OptionalHoverPngPath = TEXT(""),
		float MaxAllowedOuterWingLeakRatio = 0.005f,
		float MinWcagContrastRatio = 3.0f,
		float MaxAllowedHoverJitterPx = 2.0f,
		const FString& OptionalDiagnosticStripPngPath = TEXT(""));

	UFUNCTION(BlueprintCallable, Category = "AgentDataOptics|NiagaraVfx")
	FADONiagaraVfxOpticsReport RunNiagaraVfxDataOptics(
		UPrimitiveComponent* VfxComponent,
		int32 Resolution = 256,
		float MaxAllowedBoundsSpanCm = 5000.0f,
		float MaxAllowedPeakHdrLuminance = 50.0f,
		float MaxAllowedOverbrightRatio = 0.15f,
		const FString& OptionalDiagnosticStripPngPath = TEXT(""));

	/**
	 * Optional Bridge to GameAssetPipeline Tier-2 Learned Optics (`scripts/data_optics.py character`).
	 * Runs completely out-of-process via Python (reusing OptionalServerUrl when warm) and parses learned_optics_report.json.
	 */
	UFUNCTION(BlueprintCallable, Category = "AgentDataOptics|Bridge")
	FADOExternalLearnedOpticsReport RunExternalLearnedCharacterOptics(
		const FString& RoiDirectory,
		const FString& ReferenceFaceImagePath,
		const FString& Style = TEXT("realistic"),
		const FString& OutputDirectory = TEXT(""),
		const FString& GameAssetPipelineRoot = TEXT(""),
		const FString& OptionalServerUrl = TEXT(""),
		const FString& PythonExecutable = TEXT("python"));

	/**
	 * Optional Bridge to GameAssetPipeline Tier-3 Blind Critic Packet Builder (`scripts/blind_critic.py --backend packet`).
	 */
	UFUNCTION(BlueprintCallable, Category = "AgentDataOptics|Bridge")
	FADOBlindCriticPacketReport BuildBlindCriticPacket(
		const FString& ArtBrief,
		const FString& ReferenceImagePath,
		const TArray<FString>& StripPngPaths,
		const FString& OutputDirectory,
		const FString& GameAssetPipelineRoot = TEXT(""),
		const FString& PythonExecutable = TEXT("python"));

	/**
	 * Optional Bridge to GameAssetPipeline Upstream-vs-Downstream Escalation Router (`scripts/blind_critic.py route`).
	 */
	UFUNCTION(BlueprintCallable, Category = "AgentDataOptics|Bridge")
	FADOEscalationRouteReport RouteDataOpticsEscalation(
		const TArray<FString>& MeshReportPaths,
		const FString& UeReportPath = TEXT(""),
		const FString& LearnedReportPath = TEXT(""),
		const FString& CriticVerdictPath = TEXT(""),
		const FString& OutputJsonPath = TEXT(""),
		const FString& GameAssetPipelineRoot = TEXT(""),
		const FString& PythonExecutable = TEXT("python"));
};
