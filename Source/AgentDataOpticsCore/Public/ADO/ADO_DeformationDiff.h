// Copyright 2026 Solarian Industries LLC. All Rights Reserved.
// Pure-C++ Ground-Truth UGeometryCache Surface RMSE (ML Deformer / Morph / Alembic validation)
// and Pre-vs-Post Surface Deformation Diff Optics (ZERO UHT macros, vendor-safe).

#pragma once

#include "CoreMinimal.h"
#include "ADO/ADO_Config.h"
#include "ADO/ADO_Types.h"

#ifndef ADO_WITH_DEFORMATION_DIFF
	#define ADO_WITH_DEFORMATION_DIFF 1
#endif

#if ADO_WITH_DEFORMATION_DIFF

class UObject;
class UPrimitiveComponent;

namespace ADO_NS
{
	/**
	 * Per-vertex GPU-rendered mesh vs. ground-truth UGeometryCache RMSE & normal error report
	 * (designed for validating ML Deformer, MorphTarget compression, LOD baking, and Alembic parity).
	 */
	struct FGeometryCacheRmseReport
	{
		FString ComponentName;
		FString GeometryCacheName;
		bool bUsedHardwareRhi = false;
		bool bPassed = false;
		bool bUsedExactVertexIndexMatch = false;
		bool bVertexCountMismatch = false;
		FString FailureCode;
		int32 TrackIndex = 0;
		int32 SampleIndex = 0;
		int32 TargetVertexCount = 0;
		int32 CacheVertexCount = 0;
		int32 ComparedVertexCount = 0;
		float RmseMm = 0.0f;
		float MeanErrorMm = 0.0f;
		float P95ErrorMm = 0.0f;
		float MaxErrorMm = 0.0f;
		FVector WorstErrorWorldLocation = FVector::ZeroVector;
		float MeanNormalErrorDeg = 0.0f;
		float MaxNormalErrorDeg = 0.0f;
		TArray<FOpticsVertexOffender> TopOffenders;
		FString DiagnosticStripPngPath;
		FString SummaryJson;
		FString SummaryLog;
	};

	/**
	 * Pre-vs-Post surface deformation diff report comparing a baseline mesh/component against
	 * a deformed mesh/component (denting, muscle bulge, morph sculpt, or dynamic mesh edits).
	 */
	struct FSurfaceDeformationDiffReport
	{
		FString BaselineName;
		FString DeformedName;
		bool bUsedHardwareRhi = false;
		bool bPassed = false;
		bool bFallbackMaterialDetected = false;
		FString FailureCode;
		int32 BaselineVertexCount = 0;
		int32 DeformedVertexCount = 0;
		int32 DisplacedVertexCount = 0;
		float PeakDisplacementMm = 0.0f;
		float P95DisplacementMm = 0.0f;
		float MeanDisplacementMm = 0.0f;
		float DisplacedVolumeCm3 = 0.0f;
		float RimNormalTiltGainDeg = 0.0f;
		int32 PinnedBorderVertexCount = 0;
		float PinnedBorderMaxDriftMm = 0.0f;
		int32 FoldedOrDegenerateTriangleCount = 0;
		float MaxRelativeUvAreaStretchRatio = 1.0f;
		float P95RelativeUvAreaStretchRatio = 1.0f;
		float MaxRelativeUvAnisotropyRatio = 1.0f;
		float BaseRoughnessMean = -1.0f;
		float DeformedRoughnessMean = -1.0f;
		float RoughnessStrainDelta = 0.0f;
		FVector WorstDisplacementWorldLocation = FVector::ZeroVector;
		TArray<FOpticsVertexOffender> TopOffenders;
		FString DiagnosticStripPngPath;
		FString SummaryJson;
		FString SummaryLog;
	};

	ADO_API FGeometryCacheRmseReport CompareMeshToGeometryCacheOptics(
		UPrimitiveComponent* TargetComponent,
		UObject* GroundTruthCache,
		int32 SampleIndex = 0,
		float SampleTimeSec = 0.0f,
		int32 TrackIndex = 0,
		bool bCachePositionsInComponentSpace = true,
		float MaxAllowedRmseMm = 3.0f,
		float MaxAllowedErrorMm = 12.0f,
		int32 Resolution = 384,
		const FString& OptionalDiagnosticStripPngPath = TEXT(""));

	ADO_API FSurfaceDeformationDiffReport CompareMeshSurfaceDeformationOptics(
		UObject* BaselineMeshOrComponent,
		UObject* DeformedMeshOrComponent,
		FVector OptionalFocusCenterWorld = FVector::ZeroVector,
		float PinnedBorderOutsideRadiusCm = 0.0f,
		float MaxAllowedPinnedBorderDriftMm = 1.0f,
		float MinExpectedPeakDisplacementMm = 0.0f,
		int32 Resolution = 384,
		const FString& OptionalDiagnosticStripPngPath = TEXT(""));
}

#endif // ADO_WITH_DEFORMATION_DIFF
