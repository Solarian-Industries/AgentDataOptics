// Copyright 2026 Solarian Industries LLC. All Rights Reserved.
// Engine-native Destructible (UGeometryCollection / UGeometryCollectionComponent) Data Optics:
// intact RootProxy pinholes, RootProxy -> Collection depth pop, and internal fracture face fallback checks.

#pragma once

#include "CoreMinimal.h"
#include "ADO/ADO_Types.h"

#if ADO_WITH_GEOMETRY_COLLECTION

class UObject;

namespace ADO_NS
{
	ADO_API FDestructibleValidationReport InspectDestructibleDataOptics(
		UObject* TargetGeometryCollectionOrComponent,
		int32 Resolution = 384,
		const FString& OptionalDiagnosticStripPngPath = TEXT(""));
}

#endif // ADO_WITH_GEOMETRY_COLLECTION
