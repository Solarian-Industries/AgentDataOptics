// Copyright 2026 Solarian Industries LLC. All Rights Reserved.
// Pure-C++ Locomotion & VAT (AnimToTexture) Data Optics slice (ZERO UHT macros).
// Verifies real multi-phase GPU/VRAM vertex motion, foot-skate velocity on stance frames,
// and absence of cross-limb skinning/VAT spike explosions.

#pragma once

#include "CoreMinimal.h"
#include "ADO/ADO_Config.h"
#include "ADO/ADO_Types.h"

#ifndef ADO_WITH_LOCOMOTION_VAT
	#define ADO_WITH_LOCOMOTION_VAT 1
#endif

#if ADO_WITH_LOCOMOTION_VAT

class UPrimitiveComponent;
class USkeletalMeshComponent;
class UAnimSequenceBase;

namespace ADO_NS
{
	struct FLocomotionPhaseSample
	{
		float TimeSec = 0.0f;
		float MeanVertexDisplacementCm = 0.0f;
		float MaxVertexJumpMm = 0.0f;
		float MinFootZCm = 0.0f;
		float FootHorizontalSlideCmPerSec = 0.0f;
	};

	struct FLocomotionVatReport
	{
		FString ComponentName;
		bool bPassed = false;
		bool bUsedHardwareRhi = false;
		bool bUsedSkeletalFootBones = false;
		bool bDetectedFrozenMotion = false;
		bool bDetectedSkinningSpike = false;
		bool bDetectedFootSkate = false;
		FString FailureCode;
		int32 EvaluatedPhaseCount = 0;
		float PeakMeanDisplacementCm = 0.0f;
		float PeakVertexJumpMm = 0.0f;
		float PeakFootSlideCmPerSec = 0.0f;
		TArray<FLocomotionPhaseSample> PhaseSamples;
		FString DiagnosticStripPngPath;
		FString SummaryLog;
	};

	/**
	 * Audits skeletal or VAT/mesh locomotion across NumPhases samples:
	 *  - Flags FROZEN_LOCOMOTION_OR_VAT when mean vertex displacement < MinExpectedMotionCm
	 *  - Flags SKINNING_OR_VAT_SPIKE_EXPLOSION when frame-to-frame vertex jump > MaxAllowedJumpMm
	 *  - Flags FOOT_SKATE_SLIP when lowest-Z stance vertices slide faster than MaxAllowedFootSlideCmPerSec
	 */
	ADO_API FLocomotionVatReport RunLocomotionVatDataOptics(
		UPrimitiveComponent* TargetComponent,
		UAnimSequenceBase* OptionalAnimationAsset = nullptr,
		int32 NumPhases = 8,
		float DurationSec = 1.0f,
		float MinExpectedMotionCm = 0.5f,
		float MaxAllowedJumpMm = 120.0f,
		float MaxAllowedFootSlideCmPerSec = 45.0f,
		const FString& OptionalDiagnosticStripPngPath = TEXT(""));
}

#endif // ADO_WITH_LOCOMOTION_VAT
