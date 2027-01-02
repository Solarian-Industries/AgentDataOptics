// Copyright 2026 Solarian Industries LLC. All Rights Reserved.
// Pure-C++ Lumen / Substrate Lookdev Data Optics slice (ZERO UHT macros).
// Audits float32 BaseColor, WorldNormal, and SceneColorHDR buffers for Lumen coal/snow
// albedo bounds, HDR highlight clipping, crushed blacks, and grazing-angle Fresnel glare.

#pragma once

#include "CoreMinimal.h"
#include "ADO/ADO_Config.h"
#include "ADO/ADO_Types.h"

#ifndef ADO_WITH_LUMEN_LOOKDEV
	#define ADO_WITH_LUMEN_LOOKDEV 1
#endif

#if ADO_WITH_LUMEN_LOOKDEV

class AActor;
class UObject;
class UPrimitiveComponent;

namespace ADO_NS
{
	/** An unlit plane or backdrop that still affects the scene's lighting. */
	struct FLightingBackdrop
	{
		/** Name shown in the level's Outliner. */
		FString ActorLabel;
		FString ComponentPath;
		FString MeshName;
		FString MaterialName;
		/** Why it was taken for a backdrop. */
		FString Reason;
		bool bCastsShadow = false;
		bool bInDistanceFieldLighting = false;
	};

	struct FLumenLookdevReport
	{
		FString TargetName;
		bool bPassed = false;
		bool bUsedHardwareRhi = false;
		bool bFallbackMaterialDetected = false;
		bool bDetectedCoalAlbedoTrap = false;
		bool bDetectedSnowAlbedoTrap = false;
		bool bDetectedHdrClipping = false;
		bool bDetectedGrazingFresnelGlare = false;
		bool bDetectedNanOrInfFireflies = false;
		bool bDetectedCrushedShadows = false;
		bool bDetectedNegativeNoVReflectionRisk = false;
		bool bDetectedSubGeometricReflectionBlackSpots = false;
		FString FailureCode;
		int32 EvaluatedViewCount = 0;
		int32 NanOrInfPixelCount = 0;
		int32 ForegroundPixelCount = 0;
		int32 ShadowCastingBackdropCount = 0;
		int32 DistanceFieldBackdropCount = 0;
		TArray<FLightingBackdrop> Backdrops;
		float MeanBaseColorLuminance = 0.0f;
		float DarkCoalRatio = 0.0f;
		float BlownSnowRatio = 0.0f;
		float HdrClippedHighlightRatio = 0.0f;
		float CrushedBlackRatio = 0.0f;
		float GrazingFresnelGlareRatio = 0.0f;
		float NegativeNoVRatio = 0.0f;
		float SubGeometricReflectionBlackSpotRatio = 0.0f;
		float EstimatedDynamicRangeStops = 0.0f;
		float CheckerboardScore = 0.0f;
		FString WorstViewName;
		FString DiagnosticStripPngPath;
		FString WorstViewStripPngPath;
		FString SummaryLog;
	};

	struct FLumenLightingHazardsReport
	{
		FString TargetName;
		bool bPassed = false;
		bool bLumenCardSharingActive = false;
		bool bLumenHardwareRayTracingActive = false;
		bool bLumenHitLightingActive = false;
		bool bRayTracedShadowsEnabled = false;
		int32 InspectedPrimitiveCount = 0;
		int32 InspectedMaterialCount = 0;
		int32 InspectedLightCount = 0;
		int32 CardSharingCpdCollisionCount = 0;
		int32 MaskedRefractionHazardMaterialCount = 0;
		int32 RtShadowCapsuleLeakLightCount = 0;
		int32 MaskedLandscapeBlockingLumenCount = 0;
		int32 NiagaraHwrtShadowAliasComponentCount = 0;
		int32 ShadowCastingBackdropCount = 0;
		int32 DistanceFieldBackdropCount = 0;
		int32 VsmNaniteSkinnedRigidComponentCount = 0;
		int32 VsmNonNaniteGhostShadowComponentCount = 0;
		int32 VsmDistantPointLightThrashCount = 0;
		int32 LocalExposurePreExposureHazardVolumeCount = 0;
		int32 HwrtCubeArrayOpcodeMaterialCount = 0;
		int32 WaterBodyStaticShadowComponentCount = 0;
		int32 GroomZeroRbfGlobalInterpCrashComponentCount = 0;
		int32 SkinnedNaniteMaskedMorphCrashCount = 0;
		int32 DynamicMaskedFollowerHwrtSbtCount = 0;
		int32 MissingMaterialUsageFlagCount = 0;
		int32 ConformalFollowerVsmSelfShadowCount = 0;
		int32 FloatingDebugTextOrWidgetShadowCount = 0;
		bool bHwrtMaskedRefractionPhantomRayRisk = false;
		bool bDfaoHistoryVelocityOffsetRisk = false;
		bool bHzbOcclusionFlushOrStereoRisk = false;
		TArray<FString> CardSharingCpdOffendingComponents;
		TArray<FString> CardSharingCpdOffendingMaterials;
		TArray<FString> MaskedRefractionHazardNames;
		TArray<FString> RtShadowCapsuleLeakLightNames;
		TArray<FString> MaskedLandscapeNames;
		TArray<FString> NiagaraHwrtShadowAliasNames;
		TArray<FLightingBackdrop> Backdrops;
		TArray<FString> VsmNaniteSkinnedRigidNames;
		TArray<FString> VsmNonNaniteGhostShadowNames;
		TArray<FString> VsmDistantPointLightThrashNames;
		TArray<FString> LocalExposurePreExposureHazardNames;
		TArray<FString> HwrtCubeArrayOpcodeMaterialNames;
		TArray<FString> WaterBodyStaticShadowNames;
		TArray<FString> GroomZeroRbfGlobalInterpCrashNames;
		TArray<FString> SkinnedNaniteMaskedMorphCrashNames;
		TArray<FString> DynamicMaskedFollowerHwrtSbtNames;
		TArray<FString> MissingMaterialUsageFlagNames;
		TArray<FString> ConformalFollowerVsmSelfShadowNames;
		TArray<FString> FloatingDebugTextOrWidgetShadowNames;
		TArray<FString> FailureCodes;
		TArray<FString> RecommendedActions;
		FString FailureCode;
		FString SummaryLog;
	};

	struct FLumenCardSharingAutoFixReport
	{
		bool bSuccess = false;
		bool bAppliedGlobalCVarFallback = false;
		int32 BeforeCollisionCount = 0;
		int32 AfterCollisionCount = 0;
		int32 FixedMaterialCount = 0;
		int32 SkippedReadOnlyEngineMaterialCount = 0;
		TArray<FString> FixedMaterialNames;
		TArray<FString> SkippedMaterialNames;
		FString SummaryLog;
	};

	/**
	 * Captures float32 BaseColor, WorldNormal, SceneDepth, and SceneColorHDR on TargetActor (or component's owner)
	 * and evaluates Lumen/Substrate physical albedo energy bounds, HDR clipping, grazing Fresnel glare,
	 * and normal-vs-depth reflection black-spot hazards (UE-350323: NoV <= 0 & sub-geometric reflection vectors).
	 */
	ADO_API FLumenLookdevReport RunLumenLookdevDataOptics(
		AActor* TargetActor,
		int32 Resolution = 384,
		float MaxAllowedCoalRatio = 0.20f,
		float MaxAllowedSnowRatio = 0.15f,
		float MaxAllowedHdrClipRatio = 0.05f,
		float MaxAllowedGrazingGlareRatio = 0.12f,
		const FString& OptionalDiagnosticStripPngPath = TEXT(""),
		float MaxAllowedCrushedBlackRatio = 1.0f,
		float MaxAllowedNegativeNoVRatio = 1.0f,
		float MaxAllowedSubGeoBlackSpotRatio = 1.0f);

	/**
	 * Audits a UWorld, AActor, UPrimitiveComponent, or UMaterialInterface (defaults to active Editor world when null)
	 * for deterministic UE 5.9 Lumen / VSM / Local Exposure / HWRT / Classic RT Shadows / DFAO / HZB lighting hazards:
	 *   - LUMEN_CARD_SHARING_CPD_COLLISION (UE-313528: Nanite Custom Primitive Data shared surface cache cards)
	 *   - LUMEN_HWRT_MASKED_REFRACTION_PHANTOM_RAY_RISK (HitLighting + MaxRefractionBounces > 0 + BLEND_Masked)
	 *   - RT_SHADOWS_CAPSULE_SOURCE_LENGTH_LEAK_RISK (Classic RT Shadows SourceLength > 0 on SSS/TwoSidedFoliage/Eye/Hair)
	 *   - LUMEN_HWRT_MASKED_LANDSCAPE_SHADOW_BLOCK (UE-347428: HWRT + masked landscape with Landscape.VertexMask=0)
	 *   - LUMEN_DYNAMIC_RT_NIAGARA_MESHCARDS_ALIAS_RISK (HWRT + CastShadow Niagara mesh particle GPUScene slot aliasing)
	 *   - LOOKDEV_UNLIT_BACKDROP_CASTS_SHADOW (unlit planes or backdrops casting shadows)
	 *   - LOOKDEV_UNLIT_BACKDROP_IN_DISTANCE_FIELD (the same, counted in distance field lighting)
	 *   - VSM_NANITE_SKINNED_RIGID_INVALIDATION_RISK (UE-328823: Nanite skinned meshes ignoring Rigid/Static VSM behavior)
	 *   - VSM_NONNANITE_UNREFERENCED_GHOST_SHADOW_RISK (UE-384626: Non-Nanite ghost shadows with IncludeInCoarsePages=0)
	 *   - VSM_DISTANT_POINT_LIGHT_CACHE_THRASH_RISK (UE-351204: clean distant VSM local lights evicted every frame)
	 *   - LOCAL_EXPOSURE_PREEXPOSURE_SWING_RISK (UE-327117: Bilateral Local Exposure / Manual PreExposure swings)
	 *   - HWRT_TEXTURE_CUBE_ARRAY_SAMPLE_OPCODE_ERROR (UE-263190: TextureCubeArray Sample() failing DXR closesthit compile)
	 *   - WATER_BODY_STATIC_SHADOW_BAKE_RISK (UE-238815: internal WaterBodyInfoMeshComponent baking static shadows)
	 *   - DFAO_HISTORY_VELOCITY_UV_OFFSET_RISK (UE-261854: Non-Lumen DFAO double-scaled velocity UV offset)
	 *   - HZB_OCCLUSION_FLUSH_OR_STEREO_RISK (UE-347709 FlushRHIThread stall & UE-347065 Instanced Stereo left-eye culling)
	 * Works under both Hardware RHI and -NullRHI with zero extra UE plugin dependencies.
	 */
	ADO_API FLumenLightingHazardsReport AuditLumenAndRayTracingSceneHazards(
		UObject* TargetWorldOrActorOrMaterial = nullptr);

	/**
	 * Stock-UE-5.9 one-call AutoFix for UE-313528 (Lumen Card Sharing corrupting emissive/albedo on Nanite
	 * materials using Custom Primitive Data). Default mode adds an idempotent, zero-shader-cost disconnected
	 * ActorPositionWS node to each offending user material (dead-code-eliminated by HLSL compiler while setting
	 * CachedExpressionData.bHasWorldPosition = true so ONLY CPD materials opt out of card sharing).
	 * Pass bUseGlobalCVarFallback = true to instead set r.LumenScene.SurfaceCache.DetectCardSharingCompatibility 0.
	 */
	ADO_API FLumenCardSharingAutoFixReport AutoFixLumenCardSharingForCustomPrimitiveData(
		UObject* TargetWorldOrActorOrMaterial = nullptr,
		bool bUseGlobalCVarFallback = false,
		bool bSaveModifiedAssets = false);
}

#endif // ADO_WITH_LUMEN_LOOKDEV
