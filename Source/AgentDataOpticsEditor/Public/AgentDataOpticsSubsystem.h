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
};
