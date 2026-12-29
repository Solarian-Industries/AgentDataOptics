// Copyright 2026 Solarian Industries LLC. All Rights Reserved.
// Two-sided zone-stratified 3D garment fit metrology (poke-through + hovering/floating),
// open boundary rim (collar/cuff/hem) 3D clearance, Tailor's Cutaway 2D orthographic slice PNG strip,
// and pre-sim vs post-sim Chaos Cloth VRAM settle delta (catching collider inflation & frozen cloth).

#pragma once

#include "CoreMinimal.h"
#include "ADO/ADO_Types.h"

class UPrimitiveComponent;

namespace ADO_NS
{
	ADO_API FGarmentFitReport RunGarmentFitDataOptics(
		UPrimitiveComponent* BodyComponent,
		UPrimitiveComponent* GarmentComponent,
		const FString& OptionalCutawayStripPngPath = TEXT(""),
		int32 Resolution = 384,
		float CollarMaxP90Mm = 18.0f,
		float ShoulderMaxP90Mm = 14.0f,
		float UpperBackMaxP90Mm = 22.0f,
		float UpperChestMaxP90Mm = 28.0f,
		float PokeThroughFloorMm = -1.0f,
		const FString& GarmentStyle = TEXT("custom"),
		const TArray<UPrimitiveComponent*>& OptionalAdditionalSupportComponents = TArray<UPrimitiveComponent*>());

	ADO_API FClothSettleDeltaReport RunClothSettleDeltaOptics(
		UPrimitiveComponent* BodyComponent,
		UPrimitiveComponent* ClothComponent,
		int32 PreSettleSubsteps = 30,
		float StepDeltaSec = 0.0166667f,
		float MaxAllowedInflationHoverDeltaMm = 8.0f,
		float MinExpectedFreeDrapeSagMm = 2.0f,
		const FString& GarmentStyle = TEXT("custom"),
		const TArray<UPrimitiveComponent*>& OptionalAdditionalSupportComponents = TArray<UPrimitiveComponent*>());

	/**
	 * Single-call GPU-deformer ablation diff comparing pre-deformer CPU Chaos Cloth / skinned garment positions
	 * against live post-deformer GPU FGPUSkinCache VRAM (covering any UMeshDeformer or FSceneViewExtension without
	 * manual CVar toggling). Measures peak/P95 GPU push displacement (mm), normal flip / inversion count,
	 * pre-vs-post poke-through counts, and pre-vs-post anterior bust-apex clearance.
	 */
	ADO_API FGarmentDeformerAblationReport RunGarmentDeformerAblationOptics(
		UPrimitiveComponent* BodyComponent,
		UPrimitiveComponent* GarmentComponent,
		const FString& OptionalStripPngPath = TEXT(""),
		int32 Resolution = 384,
		float MaxAllowedDeformerPushMm = 25.0f,
		float MaxAllowedNormalFlipDeg = 75.0f,
		float MaxAllowedRescuePostClearanceMm = 8.0f,
		float MaxAllowedCollarRimOverPushMm = 10.0f);
}
