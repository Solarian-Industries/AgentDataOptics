// Copyright 2026 Solarian Industries LLC. All Rights Reserved.
// Zero-UHT runtime registry for optional UE plugin backends (HairStrands Groom & GeometryCache).
// Allows standalone AgentDataOptics to ship with ZERO required non-default UE plugins while
// dynamically loading AgentDataOpticsGroom / AgentDataOpticsGeoCache when those UE plugins are enabled.

#pragma once

#include "CoreMinimal.h"
#include "ADO/ADO_Config.h"
#include "ADO/ADO_Types.h"

class UAnimSequenceBase;
class UObject;
class UPrimitiveComponent;

namespace ADO_NS
{
	struct FGeometryCacheRmseReport;

	struct FGroomBackendHooks
	{
		using FInspectGroomFn = FGroomValidationReport(*)(
			UPrimitiveComponent* GroomComponent,
			UPrimitiveComponent* OptionalHeadgearComponent,
			int32 Resolution,
			const FString& OptionalDiagnosticStripPngPath);

		using FReadGroomStrandsFn = bool(*)(
			UPrimitiveComponent* GroomComponent,
			FActualGpuGroomReadbackData& OutData);

		using FInspectGroomAssetFn = bool(*)(
			UObject* TargetAsset,
			int32& OutStrandCount,
			int32& OutVertexCount,
			TArray<FName>& OutMaterialSlotNames,
			TArray<FString>& OutFallbackMaterialSlotNames);

		using FAuditGroomBindingFn = FGroomBindingAuditReport(*)(
			UPrimitiveComponent* GroomComponent,
			float MinRequiredRbfSamples,
			float MinRbfNonCoplanarThicknessCm,
			const FString& OptionalDiagnosticStripPngPath,
			int32 Resolution);

		using FAutoFixGroomBindingFn = FGroomBindingAutoFixReport(*)(
			UPrimitiveComponent* GroomComponent,
			bool bRestoreDecimationOnGeneratedGuideGroups,
			bool bDisableGlobalInterpFallbackIfNoHairDesc,
			bool bRebuildBindingSynchronously,
			bool bSaveModifiedAssets);

		using FDoesGroomMaterialSlotRequireHairStrandsUsageFn = bool(*)(
			UPrimitiveComponent* GroomComponent,
			int32 MaterialSlotIndex);

		using FHasZeroRbfGlobalInterpCrashHazardFn = bool(*)(
			const UPrimitiveComponent* GroomComponent,
			TArray<int32>* OutAffectedGroups);

		using FRebuildGroomBindingAndRefreshComponentFn = bool(*)(
			UObject* BindingAssetObj,
			UActorComponent* GroomComponentObj);

		using FAuditGroomGravityDrapeFn = FGroomGravityDrapeReport(*)(
			UPrimitiveComponent* GroomComponent,
			UPrimitiveComponent* BodyOrHeadMeshComponent,
			UAnimSequenceBase* OptionalAnimationAsset,
			const FGroomGravityDrapeConfig& Config);

		FInspectGroomFn InspectGroom = nullptr;
		FReadGroomStrandsFn ReadStrands = nullptr;
		FInspectGroomAssetFn InspectGroomAsset = nullptr;
		FAuditGroomBindingFn AuditGroomCardBindingAndRbfHealth = nullptr;
		FAutoFixGroomBindingFn AutoFixMetaHumanMediumGroomCardBinding = nullptr;
		FDoesGroomMaterialSlotRequireHairStrandsUsageFn DoesMaterialSlotRequireHairStrandsUsage = nullptr;
		FHasZeroRbfGlobalInterpCrashHazardFn HasZeroRbfGlobalInterpCrashHazard = nullptr;
		FRebuildGroomBindingAndRefreshComponentFn RebuildBindingAndRefreshComponent = nullptr;
		FAuditGroomGravityDrapeFn AuditGroomGravityDrape = nullptr;
	};

	struct FGeoCacheBackendHooks
	{
		using FCompareGeoCacheFn = FGeometryCacheRmseReport(*)(
			UPrimitiveComponent* TargetComponent,
			UObject* GroundTruthCache,
			int32 SampleIndex,
			float SampleTimeSec,
			int32 TrackIndex,
			bool bCachePositionsInComponentSpace,
			float MaxAllowedRmseMm,
			float MaxAllowedErrorMm,
			int32 Resolution,
			const FString& OptionalDiagnosticStripPngPath);

		FCompareGeoCacheFn CompareMeshToGeometryCache = nullptr;
	};

	ADO_API void RegisterGroomBackend(const FGroomBackendHooks& Hooks);
	ADO_API void UnregisterGroomBackend();
	ADO_API bool TryGetGroomBackend(FGroomBackendHooks& OutHooks);
	ADO_API bool IsGroomBackendAvailable();

	ADO_API void RegisterGeoCacheBackend(const FGeoCacheBackendHooks& Hooks);
	ADO_API void UnregisterGeoCacheBackend();
	ADO_API bool TryGetGeoCacheBackend(FGeoCacheBackendHooks& OutHooks);
	ADO_API bool IsGeoCacheBackendAvailable();
}
