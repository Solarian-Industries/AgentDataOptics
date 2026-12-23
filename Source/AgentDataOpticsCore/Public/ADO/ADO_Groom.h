// Copyright 2026 Solarian Industries LLC. All Rights Reserved.
// Niagara Strand Groom (UGroomComponent) GPU VRAM readback & differential hair visibility Data Optics.
// Accepts UPrimitiveComponent* (any UGroomComponent*) so AgentDataOpticsCore has zero link dependency
// on HairStrandsCore when standalone; delegates to AgentDataOpticsGroom when HairStrands is enabled,
// or compiles inline when ADO_WITH_GROOM=1 (e.g., vendored builds).

#pragma once

#include "CoreMinimal.h"
#include "ADO/ADO_Config.h"
#include "ADO/ADO_Types.h"

class UPrimitiveComponent;

namespace ADO_NS
{
	ADO_API bool ReadActualGpuGroomStrandsForComponent(
		UPrimitiveComponent* GroomComp,
		FActualGpuGroomReadbackData& OutData);

	ADO_API FGroomValidationReport InspectGroomDataOptics(
		UPrimitiveComponent* GroomComponent,
		UPrimitiveComponent* OptionalHeadgearComponent = nullptr,
		int32 Resolution = 384,
		const FString& OptionalDiagnosticStripPngPath = TEXT(""));

	ADO_API FGroomBindingAuditReport AuditGroomCardBindingAndRbfHealth(
		UPrimitiveComponent* GroomComponent,
		float MinRequiredRbfSamples = 4.0f,
		float MinRbfNonCoplanarThicknessCm = 0.5f,
		const FString& OptionalDiagnosticStripPngPath = TEXT(""),
		int32 Resolution = 384);

	ADO_API FGroomBindingAutoFixReport AutoFixMetaHumanMediumGroomCardBinding(
		UPrimitiveComponent* GroomComponent,
		bool bRestoreDecimationOnGeneratedGuideGroups = true,
		bool bDisableGlobalInterpFallbackIfNoHairDesc = true,
		bool bRebuildBindingSynchronously = true,
		bool bSaveModifiedAssets = false);
}
