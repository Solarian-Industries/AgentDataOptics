// Copyright 2026 Solarian Industries LLC. All Rights Reserved.
// Whole-silhouette cross-section contour peaks, bilateral depth/normal symmetry,
// TRUE 3D mirrored-surface vertex symmetry, Face Laplacian surface lumpiness,
// and tight 512px Face ROI Glossy Matcap strip.

#pragma once

#include "CoreMinimal.h"
#include "ADO/ADO_Types.h"

class UObject;

namespace ADO_NS
{
	ADO_API FContourAndSymmetryReport RunContourAndSymmetryDataOptics(
		UObject* TargetActorOrComponentOrAsset,
		int32 Resolution = 384,
		const FString& OptionalDiagnosticStripPngPath = TEXT(""),
		const FString& OptionalFaceRoiMatcapPngPath = TEXT(""),
		int32 FaceRoiResolution = 512);
}
