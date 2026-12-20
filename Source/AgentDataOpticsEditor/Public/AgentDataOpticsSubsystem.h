// Copyright Solarian Industries LLC. MIT License.

#pragma once

#include "CoreMinimal.h"
#include "EditorSubsystem.h"
#include "AgentDataOpticsTypes.h"
#include "AgentDataOpticsSubsystem.generated.h"

class AActor;
class UAnimSequenceBase;
class UGroomComponent;
class UPrimitiveComponent;
class USkeletalMeshComponent;
class UUserWidget;

/**
 * Editor Subsystem exposing Agent Data Optics (deterministic VRAM, G-Buffer,
 * two-sided garment fit, 3D symmetry, Groom, Destructible, Level Grounding,
 * Locomotion/VAT, Lumen Lookdev, UMG/HUD, and Niagara/VFX metrology)
 * to Blueprint, UE Python, MCP bridges, and C++.
 *
 * AI Agent Quickstart (UE Python / MCP):
 *   ado = unreal.get_editor_subsystem(unreal.AgentDataOpticsSubsystem)
 *   print(ado.get_agent_capabilities_json())   # call first: UE version, RHI status, slices, units, failure codes
 *   print(ado.get_agent_quickstart_guide())    # concise workflow cheat-sheet
 * Note: UE Python strips leading 'b' from C++ bool fields (bPassed -> passed).
 */
UCLASS()
class AGENTDATAOPTICSEDITOR_API UAgentDataOpticsSubsystem : public UEditorSubsystem
{
	GENERATED_BODY()

public:
	/**
	 * Runtime self-discovery JSON for AI agents operating over MCP/Python without C++ source access.
	 * Returns running UE version, live GPU vs -NullRHI status, compiled feature flags (ADO_WITH_*),
	 * Python reflection quirks (b-prefix stripping, forward slashes in -script), every lens method
	 * with units/sign conventions/failure codes, and canonical QA workflows.
	 */
	UFUNCTION(BlueprintCallable, Category = "AgentDataOptics|Discovery")
	FString GetAgentCapabilitiesJson() const;

	/**
	 * Concise Markdown quickstart cheat-sheet for AI agents / MCP tool runners showing exact Python calls,
	 * units (cm vs mm), sign conventions, failure codes, and pass/fail interpretation.
	 */
	UFUNCTION(BlueprintCallable, Category = "AgentDataOptics|Discovery")
	FString GetAgentQuickstartGuide() const;

	/**
	 * Reads live GPU SkinCache VRAM + float32 G-Buffer AOVs (SceneDepth, WorldNormal, BaseColor, HDR)
	 * around WorldFocusPoint (cm). Flags CPU-vs-GPU skinning divergence (mm), folded triangles, sharp
	 * dihedral creases (deg), background pinholes, and WorldGridMaterial fallback regressions.
	 */
	UFUNCTION(BlueprintCallable, Category = "AgentDataOptics|Mesh")
	FADOMeshValidationStamp RunMeshDataOptics(
		UPrimitiveComponent* TargetComponent,
		FVector WorldFocusPoint,
		FVector ExpectedOutwardNormal,
		float FocusRadiusCm = 12.0f,
		const FString& OptionalDiagnosticStripPngPath = TEXT(""),
		FVector OptionalCameraLocation = FVector::ZeroVector,
		FRotator OptionalCameraRotation = FRotator::ZeroRotator,
		float CameraFovDeg = 28.0f,
		UPrimitiveComponent* OptionalUnderlyingBodyComponent = nullptr,
		int32 Resolution = 256);

	/**
	 * Sweeps AnimationAsset across NumTimeSamples on TargetComponent, reading GPU SkinCache VRAM at each
	 * phase to locate worst-case skinning divergence, folded triangles, and poke-through keyframes.
	 */
	UFUNCTION(BlueprintCallable, Category = "AgentDataOptics|Animation")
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
		UPrimitiveComponent* OptionalUnderlyingBodyComponent = nullptr);

	/**
	 * Renders a pure-C++ 4-panel diagnostic PNG strip (Lit HDR | WorldNormal | Depth | Defect Heatmap)
	 * focused on FocusPointWorld (cm) with zero UMG/Slate dependencies.
	 */
	UFUNCTION(BlueprintCallable, Category = "AgentDataOptics|Visual")
	bool RenderDataOpticsDiagnosticStrip(
		UPrimitiveComponent* TargetComponent,
		const FString& OutputPngPath,
		FVector FocusPointWorld,
		float FocusRadiusCm = 12.0f,
		FVector CameraLocation = FVector::ZeroVector,
		FRotator CameraRotation = FRotator::ZeroRotator,
		float CameraFovDeg = 28.0f,
		UPrimitiveComponent* OptionalUnderlyingBodyComponent = nullptr,
		int32 Resolution = 256);

	/**
	 * Captures a full-detail showcase PNG after synchronous PSO compilation and measured Virtual Texture
	 * mip-0 Laplacian sharpness convergence (prevents blurry VT mips & uncompiled shader captures).
	 */
	UFUNCTION(BlueprintCallable, Category = "AgentDataOptics|Visual", meta = (WorldContext = "WorldContextObject"))
	bool CaptureFullDetailShowcaseScreenshot(
		UObject* WorldContextObject,
		const FString& OutputPngPath,
		FVector CameraLocation,
		FRotator CameraRotation,
		float FovDegrees = 35.0f,
		int32 Width = 1920,
		int32 Height = 1080,
		int32 WarmupFrames = 12,
		float ExposureBias = 0.0f);

	/**
	 * Audits all visible components on TargetActor via deep float32 Z-stack ray/pixel-owner analysis
	 * (widened MaxLayerSearchDepthCm = 25 cm). Sign convention: SignedClearanceMm < -0.25 mm = poke-through;
	 * > HoverAlertThresholdMm = hovering/floating garment. Also checks modular Body<->Face seam cracks.
	 */
	UFUNCTION(BlueprintCallable, Category = "AgentDataOptics|MultiComponent")
	FADOActorMultiComponentReport RunActorMultiComponentDataOptics(
		AActor* TargetActor,
		int32 Resolution = 384,
		bool bIncludeFourCanonicalViews = true,
		const FString& OptionalDiagnosticStripPngPath = TEXT(""),
		float MaxLayerSearchDepthCm = 25.0f,
		float HoverAlertThresholdMm = 22.0f);

	/**
	 * Two-sided 3D garment-to-body spatial-grid metrology stratified across 7 anatomical zones
	 * (CollarRim, Shoulders, UpperBack, UpperChest, Sleeves, WaistHips, SkirtDrape) + 3D open-boundary
	 * collar rim loop detection, underbust drape check, skirt lampshade check, and optional multi-layer
	 * support surfaces (inner shirt + body union).
	 * GarmentStyle: "custom" (uses explicit mm args) | "fitted" | "tunic" | "robe" | "cape".
	 * Sign convention (mm): < PokeThroughFloorMm = skin poke-through; support zone P90 > bound = floating garment.
	 * Failure codes: GARMENT_FLOATING_AND_POKE_THROUGH, COLLAR_RING_HOVER, GARMENT_FLOATING_SHOULDERS,
	 * GARMENT_FLOATING_SUPPORT_ZONE, GARMENT_BODY_POKE_THROUGH, GARMENT_SKIRT_LAMPSHADE_BALLOON.
	 */
	UFUNCTION(BlueprintCallable, Category = "AgentDataOptics|Garment")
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
	 */
	UFUNCTION(BlueprintCallable, Category = "AgentDataOptics|Garment")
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
	 * Failure codes: COLLIDER_CAPSULE_INFLATION_HOVER (support clearance inflated > MaxAllowedInflationHoverDeltaMm)
	 * and FROZEN_RIGID_CLOTH_SIM (free drape failed to sag >= MinExpectedFreeDrapeSagMm).
	 */
	UFUNCTION(BlueprintCallable, Category = "AgentDataOptics|Garment")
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
	UFUNCTION(BlueprintCallable, Category = "AgentDataOptics|Contour")
	FADOContourAndSymmetryReport RunContourAndSymmetryDataOptics(
		UObject* TargetActorOrComponentOrAsset,
		int32 Resolution = 384,
		const FString& OptionalDiagnosticStripPngPath = TEXT(""),
		const FString& OptionalFaceRoiMatcapPngPath = TEXT(""),
		int32 FaceRoiResolution = 512);

	/**
	 * Audits Niagara HairStrands GPU VRAM control points + differential hair visibility pass
	 * (exploded strand segments, headgear poke-through in mm, crown compression in mm).
	 */
	UFUNCTION(BlueprintCallable, Category = "AgentDataOptics|Groom")
	FADOGroomValidationReport InspectGroomDataOptics(
		UGroomComponent* GroomComponent,
		UPrimitiveComponent* OptionalHeadgearComponent = nullptr,
		int32 Resolution = 384,
		const FString& OptionalDiagnosticStripPngPath = TEXT(""));

	/**
	 * Audits Chaos GeometryCollection intact RootProxy UV-seam pinholes, proxy-to-collection depth pop (mm),
	 * internal fracture-face fallback materials, and fractured shard dispersion span (cm).
	 */
	UFUNCTION(BlueprintCallable, Category = "AgentDataOptics|Destructible")
	FADODestructibleValidationReport InspectDestructibleDataOptics(
		UObject* TargetGeometryCollectionOrComponent,
		int32 Resolution = 384,
		const FString& OptionalDiagnosticStripPngPath = TEXT(""));

	/**
	 * Multi-footprint vertical raycast (physics scene + software triangle fallback under -NullRHI)
	 * auditing TargetActors against supporting floor geometry. Sign convention (mm): positive = floating
	 * above floor (> MaxAllowedHoverMm fails); negative = sunk below floor (< -MaxAllowedSinkMm fails).
	 */
	UFUNCTION(BlueprintCallable, Category = "AgentDataOptics|LevelGrounding", meta = (WorldContext = "WorldContextObject"))
	FADOLevelGroundingReport RunLevelGroundingDataOptics(
		UObject* WorldContextObject,
		const TArray<AActor*>& TargetActors,
		float MaxAllowedHoverMm = 15.0f,
		float MaxAllowedSinkMm = 25.0f,
		float TraceSearchDistanceCm = 200.0f,
		const FString& OptionalDiagnosticStripPngPath = TEXT(""));

	/**
	 * Sweeps locomotion/VAT phases across NumPhases, tracking left & right feet independently on planted
	 * stance frames (foot_l/foot_r bones when skeletal, L/R clusters otherwise) to prevent weight-transfer
	 * false skate. Failure codes: SKINNING_OR_VAT_SPIKE_EXPLOSION, FROZEN_LOCOMOTION_OR_VAT, FOOT_SKATE_SLIP.
	 */
	UFUNCTION(BlueprintCallable, Category = "AgentDataOptics|LocomotionVat")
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
	 * 3-angle orbit (0 deg Front Key, 120 deg 3/4 Rim, 240 deg Rear Shadow) Lumen/Substrate lookdev audit.
	 * Failure codes: LUMEN_NAN_OR_INF_FIREFLIES, WORLD_GRID_FALLBACK_MATERIAL, LUMEN_GRAZING_FRESNEL_GLARE,
	 * LUMEN_HDR_HIGHLIGHT_CLIPPING, LUMEN_COAL_ALBEDO_TRAP, LUMEN_SNOW_ALBEDO_TRAP.
	 */
	UFUNCTION(BlueprintCallable, Category = "AgentDataOptics|LumenLookdev")
	FADOLumenLookdevReport RunLumenLookdevDataOptics(
		AActor* TargetActor,
		int32 Resolution = 384,
		float MaxAllowedCoalRatio = 0.20f,
		float MaxAllowedSnowRatio = 0.15f,
		float MaxAllowedHdrClipRatio = 0.05f,
		float MaxAllowedGrazingGlareRatio = 0.12f,
		const FString& OptionalDiagnosticStripPngPath = TEXT(""));

	/**
	 * Audits a HUD/UI PNG capture (and optional hover-state PNG) for ultrawide (32:9 -> centered 16:9)
	 * outer-wing safe-zone leaks, Snow/Dungeon backdrop WCAG contrast, local panel-vs-text WCAG contrast
	 * (InternalTextWcagContrastP10), and hover layout centroid jitter (px).
	 * Failure codes: HUD_EMPTY_TRANSPARENT_CANVAS, ULTRAWIDE_OUTER_WING_SAFEZONE_LEAK,
	 * HUD_HOVER_LAYOUT_JITTER, HUD_LOW_INTERNAL_TEXT_CONTRAST, HUD_LOW_WCAG_CONTRAST, HUD_PNG_LOAD_FAILED.
	 */
	UFUNCTION(BlueprintCallable, Category = "AgentDataOptics|UmgHud")
	FADOUmgHudOpticsReport RunUmgHudPngDataOptics(
		const FString& HudPngPath,
		const FString& OptionalHoverPngPath = TEXT(""),
		float MaxAllowedOuterWingLeakRatio = 0.005f,
		float MinWcagContrastRatio = 3.0f,
		float MaxAllowedHoverJitterPx = 2.0f,
		const FString& OptionalDiagnosticStripPngPath = TEXT(""));

	/**
	 * Renders a live UUserWidget offscreen at Width x Height (e.g. 3840x1080 for 32:9 ultrawide) via
	 * FWidgetRenderer and runs the full UMG/HUD safe-zone + WCAG contrast optics check.
	 * Requires hardware RHI (returns HUD_REQUIRES_HARDWARE_RHI under -NullRHI).
	 */
	UFUNCTION(BlueprintCallable, Category = "AgentDataOptics|UmgHud")
	FADOUmgHudOpticsReport RunUmgWidgetDataOptics(
		UUserWidget* TargetWidget,
		int32 Width = 3840,
		int32 Height = 1080,
		float MaxAllowedOuterWingLeakRatio = 0.005f,
		float MinWcagContrastRatio = 3.0f,
		const FString& OptionalDiagnosticStripPngPath = TEXT(""));

	/**
	 * Differential HDR capture (VFX visible vs hidden across temporal ticks) with zero Niagara link dep.
	 * Failure codes: VFX_NAN_OR_INF_SHADER_EXPLOSION, VFX_BOUNDS_EXPLOSION,
	 * VFX_INVISIBLE_OR_DEAD_EMITTER, VFX_HDR_BLOOM_BLOWOUT.
	 */
	UFUNCTION(BlueprintCallable, Category = "AgentDataOptics|NiagaraVfx")
	FADONiagaraVfxOpticsReport RunNiagaraVfxDataOptics(
		UPrimitiveComponent* VfxComponent,
		int32 Resolution = 256,
		float MaxAllowedBoundsSpanCm = 5000.0f,
		float MaxAllowedPeakHdrLuminance = 50.0f,
		float MaxAllowedOverbrightRatio = 0.15f,
		const FString& OptionalDiagnosticStripPngPath = TEXT(""));

	/**
	 * Optional Bridge to GameAssetPipeline Tier-2 Learned Optics (scripts/data_optics.py character).
	 * Runs out-of-process via Python (reusing OptionalServerUrl when warm) and parses learned_optics_report.json.
	 */
	UFUNCTION(BlueprintCallable, Category = "AgentDataOptics|Bridge")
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
	UFUNCTION(BlueprintCallable, Category = "AgentDataOptics|Bridge")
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
	UFUNCTION(BlueprintCallable, Category = "AgentDataOptics|Bridge")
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
};
