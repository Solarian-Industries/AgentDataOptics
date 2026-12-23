// Copyright 2026 Solarian Industries LLC. All Rights Reserved.
// Multi-component pixel-owner deep Z-stack, TWO-SIDED clearance (poke-through AND hovering/floating),
// coplanar Z-fighting (<= 0.25 mm), modular same-layer seam metrology, and fallback material detection.

#pragma once

#include "CoreMinimal.h"
#include "ADO/ADO_Types.h"

class AActor;

namespace ADO_NS
{
	ADO_API FActorMultiComponentReport RunActorMultiComponentDataOptics(
		AActor* TargetActor,
		int32 Resolution = 384,
		bool bIncludeFourCanonicalViews = true,
		const FString& OptionalDiagnosticStripPngPath = TEXT(""),
		float MaxLayerSearchDepthCm = 25.0f,
		float HoverAlertThresholdMm = 22.0f);
}
