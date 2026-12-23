// Copyright 2026 Solarian Industries LLC. All Rights Reserved.
// Pure-C++ Level Grounding Data Optics slice (ZERO UHT macros).
// Detects floating props, buried/sunk footprints, and severe floor-slope mismatch
// by sampling actual bottom-footprint vertices against scene collision/geometry.

#pragma once

#include "CoreMinimal.h"
#include "ADO/ADO_Config.h"
#include "ADO/ADO_Types.h"

#ifndef ADO_WITH_LEVEL_GROUNDING
	#define ADO_WITH_LEVEL_GROUNDING 1
#endif

#if ADO_WITH_LEVEL_GROUNDING

class AActor;
class UWorld;

namespace ADO_NS
{
	struct FLevelGroundedActorMetric
	{
		FString ActorName;
		bool bHasSupportingSurface = false;
		bool bFloating = false;
		bool bSunk = false;
		float MinGapToSurfaceMm = 0.0f;
		float P50GapToSurfaceMm = 0.0f;
		float MaxGapToSurfaceMm = 0.0f;
		float SurfaceSlopeDeg = 0.0f;
		FVector BottomCenterWorld = FVector::ZeroVector;
	};

	struct FLevelGroundingReport
	{
		bool bPassed = false;
		int32 AuditedActorCount = 0;
		int32 FloatingActorCount = 0;
		int32 SunkActorCount = 0;
		int32 UnsupportedActorCount = 0;
		float WorstFloatingGapMm = 0.0f;
		float WorstSunkDepthMm = 0.0f;
		FString WorstActorName;
		TArray<FLevelGroundedActorMetric> ActorMetrics;
		FString DiagnosticStripPngPath;
		FString SummaryLog;
	};

	/**
	 * Audits a set of placed Actors (or all visible StaticMesh/DynamicMesh actors when TargetActors is empty)
	 * against world floor geometry via multi-point bottom-footprint traces.
	 * Flags floating (> MaxAllowedHoverMm) and buried (< -MaxAllowedSinkMm) actors.
	 */
	ADO_API FLevelGroundingReport RunLevelGroundingDataOptics(
		UWorld* World,
		const TArray<AActor*>& TargetActors,
		float MaxAllowedHoverMm = 15.0f,
		float MaxAllowedSinkMm = 25.0f,
		float TraceSearchDistanceCm = 200.0f,
		const FString& OptionalDiagnosticStripPngPath = TEXT(""));
}

#endif // ADO_WITH_LEVEL_GROUNDING
