// Copyright 2026 Solarian Industries LLC. All Rights Reserved.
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
		int32 Resolution = 256,
		FName OptionalFocusBoneName = NAME_None);

	/**
	 * Captures 4 complementary 4-panel (Lit | Unlit Clay | Strain/Fold/Poke | Relief mm) diagnostic strips
	 * around WorldFocusPoint using a single persistent GPU session: Front, Side (oblique profile),
	 * Overhead (-75 deg down), and UnderView (+60 deg up). Eliminates shadow/albedo camouflage and catches
	 * flat horizontal shelves, lateral creases, underbust gaps, and underside clipping in one call.
	 */
	ADO_API FFourAngleMeshReport RunMeshFourAngleDataOptics(
		UPrimitiveComponent* TargetComponent,
		FVector WorldFocusPoint,
		FVector ForwardHint = FVector::ZeroVector,
		float FocusRadiusCm = 16.0f,
		const FString& OutputDirectory = TEXT(""),
		const FString& FilePrefix = TEXT("mesh_4angle"),
		float CameraFovDeg = 28.0f,
		UPrimitiveComponent* OptionalUnderlyingBodyComponent = nullptr,
		int32 Resolution = 256,
		FName OptionalFocusBoneName = NAME_None);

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
			[](USkeletalMeshComponent* Comp, UAnimSequenceBase*) { return Comp; },
		FVector LocalFocusOffset = FVector::ZeroVector,
		FVector LocalOutwardAxis = FVector(0.0, 1.0, 0.0),
		float SubstepHz = 120.0f);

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
