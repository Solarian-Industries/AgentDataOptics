// Copyright Solarian Industries LLC. MIT License.
// Pure-C++ Lumen / Substrate Lookdev Data Optics slice (ZERO UHT macros).
// Audits float32 BaseColor, WorldNormal, and SceneColorHDR buffers for Lumen coal/snow
// albedo bounds, HDR highlight clipping, crushed blacks, and grazing-angle Fresnel glare.

#pragma once

#include "CoreMinimal.h"
#include "ADO/ADO_Config.h"
#include "ADO/ADO_Types.h"

#ifndef ADO_WITH_LUMEN_LOOKDEV
	#define ADO_WITH_LUMEN_LOOKDEV 1
#endif

#if ADO_WITH_LUMEN_LOOKDEV

class AActor;
class UPrimitiveComponent;

namespace ADO_NS
{
	struct FLumenLookdevReport
	{
		FString TargetName;
		bool bPassed = false;
		bool bUsedHardwareRhi = false;
		bool bFallbackMaterialDetected = false;
		bool bDetectedCoalAlbedoTrap = false;
		bool bDetectedSnowAlbedoTrap = false;
		bool bDetectedHdrClipping = false;
		bool bDetectedGrazingFresnelGlare = false;
		bool bDetectedNanOrInfFireflies = false;
		bool bDetectedCrushedShadows = false;
		FString FailureCode;
		int32 EvaluatedViewCount = 0;
		int32 NanOrInfPixelCount = 0;
		int32 ForegroundPixelCount = 0;
		int32 ShadowCastingBackdropCount = 0;
		TArray<FString> ShadowCastingBackdropNames;
		float MeanBaseColorLuminance = 0.0f;
		float DarkCoalRatio = 0.0f;
		float BlownSnowRatio = 0.0f;
		float HdrClippedHighlightRatio = 0.0f;
		float CrushedBlackRatio = 0.0f;
		float GrazingFresnelGlareRatio = 0.0f;
		float EstimatedDynamicRangeStops = 0.0f;
		float CheckerboardScore = 0.0f;
		FString WorstViewName;
		FString DiagnosticStripPngPath;
		FString WorstViewStripPngPath;
		FString SummaryLog;
	};

	/**
	 * Captures float32 BaseColor, WorldNormal, and SceneColorHDR on TargetActor (or component's owner)
	 * and evaluates Lumen/Substrate physical albedo energy bounds, HDR clipping, and grazing Fresnel glare.
	 */
	ADO_API FLumenLookdevReport RunLumenLookdevDataOptics(
		AActor* TargetActor,
		int32 Resolution = 384,
		float MaxAllowedCoalRatio = 0.20f,
		float MaxAllowedSnowRatio = 0.15f,
		float MaxAllowedHdrClipRatio = 0.05f,
		float MaxAllowedGrazingGlareRatio = 0.12f,
		const FString& OptionalDiagnosticStripPngPath = TEXT(""),
		float MaxAllowedCrushedBlackRatio = 1.0f);
}

#endif // ADO_WITH_LUMEN_LOOKDEV
