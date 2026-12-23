// Copyright 2026 Solarian Industries LLC. All Rights Reserved.
// Pure-C++ Niagara / FX System VFX Data Optics slice (ZERO UHT macros, zero Niagara plugin link dep).
// Evaluates differential VFX HDR visibility, NaN/Inf shader guard, overbright bloom blowout,
// bounds explosion, and temporal evolution across warmup ticks.

#pragma once

#include "CoreMinimal.h"
#include "ADO/ADO_Config.h"
#include "ADO/ADO_Types.h"

#ifndef ADO_WITH_NIAGARA_VFX
	#define ADO_WITH_NIAGARA_VFX 1
#endif

#if ADO_WITH_NIAGARA_VFX

class UPrimitiveComponent;

namespace ADO_NS
{
	struct FNiagaraVfxOpticsReport
	{
		FString ComponentName;
		bool bPassed = false;
		bool bUsedHardwareRhi = false;
		bool bDetectedInvisibleOrDeadEmitter = false;
		bool bDetectedNanOrInfPixels = false;
		bool bDetectedOverbrightBlowout = false;
		bool bDetectedBoundsExplosion = false;
		FString FailureCode;
		int32 DifferentialActivePixelCount = 0;
		float ActiveScreenCoverageRatio = 0.0f;
		int32 NanOrInfPixelCount = 0;
		float PeakHdrLuminance = 0.0f;
		float OverbrightPixelRatio = 0.0f;
		float BoundsSpanCm = 0.0f;
		float TemporalDeltaRms = 0.0f;
		FString DiagnosticStripPngPath;
		FString SummaryLog;
	};

	/**
	 * Audits a Niagara / Cascade / FX primitive component via differential HDR visibility capture
	 * (VFX visible vs. hidden), NaN/Inf pixel checks, bounds explosion limits, and temporal delta.
	 */
	ADO_API FNiagaraVfxOpticsReport RunNiagaraVfxDataOptics(
		UPrimitiveComponent* VfxComponent,
		int32 Resolution = 256,
		float MaxAllowedBoundsSpanCm = 5000.0f,
		float MaxAllowedPeakHdrLuminance = 50.0f,
		float MaxAllowedOverbrightRatio = 0.15f,
		const FString& OptionalDiagnosticStripPngPath = TEXT(""));
}

#endif // ADO_WITH_NIAGARA_VFX
