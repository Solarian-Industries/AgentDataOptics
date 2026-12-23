// Copyright 2026 Solarian Industries LLC. All Rights Reserved.
// Pure-C++ UMG / HUD Data Optics slice (ZERO UHT macros).
// Audits captured HUD / UI RGBA buffers (or PNG files on disk) for:
//   - Ultrawide (e.g. 32:9 Dual-4K) centered 16:9 safe-zone leaks
//   - Simulated Snow & Dark Dungeon backdrop WCAG 2.1 contrast legibility
//   - Optional Hover-state focus visibility & positional layout jitter

#pragma once

#include "CoreMinimal.h"
#include "ADO/ADO_Config.h"
#include "ADO/ADO_Types.h"

#ifndef ADO_WITH_UMG_HUD
	#define ADO_WITH_UMG_HUD 1
#endif

#if ADO_WITH_UMG_HUD

namespace ADO_NS
{
	struct FUmgHudOpticsReport
	{
		bool bPassed = false;
		bool bIsUltrawideCanvas = false;
		bool bDetectedOuterWingSafeZoneLeak = false;
		bool bDetectedLowContrastOnSnow = false;
		bool bDetectedLowContrastOnDungeon = false;
		bool bDetectedLowInternalTextContrast = false;
		bool bDetectedHoverLayoutJitter = false;
		FString FailureCode;
		int32 Width = 0;
		int32 Height = 0;
		float AspectRatio = 0.0f;
		int32 ActiveUiPixelCount = 0;
		int32 OuterWingLeakPixelCount = 0;
		float OuterWingLeakRatio = 0.0f;
		float MeanWcagContrastOnSnow = 0.0f;
		float MeanWcagContrastOnDungeon = 0.0f;
		int32 InternalEdgePixelCount = 0;
		float InternalTextWcagContrastP10 = 0.0f;
		float HoverPixelDiffRatio = 0.0f;
		float HoverCentroidShiftPx = 0.0f;
		FString DiagnosticStripPngPath;
		FString SummaryLog;
	};

	/**
	 * Audits an RGBA8 sRGB HUD buffer directly in memory.
	 * On ultrawide canvases (AspectRatio >= 2.2), enforces the centered 16:9 safe-zone.
	 */
	ADO_API FUmgHudOpticsReport RunUmgHudBufferDataOptics(
		const TArray<FColor>& RgbaPixels,
		int32 Width,
		int32 Height,
		const TArray<FColor>* OptionalHoverPixels = nullptr,
		float MaxAllowedOuterWingLeakRatio = 0.005f,
		float MinWcagContrastRatio = 3.0f,
		float MaxAllowedHoverJitterPx = 2.0f,
		const FString& OptionalDiagnosticStripPngPath = TEXT(""),
		bool bPremultipliedAlpha = false);

	/**
	 * Loads a HUD PNG (and optional hover-state PNG) from disk and evaluates UMG/HUD Data Optics.
	 */
	ADO_API FUmgHudOpticsReport RunUmgHudPngDataOptics(
		const FString& HudPngPath,
		const FString& OptionalHoverPngPath = TEXT(""),
		float MaxAllowedOuterWingLeakRatio = 0.005f,
		float MinWcagContrastRatio = 3.0f,
		float MaxAllowedHoverJitterPx = 2.0f,
		const FString& OptionalDiagnosticStripPngPath = TEXT(""));
}

#endif // ADO_WITH_UMG_HUD
