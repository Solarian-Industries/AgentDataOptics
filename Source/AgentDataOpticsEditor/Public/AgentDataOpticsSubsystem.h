// Copyright 2026 Solarian Industries LLC. All Rights Reserved.

#pragma once

#include "CoreMinimal.h"
#include "EditorSubsystem.h"
#include "ToolsetCore/ToolsetProvider.h"
#include "ToolsetCore/ToolsetRegistration.h"
#include "AgentDataOpticsTypes.h"
#include "AgentDataOpticsSubsystem.generated.h"

class AActor;
class UAnimSequenceBase;
class UObject;
class UPoseAsset;
class UPrimitiveComponent;
class USkeletalMesh;
class USkeletalMeshComponent;
class UWidget;

/**
 * Editor Subsystem exposing Agent Data Optics (deterministic VRAM, G-Buffer,
 * two-sided garment fit, 3D symmetry, Stage-0 topology audit, GeometryCache RMSE,
 * surface deformation diff, MetaHuman/modular seam differential & AutoFix, Groom,
 * Destructible, Level Grounding, Locomotion/VAT, Lumen Lookdev, UMG/HUD, and
 * Niagara/VFX metrology) to UE 5.9 native MCP (IToolsetProvider / AICallable),
 * Blueprint, UE Python, and C++.
 *
 * AI Agent Quickstart:
 *   - UE 5.9 Native MCP: toolset `AgentDataOpticsEditor.AgentDataOpticsSubsystem`, skill `/Skills/AgentDataOptics`
 *   - UE Python:
 *       ado = unreal.get_editor_subsystem(unreal.AgentDataOpticsSubsystem)
 *       print(ado.get_agent_capabilities_json())   # call first: UE version, RHI status, slices, units, failure codes
 *       print(ado.get_agent_quickstart_guide())    # concise workflow cheat-sheet
 * Note: UE Python strips leading 'b' from C++ bool fields (bPassed -> passed).
 */
UCLASS()
class AGENTDATAOPTICSEDITOR_API UAgentDataOpticsSubsystem : public UEditorSubsystem, public IToolsetProvider
{
	GENERATED_BODY()

public:
	UAgentDataOpticsSubsystem();
	virtual ~UAgentDataOpticsSubsystem() override;

	//~ Begin UEditorSubsystem Interface
	virtual void Initialize(FSubsystemCollectionBase& Collection) override;
	virtual void Deinitialize() override;
	//~ End UEditorSubsystem Interface

	//~ Begin IToolsetProvider Interface
	virtual FString GetToolsetVersion() const override { return TEXT("1.0.0"); }
	virtual bool UsesInstanceDispatch() const override { return true; }
	virtual UObject* ResolveToolDispatchTarget() const override;
	//~ End IToolsetProvider Interface

	/**
	 * Runtime self-discovery JSON for AI agents operating over MCP/Python without C++ source access.
	 * Returns running UE version, live GPU vs -NullRHI status, compiled feature flags (ADO_WITH_*),
	 * Python reflection quirks (b-prefix stripping, forward slashes in -script), every lens method
	 * with units/sign conventions/failure codes, and canonical QA workflows.
	 */
	UFUNCTION(BlueprintCallable, Category = "AgentDataOptics|Discovery", meta = (AICallable, AIAccessMode = "Read"))
	FString GetAgentCapabilitiesJson() const;

	/**
	 * Concise Markdown quickstart cheat-sheet for AI agents / MCP tool runners showing exact Python calls,
	 * units (cm vs mm), sign conventions, failure codes, and pass/fail interpretation.
	 */
	UFUNCTION(BlueprintCallable, Category = "AgentDataOptics|Discovery", meta = (AICallable, AIAccessMode = "Read"))
	FString GetAgentQuickstartGuide() const;

	/**
	 * Reads live GPU SkinCache VRAM + float32 G-Buffer AOVs (SceneDepth, WorldNormal, BaseColor, Roughness, HDR)
	 * around WorldFocusPoint (cm) or OptionalFocusBoneName when valid on a USkinnedMeshComponent.
	 * Flags CPU-vs-GPU skinning divergence (mm), folded triangles, sharp dihedral creases (deg), 2x2 UV0 Jacobian
	 * texel stretch & oval anisotropy, ROI frame-border cropping, background pinholes, and WorldGridMaterial fallbacks.
	 */
	UFUNCTION(BlueprintCallable, Category = "AgentDataOptics|Mesh", meta = (AICallable, AIAccessMode = "Read"))
	FADOMeshValidationStamp RunMeshDataOptics(
		UPrimitiveComponent* TargetComponent,
		FVector WorldFocusPoint,
		FVector ExpectedOutwardNormal,
		float FocusRadiusCm = 12.0f,
		const FString& OptionalDiagnosticStripPngPath = TEXT(""),
		FVector OptionalCameraLocation = FVector(0.0, 0.0, 0.0),
		FRotator OptionalCameraRotation = FRotator(0.0, 0.0, 0.0),
		float CameraFovDeg = 28.0f,
		UPrimitiveComponent* OptionalUnderlyingBodyComponent = nullptr,
		int32 Resolution = 256,
		FName OptionalFocusBoneName = NAME_None);

	/**
	 * Captures 4 complementary 4-panel (Lit | Unlit Clay | Strain/Fold/Poke | Relief mm) strips around
	 * WorldFocusPoint (cm) or OptionalFocusBoneName in one persistent GPU session: Front, Side (60 deg profile),
	 * Overhead (-75 deg down), and UnderView (+60 deg up). Eliminates shadow/albedo camouflage, verifies static
	 * multi-view RDG deformer idempotence, and catches flat shelves, lateral creases, UV stretch/anisotropy,
	 * ROI border crops, underbust bridge gaps, and underside poke-through.
	 * Failure codes: MESH_EMPTY_OR_NOT_VISIBLE, WORLD_GRID_FALLBACK_MATERIAL, MESH_GARMENT_POKE_THROUGH,
	 * MESH_FOLDED_OR_DEGENERATE_TRIANGLES, MESH_INVERTED_OR_STALE_SHADING_NORMALS, MESH_NON_FINITE_METRICS,
	 * DEFORMER_NON_IDEMPOTENT_MULTI_VIEW_ACCUMULATION, MESH_ROI_CROPPED_OR_OUT_OF_FRAME,
	 * MESH_UV_TEXEL_STRETCH_EXCESSIVE, MESH_UV_ANISOTROPIC_OVAL_WARP, MESH_SURFACE_PINHOLES.
	 */
	UFUNCTION(BlueprintCallable, Category = "AgentDataOptics|Mesh", meta = (AICallable, AIAccessMode = "Read"))
	FADOFourAngleMeshReport RunMeshFourAngleDataOptics(
		UPrimitiveComponent* TargetComponent,
		FVector WorldFocusPoint,
		FVector ForwardHint = FVector(0.0, 0.0, 0.0),
		float FocusRadiusCm = 16.0f,
		const FString& OutputDirectory = TEXT(""),
		const FString& FilePrefix = TEXT("mesh_4angle"),
		float CameraFovDeg = 28.0f,
		UPrimitiveComponent* OptionalUnderlyingBodyComponent = nullptr,
		int32 Resolution = 256,
		FName OptionalFocusBoneName = NAME_None);

	/**
	 * Sweeps AnimationAsset across NumTimeSamples on TargetComponent with optional 120 Hz physics sub-stepping
	 * and sibling/follower refresh, reading GPU SkinCache VRAM at each phase and measuring vertex jump/speed
	 * strictly inside the focus bone/socket's local frame (preventing rigid locomotion false positives).
	 * Emits both 4-panel diagnostic strips and (on hardware RHI) full-detail showcase keyframes when enabled.
	 */
	UFUNCTION(BlueprintCallable, Category = "AgentDataOptics|Animation", meta = (AICallable, AIAccessMode = "Read"))
	FADOAnimationValidationReport RunAnimationDataOptics(
		USkeletalMeshComponent* TargetComponent,
		UAnimSequenceBase* AnimationAsset,
		FName FocusSocketOrBoneName = NAME_None,
		float FocusRadiusCm = 15.0f,
		int32 NumTimeSamples = 12,
		float StartTimeSec = 0.0f,
		float EndTimeSec = -1.0f,
		bool bRenderWorstKeyframeScreenshots = false,
		const FString& OutputDirectory = TEXT(""),
		UPrimitiveComponent* OptionalUnderlyingBodyComponent = nullptr,
		FVector LocalFocusOffset = FVector(0.0, 0.0, 0.0),
		FVector LocalOutwardAxis = FVector(0.0, 1.0, 0.0),
		float SubstepHz = 120.0f);

	/**
	 * Renders a pure-C++ 4-panel diagnostic PNG strip (Lit HDR | WorldNormal | Depth | Defect Heatmap)
	 * focused on FocusPointWorld (cm) with zero UMG/Slate dependencies.
	 */
	UFUNCTION(BlueprintCallable, Category = "AgentDataOptics|Visual", meta = (AICallable, AIAccessMode = "Read"))
	bool RenderDataOpticsDiagnosticStrip(
		UPrimitiveComponent* TargetComponent,
		const FString& OutputPngPath,
		FVector FocusPointWorld,
		float FocusRadiusCm = 12.0f,
		FVector CameraLocation = FVector(0.0, 0.0, 0.0),
		FRotator CameraRotation = FRotator(0.0, 0.0, 0.0),
		float CameraFovDeg = 28.0f,
		UPrimitiveComponent* OptionalUnderlyingBodyComponent = nullptr,
		int32 Resolution = 256);

	/**
	 * Captures a full-detail showcase PNG after synchronous PSO compilation and measured Virtual Texture
	 * mip-0 Laplacian sharpness convergence (prevents blurry VT mips & uncompiled shader captures).
	 * OutputPngPath is REQUIRED (must be a non-empty .png path even though C++ syntax gives it a trailing default).
	 * OptionalWorldContext defaults to the active Editor world when omitted or null.
	 */
	UFUNCTION(BlueprintCallable, Category = "AgentDataOptics|Visual", meta = (AICallable, AIAccessMode = "Read"))
	bool CaptureFullDetailShowcaseScreenshot(
		UObject* OptionalWorldContext = nullptr,
		const FString& OutputPngPath = TEXT(""),
		FVector CameraLocation = FVector(0.0, 0.0, 0.0),
		FRotator CameraRotation = FRotator(0.0, 0.0, 0.0),
		float FovDegrees = 35.0f,
		int32 Width = 1920,
		int32 Height = 1080,
		int32 WarmupFrames = 12,
		float ExposureBias = 0.0f);

	/**
	 * Audits all visible components on TargetActor via deep float32 Z-stack ray/pixel-owner analysis
	 * across an 8-angle full sphere (Front, FrontLeft45, FrontRight45, Left, Right, Back, Overhead -70 deg,
	 * UnderView +55 deg when bIncludeFourCanonicalViews=true). Sign convention: SignedClearanceMm < -0.25 mm =
	 * poke-through; > HoverAlertThresholdMm = hovering/floating garment. Always emits the canonical Front strip
	 * and auto-emits WorstDefectStripPngPath + WorstDefectZoomPngPath whenever an off-axis angle catches a worse defect.
	 */
	UFUNCTION(BlueprintCallable, Category = "AgentDataOptics|MultiComponent", meta = (AICallable, AIAccessMode = "Read"))
	FADOActorMultiComponentReport RunActorMultiComponentDataOptics(
		AActor* TargetActor,
		int32 Resolution = 384,
		bool bIncludeFourCanonicalViews = true,
		const FString& OptionalDiagnosticStripPngPath = TEXT(""),
		float MaxLayerSearchDepthCm = 25.0f,
		float HoverAlertThresholdMm = 22.0f);

	/**
	 * MetaHuman / Modular Character Seam Differential Optics: pairs open-boundary seam loops between
	 * ComponentA (e.g. Body) and ComponentB (e.g. Face) directly in live GPU SkinCache VRAM across LOD0..LOD3
	 * (position gap mm, normal divergence deg, tangent twist deg, shared bone delta mm), then runs a 4-angle
	 * zoomed differential AOV matrix (BaseColor, WorldNormal, ContactShadows ON/OFF, SubsurfaceScattering ON/OFF,
	 * Specular ON/OFF) to fingerprint the exact GPU stage causing any visible or 0.000mm shading seam.
	 * Failure codes: INVALID_INPUT, GEOMETRY_READBACK_FAILED, SEAM_NO_PAIRED_BOUNDARY_VERTICES,
	 * SEAM_NO_VISIBLE_BOUNDARY_PIXELS, SEAM_POSE_OR_BONE_DESYNC, SEAM_GEOMETRY_CRACK,
	 * SEAM_LOD_TOPOLOGY_DIVERGENCE, SEAM_NORMAL_DISCONTINUITY, SEAM_TANGENT_FRAME_TWIST,
	 * SEAM_BASECOLOR_OR_VT_MISMATCH, SEAM_CONTACT_SHADOW_LINE, SEAM_SSS_PROFILE_OR_BLEED,
	 * SEAM_SPECULAR_ROUGHNESS_STEP, or NONE.
	 */
	UFUNCTION(BlueprintCallable, Category = "AgentDataOptics|Seam", meta = (AICallable, AIAccessMode = "Read"))
	FADOModularSeamDifferentialReport RunModularSeamDifferentialOptics(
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

	/**
	 * Native C++ MetaHuman / Modular Character Seam Auto-Fixer (stock UE 5.9+ compatible, zero Blueprints):
	 * Canonical call order: run_modular_seam_differential_optics (before) -> auto_fix_modular_character_seams
	 * -> run_modular_seam_differential_optics (after) to verify 0.000 mm gap and < 1 deg normal divergence.
	 *   1. Welds open-boundary Body seam vertices onto Face seam vertices (0.000 mm gap, preserving Face RigLogic DNA)
	 *      with smooth interior-ring feathering (PositionFeatherRadiusCm, cm) across authored LODs (supports both
	 *      1:1 LOD meshes and 8-LOD Face / 4-LOD Body MetaHumans paired via BodyLOD = FaceLOD / 2).
	 *   2. Computes cross-mesh area-weighted shared smooth vertex normals across Body + Face incident triangles,
	 *      re-orthonormalizes tangents, and locks BuildSettings.bRecomputeNormals = false so UE 5.9 rebuilds preserve them.
	 *   3. Copies paired Face seam bone skin weights onto Body seam vertices for zero dynamic separation in animation.
	 *   4. Disables bCastContactShadow on split skin components, syncs Face tick group to TG_PostPhysics +
	 *      AddTickPrerequisiteComponent(Body) with URO disabled, and unifies SubsurfaceProfile parity.
	 * Units: SeamPairMaxSearchMm (mm), PositionFeatherRadiusCm (cm). Only saves assets to disk when bSaveModifiedAssets = true.
	 */
	UFUNCTION(BlueprintCallable, Category = "AgentDataOptics|Seam", meta = (AICallable, AIAccessMode = "Write"))
	FADOModularSeamFixReport AutoFixModularCharacterSeams(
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

	/**
	 * Audits assembled MetaHuman Body & Face baked skin textures and material instances for UE 5.9 indirect-lighting
	 * and UV-gutter texture seam bugs (back of shoulders, waist, and head/body collar; upstream PR #15584):
	 * detects unpadded #000000 UV gutters adjacent to skin texels on Virtual Textures, Head vs Body
	 * "Use Bent Normal" / "Use Material AO" mismatch, and "Micro Skin Tiling" mismatch.
	 * Units: % black gutter (0..100), tiling ratio (> 1.20 fails). Works under hardware RHI and -NullRHI.
	 * Failure codes: BAKED_SEAM_INVALID_COMPONENTS, METAHUMAN_BAKED_UV_GUTTER_BLACK_BLEED,
	 * METAHUMAN_BAKED_SKIN_TEXTURES_UNINSPECTABLE, METAHUMAN_HEAD_BODY_INDIRECT_AO_MISMATCH,
	 * METAHUMAN_HEAD_BODY_MICRO_TILING_MISMATCH.
	 */
	UFUNCTION(BlueprintCallable, Category = "AgentDataOptics|Seam", meta = (AICallable, AIAccessMode = "Read"))
	FADOMetaHumanBakedTextureSeamReport AuditMetaHumanBakedTextureSeams(
		USkeletalMeshComponent* BodyComponent,
		USkeletalMeshComponent* FaceComponent,
		float MaxAllowedBlackGutterPercent = 0.5f,
		float MaxAllowedMicroTilingRatio = 1.20f);

	/**
	 * Stock-UE-5.9 one-call native C++ fix for MetaHuman baked skin texture seams (companion to PR #15584):
	 * Canonical call order: audit_meta_human_baked_texture_seams -> auto_fix_meta_human_baked_texture_seams -> re-audit.
	 *   1. Runs O(N) UV0-masked 8-neighbor frontier-BFS UV-gutter edge dilation directly on character-owned (/Game/)
	 *      TC_Default / TC_BC7 TSF_BGRA8 baked skin textures (never touches /Engine/ or /MetaHumanCharacter/ templates,
	 *      and preserves interior dark pixels inside UV0 islands such as eyeliner, nostrils, mouth, and tattoos).
	 *      MaxDilationPasses <= 0 flood-fills 100% of empty black gutter across every mip level; positive N caps radius to N px.
	 *   2. Harmonizes Head/Body "Use Bent Normal", "Use Material AO", and "Micro Skin Tiling" on character-owned MICs
	 *      (unwrapping runtime UMaterialInstanceDynamic wrappers created by MetaHuman Face RigLogic).
	 *   3. Optionally chains auto_fix_modular_character_seams when bAlsoRunGeometrySeamWeld = true.
	 * Only saves modified packages to disk when bSaveModifiedAssets = true.
	 */
	UFUNCTION(BlueprintCallable, Category = "AgentDataOptics|Seam", meta = (AICallable, AIAccessMode = "Write"))
	FADOMetaHumanBakedTextureSeamFixReport AutoFixMetaHumanBakedTextureSeams(
		USkeletalMeshComponent* BodyComponent,
		USkeletalMeshComponent* FaceComponent,
		bool bDilateBakedSkinTextures = true,
		int32 MaxDilationPasses = 0,
		bool bHarmonizeIndirectLightingSwitches = true,
		bool bHarmonizeMicroSkinTiling = true,
		bool bAlsoRunGeometrySeamWeld = false,
		bool bSaveModifiedAssets = false);

	/**
	 * Audits SkeletalMesh corrective-bone pose & skin-weight parity across LOD 0..N-1 (catching UE 5.9's
	 * MetaHuman Known Issue: "Breast Geometry Level Differs Across LODs During Animation"; upstream PR #15585).
	 * Sweeps LOD 0..N-1 with optional animation evaluation at SampleTimeSec and measures bone drift (mm) relative
	 * to ReferenceBoneName (default "spine_04") plus LOD BonesToRemove and per-LOD skin-weight presence for
	 * clavicle_pec_l/r and spine_04_latissimus_l/r (or OptionalBonesToAuditCsv).
	 * Units: mm drift (+ vertical = upward snap), sec time.
	 * Failure codes: LOD_PARITY_INVALID_COMPONENT, LOD_PARITY_NO_AUDITED_BONES,
	 * METAHUMAN_BREAST_LOD_POSE_DRIFT, METAHUMAN_BREAST_LOD_WEIGHTS_DROPPED,
	 * SKELETAL_LOD_BONE_STRIPPED, SKELETAL_LOD_CORRECTIVE_DRIFT.
	 */
	UFUNCTION(BlueprintCallable, Category = "AgentDataOptics|LodParity", meta = (AICallable, AIAccessMode = "Read"))
	FADOSkeletalLodPoseParityReport AuditSkeletalMeshLodPoseParity(
		USkeletalMeshComponent* TargetComponent,
		UAnimSequenceBase* OptionalAnimationAsset = nullptr,
		float SampleTimeSec = 0.0f,
		const FString& OptionalBonesToAuditCsv = TEXT(""),
		FName ReferenceBoneName = FName(TEXT("spine_04")),
		float MaxAllowedDriftMm = 3.0f,
		const FString& OptionalDiagnosticStripPngPath = TEXT(""),
		int32 Resolution = 384);

	/**
	 * Stock-UE-5.9 one-call native C++ workaround for MetaHuman Breast LOD Drift (PR #15585):
	 * Canonical call order: audit_skeletal_mesh_lod_pose_parity -> auto_fix_meta_human_breast_lod_parity -> re-audit.
	 *   1. Clones shared /MetaHumanCharacter/ LODSettings into a mesh-local asset and removes clavicle_pec_l/r
	 *      and spine_04_latissimus_l/r from BonesToRemove across LOD 1..N-1.
	 *   2. Transfers LOD 0 pectoral skin weights onto LOD 1..N-1 FMeshDescription vertices within MaxSkinWeightTransferRadiusCm (cm)
	 *      using normal-aligned nearest-vertex matching against all LOD 0 vertices.
	 *   3. Clamps any owner ULODSyncComponent Body mapping to <= LOD 1 (or tightens higher-LOD ScreenSize on standalone
	 *      meshes) so stock UE 5.9 RigLogic never triggers its LOD 2+ variable-joint proportion snap.
	 * Only saves modified packages to disk when bSaveModifiedAssets = true.
	 */
	UFUNCTION(BlueprintCallable, Category = "AgentDataOptics|LodParity", meta = (AICallable, AIAccessMode = "Write"))
	FADOMetaHumanBreastLodFixReport AutoFixMetaHumanBreastLodParity(
		USkeletalMeshComponent* TargetComponent,
		bool bRestorePectoralBonesInLodSettings = true,
		bool bTransferLod0PectoralSkinWeights = true,
		bool bClampStockRigLogicLodSyncToLod1 = true,
		float MaxSkinWeightTransferRadiusCm = 2.0f,
		bool bSaveModifiedAssets = false);

	/**
	 * Audits any UStaticMesh, USkeletalMesh, UPrimitiveComponent, AActor, or UWorld (defaults to active Editor world when null)
	 * for two UE 5.9 Nanite Known Issues (no official workaround):
	 *   1. NANITE_ASSEMBLY_NEGATIVE_SCALE_INVERTED_WINDING: negative-determinant Nanite Assembly nodes rendering
	 *      inside-out back-faces and corrupted normals (upstream PR #15583).
	 *   2. NANITE_OWNERSHIP_HIDDEN_SHADOW_DROPPED: Nanite primitives with (bOwnerNoSee || bOnlyOwnerSee) &&
	 *      bCastHiddenShadow dropping Virtual Shadow Map shadows completely (upstream PR #15582).
	 * Works under both hardware RHI and -NullRHI headless CI.
	 * Failure codes: NANITE_ASSEMBLY_NEGATIVE_SCALE_INVERTED_WINDING, NANITE_OWNERSHIP_HIDDEN_SHADOW_DROPPED,
	 * NANITE_OPTICS_INVALID_TARGET.
	 */
	UFUNCTION(BlueprintCallable, Category = "AgentDataOptics|Nanite", meta = (AICallable, AIAccessMode = "Read"))
	FADONaniteOpticsAuditReport AuditNaniteAssemblyAndShadowVisibility(
		UObject* TargetWorldOrActorOrAsset = nullptr);

	/**
	 * Two-sided 3D garment-to-body spatial-grid metrology stratified across 7 anatomical zones
	 * (CollarRim, Shoulders, UpperBack, UpperChest, Sleeves, WaistHips, SkirtDrape) + 3D open-boundary
	 * collar rim loop detection, automatic companion Face discovery on headless modular bodies, dedicated
	 * anterior bust-apex contact cap (GARMENT_BUST_APEX_AIR_BUFFER), waist/abdomen folded-lip check
	 * (CLOTH_BUCKLED_OR_FOLDED), underbust drape check, skirt lampshade check, and optional multi-layer
	 * support surfaces (inner shirt + body union).
	 * GarmentStyle: "custom" (uses explicit mm args) | "fitted" | "tunic" | "robe" | "cape".
	 * Sign convention (mm): < PokeThroughFloorMm = skin poke-through; support zone P90 > bound = floating garment.
	 * Failure codes: INVALID_INPUT, GARMENT_NO_EVALUATED_GEOMETRY, GARMENT_FLOATING_AND_POKE_THROUGH,
	 * GARMENT_FLOATING_SUPPORT_ZONE,
	 * GARMENT_BODY_POKE_THROUGH, GARMENT_BUST_APEX_AIR_BUFFER, CLOTH_BUCKLED_OR_FOLDED,
	 * GARMENT_SKIRT_LAMPSHADE_BALLOON, or PASS.
	 */
	UFUNCTION(BlueprintCallable, Category = "AgentDataOptics|Garment", meta = (AICallable, AIAccessMode = "Read"))
	FADOGarmentFitReport RunGarmentFitDataOptics(
		UPrimitiveComponent* BodyComponent,
		UPrimitiveComponent* GarmentComponent,
		const FString& OptionalCutawayStripPngPath = TEXT(""),
		int32 Resolution = 384,
		float CollarMaxP90Mm = 18.0f,
		float ShoulderMaxP90Mm = 14.0f,
		float UpperBackMaxP90Mm = 22.0f,
		float UpperChestMaxP90Mm = 28.0f,
		float PokeThroughFloorMm = -1.0f,
		const FString& GarmentStyle = TEXT("custom"));

	/**
	 * Multi-layer variant of RunGarmentFitDataOptics measuring an outer garment (coat, bodice, armor)
	 * against the union of BodyComponent + AdditionalSupportComponents (inner shirt/under-tunic/body).
	 * GarmentStyle: "fitted" | "tunic" | "robe" | "cape" | "custom".
	 * Failure codes: INVALID_INPUT, GARMENT_NO_EVALUATED_GEOMETRY, GARMENT_FLOATING_AND_POKE_THROUGH,
	 * GARMENT_FLOATING_SUPPORT_ZONE,
	 * GARMENT_BODY_POKE_THROUGH, GARMENT_BUST_APEX_AIR_BUFFER, CLOTH_BUCKLED_OR_FOLDED,
	 * GARMENT_SKIRT_LAMPSHADE_BALLOON, or PASS.
	 */
	UFUNCTION(BlueprintCallable, Category = "AgentDataOptics|Garment", meta = (AICallable, AIAccessMode = "Read"))
	FADOGarmentFitReport RunMultiLayerGarmentFitDataOptics(
		UPrimitiveComponent* BodyComponent,
		UPrimitiveComponent* OuterGarmentComponent,
		const TArray<UPrimitiveComponent*>& AdditionalSupportComponents,
		const FString& OptionalCutawayStripPngPath = TEXT(""),
		int32 Resolution = 384,
		const FString& GarmentStyle = TEXT("fitted"),
		float PokeThroughFloorMm = -1.0f);

	/**
	 * Compares pre-sim vs post-sim Chaos Cloth geometry after PreSettleSubsteps physics steps.
	 * Failure codes: INVALID_INPUT, COLLIDER_CAPSULE_INFLATION_HOVER (support clearance inflated > MaxAllowedInflationHoverDeltaMm),
	 * FROZEN_RIGID_CLOTH_SIM (free drape failed to sag >= MinExpectedFreeDrapeSagMm), plus forwarded PostFit codes
	 * (GARMENT_NO_EVALUATED_GEOMETRY, GARMENT_FLOATING_SUPPORT_ZONE,
	 * GARMENT_BODY_POKE_THROUGH, GARMENT_SKIRT_LAMPSHADE_BALLOON, GARMENT_FLOATING_AND_POKE_THROUGH, PASS).
	 */
	UFUNCTION(BlueprintCallable, Category = "AgentDataOptics|Garment", meta = (AICallable, AIAccessMode = "Read"))
	FADOClothSettleDeltaReport RunClothSettleDeltaOptics(
		UPrimitiveComponent* BodyComponent,
		UPrimitiveComponent* ClothComponent,
		int32 PreSettleSubsteps = 30,
		float StepDeltaSec = 0.0166667f,
		float MaxAllowedInflationHoverDeltaMm = 8.0f,
		float MinExpectedFreeDrapeSagMm = 2.0f);

	/**
	 * Whole-silhouette anatomical contour peaks (cm), 2D bilateral depth/normal asymmetry, true 3D
	 * mirrored-surface asymmetry (mm), Face Laplacian lumpiness (FaceLaplacianRoughnessP90Mm),
	 * and tight 512px 4-view Glossy Matcap Face ROI strip (Front, 3/4 L, 3/4 R, Profile).
	 */
	UFUNCTION(BlueprintCallable, Category = "AgentDataOptics|Contour", meta = (AICallable, AIAccessMode = "Read"))
	FADOContourAndSymmetryReport RunContourAndSymmetryDataOptics(
		UObject* TargetActorOrComponentOrAsset,
		int32 Resolution = 384,
		const FString& OptionalDiagnosticStripPngPath = TEXT(""),
		const FString& OptionalFaceRoiMatcapPngPath = TEXT(""),
		int32 FaceRoiResolution = 512);

	/**
	 * Audits Niagara HairStrands GPU VRAM control points + differential hair visibility pass + pre-tonemap linear HDR
	 * specular blowout check (GROOM_HAIR_SPECULAR_BLOWOUT) + zero-RBF GlobalInterpolation D3D12 RDG crash guard
	 * (exploded strand segments, headgear poke-through in mm, crown compression in mm).
	 * Accepts any UGroomComponent (passed as UPrimitiveComponent* so HairStrands stays strictly opt-in).
	 * Auto-activates when UE's built-in HairStrands plugin is enabled; otherwise reports GROOM_PLUGIN_NOT_ENABLED.
	 * Failure codes: GROOM_PLUGIN_NOT_ENABLED, GROOM_INVALID_COMPONENT, GROOM_GLOBAL_INTERP_ZERO_RBF_RDG_CRASH_HAZARD,
	 * GROOM_HAIR_SPECULAR_BLOWOUT, WORLD_GRID_FALLBACK_MATERIAL, GROOM_EXPLODED_STRANDS, GROOM_HEADGEAR_POKE_THROUGH.
	 */
	UFUNCTION(BlueprintCallable, Category = "AgentDataOptics|Groom", meta = (AICallable, AIAccessMode = "Read"))
	FADOGroomValidationReport InspectGroomDataOptics(
		UPrimitiveComponent* GroomComponent,
		UPrimitiveComponent* OptionalHeadgearComponent = nullptr,
		int32 Resolution = 384,
		const FString& OptionalDiagnosticStripPngPath = TEXT(""));

	/**
	 * Audits Medium-Quality MetaHuman Hair Cards & Groom Binding RBF health (UE 5.9 Known Issue #1:
	 * "Long Messy Hair Groom Does Not Follow Head During Animation on Medium Quality MetaHumans").
	 * Detects Generated/Rigged guides collapsed by CurveDecimation <= 0.01 (1 guide -> 3 coplanar RBF samples),
	 * degenerate RBF sample counts (< MinRequiredRbfSamples) or coplanar 3D extent (< MinRbfNonCoplanarThicknessCm, cm,
	 * solved via exact 3x3 Jacobi eigensolver), and >= 16 Card guides bottlenecked onto 1 sim guide.
	 * Canonical call order: audit_groom_card_binding_and_rbf_health -> auto_fix_meta_human_medium_groom_card_binding -> re-audit.
	 * Failure codes: GROOM_PLUGIN_NOT_ENABLED, GROOM_BINDING_INVALID_COMPONENT, GROOM_GLOBAL_INTERP_ZERO_RBF_RDG_CRASH_HAZARD,
	 * GROOM_GENERATED_GUIDES_COLLAPSED_BY_DECIMATION, GROOM_RBF_INSUFFICIENT_OR_COPLANAR_SAMPLES,
	 * GROOM_CARDS_SINGLE_GUIDE_BOTTLENECK.
	 */
	UFUNCTION(BlueprintCallable, Category = "AgentDataOptics|Groom", meta = (AICallable, AIAccessMode = "Read"))
	FADOGroomBindingAuditReport AuditGroomCardBindingAndRbfHealth(
		UPrimitiveComponent* GroomComponent,
		float MinRequiredRbfSamples = 4.0f,
		float MinRbfNonCoplanarThicknessCm = 0.5f,
		const FString& OptionalDiagnosticStripPngPath = TEXT(""),
		int32 Resolution = 384);

	/**
	 * Stock-UE-5.9 one-call native C++ AutoFix for Medium-Quality MetaHuman Hair Cards not following the head:
	 *   - Path 1 (HairDescription present): restores CurveDecimation (>= 0.25) & VertexDecimation (1.0) on collapsed
	 *     Generated guide groups, rebuilds derived groom data, and synchronously rebuilds UGroomBindingAsset.
	 *   - Path 2 (stripped asset without HairDescription): disables GlobalInterpolation on affected Card/Mesh LODs
	 *     so cards fall back cleanly to per-triangle skinning instead of degenerate 3-vertex RBF.
	 * Only mutates /Game/, /Temp/, or Transient assets; only saves /Game/ packages when bSaveModifiedAssets = true.
	 */
	UFUNCTION(BlueprintCallable, Category = "AgentDataOptics|Groom", meta = (AICallable, AIAccessMode = "Write"))
	FADOGroomBindingAutoFixReport AutoFixMetaHumanMediumGroomCardBinding(
		UPrimitiveComponent* GroomComponent,
		bool bRestoreDecimationOnGeneratedGuideGroups = true,
		bool bDisableGlobalInterpFallbackIfNoHairDesc = true,
		bool bRebuildBindingSynchronously = true,
		bool bSaveModifiedAssets = false);

	/**
	 * Steps a UGroomComponent + animated character across upright (after UprightSettleWarmupSec settle so Frame-0 rest drop
	 * does not inflate tip shift) -> head-bowed / all-fours (40..90 deg pitch) -> stand-up recovery checkpoints to verify
	 * long hair responds naturally to world -Z gravity (catching GROOM_GRAVITY_FROZEN_RIGID_LACQUER), collides cleanly against
	 * live skull/face/jaw/neck/shoulder geometry without interior penetration (GROOM_DYNAMIC_HEAD_OR_BODY_PENETRATION),
	 * and slides cleanly back off the face upon standing up (GROOM_STANDUP_RECOVERY_ENTANGLEMENT) with zero exploded strands
	 * or scalp root detachment. Fails closed with GROOM_GRAVITY_NO_HEAD_PITCH when OptionalAnimationAsset is null or never
	 * reaches MinHeadPitchForGravityCheckDeg unless bAllowStaticLivePose=true.
	 * Accepts any UGroomComponent (passed as UPrimitiveComponent* so HairStrands stays strictly opt-in).
	 * Units: cm (free strand length), mm (gravity tip shift, penetration, root detachment), deg (head pitch), sec (warmup), 0..1 ratios.
	 * Failure codes: GROOM_PLUGIN_NOT_ENABLED, GROOM_INVALID_COMPONENT, GROOM_GRAVITY_INVALID_INPUT,
	 * GROOM_GRAVITY_NO_HEAD_PITCH, GROOM_GRAVITY_NO_VALID_STRANDS, GROOM_GRAVITY_FROZEN_RIGID_LACQUER,
	 * GROOM_DYNAMIC_HEAD_OR_BODY_PENETRATION, GROOM_STANDUP_RECOVERY_ENTANGLEMENT, GROOM_EXPLODED_STRANDS,
	 * GROOM_SCALP_ROOT_DETACHMENT, or NONE.
	 */
	UFUNCTION(BlueprintCallable, Category = "AgentDataOptics|Groom", meta = (AICallable, AIAccessMode = "Read"))
	FADOGroomGravityDrapeReport AuditGroomGravityDrapeOptics(
		UPrimitiveComponent* GroomComponent,
		UPrimitiveComponent* BodyOrHeadMeshComponent,
		UAnimSequenceBase* OptionalAnimationAsset = nullptr,
		int32 CheckpointCount = 10,
		float SubstepHz = 60.0f,
		float MinHeadPitchForGravityCheckDeg = 40.0f,
		float MinFreeStrandLengthCm = 10.0f,
		float MinExpectedGravityTipShiftMm = 8.0f,
		float MaxAllowedDynamicPenetrationRatio = 0.015f,
		float MaxAllowedStandUpResidualFaceFractionDelta = 0.18f,
		bool bRestoreStateOnExit = true,
		const FString& OptionalDiagnosticStripPngPath = TEXT(""),
		int32 StripResolution = 384,
		float UprightSettleWarmupSec = 0.35f,
		bool bAllowStaticLivePose = false);

	/**
	 * Audits MetaHuman Body vs. Face RefSkeleton & live pose drift (UE 5.9 Known Issue #3:
	 * Whole-Rig Head Pose Driven by Unmatched Body via CopyPoseFromMesh). Zero RigLogic link dependency.
	 * Units: mm (head shift, RefSkeleton delta, neck shear), deg (head & RBF driver rotation offset).
	 * Canonical call order: audit_meta_human_face_body_pose_drift -> auto_fix_meta_human_whole_rig_head_pose -> re-audit.
	 * Failure codes: HEAD_POSE_INVALID_COMPONENTS, METAHUMAN_WHOLE_RIG_HEAD_DRIVEN_BY_UNMATCHED_BODY,
	 * METAHUMAN_HEAD_BODY_REFSKELETON_MISMATCH, METAHUMAN_FACE_NECK_STRETCH_FROM_BODY_COPY,
	 * METAHUMAN_FACE_SPURIOUS_RBF_DRIVER_OFFSET.
	 */
	UFUNCTION(BlueprintCallable, Category = "AgentDataOptics|PoseIntegrity", meta = (AICallable, AIAccessMode = "Read"))
	FADOMetaHumanFaceBodyPoseDriftReport AuditMetaHumanFaceBodyPoseDrift(
		USkeletalMeshComponent* BodyComponent,
		USkeletalMeshComponent* FaceComponent,
		float MaxAllowedHeadShiftMm = 1.0f,
		float MaxAllowedHeadRotDriftDeg = 1.0f,
		const FString& OptionalDiagnosticStripPngPath = TEXT(""),
		int32 Resolution = 384);

	/**
	 * Stock-UE-5.9 one-call native C++ static-pose / lookdev workaround for Whole-Rig MetaHuman Head Pose Driven
	 * by Unmatched Body: detaches/re-parents FaceComponent off BodyComponent to BodyComponent->GetAttachParent()
	 * matching BodyComponent's world transform (keeping child Grooms attached to FaceComponent), clears
	 * CopyPoseFromMesh main AnimClass when bClearCopyPoseMainAnimBp = true, forces FaceComponent->InitAnim(true)
	 * to flush FAnimNode_CopyPoseFromMesh caches back to neutral DNA RefPose, and returns before/after head shift
	 * & neck shear (mm).
	 * Caveat: detaching FaceComponent also stops ABP_Face_PostProcess's CopyPoseFromMesh(bCopyCurves=true) from
	 * copying animated Body head movement and Body-sourced facial preview curves/Live Link (use for static head
	 * lookdev / neutral DNA inspection or when driving Face RigLogic directly).
	 */
	UFUNCTION(BlueprintCallable, Category = "AgentDataOptics|PoseIntegrity", meta = (AICallable, AIAccessMode = "Write"))
	FADOMetaHumanWholeRigHeadPoseFixReport AutoFixMetaHumanWholeRigHeadPose(
		USkeletalMeshComponent* BodyComponent,
		USkeletalMeshComponent* FaceComponent,
		bool bClearCopyPoseMainAnimBp = true,
		bool bReinitFaceAnimation = true);

	/**
	 * Zero-link reflection audit for UE 5.9 UAF / AnimNext MetaHuman Face deformation on Editor drop (Known Issue #2).
	 * Checks Face bEnableAnimation, PostProcessAnimBP vs UAF UAssetUserData, bHasValidBoneTransform flag, neutral
	 * FACIAL_* drift (mm), Body<->Face neck/head desync (mm), unbound editor mesh vars, stale
	 * /MetaHumanCharacter/Animation/UAF/ override variable paths, and ControlRig RefPose sync flags.
	 * Failure codes: UAF_METAHUMAN_INVALID_ACTOR, UAF_FACE_INVALID_BONE_TRANSFORM_FLAG,
	 * UAF_BODY_INVALID_BONE_TRANSFORM_FLAG, UAF_METAHUMAN_FACE_EDITOR_POSE_DEFORMED,
	 * UAF_METAHUMAN_BODY_FACE_NECK_DESYNC, UAF_METAHUMAN_UNBOUND_EDITOR_MESH_VARS,
	 * UAF_METAHUMAN_STALE_OVERRIDE_VARIABLES_PATH, UAF_CONTROLRIG_MISSING_REFPOSE_SYNC.
	 */
	UFUNCTION(BlueprintCallable, Category = "AgentDataOptics|PoseIntegrity", meta = (AICallable, AIAccessMode = "Read"))
	FADOUafMetaHumanEditorPoseReport AuditUafMetaHumanEditorPose(
		AActor* TargetActor,
		float MaxAllowedFaceDriftMm = 1.5f,
		float MaxAllowedHeadNeckDesyncMm = 1.5f);

	/**
	 * Stock-UE-5.9 one-call native C++ AutoFix for UAF MetaHuman Editor pose deformation:
	 * finalizes Face & Body bone transforms (restoring bHasValidBoneTransform=true), aligns Face structural
	 * bones to Body while preserving neutral DNA FACIAL_* joints, and safely binds unbound UAF mesh properties
	 * when discoverable via reflection.
	 */
	UFUNCTION(BlueprintCallable, Category = "AgentDataOptics|PoseIntegrity", meta = (AICallable, AIAccessMode = "Write"))
	FADOUafMetaHumanEditorPoseFixReport AutoFixUafMetaHumanEditorPose(
		AActor* TargetActor,
		bool bAlignFaceStructuralBonesToBody = true,
		bool bTryBindUafMeshVariables = true);

	/**
	 * Audits live evaluated bone-to-parent segment lengths vs RefSkeleton bind lengths on any USkeletalMeshComponent
	 * to detect ControlRig / Preview stretched or compressed limbs (UE 5.9 Known Issue #4).
	 * Units: ratio (1.0 = exact rest length; > MaxAllowedStretchRatio or < MinAllowedCompressionRatio fails), cm (lengths).
	 * Skips root, pelvis, and ik_/vb_/target helper bones by default plus any comma-separated OptionalIgnoreBoneSubstringsCsv.
	 * Failure codes: SKELETAL_BONE_STRETCH_INVALID_COMPONENT, SKELETAL_POSE_BONE_STRETCH_DETECTED,
	 * SKELETAL_POSE_BONE_COMPRESSION_DETECTED.
	 */
	UFUNCTION(BlueprintCallable, Category = "AgentDataOptics|PoseIntegrity", meta = (AICallable, AIAccessMode = "Read"))
	FADOSkeletalBoneStretchReport AuditSkeletalBoneStretchAndProportions(
		USkeletalMeshComponent* TargetComponent,
		float MaxAllowedStretchRatio = 1.05f,
		float MinAllowedCompressionRatio = 0.95f,
		float MinBoneLengthCm = 1.0f,
		const FString& OptionalIgnoreBoneSubstringsCsv = TEXT(""));

	/**
	 * Audits Chaos GeometryCollection intact RootProxy UV-seam pinholes, proxy-to-collection depth pop (mm),
	 * internal fracture-face fallback materials, and fractured shard dispersion span (cm).
	 */
	UFUNCTION(BlueprintCallable, Category = "AgentDataOptics|Destructible", meta = (AICallable, AIAccessMode = "Read"))
	FADODestructibleValidationReport InspectDestructibleDataOptics(
		UObject* TargetGeometryCollectionOrComponent,
		int32 Resolution = 384,
		const FString& OptionalDiagnosticStripPngPath = TEXT(""));

	/**
	 * Multi-footprint vertical raycast (physics scene + software triangle fallback under -NullRHI)
	 * auditing TargetActors against supporting floor geometry. Sign convention (mm): positive = floating
	 * above floor (> MaxAllowedHoverMm fails); negative = sunk below floor (< -MaxAllowedSinkMm fails).
	 * OptionalWorldContext defaults to TargetActors' world or the active Editor world when omitted or null.
	 */
	UFUNCTION(BlueprintCallable, Category = "AgentDataOptics|LevelGrounding", meta = (AICallable, AIAccessMode = "Read", AutoCreateRefTerm = "TargetActors"))
	FADOLevelGroundingReport RunLevelGroundingDataOptics(
		const TArray<AActor*>& TargetActors,
		float MaxAllowedHoverMm = 15.0f,
		float MaxAllowedSinkMm = 25.0f,
		float TraceSearchDistanceCm = 200.0f,
		const FString& OptionalDiagnosticStripPngPath = TEXT(""),
		UObject* OptionalWorldContext = nullptr);

	/**
	 * Sweeps locomotion/VAT phases across NumPhases, tracking left & right feet independently on planted
	 * stance frames (foot_l/foot_r bones when skeletal, L/R clusters otherwise) to prevent weight-transfer
	 * false skate. Failure codes: SKINNING_OR_VAT_SPIKE_EXPLOSION, FROZEN_LOCOMOTION_OR_VAT, FOOT_SKATE_SLIP.
	 */
	UFUNCTION(BlueprintCallable, Category = "AgentDataOptics|LocomotionVat", meta = (AICallable, AIAccessMode = "Read"))
	FADOLocomotionVatReport RunLocomotionVatDataOptics(
		UPrimitiveComponent* TargetComponent,
		UAnimSequenceBase* OptionalAnimationAsset = nullptr,
		int32 NumPhases = 8,
		float DurationSec = 1.0f,
		float MinExpectedMotionCm = 0.5f,
		float MaxAllowedJumpMm = 120.0f,
		float MaxAllowedFootSlideCmPerSec = 45.0f,
		const FString& OptionalDiagnosticStripPngPath = TEXT(""));

	/**
	 * 4-angle polar-included orbit (0 deg Front Key, 120 deg Rim, 240 deg Shadow, Overhead -65 deg)
	 * Lumen/Substrate lookdev audit + nearby unlit/image-plane backdrop CastShadow/DFAO leak scan (UE 5.9 Known Issue #5)
	 * + normal-vs-depth reflection black-spot detection (UE-350323: NegativeNoVRatio & SubGeometricReflectionBlackSpotRatio).
	 * Pass MaxAllowedCrushedBlackRatio < 1.0 to enforce crushed-shadow darkening bounds on Hardware RHI.
	 * Auto-emits WorstViewStripPngPath when a non-Front angle fails.
	 * Failure codes: LUMEN_CAPTURE_FAILED, LUMEN_NO_FOREGROUND_PIXELS, LUMEN_NAN_OR_INF_FIREFLIES, WORLD_GRID_FALLBACK_MATERIAL,
	 * LOOKDEV_UNLIT_BACKDROP_CASTS_SHADOW, LOOKDEV_UNLIT_BACKDROP_IN_DISTANCE_FIELD, LUMEN_CRUSHED_SHADOWS_DARKENING, LUMEN_REFLECTION_NEGATIVE_NOV_NAN_RISK,
	 * LUMEN_REFLECTION_SUBGEOMETRIC_BLACK_SPOTS, LUMEN_GRAZING_FRESNEL_GLARE, LUMEN_HDR_HIGHLIGHT_CLIPPING,
	 * LUMEN_COAL_ALBEDO_TRAP, LUMEN_SNOW_ALBEDO_TRAP.
	 */
	UFUNCTION(BlueprintCallable, Category = "AgentDataOptics|LumenLookdev", meta = (AICallable, AIAccessMode = "Read"))
	FADOLumenLookdevReport RunLumenLookdevDataOptics(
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
	 * Scene-wide Light Director / Lumen / VSM / Local Exposure / Hardware Ray Tracing / Classic RT Shadows / DFAO / HZB hazard audit.
	 * Accepts a UWorld, AActor, UPrimitiveComponent, or UMaterialInterface (defaults to active Editor world when null).
	 * Works under both Hardware RHI and -NullRHI with zero extra UE plugin dependencies.
	 * Failure codes: LUMEN_HAZARDS_INVALID_TARGET, LUMEN_CARD_SHARING_CPD_COLLISION (UE-313528),
	 * LUMEN_HWRT_MASKED_REFRACTION_PHANTOM_RAY_RISK, RT_SHADOWS_CAPSULE_SOURCE_LENGTH_LEAK_RISK,
	 * LUMEN_HWRT_MASKED_LANDSCAPE_SHADOW_BLOCK (UE-347428), LUMEN_DYNAMIC_RT_NIAGARA_MESHCARDS_ALIAS_RISK,
	 * LOOKDEV_UNLIT_BACKDROP_CASTS_SHADOW, LOOKDEV_UNLIT_BACKDROP_IN_DISTANCE_FIELD, VSM_NANITE_SKINNED_RIGID_INVALIDATION_RISK (UE-328823),
	 * VSM_NONNANITE_UNREFERENCED_GHOST_SHADOW_RISK (UE-384626), VSM_DISTANT_POINT_LIGHT_CACHE_THRASH_RISK (UE-351204),
	 * LOCAL_EXPOSURE_PREEXPOSURE_SWING_RISK (UE-327117), HWRT_TEXTURE_CUBE_ARRAY_SAMPLE_OPCODE_ERROR (UE-263190),
	 * WATER_BODY_STATIC_SHADOW_BAKE_RISK (UE-238815), DFAO_HISTORY_VELOCITY_UV_OFFSET_RISK (UE-261854),
	 * HZB_OCCLUSION_FLUSH_OR_STEREO_RISK (UE-347709 / UE-347065), GROOM_GLOBAL_INTERP_ZERO_RBF_RDG_CRASH_HAZARD.
	 */
	UFUNCTION(BlueprintCallable, Category = "AgentDataOptics|LumenLookdev", meta = (AICallable, AIAccessMode = "Read"))
	FADOLumenLightingHazardsReport AuditLumenAndRayTracingSceneHazards(
		UObject* TargetWorldOrActorOrMaterial = nullptr);

	/**
	 * Stock-UE-5.9 one-call AutoFix for UE-313528 (Lumen Card Sharing corrupting emissive/albedo on Nanite
	 * materials using Custom Primitive Data). Default mode adds an idempotent, zero-shader-cost disconnected
	 * ActorPositionWS node to each offending user base material (dead-code-eliminated by HLSL compiler while
	 * disabling card sharing ONLY for CPD materials). Pass bUseGlobalCvarFallback=true (Python: use_global_cvar_fallback=True)
	 * to instead toggle r.LumenScene.SurfaceCache.DetectCardSharingCompatibility 0.
	 */
	UFUNCTION(BlueprintCallable, Category = "AgentDataOptics|LumenLookdev", meta = (AICallable, AIAccessMode = "Write"))
	FADOLumenCardSharingAutoFixReport AutoFixLumenCardSharingForCustomPrimitiveData(
		UObject* TargetWorldOrActorOrMaterial = nullptr,
		bool bUseGlobalCvarFallback = false,
		bool bSaveModifiedAssets = false);

	/**
	 * Audits a HUD/UI PNG capture (and optional hover-state PNG) for ultrawide (32:9 -> centered 16:9)
	 * outer-wing safe-zone leaks, Snow/Dungeon backdrop WCAG contrast, local panel-vs-text WCAG contrast
	 * (InternalTextWcagContrastP10), and hover layout centroid jitter (px).
	 * Failure codes: HUD_PNG_LOAD_FAILED, HUD_HOVER_PNG_LOAD_FAILED, HUD_HOVER_DIMENSION_MISMATCH,
	 * HUD_INVALID_BUFFER, HUD_EMPTY_TRANSPARENT_CANVAS, ULTRAWIDE_OUTER_WING_SAFEZONE_LEAK,
	 * HUD_HOVER_LAYOUT_JITTER, HUD_LOW_INTERNAL_TEXT_CONTRAST, HUD_LOW_WCAG_CONTRAST.
	 */
	UFUNCTION(BlueprintCallable, Category = "AgentDataOptics|UmgHud", meta = (AICallable, AIAccessMode = "Read"))
	FADOUmgHudOpticsReport RunUmgHudPngDataOptics(
		const FString& HudPngPath,
		const FString& OptionalHoverPngPath = TEXT(""),
		float MaxAllowedOuterWingLeakRatio = 0.005f,
		float MinWcagContrastRatio = 3.0f,
		float MaxAllowedHoverJitterPx = 2.0f,
		const FString& OptionalDiagnosticStripPngPath = TEXT(""));

	/**
	 * Renders any live UMG UWidget (UUserWidget, UCanvasPanel, UBorder, etc.) offscreen at Width x Height
	 * (e.g. 3840x1080 for 32:9 ultrawide) via FWidgetRenderer using UUserInterfaceSettings DPI scaling for Width x Height,
	 * and runs the full UMG/HUD safe-zone + WCAG contrast optics check. Requires hardware RHI
	 * (returns HUD_REQUIRES_HARDWARE_RHI under -NullRHI).
	 * With bCheckOrganization it also reads the laid-out widgets and fills Organization: small, cut-off or overlapping
	 * text, long or wordy or ragged lists and how long an item takes to find, crowding, and focus order. Each finding
	 * names the widget at fault. This part also works under -NullRHI. MinTextPxAt1080p is 18 for PC, 26 for a TV.
	 * MaxWordsOnScreen is where crowding starts; raise it for games that show a lot by nature, such as factory or strategy games.
	 * LowContrastSpots says where contrast is low, in which widget and between which colors. In a running game, ask for
	 * the size of its window: at another size the safe zone isn't judged (bGameWindowSizeDiffers).
	 * Show the screen as a player sees it first (open the tab or window), since hidden widgets aren't judged.
	 * Failure codes: HUD_NULL_WIDGET, HUD_REQUIRES_HARDWARE_RHI, HUD_REQUIRES_SLATE_APPLICATION,
	 * HUD_RENDER_TARGET_FAILED, HUD_READBACK_FAILED, HUD_INVALID_BUFFER, HUD_EMPTY_TRANSPARENT_CANVAS,
	 * ULTRAWIDE_OUTER_WING_SAFEZONE_LEAK, HUD_LOW_INTERNAL_TEXT_CONTRAST, HUD_LOW_SHAPE_CONTRAST,
	 * HUD_LOW_WCAG_CONTRAST, HUD_POORLY_ORGANIZED.
	 */
	UFUNCTION(BlueprintCallable, Category = "AgentDataOptics|UmgHud", meta = (AICallable, AIAccessMode = "Read"))
	FADOUmgHudOpticsReport RunUmgWidgetDataOptics(
		UWidget* TargetWidget,
		int32 Width = 3840,
		int32 Height = 1080,
		float MaxAllowedOuterWingLeakRatio = 0.005f,
		float MinWcagContrastRatio = 3.0f,
		const FString& OptionalDiagnosticStripPngPath = TEXT(""),
		bool bCheckOrganization = true,
		float MinTextPxAt1080p = 18.0f,
		int32 MaxWordsOnScreen = 150);

	/**
	 * Says what changed between two screens judged by RunUmgWidgetDataOptics: widgets that appeared or disappeared,
	 * changed text, moved or scrolled, each list's rows and find time, and findings fixed, new or remaining.
	 * Use it around a click in a script (did the tab really switch?) or between two versions of a screen.
	 * Each argument is the other call's Organization.JsonPath, or that file's contents. bValid is false when one can't be read.
	 */
	UFUNCTION(BlueprintCallable, Category = "AgentDataOptics|UmgHud", meta = (AICallable, AIAccessMode = "Read"))
	FADOUiCompareReport CompareUmgWidgetDataOptics(
		const FString& BeforeJsonPathOrJson,
		const FString& AfterJsonPathOrJson);

	/**
	 * In a running game, says how much of the screen the HUD covers, and which of the given actors sit behind HUD panels
	 * in the player's view now, with the panel's name. Give actors, a tag, or both. With neither, only the panels are listed.
	 * Goes by each actor's box, and by UMG widgets with a mostly opaque background. A HUD painted in AHUD::DrawHUD isn't seen.
	 * Failure codes: HUD_COVER_NO_VIEW, HUD_COVER_NO_ACTORS, HUD_COVERS_ACTOR (more than MaxCoveredShare of one is covered).
	 */
	UFUNCTION(BlueprintCallable, Category = "AgentDataOptics|UmgHud", meta = (AICallable, AIAccessMode = "Read"))
	FADOHudCoverReport RunHudCoverDataOptics(
		const TArray<AActor*>& Actors,
		FName ActorTag = NAME_None,
		float MaxCoveredShare = 0.5f,
		UObject* OptionalWorldContext = nullptr);

	/**
	 * Checks that text placed in the 3D world can be read from the camera: text render components, and world-space widget
	 * components with text. In a running game it plays on for SampleSeconds and reports each label at its worst moment, so a
	 * part that turns in front of a label is caught. SampleSeconds 0 judges the current moment.
	 * Without OptionalCamera it uses the player's view and also counts HUD panels in front of a label. With one, or when the
	 * game isn't running, it looks from that actor at 1920x1080.
	 * OptionalPngPath saves the worst moment with the faults outlined. Screen-space widgets aren't judged.
	 * Failure codes: LABEL_TOO_SMALL, LABEL_LOW_CONTRAST, LABEL_HIDDEN_BY_OBJECT, LABELS_OVERLAP, LABEL_BEHIND_HUD,
	 * LABELS_NONE_FOUND, LABELS_NONE_ON_SCREEN, LABELS_NO_VIEW, LABELS_INVALID_WORLD, LABELS_REQUIRES_HARDWARE_RHI, PLAY_STOPPED_EARLY.
	 */
	UFUNCTION(BlueprintCallable, Category = "AgentDataOptics|SceneLabels", meta = (AICallable, AIAccessMode = "Read"))
	FADOSceneLabelReport RunSceneLabelDataOptics(
		float SampleSeconds = 3.0f,
		int32 SampleCount = 8,
		float MinTextPxAt1080p = 18.0f,
		float MinContrastRatio = 3.0f,
		AActor* OptionalCamera = nullptr,
		const FString& OptionalPngPath = TEXT(""),
		UObject* OptionalWorldContext = nullptr);

	/**
	 * Differential HDR capture (VFX visible vs hidden across temporal ticks) with zero Niagara link dep.
	 * Failure codes: VFX_CAPTURE_FAILED, VFX_NAN_OR_INF_SHADER_EXPLOSION, VFX_BOUNDS_EXPLOSION,
	 * VFX_INVISIBLE_OR_DEAD_EMITTER, VFX_HDR_BLOOM_BLOWOUT, VFX_NIAGARA_DISABLED_IN_COMMANDLET.
	 */
	UFUNCTION(BlueprintCallable, Category = "AgentDataOptics|NiagaraVfx", meta = (AICallable, AIAccessMode = "Read"))
	FADONiagaraVfxOpticsReport RunNiagaraVfxDataOptics(
		UPrimitiveComponent* VfxComponent,
		int32 Resolution = 256,
		float MaxAllowedBoundsSpanCm = 5000.0f,
		float MaxAllowedPeakHdrLuminance = 50.0f,
		float MaxAllowedOverbrightRatio = 0.15f,
		const FString& OptionalDiagnosticStripPngPath = TEXT(""));

	/**
	 * Read-only Stage-0 onboarding topology health audit for any USkeletalMesh or UStaticMesh (garments, characters,
	 * or props; works directly on raw .uasset objects with no actor spawn). Detects double-walled inner linings,
	 * unwelded sewing-panel seams (<= 0.45 mm), degenerate/sliver triangles (> 25:1), unstructured Delaunay asymmetry,
	 * boxy sharp creases (> 48 deg), isolated spikes, coarse apex density, initial penetration vs OptionalReferenceBodyMesh,
	 * open split-body collar voids, collapsed UV0, Nanite flags, and aggressive higher-LOD ScreenSize.
	 * Units: cm edges/thickness, mm penetration, deg dihedral. Failure codes: TOPO_INVALID_TARGET,
	 * TOPO_MISSING_MESH_DESCRIPTION, TOPO_COLLAPSED_UV0, TOPO_INVERTED_SINGLE_SIDED_WINDING, TOPO_ISOLATED_SPIKES, TOPO_BOXY_CREASES,
	 * TOPO_OPEN_BODY_SPLIT_VOID, TOPO_INITIAL_PENETRATION, TOPO_SLIVER_TRIANGLES, TOPO_NANITE_ENABLED_ON_SKELMESH,
	 * TOPO_UNWELDED_SEAMS, TOPO_DOUBLE_WALLED, TOPO_UNSTRUCTURED_DELAUNAY, TOPO_COARSE_APEX_MESH,
	 * TOPO_AGGRESSIVE_LOD_SCREENSIZE, or NONE.
	 */
	UFUNCTION(BlueprintCallable, Category = "AgentDataOptics|Topology", meta = (AICallable, AIAccessMode = "Read"))
	FADOMeshTopologyAuditReport AuditMeshOrGarmentTopology(
		UObject* TargetAsset,
		USkeletalMesh* OptionalReferenceBodyMesh = nullptr,
		USkeletalMesh* OptionalCompanionHeadOrBodyMesh = nullptr);

	/**
	 * Direct asset-level metadata & material-slot health inspector (works on raw USkeletalMesh, UStaticMesh,
	 * UGroomAsset, UGeometryCollection, or UChaosClothAssetBase without spawning an actor in a level).
	 * Reports vertex/triangle/LOD/strand counts, local bounds (cm), bone names, material slots,
	 * FallbackMaterialSlotNames (null / WorldGridMaterial), Nanite status, and JSON summary.
	 */
	UFUNCTION(BlueprintCallable, Category = "AgentDataOptics|Asset", meta = (AICallable, AIAccessMode = "Read"))
	FADOAssetTopologyInspection InspectAssetTopology(UObject* TargetAsset);

	/**
	 * Renders 4 canonical orthographic PNGs (Front, Right, Back, ThreeQuarter) + camera metadata JSON
	 * directly from any raw asset (USkeletalMesh, UStaticMesh, UGeometryCollection, UChaosClothAssetBase),
	 * component, or actor (hardware RHI HDR tonemap when available; deterministic clay normal raster under -NullRHI).
	 */
	UFUNCTION(BlueprintCallable, Category = "AgentDataOptics|Visual", meta = (AICallable, AIAccessMode = "Read"))
	FADODiagnosticViewsReport RenderAssetDiagnosticViews(
		UObject* TargetAssetOrActor,
		const FString& OutputDirectory = TEXT(""),
		int32 Resolution = 512);

	/**
	 * Compares a live GPU-rendered component (e.g. ML Deformer, MorphTarget, or LOD-baked mesh) against a
	 * ground-truth UGeometryCache sample (SampleIndex >= 0, or SampleTimeSec when SampleIndex < 0).
	 * Accepts UGeometryCache* (passed as UObject* so GeometryCache stays strictly opt-in; auto-activates
	 * whenever UE's built-in GeometryCache plugin is enabled).
	 * Uses exact 1:1 vertex pairing (via ImportedVertexNumbers / MeshToImportVertexMap) or spatial fallback.
	 * Units: mm (RmseMm, MeanErrorMm, P95ErrorMm, MaxErrorMm), deg (MeanNormalErrorDeg, MaxNormalErrorDeg).
	 * Failure codes: GEOCACHE_PLUGIN_NOT_ENABLED, GEOCACHE_INVALID_OR_EMPTY, GEOCACHE_NON_FINITE_VERTICES, GEOCACHE_RMSE_EXCEEDED, GEOCACHE_MAX_ERROR_EXCEEDED, or NONE.
	 */
	UFUNCTION(BlueprintCallable, Category = "AgentDataOptics|GeometryCache", meta = (AICallable, AIAccessMode = "Read"))
	FADOGeometryCacheRmseReport CompareMeshToGeometryCacheOptics(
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

	/**
	 * Pre-vs-Post surface deformation diff comparing any Baseline mesh/component against a Deformed mesh/component
	 * (plastic denting, muscle bulge, morph sculpts, or DynamicMesh edits). Measures PeakDisplacementMm, P95DisplacementMm,
	 * area-weighted DisplacedVolumeCm3, RimNormalTiltGainDeg, FoldedOrDegenerateTriangleCount, and optional
	 * PinnedBorderMaxDriftMm for vertices beyond PinnedBorderOutsideRadiusCm from OptionalFocusCenterWorld.
	 * Failure codes: DEFORM_INVALID_INPUT, WORLD_GRID_FALLBACK_MATERIAL, DEFORM_PINNED_BORDER_DRIFT,
	 * DEFORM_FOLDED_TRIANGLES, DEFORM_NO_DISPLACEMENT_DETECTED, or NONE.
	 */
	UFUNCTION(BlueprintCallable, Category = "AgentDataOptics|Deformation", meta = (AICallable, AIAccessMode = "Read"))
	FADOSurfaceDeformationDiffReport CompareMeshSurfaceDeformationOptics(
		UObject* BaselineMeshOrComponent,
		UObject* DeformedMeshOrComponent,
		FVector OptionalFocusCenterWorld = FVector(0.0, 0.0, 0.0),
		float PinnedBorderOutsideRadiusCm = 0.0f,
		float MaxAllowedPinnedBorderDriftMm = 1.0f,
		float MinExpectedPeakDisplacementMm = 0.0f,
		int32 Resolution = 384,
		const FString& OptionalDiagnosticStripPngPath = TEXT(""));

	/**
	 * Deterministic Frame Performance & Frame-Drop Data Optics across Live Editor viewports, active PIE worlds,
	 * and headless -RenderOffscreen runs (with clean -NullRHI CPU & static active-work inventory fallback).
	 * Measures unclamped Frame/Game/Render/RHI/GPU timings (ms, FPS, HitchRatio), hierarchical UE 5.9 ProfileGPU
	 * inclusive & exclusive (self) pass durations + per-frame dispatch counts, DrawCalls/Primitives/VRAM/Texture
	 * Streaming Pool overflow/PSO backlog, Shader Complexity & Quad Overdraw hotspot fractions (0..1), and
	 * out-of-frustum active work (MeshDeformers, ChaosCloth, Grooms, NiagaraVfx, dynamic shadow lights).
	 * Read-only by default; set bRunSubsystemAblation=true (Python: run_subsystem_ablation=True) to run reversible
	 * per-bucket ablation (every toggled component/setting is restored cleanly via ON_SCOPE_EXIT).
	 * Emits an optional 4-panel Perf Optics strip PNG (Beauty | ShaderComplexity | QuadOverdraw | Threads & Top GPU Passes)
	 * and JSON report for wave-to-wave CompareFramePerformanceOptics diffs.
	 * Units: ms (frame/thread/GPU), FPS, 0..100% dominance, 0..1 hotspot/offscreen fractions, MB memory.
	 * WindowWidth x WindowHeight sets the size to measure at; the window goes back a moment after the call (0 keeps the current size).
	 * Warnings lists readings not to take at face value, such as GPU time from a fallback counter or an empty overdraw picture.
	 * OptionalWorldContext defaults to active PIE world if running, otherwise the active Editor world.
	 * Failure codes: PERF_INVALID_WORLD, PERF_GPU_FRAME_BUDGET_EXCEEDED, PERF_GAME_THREAD_BOUND,
	 * PERF_RENDER_THREAD_BOUND, PERF_FRAME_HITCH_SPIKE, PERF_SINGLE_PASS_DOMINANCE,
	 * PERF_OFFSCREEN_ACTOR_COST_LEAK, PERF_TEXTURE_STREAMING_OVER_BUDGET,
	 * PERF_SHADER_COMPLEXITY_HOTSPOT, PERF_QUAD_OVERDRAW_HOTSPOT, PERF_PSO_COMPILES_PENDING, or NONE.
	 */
	UFUNCTION(BlueprintCallable, Category = "AgentDataOptics|Performance", meta = (AICallable, AIAccessMode = "Read"))
	FADOPerfOpticsReport RunFramePerformanceDataOptics(
		int32 WarmupFrames = 4,
		int32 SampleFrames = 12,
		float MaxFrameTimeMs = 33.333f,
		bool bRunSubsystemAblation = false,
		const FString& OptionalDiagnosticStripPngPath = TEXT(""),
		const FString& OptionalOutputJsonPath = TEXT(""),
		int32 StripResolution = 384,
		float MaxSinglePassDominancePct = 40.0f,
		float MaxShaderComplexityHotspotFraction = 0.20f,
		float MaxQuadOverdrawHotspotFraction = 0.20f,
		bool bUseExplicitCamera = false,
		FVector OptionalCameraLocation = FVector(0.0, 0.0, 0.0),
		FRotator OptionalCameraRotation = FRotator(0.0, 0.0, 0.0),
		float CameraFovDeg = 60.0f,
		int32 WindowWidth = 0,
		int32 WindowHeight = 0,
		UObject* OptionalWorldContext = nullptr);

	/**
	 * Compares two RunFramePerformanceDataOptics captures (accepting either JSON file paths or inline report_json
	 * strings) and returns per-pass exclusive self-time deltas, speedup factor, draw/deformer count deltas, and
	 * regression verdict (bRegressed when frame or GPU median worsens > RegressionThresholdPct and >= 0.5 ms).
	 * bLikeForLike is false when map, camera, window size, settings or the amount of scene differ; SceneDifferences says how.
	 * Canonical call order: baseline = run_frame_performance_data_optics(..., json_a) -> optimize ->
	 * current = run_frame_performance_data_optics(..., json_b) -> compare_frame_performance_optics(json_a, json_b).
	 */
	UFUNCTION(BlueprintCallable, Category = "AgentDataOptics|Performance", meta = (AICallable, AIAccessMode = "Read"))
	FADOPerfOpticsDiffReport CompareFramePerformanceOptics(
		const FString& BaselineJsonPathOrJson,
		const FString& CurrentJsonPathOrJson,
		float RegressionThresholdPct = 10.0f);

	/**
	 * Deterministic reversible A/B performance delta gate for a single garment, outfit, or hero component:
	 * compares Visible+Active vs Hidden+ClothSuspended in one call (plus automatic MeshDeformer-only and
	 * ChaosCloth-sim-only sub-bucket isolation and untruncated median-aggregated ProfileGPU pass diffs across
	 * ProfileGpuPassSamples frames), separating GPU FSceneViewExtension/SkinCache/post-cloth compute
	 * (ClothGpuOrPostDeformer) from CPU Chaos Cloth GameThread cost (ChaosClothCpu) and restoring every
	 * visibility, tick, MeshDeformer (incl. MeshDeformerInstanceSettings), and ChaosCloth suspension flag on exit.
	 * Also isolates ray tracing visibility and shadow casting, and (bMeasureOffFrustumCost) turns the camera away and compares
	 * equipped vs hidden from that same view, which exposes cost paid while TargetComponent is not visible. Outside PIE the
	 * target alone is ticked each frame so its simulation is measured (GameThread cost is then an upper bound).
	 * Units: ms (frame/GPU/GameThread/RenderThread deltas; positive AddedFrameMs = cost added by TargetComponent), FPS, draw/prim counts.
	 * Failure codes: PERF_COMPONENT_INVALID_TARGET, PERF_COMPONENT_FRAME_COST_EXCEEDED, PERF_COMPONENT_GPU_COST_EXCEEDED,
	 * PERF_COMPONENT_GAMETHREAD_COST_EXCEEDED, PERF_COMPONENT_FPS_FLOOR_BREACHED,
	 * PERF_COMPONENT_OFFSCREEN_EQUIPPED_COST_LEAK, or NONE.
	 */
	UFUNCTION(BlueprintCallable, Category = "AgentDataOptics|Performance", meta = (AICallable, AIAccessMode = "Read"))
	FADOComponentPerfDeltaReport RunComponentVisibilityPerformanceDeltaOptics(
		UPrimitiveComponent* TargetComponent,
		int32 WarmupFrames = 3,
		int32 SampleFrames = 10,
		float MaxAllowedAddedFrameMs = 8.0f,
		float MaxAllowedAddedGpuMs = 6.0f,
		float MaxAllowedAddedGameThreadMs = 4.0f,
		float MinVisibleFpsFloor = 30.0f,
		bool bIsolateDeformerAndClothSubBuckets = true,
		bool bUseExplicitCamera = false,
		FVector OptionalCameraLocation = FVector(0.0, 0.0, 0.0),
		FRotator OptionalCameraRotation = FRotator(0.0, 0.0, 0.0),
		float CameraFovDeg = 60.0f,
		int32 ProfileGpuPassSamples = 3,
		bool bMeasureOffFrustumCost = true,
		float MaxAllowedOffFrustumAddedMs = 3.0f);

	/**
	 * Audits skeletal skin-weight contamination and isolates mesh deformation anomalies across three deterministic stages:
	 *   Stage A (RestPose)           -> baked/refitted bind-pose geometry defects before skinning
	 *   Stage B (PosedLBS)           -> pure CPU LBS under live pose, optional UAnimSequence/UAnimComposite, and/or
	 *                                   built-in skeleton-derived synthetic stress poses (ArmsDown_Idle, ArmsOverhead, Stride)
	 *   Stage C (LiveGPU / Sim VRAM) -> live GPU SkinCache / Chaos Cloth / MeshDeformer / MorphTarget output (when a
	 *                                   live USkinnedMeshComponent is supplied)
	 * Detects BOTH co-weighted kinematically disjoint bone pairs (e.g. lowerarm_l <-> spine_03, thigh_l <-> thigh_r)
	 * AND 3D bone-capsule spatial host mismatches (catching 100%-overwritten sleeve/cuff vertices) + unnormalized/zero
	 * weights, emitting ranked TopBonePairOffenders, PrimaryDefectStage (CLEAN, STAGE_A_REST_POSE, STAGE_B_LBS_SKIN_WEIGHTS,
	 * STAGE_C_CLOTH_OR_DEFORMER, INVALID_INPUT), and an optional 4-panel pure-C++ orthographic strip PNG (GPU & -NullRHI).
	 * Units: weight 0..1, stretch ratio (L_stage / L_rest), crease angle (deg), centroid/defect locations (cm).
	 * Failure codes: SKIN_WEIGHT_INVALID_TARGET, SKIN_WEIGHT_UNREADABLE_DATA, STAGE_A_REST_POSE_DEFECT,
	 * SKIN_WEIGHT_UNNORMALIZED_OR_ZERO, SKIN_WEIGHT_CROSS_REGION_LEAK, STAGE_B_LBS_FOLD_OR_STRETCH_SPIKE,
	 * STAGE_C_SIM_OR_DEFORMER_FOLD_OR_STRETCH_SPIKE, or NONE.
	 */
	UFUNCTION(BlueprintCallable, Category = "AgentDataOptics|SkinWeights", meta = (AICallable, AIAccessMode = "Read"))
	FADOSkinWeightOpticsReport AuditSkeletalSkinWeightsAndDeformationStages(
		UObject* TargetMeshOrComponent,
		UAnimSequenceBase* OptionalAnimationAsset = nullptr,
		int32 ActiveLOD = 0,
		bool bRunSyntheticStressPoses = true,
		float SampleTimeSec = 0.0f,
		float MinLeakWeight = 0.05f,
		float MaxAllowedEdgeStretchRatio = 1.65f,
		float MaxAllowedDihedralCreaseDeg = 115.0f,
		int32 MaxAllowedFoldedTriangles = 0,
		const FString& OptionalDiagnosticStripPngPath = TEXT(""),
		int32 StripResolution = 384);

	/**
	 * Audits a USkeletalMesh or USkeletalMeshComponent's UPhysicsAsset (plus an optional companion/follower UPhysicsAsset)
	 * against the actual skinned mesh surface (including active UMorphTarget pre-skin deltas and live GPU SkinCache VRAM)
	 * in rest pose AND across an optional UAnimSequence/UAnimComposite or live pose, plus optional Frame-0 garment-vs-collider traps.
	 * Evaluates Sphere, Sphyl, TaperedCapsule (exact UE 5.9 FTaperedCapsule::PhiWithNormal guillotine truncation check), Box,
	 * and Convex primitives to catch oversized/protruding capsules, uncovered skin gaps, longitudinal multi-capsule step cliffs,
	 * stacked duplicate colliders, mid-air motion capsules, collider centers outside rest garments (180-deg normal flip),
	 * < 2*ClothCollisionThicknessCm cross-bone pinch valleys, distal arm/hand capsules trapped inside closed garment cones,
	 * and anterior-medial sternum concavity-bridge colliders protruding above a low-cut garment's open 3D neckline aperture
	 * (COLLIDER_STERNUM_BRIDGE_EXPOSED_ABOVE_APERTURE).
	 * Emits a pure-C++ 4-panel orthographic diagnostic strip PNG (GPU & -NullRHI).
	 * Units: mm (protrusion > 0 outside skin, uncovered skin, step cliff, motion mid-air gap, sternum bridge above aperture), cm (ClothCollisionThicknessCm, locations, aperture Z), sec (frame time).
	 * Failure codes: PHYSICS_ASSET_INVALID_TARGET, PHYSICS_ASSET_MISSING, PHYSICS_ASSET_EMPTY, PHYSICS_ASSET_UNREADABLE_MESH, PHYSICS_ASSET_UNREADABLE_ANIMATION,
	 * COLLIDER_TAPERED_CAPSULE_GUILLOTINE_TRUNCATION, COLLIDER_CENTER_OUTSIDE_REST_GARMENT_NORMAL_FLIP, COLLIDER_CROSS_BONE_PINCH_TRAP,
	 * COLLIDER_TRAPPED_INSIDE_GARMENT_AT_FRAME0, COLLIDER_STERNUM_BRIDGE_EXPOSED_ABOVE_APERTURE, COLLIDER_SKIN_OVERSHOOT_BULGE, COLLIDER_UNCOVERED_LIMB_GAP,
	 * COLLIDER_LONGITUDINAL_STEP_CLIFF, COLLIDER_DUPLICATE_OVERLAP, COLLIDER_MIDAIR_PROTRUSION_IN_MOTION, or NONE.
	 */
	UFUNCTION(BlueprintCallable, Category = "AgentDataOptics|PhysicsAsset", meta = (AICallable, AIAccessMode = "Read"))
	FADOPhysicsAssetOpticsReport AuditPhysicsAssetColliders(
		UObject* TargetMeshOrComponent,
		UPhysicsAsset* OptionalPhysicsAssetOverride = nullptr,
		UPhysicsAsset* OptionalCompanionPhysicsAsset = nullptr,
		UAnimSequenceBase* OptionalAnimationAsset = nullptr,
		int32 ActiveLOD = 0,
		int32 SampleFrameCount = 5,
		float MaxAllowedProtrusionMm = 15.0f,
		float MaxAllowedUncoveredSkinMm = 20.0f,
		float MaxAllowedStepCliffMm = 18.0f,
		float MaxAllowedMotionMidAirMm = 35.0f,
		const FString& OptionalDiagnosticStripPngPath = TEXT(""),
		int32 StripResolution = 384,
		UObject* OptionalGarmentMeshOrComponent = nullptr,
		float ClothCollisionThicknessCm = 0.0f,
		float MaxAllowedSternumBridgeAboveApertureMm = 5.0f);

	/**
	 * Audits a garment or character mesh/component's vertical outer silhouette continuity (R_left(Z), R_right(Z),
	 * Y_front(Z), Y_back(Z)) and opening/trim/hem rim loops across BOTH single-walled 1-manifold open borders AND
	 * watertight double-walled 155..180 deg fold rims. Catches horizontal hip/sub-gluteal shelf ledges, sustained
	 * high-frequency shin/skirt ripple oscillations, neckline/V-neck opening width drift vs an optional stature-normalized
	 * unaltered reference mesh, anterior V-neck apex bowtie crossovers, and localized hem snag arches or rolled-back
	 * hem curls. Emits a pure-C++ 4-panel orthographic diagnostic strip PNG (Live GPU & -NullRHI).
	 * Units: mm (shelf step, ripple amplitude, hem snag arch/drop), cm (widths/heights), deg (hem curl), ratio 0..1 (drift).
	 * Failure codes: SILHOUETTE_INVALID_TARGET, SILHOUETTE_UNREADABLE_MESH, SILHOUETTE_UNREADABLE_REFERENCE,
	 * SILHOUETTE_SLOPE_REVERSAL_SHELF, SILHOUETTE_LIMB_RIPPLE_OSCILLATION, TRIM_OPENING_WIDTH_DRIFT_OR_CROSSOVER,
	 * HEM_LEVELNESS_OR_SNAG_ARCH, or NONE.
	 */
	UFUNCTION(BlueprintCallable, Category = "AgentDataOptics|SilhouetteTrim", meta = (AICallable, AIAccessMode = "Read"))
	FADOSilhouetteAndTrimReport AuditSilhouetteAndTrimFidelity(
		UObject* TargetMeshOrComponent,
		UObject* OptionalReferenceUnalteredMeshOrComponent = nullptr,
		int32 ActiveLOD = 0,
		float MaxAllowedShelfStepMm = 18.0f,
		float MinRippleAmplitudeMm = 8.0f,
		int32 MinRippleAlternations = 3,
		float MaxAllowedNecklineWidthDriftRatio = 0.25f,
		float MaxAllowedHemSnagArchMm = 35.0f,
		const FString& OptionalDiagnosticStripPngPath = TEXT(""),
		int32 StripResolution = 384);

	/**
	 * Audits compiled UClothingAssetCommon weight maps, Geodesic/Euclidean tether anchor graphs, zero-link reflected
	 * ChaosClothConfig parameters (Friction, CollisionThickness, TetherScale, TetherStiffness, FlatnessRatio,
	 * AnimDriveStiffness over dynamic tissue), AND live simulated cloth geometry (GetCurrentClothingData_AnyThread()
	 * transformed via ComponentRelativeTransform into Component Space, or GPU VRAM fallback) for limb-anchored tethers,
	 * double-wall kinematic/dynamic pin desync, zero-slack tissue pinning, self-fold gashes or rolled-hem curls,
	 * and glued sub-cloth tangential slip against an optional moving body component. For cloth pulled in between the thighs,
	 * use RunDrapeAndLayeringDataOptics. Emits a pure-C++ 3-panel orthographic diagnostic strip PNG (zero ChaosCloth plugin link dependency; Live GPU & -NullRHI).
	 * Units: ratio 0..1 (limb tether, pin desync, slip), deg (self-fold crease), mm (post-bind drift), cm (locations).
	 * Failure codes: CLOTH_SOLVER_INVALID_TARGET, CLOTH_SOLVER_NO_CLOTH_DATA, CLOTH_SOLVER_UNREADABLE_ANIMATION,
	 * CLOTH_CAUSTIC_MESH_TO_MESH_BARYCENTRICS, CLOTH_MAPPING_INVERTED_SIM_NORMAL_SIGN, CLOTH_POST_BIND_REST_TO_PROXY_DRIFT,
	 * CLOTH_MAPPING_UNWELDED_SEAM_TEAR_RISK, CLOTH_MAPPING_ISOLATED_STATIC_PIN_PUCKER, CLOTH_MAPPING_ABRUPT_KINEMATIC_TRANSITION_CLIFF,
	 * CLOTH_HIDDEN_COMPONENT_SIMULATING_LEAK, CLOTH_UNPROXIED_HIGH_POLY_SIM_MESH, CLOTH_EXP_STIFFNESS_DEAD_ZONE,
	 * CLOTH_ANIM_DRIVE_BONE_SWAY_CONTAMINATION, CLOTH_SELF_COLLISION_DISABLED_ON_FREE_SKIRT,
	 * CLOTH_EXTERNAL_COLLIDER_NO_SUBSTEP_INTERP, CLOTH_FIXED_SUBSTEPS_LOW_FPS_TUNNEL_RISK,
	 * CLOTH_TETHER_ANCHORED_TO_LIMB, CLOTH_DOUBLE_WALL_PIN_DESYNC, CLOTH_ZERO_SLACK_OVER_DYNAMIC_TISSUE,
	 * CLOTH_SELF_FOLD_GASH_OR_HEM_CURL, CLOTH_SUBCLOTH_SLIP_GLUED, or NONE.
	 */
	UFUNCTION(BlueprintCallable, Category = "AgentDataOptics|ClothSolver", meta = (AICallable, AIAccessMode = "Read"))
	FADOClothSolverOpticsReport AuditClothSolverAndSubClothSlip(
		UObject* TargetClothMeshOrComponent,
		UObject* OptionalUnderlyingBodyComponent = nullptr,
		UAnimSequenceBase* OptionalAnimationAsset = nullptr,
		int32 ActiveLOD = 0,
		float MaxAllowedLimbTetherRatio = 0.05f,
		float MaxAllowedDoubleWallPinDesyncRatio = 0.05f,
		float MaxAllowedDynamicTissueFriction = 0.90f,
		float MaxAllowedSelfFoldCreaseDeg = 135.0f,
		float MinExpectedSubClothSlipRatio = 0.10f,
		const FString& OptionalDiagnosticStripPngPath = TEXT(""),
		int32 StripResolution = 384,
		bool bStepLiveClothForAnimation = true,
		bool bFlagDynamicExternalClothColliders = true,
		float LowFpsStressTargetFps = 30.0f,
		float MaxAllowedLowFpsSubstepTravelCm = 3.0f);

	/**
	 * Audits woven garment drape, two-sided sternum-bridge tension (catching BOTH skin-painted vacuum clefts < 0.25 AND
	 * outward convex bows > 1.04 / +3.0 mm ahead of the straight L-R bust-apex tangent chord), unbelted underbust drape-lip
	 * departure angle from vertical gravity plumb, sub-apex flat overextension wedges & break-off corners
	 * (SUB_APEX_FLAT_WEDGE_OVEREXTENSION), dynamic animation drape-point alignment tracking
	 * (STATIC_DRAPE_POINT_PINNED_TO_SPINE), multi-phase walking/standing anterior waist/abdomen outward pouch buckle & lower
	 * fold-lip overhang (CLOTH_BUCKLED_OR_FOLDED), stride-weighted inter-thigh curtain concavity, azimuthal gore-flute
	 * convexity, two-sided 120 Hz walk-cycle ribcage-relative Medieval Sway (subtracting rigid central-bodice bobbing to catch
	 * BOTH glued bodice drag > 0.45 AND dead/frozen mid-air bust pockets < MinExpectedLocalBustSwayReliefMm), and optional
	 * cinch-belt waist hoop flushness & inner poke-through. Emits TopOffenders, SummaryJson, and a 4-panel Polar Slice &
	 * Sagittal Cutaway PNG.
	 * Units: mm (concavity, outward bow, saddle, sub-apex overextension, waist pouch bulge, sway, local bust relief, cinch gap), ratio 0..1+ (sternum span, tracking ratio, gore convexity, lateral drag), deg (lip departure, break corner, facet, waist pouch lip), sec (stride time).
	 * Failure codes: DRAPE_INVALID_INPUT, DRAPE_COMPONENT_DESTROYED, GARMENT_BODY_POKE_THROUGH, CINCH_INNER_POKE_THROUGH,
	 * CINCH_FLOATING_BAND, CLOTH_PULLED_BETWEEN_LEGS, WOVEN_BUST_VACUUM_CLEFT, STERNUM_BRIDGE_OUTWARD_BOW,
	 * UNBELTED_IMF_SHRINK_WRAP, CLOTH_BUCKLED_OR_FOLDED, SUB_APEX_FLAT_WEDGE_OVEREXTENSION,
	 * STATIC_DRAPE_POINT_PINNED_TO_SPINE, BODICE_LATERAL_SWAY_GLUE, CLOTH_NOT_MOVING_FREELY, or NONE.
	 */
	UFUNCTION(BlueprintCallable, Category = "AgentDataOptics|Drape", meta = (AICallable, AIAccessMode = "Read"))
	FADODrapeAndLayeringReport RunDrapeAndLayeringDataOptics(
		UPrimitiveComponent* BodyComponent,
		UPrimitiveComponent* GarmentComponent,
		UPrimitiveComponent* OptionalCinchBeltComponent = nullptr,
		UAnimSequenceBase* OptionalStrideAnimation = nullptr,
		float StrideSampleTimeSec = -1.0f,
		const FString& OptionalDiagnosticStripPngPath = TEXT(""),
		int32 Resolution = 512,
		float MaxAllowedInterThighConcavityMm = 28.0f,
		float MinExpectedWovenSternumBridgeRatio = 0.25f,
		float MaxAllowedSternumBridgeSpanRatio = 1.04f,
		float MaxAllowedSternumBridgeOutwardBowMm = 3.0f,
		float MaxAllowedUnbeltedLipDepartureDeg = 32.0f,
		float MaxAllowedBodiceLateralDragRatio = 0.45f,
		float MaxAllowedCinchHorizonGapP90Mm = 18.0f,
		float MaxAllowedWaistPouchBulgeMm = 16.0f,
		float MaxAllowedWaistPouchLipDeg = 38.0f,
		float MinExpectedLocalBustSwayReliefMm = 1.2f,
		float MaxAllowedSubApexOverextensionMm = 5.0f,
		float MaxAllowedSubApexBreakCornerDeg = 28.0f,
		float MinExpectedDrapePointTrackingRatio = 0.35f);

	/**
	 * Slices exact 3D mesh triangles (excluding upperarm/forearm/hand skin-weighted & lateral arm-island triangles)
	 * to build arm-free horizontal torso loops AND double-valued overhang sagittal meridian chains that walk continuously
	 * around tucked under-breast/IMF overhangs where front depth buffers are blind. Optionally sweeps a comma-separated
	 * MorphTarget continuum in one FCaptureSession (e.g. "Flat,Small,Medium,Large,ExtraLarge" or "Base:0,Bust:0.5,Bust:1",
	 * restoring curve weights on exit) to verify strictly monotonic enclosed mL prism volume growth, clinical Upper-Pole
	 * fraction UP/(UP+LP) & upper-pole shelf bulge (optional opt-in gate MORPH_UPPER_POLE_IMPLANT_SHELF_RATIO), caliper
	 * base footprint width (cm), and lateral sidewinder reach ratio. Emits a pure-C++ 4-panel scientific cross-section &
	 * multi-tier continuum overlay PNG (Live GPU & -NullRHI).
	 * Units: deg (splay, C1 pec kink, sagittal beak included angle, IMF corner sharpness), mm (bottom flat plank, intra-mound dent, upper-pole shelf bulge), cm (elevation [pelvis-relative or world Z], IMF overhang drop, base footprint width), 0..1 (UpperPoleFraction, LateralWallFlatnessRatio), mL == cm^3 (total/left/right/mean-single mound volume).
	 * Failure codes: MORPH_OPTICS_INVALID_TARGET, MORPH_OPTICS_NO_TORSO_CONTOUR, MORPH_EXCESSIVE_LATERAL_APEX_SPLAY,
	 * MORPH_FLAT_HORIZONTAL_UNDERSIDE_PLANK, MORPH_UPPER_PECTORAL_C1_SLOPE_KINK, MORPH_UPPER_POLE_IMPLANT_SHELF_RATIO,
	 * MORPH_SAGITTAL_SKI_RAMP_BEAK, MORPH_INTRA_MOUND_CONCAVE_SADDLE_DENT, MORPH_PERIPHERAL_SIDE_CURVE_DEFLATION,
	 * MORPH_TORPEDO_FLAT_SIDE_WALLS, MORPH_CONTINUUM_VOLUME_NON_MONOTONIC, or NONE.
	 */
	UFUNCTION(BlueprintCallable, Category = "AgentDataOptics|Morphology", meta = (AICallable, AIAccessMode = "Read"))
	FADOMorphologyOpticsReport AuditAnatomicalCrossSectionsAndContinuumOptics(
		UObject* TargetMeshOrComponent,
		int32 ActiveLOD = 0,
		float OptionalApexElevationCm = -1000.0f,
		const FString& OptionalOrderedMorphTiersCsv = TEXT(""),
		float MaxAllowedApexSplayDeg = 38.0f,
		float MaxAllowedBottomFlatPlankMm = 28.0f,
		float MaxAllowedUpperPecKinkDeg = 26.0f,
		float MinAllowedApexIncludedAngleDeg = 72.0f,
		float MaxAllowedIntraMoundDentMm = 2.5f,
		const FString& OptionalDiagnosticStripPngPath = TEXT(""),
		int32 StripResolution = 384,
		float MaxAllowedUpperPoleFraction = 0.0f,
		float MaxAllowedUpperPoleShelfBulgeMm = 0.0f);

	/**
	 * Same-woman / same-character 1G pose-delta biomechanics ruler (Neutral -> ArmsOverhead or ForwardLean):
	 * aligns Neutral and Posed states into an invariant upper-ribcage frame (subtracting rigid torso pitch & translation)
	 * and slices exact arm-free 3D triangles to measure torso-local apex lift (+ upward mm), anterior gravity pendulation
	 * (+ forward mm), lateral shift (mm), IMF vertical shift (mm), upper-pole fascia stretch ratio, and bilateral L/R symmetry.
	 * Works on BOTH paired 3D scans (Neutral + Posed UStaticMesh / USkeletalMesh) AND live rigged characters evaluated via
	 * an animation clip or synthetic overhead arm-raise pose. Emits a pure-C++ 4-panel Neutral-vs-Posed overlay PNG.
	 * Units: mm (apex lift, anterior pendulation, lateral shift, total 3D shift, IMF shift, bilateral asymmetry), deg (arm raise & torso pitch deltas), ratio (UpperPoleStretchRatio), sec (animation times).
	 * Failure codes: POSE_DELTA_INVALID_INPUT, POSE_DELTA_UNREADABLE_GEOMETRY, POSE_DELTA_FROZEN_RIGID_TISSUE,
	 * POSE_DELTA_EXCESSIVE_TISSUE_EXPLOSION, POSE_DELTA_BILATERAL_ASYMMETRY, MORPH_OPTICS_DISABLED, or NONE.
	 */
	UFUNCTION(BlueprintCallable, Category = "AgentDataOptics|Morphology", meta = (AICallable, AIAccessMode = "Read"))
	FADOAnatomicalPoseDeltaReport AuditAnatomicalPoseDeltaOptics(
		UObject* NeutralTargetMeshOrComponent,
		UObject* OptionalPosedTargetMeshOrComponent = nullptr,
		UAnimSequenceBase* OptionalPoseAnimation = nullptr,
		int32 ActiveLOD = 0,
		const FString& PoseEvalMode = TEXT("Auto"),
		float NeutralTimeSec = 0.0f,
		float PosedTimeSec = -1.0f,
		float SyntheticArmRaiseDeg = 140.0f,
		float MinExpectedApexShiftMm = 0.0f,
		float MaxAllowedApexShiftMm = 180.0f,
		float MaxAllowedBilateralAsymmetryMm = 25.0f,
		bool bRestoreStateOnExit = true,
		const FString& OptionalDiagnosticStripPngPath = TEXT(""),
		int32 StripResolution = 384);

	/**
	 * Describes what morph targets do to a surface in numbers and short sentences, so an agent knows what to expect without
	 * opening a picture. For each region the morphs move (one, or a mirrored pair) and each size: volume, reach to every side,
	 * where the highest point and the middle of the form sit against an optional marker, level and upright outlines in words
	 * (bends, straight stretches, second corners, hollows), the edge where the morph stops, shelves inside it, local bumps and
	 * dents, and growth between sizes. With an earlier version of the mesh it also lists what changed. Works from the rest pose
	 * and the morph data in the asset: no rendering, no pose or world changes, any body part or prop.
	 * Notes say where to look and what to expect there; they are not a pass or fail, and looks still need an eye.
	 * OrderedMorphTiersCsv: morphs in growth order, "Small,Medium,Large"; "Name:0.5" and "A:0.5+B:0.5" also work.
	 * ReferenceMorph: the shape everything grows out of (empty = no morphs); for the skin between a pair, the shape without the forms. MarkerPoints: "x y z; x y z" in component space or bone names.
	 * Units: cm, mL, deg, mm (hollows, bumps, edge step), 0..1 shares.
	 * Notes: SHAPE_EDGE_OUTLINE, SHAPE_INNER_LEDGE, SHAPE_MARKER_OFF_TOP, SHAPE_MASS_OFF_MARKER, SHAPE_SECOND_CORNER, SHAPE_RIDGE, SHAPE_HOLLOW, SHAPE_LOCAL_BUMP, SHAPE_STRAIGHT_EDGE, SHAPE_SECOND_LEVEL, SHAPE_TALL, SHAPE_SHARP_BEND, SHAPE_BRIDGE, SHAPE_FOLD_WRAP, SHAPE_SHARP_CREASE, SHAPE_FOLDED_SKIN, SHAPE_GROWTH_OUT_OF_ORDER.
	 * Failure codes: SHAPE_INVALID_TARGET, SHAPE_NO_TIERS, SHAPE_TOPOLOGY_MISMATCH, SHAPE_MARKER_NOT_FOUND, SHAPE_NOTHING_MOVES, MORPH_OPTICS_DISABLED, or NONE.
	 */
	UFUNCTION(BlueprintCallable, Category = "AgentDataOptics|Morphology", meta = (AICallable, AIAccessMode = "Read"))
	FADOShapeDescriptionReport DescribeMorphShape(
		UObject* TargetMeshOrComponent,
		const FString& OrderedMorphTiersCsv,
		const FString& ReferenceMorph = TEXT(""),
		const FString& MarkerPoints = TEXT(""),
		UObject* OptionalReferenceMesh = nullptr,
		UObject* OptionalEarlierMesh = nullptr,
		int32 ActiveLOD = 0);

	/**
	 * Audits a character AActor, USkinnedMeshComponent/UPrimitiveComponent, or raw mesh expected to represent clean bare skin
	 * across 5 skeleton-derived 3D anatomical zones (UpperChestShoulders, UnderbustMidriff, PelvisGroinGlutes, UpperThighs, MidBack),
	 * unlit G-Buffers (BaseColor, WorldNormal, Roughness) + CPU TextureSource UV0/UDIM fallback under -NullRHI, and reflected
	 * material parameters to catch baked MetaHuman grey/achromatic underwear albedo, baked tank-top/bra/waistband normal & SRMF
	 * roughness impressions along smooth 3D mesh horizons, active Underwear_Mask / Use Body Hider switches, and localized 8x8
	 * sub-zone micro-normal stucco hotspots. Emits a pure-C++ 4-panel Bare-Skin Purity strip PNG.
	 * Units: 0..1 chroma/roughness/RGB delta, ratio (PelvisZoneChroma / ReferenceSkinChroma), deg (horizon normal step, stucco micro-normal roughness).
	 * Failure codes: BARE_SKIN_INVALID_TARGET, WORLD_GRID_FALLBACK_MATERIAL, SKIN_ACTIVE_UNDERWEAR_MASK_OR_BODY_HIDER,
	 * SKIN_BAKED_GREY_UNDERWEAR_ALBEDO, SKIN_BAKED_GARMENT_NORMAL_OR_ROUGHNESS_IMPRESSION, SKIN_LOCALIZED_NORMAL_STUCCO_HOTSPOT, or NONE.
	 */
	UFUNCTION(BlueprintCallable, Category = "AgentDataOptics|BareSkin", meta = (AICallable, AIAccessMode = "Read"))
	FADOBareSkinOpticsReport AuditCharacterBareSkinAndTexturePurity(
		UObject* TargetActorOrComponent,
		int32 Resolution = 384,
		float MinAllowedPelvisToSkinChromaRatio = 0.48f,
		float MaxAllowedPelvisToSkinAlbedoDelta = 0.22f,
		float MaxAllowedGarmentHorizonNormalStepDeg = 14.0f,
		float MaxAllowedGarmentHorizonRoughnessStep = 0.18f,
		float MaxAllowedSubZoneNormalStuccoDeg = 6.5f,
		const FString& OptionalDiagnosticStripPngPath = TEXT(""));

	/**
	 * Evaluates dual-state (State A <-> State B) macro conformity of a skin-tight/body-glove garment over an underlying body
	 * (or single-mesh anatomical transition when OptionalGarmentMeshOrComponent is null), measuring circumferential radial
	 * slack-wedge bunching, 3D apex tip air-pockets & medial overhang ledges, bottle-cap flat crown plateaus, < 4-edge coarse
	 * origami apex faceting, > 75-deg vacuum-button base undercuts, 0-deg unrotated LBS shading normals, cross-LOD
	 * MorphLODModels remap survival, BaseColor pigment-ring to 3D sulcus drift, and compositing a Panel-4 "Digital Sheer X-Ray"
	 * semi-translucent garment-over-body cutaway even on 100% opaque fabrics (restoring morph curve weights on exit).
	 * Units: mm (relief gain, slack amplitude, tip air-pocket gap, pigment-to-sulcus drift), cm (FocusRadiusCm, DetectedApexRadiusCm), deg (ledge slope, undercut, slope/normal tilt), ratio 0..1 (plateau flatness, normal-to-geo tilt gain).
	 * Failure codes: CONFORM_INVALID_INPUT, CONFORM_RADIAL_SLACK_WEDGE_BUNCHING, CONFORM_APEX_TIP_AIR_POCKET_OR_LEDGE,
	 * CONFORM_BOTTLE_CAP_CROWN_PLATEAU, CONFORM_COARSE_ORIGAMI_APEX_FACETING, CONFORM_VACUUM_BUTTON_BASE_UNDERCUT,
	 * CONFORM_UNROTATED_SHADING_NORMALS, CONFORM_MORPH_LOD_REMAP_COLLAPSE, CONFORM_PIGMENT_TO_SULCUS_DRIFT, or NONE.
	 */
	UFUNCTION(BlueprintCallable, Category = "AgentDataOptics|BodyGlove", meta = (AICallable, AIAccessMode = "Read"))
	FADOBodyGloveOpticsReport RunTransitionalGarmentConformityOptics(
		UObject* BodyMeshOrComponent,
		UObject* OptionalGarmentMeshOrComponent = nullptr,
		UObject* OptionalStateBGarmentOverride = nullptr,
		FName OptionalTransitionMorphName = NAME_None,
		float StateBMorphWeight = 1.0f,
		FName OptionalFocusBoneName = NAME_None,
		FVector FocusCenterWorld = FVector(0.0, 0.0, 0.0),
		float FocusRadiusCm = 8.0f,
		float MaxAllowedRadialSlackAmplitudeMm = 1.2f,
		float MaxAllowedTipAirPocketMm = 2.2f,
		float MaxAllowedPigmentToSulcusDriftMm = 3.0f,
		int32 Resolution = 384,
		const FString& OptionalDiagnosticStripPngPath = TEXT(""));

	/**
	 * Audits dual-state (Warm/Relaxed State A <-> Vasoconstriction/Erect State B) bare-body anatomy preservation AND
	 * fabric-resistance-scaled soft cloth printing underneath a dressed garment. Reads BodyGpu VRAM directly beneath
	 * GarmentGpu (zero link dependency on soft-body/cloth plugins — toggles MorphTargets or reflected ActorComponent
	 * float/bool properties/setters and restores on exit) to catch unlined/loose garments illegally retracting or
	 * deleting underlying body anatomy (GARMENT_ILLEGAL_BARE_BODY_ANATOMY_SUPPRESSION), unresponsive sheer/thin cloth
	 * printing (GARMENT_NIPPLE_PRINTING_UNRESPONSIVE), or erect apex poke-through (GARMENT_PROTRUSION_POKE_THROUGH).
	 * Emits TopOffenders, SummaryJson, and a 4-panel Digital Sheer X-Ray + B-A Relief/Print Heatmap PNG.
	 * Units: mm (relief gain, prominence, printing gain, clearance), cm (FocusRadiusCm, locations), deg (normal tilt), 0..1 resistance.
	 * Failure codes: PROTRUSION_INVALID_INPUT, PROTRUSION_UNREADABLE_GEOMETRY,
	 * GARMENT_ILLEGAL_BARE_BODY_ANATOMY_SUPPRESSION, GARMENT_NIPPLE_PRINTING_UNRESPONSIVE,
	 * GARMENT_PROTRUSION_POKE_THROUGH, BODY_GLOVE_DISABLED, or NONE.
	 */
	UFUNCTION(BlueprintCallable, Category = "AgentDataOptics|BodyGlove", meta = (AICallable, AIAccessMode = "Read"))
	FADODressedProtrusionPreservationReport AuditDressedProtrusionAndAnatomyPreservation(
		UObject* BodyMeshOrComponent,
		UObject* GarmentMeshOrComponent,
		FName StateBControlName = NAME_None,
		float StateAValue = 0.0f,
		float StateBValue = 1.0f,
		FName OptionalFocusBoneName = NAME_None,
		FVector FocusCenterWorld = FVector(0.0, 0.0, 0.0),
		float FocusRadiusCm = 6.0f,
		float ExpectedFabricProtrusionResistance = 0.50f,
		bool bExpectRigidShellSuppression = false,
		float MinExpectedBareBodyReliefGainMm = 1.2f,
		float MinExpectedGarmentPrintingGainMm = -1.0f,
		int32 SettleSubsteps = 12,
		int32 Resolution = 384,
		const FString& OptionalDiagnosticStripPngPath = TEXT(""));

	/**
	 * Zero-link reflection audit of a USkeletalMeshComponent, USkeletalMesh, AActor, or UAnimInstance's animation & corrective
	 * pipeline: traverses AnimScriptInstance, PostProcessAnimInstance, and FAnimNode_CustomProperty / FAnimNode_LinkedAnimGraph
	 * sub-instances to catch UE 5.9 FCustomPropertyOptionalPinManager CDO zero-pin clobbering (e.g. bEnableBodyCorrectives=false),
	 * PostProcess USkeleton mismatches, EBoneTranslationRetargetingMode::Skeleton corrective translation starvation, dead
	 * RBF/UPoseAsset correctives across a non-destructive synthetic limb ROM sweep, limb twist-bone candy-wrapper counter-rotation,
	 * and downward shoulder-girdle clavicle plunge ("giraffe neck" even when neck_01->head segment length == 1.00x).
	 * Units: deg (twist counter-rotation), mm (girdle plunge, bilateral pec skew, ROM displacement), ratio (torso plunge ratio, neck length ratio).
	 * Failure codes: ANIM_PIPELINE_INVALID_TARGET, ANIM_POSTPROCESS_SKELETON_MISMATCH, ANIM_LINKED_GRAPH_CDO_ZERO_PIN_CLOBBER,
	 * ANIM_SKELETON_RETARGET_STARVES_CORRECTIVE_TRANSLATION, ANIM_CORRECTIVE_RBF_OR_POSE_DEAD_IN_ROM,
	 * ANIM_TWIST_BONE_COUNTER_ROTATION_COLLAPSE, ANIM_SHOULDER_GIRDLE_PLUNGE_OR_PEC_SKEW, or NONE.
	 */
	UFUNCTION(BlueprintCallable, Category = "AgentDataOptics|AnimPipeline", meta = (AICallable, AIAccessMode = "Read"))
	FADOAnimPipelineOpticsReport AuditAnimBlueprintAndCorrectivePipelineOptics(
		UObject* TargetActorMeshOrComponent,
		UPoseAsset* OptionalPoseAsset = nullptr,
		bool bRunSyntheticRomSweep = true,
		float MaxAllowedTwistBoneCounterRotDeg = 105.0f,
		float MaxAllowedShoulderPlungeTorsoRatio = 0.045f,
		float MaxAllowedBilateralPecSkewMm = 12.0f,
		const FString& OptionalDiagnosticStripPngPath = TEXT(""),
		int32 StripResolution = 384);

	/**
	 * Partitions a single monolithic USkinnedMeshComponent / USkeletalMesh (e.g. characters combining core body, articulated
	 * ribbons/sashes/tails, embedded Chaos Cloth sections, and double-walled linings in one component) into Core Body Hull,
	 * Auxiliary Dangling Bone-Chains, Embedded Cloth Sections, and Paired Double-Wall Shells to catch intra-component stabs &
	 * live inner-lining bleed, plus runs an optional 120 Hz temporal soft-tissue realism sweep measuring parent-local
	 * excursion-to-rest-relief ratio, logarithmic-decrement damping ratio zeta, idle respiratory heave, core-vs-periphery
	 * blister shear, and flush panel flapping. Emits a pure-C++ 4-panel partition & 120 Hz waveform strip PNG.
	 * Units: mm (penetration, lining bleed, excursion, rest relief, flush panel flap, heave), ratio (excursion/relief, damping zeta, cohesion), deg (blister shear), Hz (respiratory frequency).
	 * Failure codes: INTRAMESH_INVALID_TARGET, INTRAMESH_UNREADABLE_MESH, INTRAMESH_AUX_CHAIN_BODY_PENETRATION,
	 * INTRAMESH_EMBEDDED_CLOTH_BODY_PENETRATION, INTRAMESH_DOUBLE_WALL_INNER_LINING_BLEED,
	 * TISSUE_EXCURSION_EXCEEDS_ANATOMICAL_RELIEF, TISSUE_UNDERDAMPED_OSCILLATION_JIGGLE,
	 * TISSUE_BLISTER_SHEAR_CORE_DECOHESION, TISSUE_FLUSH_PANEL_FLAPPING, or NONE.
	 */
	UFUNCTION(BlueprintCallable, Category = "AgentDataOptics|IntraMeshDynamics", meta = (AICallable, AIAccessMode = "Read"))
	FADOIntraMeshDynamicsReport AuditIntraMeshCollisionAndTissueDynamicsOptics(
		UObject* TargetMeshOrComponent,
		UAnimSequenceBase* OptionalAnimationAsset = nullptr,
		int32 ActiveLOD = 0,
		int32 TemporalSubsteps = 48,
		float MinPenetrationAlertMm = 2.5f,
		float MaxAllowedExcursionToReliefRatio = 0.85f,
		float MinAllowedDampingRatioZeta = 0.18f,
		float MaxAllowedPeripheralBlisterShearDeg = 42.0f,
		float MaxAllowedFlushPanelFlapMm = 18.0f,
		const FString& OptionalDiagnosticStripPngPath = TEXT(""),
		int32 StripResolution = 384);

	/**
	 * Pre-PIE / live-PIE package & lifecycle hygiene audit across an optional target AActor or the active PIE/Editor UWorld:
	 * detects dirty unsaved /Game/ packages referenced by audited characters/materials, stale cached .png/.json verification
	 * files older than modified on-disk .uasset write timestamps, non-idempotent double-rigging accumulation (duplicate pp_*
	 * procedural bones, morph targets, or components), modular follower USkinnedMeshComponent missing LeaderPoseComponent or
	 * inverted tick prerequisites, and AController IgnoreLookInput / IgnoreMoveInput counter leaks locking camera/movement.
	 * Units: counts and offending package/file/component/controller lists (trailing OptionalWorldContext defaults to active PIE or Editor world).
	 * Failure codes: PIE_SYNC_INVALID_WORLD_OR_TARGET, PIE_DIRTY_UNSAVED_GAME_PACKAGES, PIE_STALE_VERIFICATION_ARTIFACTS,
	 * PIE_NON_IDEMPOTENT_DUPLICATE_RIG_ARTIFACTS, PIE_FOLLOWER_MISSING_LEADER_POSE_SYNC, PIE_CONTROLLER_INPUT_LOCK_LEAK, or NONE.
	 */
	UFUNCTION(BlueprintCallable, Category = "AgentDataOptics|PieReadiness", meta = (AICallable, AIAccessMode = "Read"))
	FADOPieLifecycleReadinessReport AuditPieLifecycleAndPackageSyncOptics(
		AActor* OptionalTargetActor = nullptr,
		const FString& OptionalVerificationArtifactDir = TEXT(""),
		bool bFailOnDirtyReferencedPackages = true,
		UObject* OptionalWorldContext = nullptr);

	/**
	 * Audits dynamic anatomical or volume MorphTarget expansion (e.g. 360 mL -> 1450 mL bust scaling, muscle flex, heavy-build
	 * morphs) under Chaos Cloth: checks analytical constraint geometry (MaxDistance sphere-center volcano-crater inversion against
	 * expanded colliders & skin, 3D meridian over-apex arc expansion vs compiled TetherScale slack, and per-substep collider-ramp
	 * anti-tunneling speed vs 0.90 * CollisionThickness) plus runs an optional 120 Hz two-stage live simulation transient
	 * (Early 83 ms morph-snap lag poke check + Settled 1.2 s crater/poke check, restoring component morph & cloth state on exit).
	 * Emits a pure-C++ 4-panel Early / Settled / Sagittal MaxDistance-Collider Cutaway / Ramp Trajectory strip PNG (Live GPU & -NullRHI).
	 * Units: mm (outward morph expansion, MaxDistance shortfall, early/settled poke depth), cm (CollisionThickness, recommended MaxDistance, substep travel), ratio >= 1.0 (meridian arc vs TetherScale), sec (settle durations), Hz (substep frequency).
	 * Failure codes: CLOTH_MORPH_INVALID_INPUT, CLOTH_MORPH_NO_CLOTH_DATA, CLOTH_MAXDISTANCE_BEHIND_EXPANDED_COLLIDER_CENTER,
	 * CLOTH_MAXDISTANCE_CHOKES_MORPH_EXPANSION, CLOTH_TETHER_CHOKES_MORPH_EXPANSION, CLOTH_COLLIDER_RAMP_TUNNELING_SPEED, CLOTH_MORPH_TRANSIENT_EARLY_POKE,
	 * CLOTH_MORPH_SETTLED_POKE_OR_CRATER, CLOTH_MORPH_DISABLED, or NONE.
	 */
	UFUNCTION(BlueprintCallable, Category = "AgentDataOptics|ClothMorphTransient", meta = (AICallable, AIAccessMode = "Read"))
	FADOClothMorphTransientReport RunMorphExpansionClothTransientOptics(
		UObject* BodyMeshOrComponent,
		UObject* ClothGarmentMeshOrComponent,
		UPhysicsAsset* OptionalExpandedPhysicsAssetOverride = nullptr,
		FName OptionalTargetMorphName = NAME_None,
		float BaseMorphWeight = 0.0f,
		float TargetMorphWeight = 1.0f,
		int32 ActiveLOD = 0,
		int32 ColliderRampSubsteps = 0,
		float EarlyTransientSettleSec = 0.0833f,
		float FullSettleDurationSec = 1.20f,
		float SubstepHz = 120.0f,
		float MaxAllowedPokeDepthMm = 0.5f,
		bool bRestoreStateOnExit = true,
		const FString& OptionalDiagnosticStripPngPath = TEXT(""),
		int32 StripResolution = 384);

	/**
	 * Continuously steps a character + garment across multiple full locomotion stride cycles at 120 Hz with ZERO mid-walk
	 * cloth resets (restoring component animation & cloth state on exit) to catch multi-stride hysteresis failures that
	 * single-frame and single-cycle sweeps miss: irreversible cycle-over-cycle upward hem ratcheting (comparing pelvis-compensated
	 * late-walk cycle trough against gravity-settled baseline so periodic stride kicks returning to ankle level never false-fire),
	 * gravity floor-sag below sole level into the swinging foot's step-over path, lower-leg 12-sector azimuthal skirt wrapping
	 * & A-line bell-width collapse, and uncovered shin / dorsal-instep tunneling outside the skirt hem loop. Emits a pure-C++
	 * 4-panel Early Stride / Mid Walk / Late Walk / Ratchet Trajectory strip PNG (Live GPU & -NullRHI).
	 * In a running Play world it steps the whole game at PlayFps on the same clip every run, with the game's own cloth
	 * settings, and turns the player's view to the body meanwhile (set bStepRealPlay=false to step only the two components).
	 * Units: mm (irreversible net hem rise, floor submergence), mm/sec (hem elevation drift slope), cm (floor elevation, hem height & lateral width), ratio 0..1 (bell width retention, 12-sector shin wrap fraction), sec (warmup & walk duration), Hz (substeps).
	 * Failure codes: STRIDE_RATCHET_INVALID_INPUT, STRIDE_RATCHET_UNREADABLE_GEOMETRY, GARMENT_HEM_FLOOR_SAG_STEP_OVER,
	 * GARMENT_STRIDE_HEM_RIDEUP_RATCHET, GARMENT_LOWER_LEG_WRAP_COLLAPSE, GARMENT_BODY_POKE_THROUGH,
	 * GARMENT_HEM_GIRTH_TOO_NARROW_FOR_STRIDE, CLOTH_BUCKLED_OR_FOLDED, PLAY_STOPPED_EARLY, PLAY_MOTION_OVERRIDDEN,
	 * STRIDE_RATCHET_DISABLED, or NONE.
	 */
	UFUNCTION(BlueprintCallable, Category = "AgentDataOptics|StrideRatchet", meta = (AICallable, AIAccessMode = "Read"))
	FADOStrideRatchetOpticsReport RunMultiStrideGarmentRatchetOptics(
		UObject* BodyMeshOrComponent,
		UObject* GarmentMeshOrComponent,
		UAnimSequenceBase* LocomotionAnimation,
		int32 ActiveLOD = 0,
		float InitialSettleSec = 0.65f,
		float TotalWalkDurationSec = 4.80f,
		float SubstepHz = 120.0f,
		int32 CheckpointCount = 8,
		float FloorElevationOffsetCm = 0.0f,
		float MaxAllowedNetHemRiseMm = 45.0f,
		float MaxAllowedFloorSubmergenceMm = 18.0f,
		float MinAllowedBellWidthRetentionRatio = 0.62f,
		float MaxAllowedShinWrapArcFraction = 0.68f,
		bool bRestoreStateOnExit = true,
		const FString& OptionalDiagnosticStripPngPath = TEXT(""),
		int32 StripResolution = 384,
		bool bEnablePieHitchStressProfile = false,
		float TargetPieFps = 45.0f,
		bool bUseGpuVramReadback = true,
		float MaxAllowedAnteriorHemRiseMm = 55.0f,
		float MinAllowedHemGirthToStrideRatio = 0.85f,
		float MaxAllowedWalkWaistPouchMm = 16.0f,
		bool bStepRealPlay = true,
		float PlayFps = 60.0f);

	/**
	 * Single-call GPU-deformer ablation diff comparing pre-deformer CPU Chaos Cloth / skinned garment positions against
	 * live post-deformer GPU FGPUSkinCache VRAM (with Body + companion Face dispatched strictly BEFORE Garment, excluding
	 * MetaHuman M_Hide / internal Face slots, preserving live SkinCache via SetForceRenderedLOD, and covering any
	 * UMeshDeformer or FSceneViewExtension with zero manual CVar toggles). Distinguishes legitimate kinematic burial
	 * rescue (PreClr < -1 mm -> PostClr <= MaxAllowedRescuePostClearanceMm) from excessive air-gap over-push and
	 * collar/neckline rim bevel over-push (DEFORMER_COLLAR_RIM_OVERPUSH), measuring peak/P95 GPU push offset (mm),
	 * shading-normal flip / inversion count, pre-vs-post poke-through counts, and pre-vs-post anterior bust-apex gap (mm)
	 * + TopOffenders + SummaryJson + 4-panel CPU-vs-GPU diff strip PNG.
	 * Units: mm (displacement, rescue clearance, collar over-push, bust-apex gap), deg (normal flip), counts.
	 * Failure codes: DEFORMER_ABLATION_INVALID_INPUT, DEFORMER_ABLATION_UNREADABLE_GEOMETRY, DEFORMER_RESIDUAL_POKE_THROUGH,
	 * DEFORMER_SHADING_NORMAL_INVERSION, DEFORMER_EXCESSIVE_GPU_PUSH_OFFSET, DEFORMER_COLLAR_RIM_OVERPUSH, or NONE.
	 */
	UFUNCTION(BlueprintCallable, Category = "AgentDataOptics|GarmentFit", meta = (AICallable, AIAccessMode = "Read"))
	FADOGarmentDeformerAblationReport RunGarmentDeformerAblationOptics(
		UPrimitiveComponent* BodyComponent,
		UPrimitiveComponent* GarmentComponent,
		const FString& OptionalDiagnosticStripPngPath = TEXT(""),
		int32 Resolution = 384,
		float MaxAllowedDeformerPushMm = 25.0f,
		float MaxAllowedNormalFlipDeg = 75.0f,
		float MaxAllowedRescuePostClearanceMm = 8.0f,
		float MaxAllowedCollarRimOverPushMm = 10.0f);

	/**
	 * Steps a live character + garment across N consecutive rendered frames (honoring anim RateScale & configurable
	 * TimeDilation e.g. 0.40/0.20/0.08 slow-mo, incrementing GFrameCounter & Scene frame number, syncing companion Face,
	 * and dispatching Body + Face strictly BEFORE Garment) while simultaneously capturing pre-deformer CPU Chaos Cloth
	 * and bare-body bust VRAM positions. Computes multi-zone bone-local (UpperTorso/Pelvis/Root, eliminating spine_04
	 * lever-arm projection onto ankle hems) 2nd-difference acceleration jitter, sign-reversal chatter rate, NPC
	 * conversation-distance pixel shimmer, and shading-normal flicker to separate bare-body SBP tissue oscillation
	 * (BodyDriven / CLOTH_BODY_TISSUE_DRIVEN_JITTER) vs CPU Chaos Cloth solver vs GPU UMeshDeformer snapping.
	 * Then captures LowFreqWindowSec more and measures slow (~0.5-4 Hz) cloth wobble against the skin under it over the
	 * whole garment, with body motion subtracted; gated only while the body is near-idle.
	 * In a running Play world it steps the whole game at TargetFps, on the same clip every run when one is given, and turns
	 * the player's view to the body meanwhile (set bStepRealPlay=false to step only the two components).
	 * Units: mm (RMS/P95/peak jitter, GPU added jitter), px (conversation shimmer), deg (normal flicker), ratio 0..1 (chatter), Hz (TargetFps), sec (warmup).
	 * Failure codes: JITTER_INVALID_INPUT, JITTER_UNREADABLE_GEOMETRY, CLOTH_GPU_DEFORMER_TEMPORAL_JITTER,
	 * CLOTH_CPU_SOLVER_TEMPORAL_JITTER, CLOTH_BODY_TISSUE_DRIVEN_JITTER, CLOTH_UNATTRIBUTED_TEMPORAL_JITTER,
	 * CLOTH_CONVERSATION_DISTANCE_BUST_JITTER, CLOTH_SHADING_NORMAL_FLICKER_JITTER,
	 * CLOTH_LOW_FREQ_WOBBLE_NORMAL, CLOTH_LOW_FREQ_WOBBLE_TANGENTIAL, PLAY_STOPPED_EARLY, PLAY_MOTION_OVERRIDDEN,
	 * CLOTH_JITTER_DISABLED, or NONE.
	 */
	UFUNCTION(BlueprintCallable, Category = "AgentDataOptics|ClothJitter", meta = (AICallable, AIAccessMode = "Read"))
	FADOClothTemporalJitterReport RunClothTemporalJitterOptics(
		UObject* BodyMeshOrComponent,
		UObject* GarmentMeshOrComponent,
		UAnimSequenceBase* OptionalAnimationAsset = nullptr,
		int32 ActiveLOD = 0,
		float WarmupSettleSec = 0.35f,
		int32 MeasuredFrameCount = 30,
		float TargetFps = 45.0f,
		bool bEnablePieHitchSpikes = true,
		bool bPreserveTimeStepSmoothing = true,
		float MaxAllowedBustRmsJitterMm = 1.25f,
		float MaxAllowedPeakFrameSnapMm = 3.50f,
		float MaxAllowedNormalFlickerP95Deg = 12.0f,
		bool bRestoreStateOnExit = true,
		const FString& OptionalDiagnosticStripPngPath = TEXT(""),
		int32 StripResolution = 384,
		bool bEnableConversationDistanceGate = true,
		float ConversationCameraDistanceCm = 100.0f,
		float ConversationCameraFovDeg = 55.0f,
		int32 ConversationViewportHeightPx = 1080,
		float MaxAllowedConversationBustRmsMm = 0.60f,
		float MaxAllowedConversationPixelShimmerPx = 1.80f,
		float TimeDilation = 1.0f,
		float MaxAllowedGlobalRmsJitterMm = 2.50f,
		float MaxAllowedGlobalPeakSnapMm = 7.00f,
		float MaxAllowedGlobalP95ForPeakGateMm = 1.875f,
		bool bEnableLowFreqWobble = true,
		float LowFreqWindowSec = 2.0f,
		float MaxAllowedLowFreqNormalWobbleMm = 2.0f,
		float MaxAllowedLowFreqTangentialWobbleMm = 3.0f,
		bool bStepRealPlay = true);

	/**
	 * Continuously steps a character + garment across an extreme-pose animation trajectory (starting from a clean t = 0
	 * pose & cloth reset before warmup, honoring anim RateScale & companion Face sync, zero mid-clip cloth resets),
	 * auto-detecting gravity-inverted torso pitch, 90+ deg hip flexion, 100+ deg knee floor contact, quadruped hand support,
	 * and stand-up recovery phases directly from skeleton geometry. Separates physically honest short-skirt ride-up and
	 * downward gravity drape of loose tunics from genuine solver errors: AnimDrive gravity-tenting freeze, stiff rear-hem
	 * board hover, rigid posterior rear-glute horizontal shelf overhang (EXTREME_POSE_REAR_PELVIS_SHELF_OVERHANG),
	 * skin poking through the cloth anywhere but the arms, hands and head (GARMENT_BODY_POKE_THROUGH, with the nearest bone;
	 * bare feet past an open hem are ignored), groin
	 * collider ballooning, floor-pool tunneling, floor-pooled hem cloth-on-cloth self-intersection
	 * (EXTREME_POSE_FLOOR_HEM_SELF_INTERSECTION), quadruped floating palms / thumb kickstands
	 * (EXTREME_POSE_FLOATING_HANDS_GAP), and stand-up snags. In every pose it also measures cloth floating above any skin
	 * that faces up, wherever that is on the body (EXTREME_POSE_UPWARD_SURFACE_GRAVITY_LOFT), minus hollows cloth can bridge.
	 * It also reports how deep the raw cloth simulation sits inside the body before any GPU clean-up pass hides it
	 * (CLOTH_SOLVER_INSIDE_BODY), next to the same figure for the drawn garment.
	 * Set bCheckOpenNeckline=true for a low-cut or oversized top, with a clip that leans 30-60 deg and stands up again. It
	 * follows the edge of the neckline: hovering off the shoulders (GARMENT_FLOATING_SUPPORT_ZONE), a front that does not
	 * hang free in the lean (CLOTH_NOT_MOVING_FREELY), jumps (NECKLINE_RIM_DEFORMER_TELEPORT_SNAP), sharp snags
	 * (NECKLINE_RIM_APEX_VHOOK_SNAG) and edges cutting through the chest (NECKLINE_RIM_BREAST_PHASE_THROUGH, or
	 * NECKLINE_RIM_STANDUP_PHASE_THROUGH while standing up). Cloth that slips past a breast and stays caught is honest
	 * physics and never fails. Readings are in Neckline, with a second picture named "..._neckline.png".
	 * In a running Play world it steps the whole game at PlayFps on the same clip every run, with the game's own cloth
	 * settings, and turns the player's view to the body meanwhile (set bStepRealPlay=false to step only the two components).
	 * Units: deg (torso pitch, hip/knee flexion, rear hem drop), mm (gravity tent drop, rear shelf, balloon, floor submergence, hand gap, thumb drop, snap, residual rise), cm (floor Z, pool spread), Hz (substeps), sec (settle).
	 * Failure codes: EXTREME_POSE_INVALID_INPUT, EXTREME_POSE_UNREADABLE_GEOMETRY,
	 * CLOTH_NOT_MOVING_FREELY, SKIRT_STIFF_BOARD_GRAVITY_DEFY,
	 * EXTREME_POSE_REAR_PELVIS_SHELF_OVERHANG, EXTREME_POSE_UPWARD_SURFACE_GRAVITY_LOFT, GARMENT_BODY_POKE_THROUGH, EXTREME_POSE_PELVIS_COLLIDER_BALLOON,
	 * GARMENT_FLOOR_POOL_TUNNELING, EXTREME_POSE_FLOOR_HEM_SELF_INTERSECTION,
	 * EXTREME_POSE_FLOATING_HANDS_GAP,
	 * GARMENT_STANDUP_HEM_SNAG_EXPLOSION, CLOTH_SOLVER_INSIDE_BODY, PLAY_STOPPED_EARLY, PLAY_MOTION_OVERRIDDEN,
	 * OPEN_NECKLINE_NO_RIM_LOOP_FOUND, EXTREME_POSE_DISABLED, or NONE.
	 */
	UFUNCTION(BlueprintCallable, Category = "AgentDataOptics|ExtremePose", meta = (AICallable, AIAccessMode = "Read"))
	FADOExtremePoseOpticsReport RunExtremePoseClothAndFloorOptics(
		UObject* BodyMeshOrComponent,
		UObject* GarmentMeshOrComponent,
		UAnimSequenceBase* ExtremePoseAnimation,
		int32 ActiveLOD = 0,
		const FString& GarmentStyle = TEXT("tunic"),
		float InitialSettleSec = 0.45f,
		float SubstepHz = 120.0f,
		int32 CheckpointCount = 12,
		bool bUseGpuVramReadback = true,
		float FloorElevationOffsetCm = 0.0f,
		float MinTorsoPitchForGravityTentDeg = 55.0f,
		float MinExpectedLooseGravityTentMm = 6.0f,
		float MinExpectedRearHemDropDeg = 22.0f,
		float MaxAllowedPelvisBalloonDeltaMm = 35.0f,
		float MaxAllowedFloorSubmergenceMm = 15.0f,
		float MaxAllowedStandUpSnapMm = 45.0f,
		float MaxAllowedPostStandUpResidualRiseMm = 60.0f,
		bool bRestoreStateOnExit = true,
		const FString& OptionalDiagnosticStripPngPath = TEXT(""),
		int32 StripResolution = 384,
		float MaxAllowedPosteriorPelvisShelfMm = 55.0f,
		float MaxAllowedQuadrupedHandFloorGapMm = 20.0f,
		float MaxAllowedQuadrupedThumbBelowPalmMm = 12.0f,
		int32 MaxAllowedFloorHemSelfIntersectionCount = 6,
		float MaxAllowedUpwardSurfaceLoftMm = 20.0f,
		bool bStepRealPlay = true,
		float PlayFps = 60.0f,
		float MaxAllowedRawInsidePct = 1.0f,
		int32 MaxAllowedBodyPokeVertCount = 2,
		bool bCheckOpenNeckline = false,
		float MinTorsoPitchForGapeDeg = 28.0f,
		float MaxAllowedShoulderSaddleGapMm = 16.0f,
		float MinExpectedAnteriorGapeMm = 8.0f,
		float MaxAllowedRimSingleStepSnapMm = 18.0f,
		float MaxAllowedRimSnagKinkDeg = 72.0f,
		int32 MaxAllowedRimEdgePierceCount = 0);

	/**
	 * Optional Bridge to GameAssetPipeline Tier-2 Learned Optics (scripts/data_optics.py character).
	 * Runs out-of-process via Python (reusing OptionalServerUrl when warm) and parses learned_optics_report.json.
	 */
	UFUNCTION(BlueprintCallable, Category = "AgentDataOptics|Bridge", meta = (AICallable, AIAccessMode = "Execute"))
	FADOExternalLearnedOpticsReport RunExternalLearnedCharacterOptics(
		const FString& RoiDirectory,
		const FString& ReferenceFaceImagePath,
		const FString& Style = TEXT("realistic"),
		const FString& OutputDirectory = TEXT(""),
		const FString& GameAssetPipelineRoot = TEXT(""),
		const FString& OptionalServerUrl = TEXT(""),
		const FString& PythonExecutable = TEXT("python"));

	/**
	 * Optional Bridge to GameAssetPipeline Tier-3 Blind Critic Packet Builder (scripts/blind_critic.py --backend packet).
	 * Strips metadata, crops burned-in status headers, masks learned verdict badges, and verifies zero leaks.
	 */
	UFUNCTION(BlueprintCallable, Category = "AgentDataOptics|Bridge", meta = (AICallable, AIAccessMode = "Execute"))
	FADOBlindCriticPacketReport BuildBlindCriticPacket(
		const FString& ArtBrief,
		const FString& ReferenceImagePath,
		const TArray<FString>& StripPngPaths,
		const FString& OutputDirectory,
		const FString& GameAssetPipelineRoot = TEXT(""),
		const FString& PythonExecutable = TEXT("python"));

	/**
	 * Optional Bridge to GameAssetPipeline Upstream-vs-Downstream Escalation Router (scripts/blind_critic.py route).
	 * Returns route in {SHIP, FIX_DOWNSTREAM, REJECT_UPSTREAM_REROLL, ESCALATE_BLIND_CRITIC} with exit codes
	 * {0, 1, 3, 4}. Pass StateFilePath to enforce the deterministic MaxFixIterations cap (default 2).
	 */
	UFUNCTION(BlueprintCallable, Category = "AgentDataOptics|Bridge", meta = (AICallable, AIAccessMode = "Execute", AutoCreateRefTerm = "MeshReportPaths"))
	FADOEscalationRouteReport RouteDataOpticsEscalation(
		const TArray<FString>& MeshReportPaths,
		const FString& UeReportPath = TEXT(""),
		const FString& LearnedReportPath = TEXT(""),
		const FString& CriticVerdictPath = TEXT(""),
		const FString& OutputJsonPath = TEXT(""),
		const FString& GameAssetPipelineRoot = TEXT(""),
		const FString& PythonExecutable = TEXT("python"),
		const FString& StateFilePath = TEXT(""),
		int32 MaxFixIterations = 2);

private:
	/** Registers this subsystem with UE 5.9's native MCP ToolsetRegistry when loaded (zero plugin dependency). */
	TUniquePtr<UE::Toolset::FToolsetRegistration> ToolsetRegistration;
};
