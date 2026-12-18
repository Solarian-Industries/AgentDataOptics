// Copyright Solarian Industries LLC. MIT License.
// Niagara Strand Groom (UGroomComponent) GPU VRAM readback & differential hair visibility Data Optics.

#pragma once

#include "CoreMinimal.h"
#include "ADO/ADO_Types.h"

#if ADO_WITH_GROOM

class UGroomComponent;
class UPrimitiveComponent;

namespace ADO_NS
{
	ADO_API bool ReadActualGpuGroomStrandsForComponent(
		UGroomComponent* GroomComp,
		FActualGpuGroomReadbackData& OutData);

	ADO_API FGroomValidationReport InspectGroomDataOptics(
		UGroomComponent* GroomComponent,
		UPrimitiveComponent* OptionalHeadgearComponent = nullptr,
		int32 Resolution = 384,
		const FString& OptionalDiagnosticStripPngPath = TEXT(""));
}

#endif // ADO_WITH_GROOM
