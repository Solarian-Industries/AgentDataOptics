// Copyright 2026 Solarian Industries LLC. All Rights Reserved.
// Pure-C++ Character Bare-Skin & Texture Purity Optics Lens
// Detects baked MetaHuman grey/colored underwear albedo, baked tank-top/bra/waistband normal & roughness
// seam impressions, active Underwear_Mask / Use Body Hider material parameters, and localized sub-zone
// micro-normal stucco hotspots across skeleton-derived anatomical bare-skin zones
// (ZERO UHT macros, ZERO extra UE plugin dependencies, vendor-safe via ADO_NS / ADO_API).

#pragma once

#include "CoreMinimal.h"
#include "ADO/ADO_Config.h"
#include "ADO/ADO_Types.h"

#ifndef ADO_WITH_BARE_SKIN_OPTICS
	#define ADO_WITH_BARE_SKIN_OPTICS 1
#endif

#if ADO_WITH_BARE_SKIN_OPTICS

class UObject;

namespace ADO_NS
{
	struct FBareSkinOpticsConfig
	{
		/** Per-panel square pixel resolution for front/back orthographic unlit G-Buffer & CPU texture projection (default 384). */
		int32 Resolution = 384;

		/** Minimum allowed ratio (0..1) of PelvisGroinGlutes HSV saturation (chroma) to reference bare-skin chroma (UpperChestShoulders + UpperThighs) before flagging SKIN_BAKED_GREY_UNDERWEAR_ALBEDO (default 0.48). */
		float MinAllowedPelvisToSkinChromaRatio = 0.48f;

		/** Maximum allowed linear RGB Euclidean delta between PelvisGroinGlutes and adjacent UpperThighs/Midriff bare skin before flagging SKIN_BAKED_GREY_UNDERWEAR_ALBEDO (default 0.22). */
		float MaxAllowedPelvisToSkinAlbedoDelta = 0.22f;

		/** Maximum allowed concentrated shading-normal step (deg) across smooth-geometry waistband/underbust-bra/brief-hem horizons before flagging SKIN_BAKED_GARMENT_NORMAL_OR_ROUGHNESS_IMPRESSION (default 14.0 deg). */
		float MaxAllowedGarmentHorizonNormalStepDeg = 14.0f;

		/** Maximum allowed linear Roughness step (0..1) across smooth-geometry waistband/bra/brief-hem horizons before flagging SKIN_BAKED_GARMENT_NORMAL_OR_ROUGHNESS_IMPRESSION (default 0.18). */
		float MaxAllowedGarmentHorizonRoughnessStep = 0.18f;

		/** Maximum allowed localized 8x8 sub-zone micro-normal roughness hotspot (deg) when > 2.4x median skin sub-zone roughness before flagging SKIN_LOCALIZED_NORMAL_STUCCO_HOTSPOT (default 6.5 deg). */
		float MaxAllowedSubZoneNormalStuccoDeg = 6.5f;

		/** Optional output path for a pure-C++ 4-panel bare-skin purity diagnostic strip PNG. */
		FString OptionalDiagnosticStripPngPath;
	};

	struct FBareSkinZoneMetric
	{
		FString ZoneName;
		int32 SampleCount = 0;
		float MeanLinearLuminance = 0.0f;
		float MeanHsvChroma = 0.0f;
		float MeanRoughness = -1.0f;
		float MicroNormalRoughnessDeg = 0.0f;
	};

	struct FBareSkinOpticsReport
	{
		bool bPassed = false;
		bool bUsedHardwareRhi = false;
		FString TargetName;
		int32 InspectedSkinComponentCount = 0;
		int32 InspectedMaterialSlotCount = 0;

		/** Primary failure code (or NONE): BARE_SKIN_INVALID_TARGET, WORLD_GRID_FALLBACK_MATERIAL, SKIN_ACTIVE_UNDERWEAR_MASK_OR_BODY_HIDER, SKIN_BAKED_GREY_UNDERWEAR_ALBEDO, SKIN_BAKED_GARMENT_NORMAL_OR_ROUGHNESS_IMPRESSION, SKIN_LOCALIZED_NORMAL_STUCCO_HOTSPOT. */
		FString FailureCode = TEXT("NONE");
		TArray<FString> FailureCodes;

		/** Active scalar/switch/texture material parameters indicating enabled underwear or body-hider masks. */
		TArray<FString> ActiveUnderwearOrBodyHiderParams;

		/** Reference bare-skin HSV saturation (chroma, 0..1) averaged across UpperChestShoulders and UpperThighs. */
		float ReferenceSkinChroma = 0.0f;

		/** Pelvis/groin/glutes HSV saturation (chroma, 0..1). */
		float PelvisZoneChroma = 0.0f;

		/** Ratio PelvisZoneChroma / ReferenceSkinChroma (< 0.48 on chromatic skin indicates baked achromatic grey underwear shorts). */
		float PelvisToSkinChromaRatio = 1.0f;

		/** Linear RGB Euclidean color jump between PelvisGroinGlutes and adjacent bare UpperThighs/Midriff skin. */
		float PelvisToSkinAlbedoDelta = 0.0f;

		/** Peak shading-normal ridge step (deg) along smooth-geometry waistband, bra-band, or brief-leg horizons. */
		float MaxGarmentHorizonNormalStepDeg = 0.0f;

		/** Peak G-Buffer / SRMF linear Roughness step [0..1] along smooth-geometry waistband, bra-band, or brief-leg horizons. */
		float MaxGarmentHorizonRoughnessStep = 0.0f;

		FString WorstGarmentImpressionHorizon;

		/** Median sub-zone micro-normal roughness (deg) across all bare-skin sub-patches. */
		float MedianSubZoneNormalRoughnessDeg = 0.0f;

		/** Peak localized sub-zone micro-normal stucco roughness (deg) across 8x8 anatomical sub-patches. */
		float MaxSubZoneNormalStuccoDeg = 0.0f;

		FString WorstStuccoSubZoneLabel;

		TArray<FBareSkinZoneMetric> ZoneMetrics;
		TArray<FOpticsVertexOffender> TopOffenders;
		FString DiagnosticStripPngPath;
		FString SummaryJson;
		FString SummaryLog;
	};

	/**
	 * Audits a character AActor or USkinnedMeshComponent/UPrimitiveComponent expected to represent clean bare skin
	 * across 5 skeleton-derived 3D anatomical zones (UpperChestShoulders, UnderbustMidriff, PelvisGroinGlutes,
	 * UpperThighs, MidBack), unlit G-Buffers (BaseColor, WorldNormal, Roughness) + CPU TextureSource UV0 fallback,
	 * and reflected material parameters to catch baked MetaHuman grey underwear albedo, tank-top/bra/waistband
	 * normal & SRMF roughness impressions, active Underwear_Mask / Use Body Hider switches, and localized normal stucco.
	 */
	ADO_API FBareSkinOpticsReport AuditCharacterBareSkinAndTexturePurity(
		UObject* TargetActorOrComponent,
		const FBareSkinOpticsConfig& Config = FBareSkinOpticsConfig());
}

#endif // ADO_WITH_BARE_SKIN_OPTICS
