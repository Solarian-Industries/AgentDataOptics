// Copyright 2026 Solarian Industries LLC. All Rights Reserved.
// Pure-C++ MetaHuman / Modular Character Seam Differential Optics slice (ZERO UHT macros).
// Combines:
//   1. 3D paired open-boundary vertex audit from live GPU SkinCache VRAM (position gap mm,
//      normal divergence deg, tangent twist deg, shared bone delta mm) across LOD0..LOD3.
//   2. 4-angle zoomed seam-facing differential AOV matrix isolating exact GPU shading stage:
//      BaseColor/VT mismatch, WorldNormal step, ContactShadow line (CS ON vs OFF),
//      Subsurface Scattering bleed/profile step (SSS ON vs OFF), and Specular/Roughness step.
//   3. Pure-C++ 4-panel zoomed Seam Differential diagnostic strip PNG.

#pragma once

#include "CoreMinimal.h"
#include "ADO/ADO_Config.h"
#include "ADO/ADO_Types.h"

#ifndef ADO_WITH_SEAM_DIFF
	#define ADO_WITH_SEAM_DIFF 1
#endif

#if ADO_WITH_SEAM_DIFF

class UPrimitiveComponent;
class USkeletalMeshComponent;

namespace ADO_NS
{
	struct FModularSeamLodMetric
	{
		int32 LodIndex = 0;
		int32 PairedVertexCount = 0;
		float PositionGapP50Mm = 0.0f;
		float PositionGapP95Mm = 0.0f;
		float PositionGapMaxMm = 0.0f;
		float NormalDivergenceP95Deg = 0.0f;
		float NormalDivergenceMaxDeg = 0.0f;
		float TangentDivergenceP95Deg = 0.0f;
	};

	struct FModularSeamDifferentialReport
	{
		FString ComponentAName;
		FString ComponentBName;
		bool bUsedHardwareRhi = false;
		bool bPassed = false;
		FString PrimarySeamCause;
		TArray<FString> FailureCodes;

		// Stage 1: 3D paired open-boundary VRAM audit (active LOD)
		int32 ActiveLodA = 0;
		int32 ActiveLodB = 0;
		int32 PairedSeamVertexCount = 0;
		float VramPositionGapP50Mm = 0.0f;
		float VramPositionGapP95Mm = 0.0f;
		float VramPositionGapMaxMm = 0.0f;
		float VramNormalDivergenceP50Deg = 0.0f;
		float VramNormalDivergenceP95Deg = 0.0f;
		float VramNormalDivergenceMaxDeg = 0.0f;
		float VramTangentDivergenceP95Deg = 0.0f;
		FVector SeamCentroidWorld = FVector::ZeroVector;
		float SeamSpanCm = 0.0f;
		FVector WorstGapWorldLocation = FVector::ZeroVector;

		// Skeleton pose & component metadata diagnostics
		float MaxSharedBoneDeltaMm = 0.0f;
		float MaxSharedBoneRotDeltaDeg = 0.0f;
		FString WorstSharedBoneName;
		bool bComponentACastsContactShadow = false;
		bool bComponentBCastsContactShadow = false;
		FString SubsurfaceProfileNameA;
		FString SubsurfaceProfileNameB;
		bool bSubsurfaceProfilesMatch = true;
		bool bComponentAUsesVirtualTextures = false;
		bool bComponentBUsesVirtualTextures = false;

		// Cross-LOD sweep (LOD0..LOD3)
		int32 WorstLodIndex = 0;
		float WorstLodPositionGapP95Mm = 0.0f;
		float WorstLodNormalDivergenceP95Deg = 0.0f;
		TArray<FModularSeamLodMetric> LodMetrics;

		// Stage 2: 4-angle zoomed differential AOV & shading-stage attribution
		int32 EvaluatedViewCount = 0;
		int32 TotalBoundaryPixelCount = 0;
		int32 BackgroundCrackPixelCount = 0;
		float AovDepthStepP95Mm = 0.0f;
		float AovNormalStepP95Deg = 0.0f;
		float BaseColorStepP95 = 0.0f;
		float BaseColorSignedLumaBias = 0.0f; // Mean(LumA - LumB) along seam
		float LitBaselineStepP95 = 0.0f;
		float ContactShadowContributionP95 = 0.0f;
		float SssContributionP95 = 0.0f;
		float SpecularContributionP95 = 0.0f;
		FString WorstSeamViewName;
		FString DiagnosticStripPngPath;
		FString SummaryLog;
	};

	/**
	 * Performs surgical 3D VRAM open-boundary pairing (across LOD0..LOD3) plus 4-angle zoomed
	 * differential GPU shading-stage attribution (BaseColor, WorldNormal, ContactShadows ON/OFF,
	 * SubsurfaceScattering ON/OFF, Specular ON/OFF) between two modular skin/mesh components
	 * (e.g., MetaHuman Body and Face).
	 */
	ADO_API FModularSeamDifferentialReport RunModularSeamDifferentialOptics(
		UPrimitiveComponent* ComponentA,
		UPrimitiveComponent* ComponentB,
		int32 Resolution = 384,
		const FString& OptionalDiagnosticStripPngPath = TEXT(""),
		bool bAuditLods0To3 = true,
		float SeamPairMaxSearchMm = 25.0f,
		float MaxAllowedGapP95Mm = 0.5f,
		float MaxAllowedNormalStepP95Deg = 8.0f,
		float MaxAllowedBaseColorStepP95 = 0.035f,
		float MaxAllowedShadingStageStepP95 = 0.035f);

	struct FModularSeamFixReport
	{
		bool bSuccess = false;
		int32 WeldedLodCount = 0;
		int32 TotalWeldedBoundaryVertices = 0;
		int32 TotalFeatheredInteriorVertices = 0;
		int32 TotalCopiedSkinWeightVertices = 0;
		float MaxClosedPositionGapMm = 0.0f;
		float MaxPreWeldNormalDivergenceDeg = 0.0f;
		bool bDisabledContactShadows = false;
		bool bSyncedTickGroupAndDisabledURO = false;
		bool bUnifiedSubsurfaceProfile = false;
		int32 RebuiltGroomBindingCount = 0;
		TArray<FString> InvalidatedGroomBindingNames;
		FString SummaryLog;
	};

	/**
	 * Native C++ MetaHuman / Modular Character Seam Auto-Fixer (stock UE 5.9+ compatible, zero Blueprints):
	 *   1. Welds open-boundary Body seam vertices onto Face seam vertices (0.000 mm gap, preserving Face DNA)
	 *      with smooth interior-ring feathering across authored LODs (supports both 1:1 LODs and 8-LOD Face / 4-LOD Body MetaHumans).
	 *   2. Computes cross-mesh area-weighted shared smooth vertex normals across Body + Face incident triangles,
	 *      re-orthonormalizes tangents, and locks BuildSettings.bRecomputeNormals = false so UE 5.9 rebuilds preserve them.
	 *   3. Copies paired Face seam bone skin weights onto Body seam vertices for zero dynamic separation in animation.
	 *   4. Disables bCastContactShadow on split skin components, syncs Face tick group to TG_PostPhysics +
	 *      AddTickPrerequisiteComponent(Body) with URO disabled, and unifies SubsurfaceProfile parity.
	 * Only saves modified packages to disk when bSaveModifiedAssets = true.
	 */
	ADO_API FModularSeamFixReport AutoFixModularCharacterSeams(
		USkeletalMeshComponent* BodyComponent,
		USkeletalMeshComponent* FaceComponent,
		bool bWeldGeometryAndNormalsAcrossLods = true,
		bool bCopySeamSkinWeights = true,
		bool bDisableContactShadows = true,
		bool bSyncTickGroupAndDisableURO = true,
		bool bUnifySubsurfaceProfile = true,
		float SeamPairMaxSearchMm = 25.0f,
		float PositionFeatherRadiusCm = 2.5f,
		bool bSaveModifiedAssets = false);

	// -------------------------------------------------------------------------
	// MetaHuman Baked Skin Texture Seam Audit & AutoFix (UE 5.9 Known Issue,
	// companion to upstream PR #15584 & PR #15578)
	// -------------------------------------------------------------------------

	struct FMetaHumanBakedTextureSeamMetric
	{
		FString ComponentName;
		FString MaterialName;
		FString ParameterName;
		FString TexturePath;
		int32 Width = 0;
		int32 Height = 0;
		float BlackGutterPercent = 0.0f;
		int32 BorderBlackAdjacentPixels = 0;
		bool bVirtualTextured = false;
		bool bNeedsDilation = false;
	};

	struct FMetaHumanBakedTextureSeamReport
	{
		bool bPassed = false;
		bool bFoundHeadBentNormalSwitch = false;
		bool bFoundBodyBentNormalSwitch = false;
		bool bHeadUseBentNormal = false;
		bool bBodyUseBentNormal = false;
		bool bFoundHeadMaterialAOSwitch = false;
		bool bFoundBodyMaterialAOSwitch = false;
		bool bHeadUseMaterialAO = false;
		bool bBodyUseMaterialAO = false;
		float HeadMicroSkinTiling = 0.0f;
		float BodyMicroSkinTiling = 0.0f;
		bool bIndirectLightingSwitchMismatch = false;
		bool bMicroTilingMismatch = false;
		int32 UnpaddedTextureCount = 0;
		float MaxBlackGutterPercent = 0.0f;
		TArray<FString> FailureCodes;
		TArray<FMetaHumanBakedTextureSeamMetric> TextureMetrics;
		FString SummaryLog;
	};

	struct FMetaHumanBakedTextureSeamFixReport
	{
		bool bSuccess = false;
		int32 DilatedTextureCount = 0;
		int32 TotalDilatedPixels = 0;
		bool bHarmonizedIndirectSwitches = false;
		bool bHarmonizedMicroSkinTiling = false;
		bool bRanGeometrySeamWeld = false;
		FString SummaryLog;
	};

	/**
	 * Audits assembled MetaHuman Body & Face materials and baked skin textures for UE 5.9's indirect-lighting
	 * and UV-gutter texture seam issues (back of shoulders, waist, and head/body collar):
	 *   1. METAHUMAN_BAKED_UV_GUTTER_BLACK_BLEED: pure #000000 UV-gutter pixels immediately bordering valid
	 *      skin pixels on baked BaseColor/Scatter Virtual Textures (bleeds dark lines across VT mips).
	 *   2. METAHUMAN_BAKED_SKIN_TEXTURES_UNINSPECTABLE: skin textures were discovered, but 0 had an inspectable
	 *      single-block TSF_BGRA8 source (e.g. TSF_RGBA16 or multi-tile UDIM).
	 *   3. METAHUMAN_HEAD_BODY_INDIRECT_AO_MISMATCH: Head enables "Use Bent Normal" / "Use Material AO"
	 *      while Body disables them, creating a sharp indirect-lighting brightness step across the collar.
	 *   4. METAHUMAN_HEAD_BODY_MICRO_TILING_MISMATCH: Head vs Body "Micro Skin Tiling" mismatch (e.g. 44 vs 70).
	 * Works under both hardware RHI and -NullRHI headless CI.
	 */
	ADO_API FMetaHumanBakedTextureSeamReport AuditMetaHumanBakedTextureSeams(
		USkeletalMeshComponent* BodyComponent,
		USkeletalMeshComponent* FaceComponent,
		float MaxAllowedBlackGutterPercent = 0.5f,
		float MaxAllowedMicroTilingRatio = 1.20f);

	/**
	 * Stock-UE-5.9 Native C++ One-Call Fix for MetaHuman Baked Skin Texture Seams (PR #15584):
	 *   1. Runs fast O(N) 8-neighbor frontier-BFS RGB-only UV-gutter dilation (preserving Alpha verbatim) directly on
	 *      unpadded TC_Default/TC_BC7 TSF_BGRA8 baked skin textures referenced by Body & Face (skipping engine
	 *      /Engine/ & /MetaHumanCharacter/ templates so only character-owned assets in /Game/ are modified).
	 *      MaxDilationPasses <= 0 flood-fills 100% of the empty gutter across every mip level down to 2x2/1x2;
	 *      positive N caps the dilation radius to N px.
	 *   2. Harmonizes Head/Body indirect-lighting switches ("Use Bent Normal", "Use Material AO") and
	 *      "Micro Skin Tiling" scalar across all character-owned MaterialInstanceConstants (unwrapping runtime
	 *      UMaterialInstanceDynamic wrappers created by MetaHuman Face RigLogic) so indirect lighting
	 *      and pore scale match seamlessly across the collar.
	 *   3. Optionally chains AutoFixModularCharacterSeams when bAlsoRunGeometrySeamWeld = true.
	 * Only saves modified packages to disk when bSaveModifiedAssets = true.
	 */
	ADO_API FMetaHumanBakedTextureSeamFixReport AutoFixMetaHumanBakedTextureSeams(
		USkeletalMeshComponent* BodyComponent,
		USkeletalMeshComponent* FaceComponent,
		bool bDilateBakedSkinTextures = true,
		int32 MaxDilationPasses = 0,
		bool bHarmonizeIndirectLightingSwitches = true,
		bool bHarmonizeMicroSkinTiling = true,
		bool bAlsoRunGeometrySeamWeld = false,
		bool bSaveModifiedAssets = false);
}

#endif // ADO_WITH_SEAM_DIFF
