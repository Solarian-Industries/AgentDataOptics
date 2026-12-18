// Copyright Solarian Industries LLC. MIT License.
// Stage 1 GPUSkinCache VRAM + Stage 2 float32 G-Buffer single-mesh & full-clip animation Data Optics.

#pragma once

#include "CoreMinimal.h"
#include "Templates/Function.h"
#include "ADO/ADO_Types.h"

class UPrimitiveComponent;
class USkeletalMeshComponent;
class UAnimSequenceBase;

namespace ADO_NS
{
	class FCaptureSession;

	ADO_API FMeshValidationStamp EvaluateMeshWithSession(
		FCaptureSession& Session,
		UPrimitiveComponent* TargetComponent,
		FVector WorldFocusPoint,
		FVector ExpectedOutwardNormal,
		float FocusRadiusCm = 12.0f,
		const FString& OptionalDiagnosticStripPngPath = TEXT(""),
		FVector OptionalCameraLocation = FVector::ZeroVector,
		FRotator OptionalCameraRotation = FRotator::ZeroRotator,
		float CameraFovDeg = 28.0f,
		UPrimitiveComponent* OptionalUnderlyingBodyComponent = nullptr,
		const TArray<FVector>* OptionalPrevPositionsForExcursion = nullptr);

	ADO_API FMeshValidationStamp RunMeshDataOptics(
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

	ADO_API FAnimationValidationReport RunAnimationDataOptics(
		USkeletalMeshComponent* TargetComponent,
		UAnimSequenceBase* AnimationAsset,
		FName FocusSocketOrBoneName = NAME_None,
		float FocusRadiusCm = 15.0f,
		int32 NumTimeSamples = 12,
		float StartTimeSec = 0.0f,
		float EndTimeSec = -1.0f,
		bool bRenderWorstKeyframeScreenshots = false,
		const FString& OutputDirectory = TEXT(""),
		UPrimitiveComponent* OptionalUnderlyingBodyComponent = nullptr,
		TFunctionRef<USkeletalMeshComponent*(USkeletalMeshComponent*, UAnimSequenceBase*)> OptionalRetargetDriverResolver =
			[](USkeletalMeshComponent* Comp, UAnimSequenceBase*) { return Comp; });

	ADO_API bool RenderDiagnosticStrip(
		UPrimitiveComponent* TargetComponent,
		const FString& OutputPngPath,
		FVector FocusPointWorld,
		float FocusRadiusCm = 12.0f,
		FVector CameraLocation = FVector::ZeroVector,
		FRotator CameraRotation = FRotator::ZeroRotator,
		float CameraFovDeg = 28.0f,
		UPrimitiveComponent* OptionalUnderlyingBodyComponent = nullptr,
		int32 Resolution = 256);
}
