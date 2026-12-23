// Copyright 2026 Solarian Industries LLC. All Rights Reserved.
// Pure-C++ lossless PNG writer, 5x7 bitmap font, color ramps, 4-panel diagnostic strip,
// glossy specular Matcap shader, and 2D Tailor's Cutaway strip composer (zero UMG/font asset deps).

#pragma once

#include "CoreMinimal.h"
#include "ADO/ADO_Types.h"

namespace ADO_NS
{
	ADO_API bool SaveColorBufferToPng(const FString& FilePath, int32 Width, int32 Height, const TArray<FColor>& Pixels);
	ADO_API float LinearLuminance(const FLinearColor& C);
	ADO_API uint8 LinearToSrgbByte(float V);
	ADO_API FColor TonemapAcesToSrgb(const FLinearColor& Hdr);

	ADO_API void DrawBitmapText(
		TArray<FColor>& Canvas,
		int32 CanvasW,
		int32 CanvasH,
		const FString& Text,
		int32 StartX,
		int32 StartY,
		const FColor& Color,
		int32 Scale = 2);

	ADO_API void DrawRectOutline(
		TArray<FColor>& Canvas,
		int32 CanvasW,
		int32 CanvasH,
		int32 MinX,
		int32 MinY,
		int32 MaxX,
		int32 MaxY,
		const FColor& Color,
		int32 Thickness = 2);

	ADO_API void DrawLineSegment(
		TArray<FColor>& Canvas,
		int32 CanvasW,
		int32 CanvasH,
		int32 X0,
		int32 Y0,
		int32 X1,
		int32 Y1,
		const FColor& Color,
		int32 Thickness = 1);

	ADO_API FColor ColorFromStrainRatio(float Ratio);
	ADO_API FColor ColorFromMillimetersRamp(float Mm, float MaxMm = 35.0f);
	ADO_API FColor ColorFromSignedClearanceMm(float ClearanceMm, bool bIsSupportZone, float UpperLimitMm, float PokeFloorMm = 0.0f);
	ADO_API FColor ShadeClayNormal(const FVector& WorldNormal, const FVector& CamFwd, const FVector& CamRight, const FVector& CamUp);
	ADO_API FColor ShadeGlossyMatcapNormal(const FVector& WorldNormal, const FVector& CamFwd, const FVector& CamRight, const FVector& CamUp);

	ADO_API bool ComposeDiagnosticStripPng(
		const FString& OutputPngPath,
		const FAovFrame& Aov,
		const FActualGpuMeshReadbackData* TargetGeom,
		const TArray<float>* OptionalPerVertStrain,
		const TArray<float>* OptionalPerVertExcursionMm,
		const TArray<bool>* OptionalDefectMaskPixels,
		const TArray<bool>* OptionalHoverMaskPixels,
		bool bFallbackMaterialWarning,
		const FString& FooterSummaryText);

	ADO_API bool ComposeFaceRoiMatcapStripPng(
		const FString& OutputPngPath,
		const TArray<FAovFrame>& ViewFrames,
		const TArray<FString>& ViewLabels,
		const FString& FooterSummaryText);
}
