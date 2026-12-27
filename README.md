# AgentDataOptics

Deterministic VRAM, G-Buffer, two-sided garment fit, 3D symmetry, Groom, and Destructible metrology (**Data Optics**) for **Unreal Engine 5.9** — engineered for AI agents, automated QA gates, and zero-dependency plugin vendoring.

## Why AgentDataOptics?

Human-oriented beauty renders hide defects that autonomous pipelines must catch deterministically:
- **Floating / hovering garments** (e.g., dresses hovering 3–6 cm above shoulders or collarbones while passing one-sided poke-through checks)
- **Deformed / lumpy / asymmetric 3D characters** (e.g., melted faces hidden at 35 px resolution on full-body turnarounds or masked by bounding-box symmetry)
- **GPU SkinCache / Chaos Cloth / HairStrands VRAM divergence**, folded triangles, dihedral creases, modular body-part seam cracks, and fallback `WorldGridMaterial` regressions

`AgentDataOptics` reads back actual GPU buffers (`FGPUSkinCache`, `FHairStrandsDeformedResource`, SceneDepth / WorldNormal / BaseColor / HDR G-Buffer AOVs) on any Unreal-supported GPU (NVIDIA, AMD, Intel) with deterministic `-NullRHI` software rasterization fallbacks for headless CI, outputting both **structured numerical verdicts** and **pure-C++ diagnostic PNG strips** (zero UMG/Slate font dependencies).

**100% Native UE C++ — Zero Required UE Plugins & Zero External Dependencies:** Ready for standalone distribution (including Fab). Requires **no** extra Unreal Engine plugins to be enabled, no Python runtime, no external SDKs, no local ML models, and no vendor-specific GPU hardware. Optional lenses for `HairStrands` (Groom) and `GeometryCache` auto-activate via `LoadingPhase=None` adapter modules only when your project already has those built-in UE plugins enabled.

---

## Modular Zero-Dependency Architecture (Standalone Plugin + Zero-Collision Vendoring)

| Module | UHT Macros | LoadingPhase | Purpose |
|---|---|---|---|
| **`AgentDataOpticsCore`** | **Zero** (`UCLASS`/`USTRUCT`/`UENUM`-free) | `Default` | 100% pure C++ metrology library inside configurable namespace `ADO_NS` (default `AgentDataOpticsCore`) with export macro `ADO_API`. Links **only** core UE 5.9 Engine modules (Destructible uses core `GeometryCollectionEngine`; ChaosClothAsset & Niagara use zero-link reflection). |
| **`AgentDataOpticsEditor`** | Thin UE Editor reflection layer | `PostEngineInit` | Exposes `UAgentDataOpticsSubsystem : public UEditorSubsystem` + `FADO*` Blueprint/Python structs + UE Automation Tests (`AgentDataOptics.*`). Dynamically loads optional adapters below only if their UE plugin is enabled. |
| **`AgentDataOpticsGroom`** *(opt-in)* | **Zero** | `None` | Loaded automatically at startup **only** when UE's built-in `HairStrands` plugin is enabled. Registers full GPU VRAM `FHairStrandsDeformedResource` & `UGroomAsset` inspection. |
| **`AgentDataOpticsGeoCache`** *(opt-in)* | **Zero** | `None` | Loaded automatically at startup **only** when UE's built-in `GeometryCache` plugin is enabled (on by default in UE 5.9). Registers ground-truth `UGeometryCache` RMSE inspection. |

Because `AgentDataOpticsCore` has **zero UHT types**, any marketplace / FAB plugin (such as `PhysicsDirector`) can vendor `AgentDataOpticsCore` directly into its own `Private/ThirdParty/AgentDataOptics/` folder with a private `ADO_NS` namespace — shipping **zero external plugin dependencies** and **zero symbol or UHT collisions** even when a user also installs the standalone `AgentDataOptics` plugin.

---

## Lenses Included

1. **Mesh & GPU SkinCache Optics (`ADO_SkinCache`)**
   - Reads live `FGPUSkinCache` VRAM buffers (`ReadActualGpuSkinCacheGeometryForComponent`), compares CPU bone-only & CPU+MorphTarget positions against GPU VRAM, detects folded triangles, **UV-seam-safe position-welded dihedral creases**, edge stretch/compression strain, background pinholes, **unprojected float32 G-Buffer relief prominence & micro-normal roughness** (`GbufferLocalApexProminenceMm`, `GbufferMicroNormalRoughnessDeg`), and `WorldGridMaterial` fallback regressions.
   - `RunMeshFourAngleDataOptics` captures all 4 complementary angles (`Front`, `Side 60°`, `Overhead -75°`, `UnderView +60°`) around a tight ROI in one call; `RunAnimationDataOptics` sweeps animations with **120 Hz physics sub-stepping**, follower/sibling component refresh, **focus-bone-local vertex jump & speed**, and paired worst-keyframe diagnostic strips + full-detail showcase captures.
2. **Two-Sided Garment Fit & Cloth Settle Optics (`ADO_GarmentFit`)**
   - `RunGarmentFitDataOptics` & `RunMultiLayerGarmentFitDataOptics`: Uniform spatial-grid 3D signed vertex-to-body-triangle clearance stratified across 7 anatomical zones (`CollarRim`, `Shoulders`, `UpperBack`, `UpperChest`, `Sleeves`, `WaistHips`, `SkirtDrape`) with 3D open-boundary collar rim detection, calibrated `GarmentStyle` presets (`"custom"`, `"fitted"`, `"tunic"`, `"robe"`, `"cape"`), underbust shrink-wrap vs. natural drape check (`UnderbustDrapeP50Mm`), skirt lampshade balloon check (`SkirtLampshadeP90Mm`, `GARMENT_SKIRT_LAMPSHADE_BALLOON`), multi-layer support surface unions (`body + inner garment`), two-sided pass/fail bounds, and a pure-C++ **4-Panel Tailor's Cross-Section Cutaway PNG** (`Mid-Sagittal Y-Z`, `Lateral Shoulder Y-Z`, `Coronal X-Z`, `Collar/Bust/Waist X-Y Rings`).
   - `RunClothSettleDeltaOptics`: Pre-sim vs. post-sim Chaos Cloth delta detecting `COLLIDER_CAPSULE_INFLATION_HOVER` and `FROZEN_RIGID_CLOTH_SIM`.
3. **Multi-Component Full-Sphere 8-Angle Z-Stack, Fallback Material Sweep & Auto Worst-Offender Surfacing (`ADO_MultiComponent`)**
   - `RunActorMultiComponentDataOptics`: Sweeps an 8-angle full sphere (`Front`, `FrontLeft45`, `FrontRight45`, `Left`, `Right`, `Back`, `Overhead -70°`, `UnderView +55°`) with widened `25 cm` deep Z-stacks (`Min / P50 / P90 / P95 / Max` clearances, `HoveringFloatingPixelCount`, `WorstFloatingWorldLocation`), audits every visible sub-component for `WorldGridMaterial` / invalid fallback materials (`FallbackMaterialComponentCount`, `FallbackMaterialComponentNames`), and **automatically surfaces** off-axis `<stem>_worst_<View>.png` + tight 1:1 `<stem>_worst_zoom_<View>.png` strips whenever a non-Front view catches a worse defect.
4. **Contour, Pass-1 Sanity Cross-Section Bands, True 3D Mirrored-Surface Symmetry & Face ROI Matcap (`ADO_ContourSymmetry`)**
   - `RunContourAndSymmetryDataOptics`: 5 horizontal Z-slice cross-section bands (`ChestBust_72Pct`, `UnderbustRibs_64Pct`, `Waist_58Pct`, `HipsGlutes_50Pct`, `UpperThighs_42Pct`) with topographic peak counting, central sternum-ridge & flat box-shelf detectors, single-ring `MaxVerticalWeightCliffStepMm`, automated `bPass1VisualSanityClean` + `DetectedSanityAnomalies`, anatomical silhouette peaks (shoulder, bust, waist, hip, neck), 2D bilateral depth/normal symmetry, **true 3D mirrored-surface symmetry** (`Surface3DMirrorAsymmetryRmsMm`, `Surface3DMirrorAsymmetryP95Mm`, `Face3DMirrorAsymmetryP95Mm`), **Face Laplacian surface lumpiness** (`FaceLaplacianRoughnessP90Mm`), and tight **512 px Face ROI Glossy Matcap Strip** (`Front`, `3/4 Left`, `3/4 Right`, `Profile`).
5. **Groom / HairStrands & Medium Card Binding RBF Optics (`ADO_Groom`, opt-in via `AgentDataOpticsGroom` when `HairStrands` is enabled)**
   - `InspectGroomDataOptics`: Differential hair visibility pass + `FHairStrandsDeformedResource` VRAM strand readback + exploded segment & headgear poke-through checks. Auto-activates whenever `HairStrands` is enabled; never forces `HairStrands` on in projects that don't use it.
   - `AuditGroomCardBindingAndRbfHealth` & `AutoFixMetaHumanMediumGroomCardBinding`: Detects and repairs UE 5.9's *"Long Messy Hair Groom Does Not Follow Head During Animation on Medium Quality MetaHumans"* bug (upstream **UE PR #15589**) — catching collapsed Generated guides (`CurveDecimation <= 0.01`), degenerate/coplanar RBF samples (`< 4` or `< 0.5 cm` minor principal thickness via exact 3×3 Jacobi eigensolver), and `>= 16` Card guides bottlenecked onto 1 sim guide; restores decimation + rebuilds `UGroomBindingAsset` (Path 1) or safely disables `GlobalInterpolation` on Card LODs when `HairDescription` is stripped (Path 2).
6. **Destructible / GeometryCollection Optics (`ADO_Destructible`, zero extra UE plugins)**
   - `InspectDestructibleDataOptics`: Engine-native intact RootProxy pinhole & proxy-to-collection depth pop audit + internal fracture-face fallback material check (uses core Engine `GeometryCollectionEngine`).
7. **Full-Detail Showcase Capture (`ADO_RhiGuards`)**
   - `CaptureFullDetailShowcaseScreenshot`: Synchronous PSO guard + measured Virtual Texture Laplacian sharpness convergence gate.
8. **Level Grounding & Placement Optics (`ADO_LevelGrounding`)**
   - `RunLevelGroundingDataOptics`: Multi-footprint vertical raycast (physics scene + software triangle fallback under `-NullRHI`) against non-target level geometry, reporting `FloatingActorCount`, `SunkActorCount`, `UnsupportedActorCount`, and per-actor `Min/P50/MaxGapToSurfaceMm` + `SurfaceSlopeDeg`.
9. **Locomotion, Foot-Sliding & VAT Deformation Optics (`ADO_LocomotionVat`)**
   - `RunLocomotionVatDataOptics`: Sweeps animation phases via `FGPUSkinCache` / CPU pose readback to measure foot-skate slip, frozen motion, and VAT/skinning vertex-jump explosions (`SKINNING_OR_VAT_SPIKE_EXPLOSION`, `FROZEN_LOCOMOTION_OR_VAT`, `FOOT_SKATE_SLIP`).
10. **Lumen, Virtual Shadow Map, 4-Angle Polar Lookdev & Scene-Wide Lighting Hazards (`ADO_LumenLookdev`)**
    - `RunLumenLookdevDataOptics`: 4-angle polar-included orbit (`Front_0deg`, `Rim_120deg`, `Shadow_240deg`, `Overhead_65deg`) HDR AOV exposure, NaN/Inf firefly audit, clipped-highlight ratio, optional crushed-shadow darkening bound (`LUMEN_CRUSHED_SHADOWS_DARKENING`), normal-vs-depth reflection black-spot detection (`LUMEN_REFLECTION_NEGATIVE_NOV_NAN_RISK`, `LUMEN_REFLECTION_SUBGEOMETRIC_BLACK_SPOTS`; upstream **UE PR #15602**), nearby unlit/image-plane backdrop `CastShadow`/`bAffectDistanceFieldLighting` leak detection (`LOOKDEV_UNLIT_BACKDROP_CASTS_SHADOW_OR_DFAO`, upstream **UE PR #15592**), coal/snow PBR albedo traps, grazing Fresnel glare, `WorldGridMaterial` fallback checks, and `WorstViewName` / `WorstViewStripPngPath` surfacing.
    - `AuditLumenAndRayTracingSceneHazards` & `AutoFixLumenCardSharingForCustomPrimitiveData`: Scene-wide audit for 14 deterministic UE 5.9 lighting/rendering hazards across Lumen Card Sharing (`UE-313528` / **UE PR #15600**, with one-call zero-shader-cost AutoFix), HWRT masked refraction & dynamic mesh cards (**UE PRs #15601, #15603**), Classic RT Shadows capsule leaks (**UE PR #15604**), HWRT masked landscape (`UE-347428`), shadow/DFAO-casting unlit backdrops (**UE PR #15592**), HWRT `TextureCubeArraySample` (`UE-263190` / **UE PR #15618**), VSM Nanite skinned (`UE-328823` / **UE PR #15611**), VSM non-Nanite ghost (`UE-384626` / **UE PR #15620**), VSM distant-light thrash (`UE-351204` / **UE PR #15613**), Local Exposure `PreExposure` swings (`UE-327117` / **UE PR #15612**), Water static shadow baking (`UE-238815` / **UE PR #15616**), DFAO history velocity UV offset (`UE-261854` / **UE PR #15619**), and HZB occlusion flushes (`UE-347709` / **UE PR #15622**) & Instanced Stereo culling (`UE-347065` / **UE PR #15621**). Works under both Hardware RHI and `-NullRHI`.
    - See **[docs/upstream-ue-prs.md](docs/upstream-ue-prs.md)** for the full table of all 27 upstream `EpicGames/UnrealEngine` PRs and their matching ADO detectors & stock-UE-5.9 AutoFixes.
11. **UMG / HUD Ultrawide (`32:9`) Safe-Zone, Hover-Jitter & WCAG Contrast Optics (`ADO_UmgHud`)**
    - `RunUmgWidgetDataOptics` (live offscreen `FWidgetRenderer` capture of any `UWidget` — `UUserWidget`, `UCanvasPanel`, `UBorder`, etc. — with true sRGB readback and `HUD_REQUIRES_SLATE_APPLICATION` commandlet guard) & `RunUmgHudPngDataOptics`: Validates HUD renders for central `16:9` safe-zone discipline on `32:9` Dual-4K monitors, hover layout centroid jitter, Snow/Dungeon backdrop WCAG contrast, and scale-invariant local internal panel-vs-text WCAG stroke contrast (`ULTRAWIDE_OUTER_WING_SAFEZONE_LEAK`, `HUD_HOVER_LAYOUT_JITTER`, `HUD_LOW_INTERNAL_TEXT_CONTRAST`, `HUD_LOW_WCAG_CONTRAST`, `HUD_EMPTY_TRANSPARENT_CANVAS`).
12. **Niagara / VFX Differential Optics (`ADO_NiagaraVfx`)**
    - `RunNiagaraVfxDataOptics`: Synchronous cold-start compilation/PSO flush + differential HDR capture across temporal ticks detecting NaN/Inf shader explosions, bounding-box blowouts, dead/invisible emitters, and HDR bloom blowout (`VFX_NAN_OR_INF_SHADER_EXPLOSION`, `VFX_BOUNDS_EXPLOSION`, `VFX_INVISIBLE_OR_DEAD_EMITTER`, `VFX_HDR_BLOOM_BLOWOUT`, `VFX_NIAGARA_DISABLED_IN_COMMANDLET`) with zero Niagara link dependency.
13. **Modular Character / MetaHuman Multi-LOD Seam Differential, Baked Skin Texture Seams & Auto-Fix (`ADO_SeamDiff`)**
    - `RunModularSeamDifferentialOptics` & `AutoFixModularCharacterSeams`: Audits paired 3D open-boundary VRAM across **`LOD0..LOD3`** + 4-angle zoomed differential AOV attribution (`ContactShadows`, `SubsurfaceScattering`, `Specular`, `BaseColor`, `WorldNormal`) and repairs Body↔Face geometry/normals/skin weights/ContactShadows/TickGroup/SSS in one call (upstream **UE PR #15578**).
    - `AuditMetaHumanBakedTextureSeams` & `AutoFixMetaHumanBakedTextureSeams`: Detects and fixes UE 5.9's indirect-lighting & UV-gutter baked skin texture seams (back of shoulders, waist, head/body collar; upstream **UE PR #15584**) via O(N) UV0-masked frontier-BFS UV-gutter edge dilation on character-owned `/Game/` textures (flood-filling all mips while preserving interior dark features) plus Head/Body `Use Bent Normal`, `Use Material AO`, and `Micro Skin Tiling` parity.
14. **Skeletal / MetaHuman Breast & Corrective-Bone LOD Pose Parity & Auto-Fix (`ADO_LodPoseParity`)**
    - `AuditSkeletalMeshLodPoseParity` & `AutoFixMetaHumanBreastLodParity`: Audits corrective-bone pose drift (mm relative to `spine_04`), `BonesToRemove`, and per-LOD skin-weight drop across `LOD0..N-1` — detecting and immediately fixing UE 5.9's MetaHuman *"Breast Geometry Level Differs Across LODs During Animation"* bug (upstream **UE PR #15585**) via a mesh-local `LODSettings` clone preserving `clavicle_pec_l/r`, LOD 0→1..N-1 pectoral skin-weight transfer, and `ULODSyncComponent` Body mapping clamp (`<= LOD 1`) on stock UE 5.9.
15. **Nanite Assembly Negative-Scale & Ownership Hidden-Shadow Optics (`ADO_NaniteOptics`)**
    - `AuditNaniteAssemblyAndShadowVisibility`: Audits any `UStaticMesh`, `USkeletalMesh`, `UPrimitiveComponent`, `AActor`, or `UWorld` for two UE 5.9 Nanite Known Issues: negative-determinant Nanite Assembly parts rendering inside-out back-faces (`NANITE_ASSEMBLY_NEGATIVE_SCALE_INVERTED_WINDING`, upstream **UE PR #15583**) and Nanite primitives with `(bOwnerNoSee || bOnlyOwnerSee) && bCastHiddenShadow` dropping Virtual Shadow Map shadows (`NANITE_OWNERSHIP_HIDDEN_SHADOW_DROPPED`, upstream **UE PR #15582**).
16. **Stage-0 Mesh / Garment Topology Onboarding Audit & Zero-Spawn Asset Inspector (`ADO_TopologyAudit`)**
    - `AuditMeshOrGarmentTopology`: Read-only Stage-0 onboarding topology audit directly on raw `USkeletalMesh` / `UStaticMesh` assets — detects double-walled inner linings (+ wall thickness, `OuterShellVertexRatio`, and **watertight double-wall `155°–180°` fold-rim edge & loop classification** vs. raw 1-manifold open borders), unwelded sewing-panel seams (`<= 0.45 mm`), degenerate/sliver triangles (`> 25:1`), unstructured Delaunay asymmetry, sharp boxy creases (`> 48 deg`), isolated spike vertices, coarse apex density, initial body penetration, split-body open-collar voids, collapsed UV0, Nanite flags, and aggressive higher-LOD ScreenSize.
    - `InspectAssetTopology` & `RenderAssetDiagnosticViews`: Zero-spawn raw `.uasset` metadata + fallback-material-slot audit (`USkeletalMesh`, `UStaticMesh`, `UGroomAsset`, `UGeometryCollection`, `UChaosClothAssetBase`) and 4-view orthographic diagnostic PNG renderer (`Front`, `Right`, `Back`, `ThreeQuarter` + camera JSON).
17. **Ground-Truth `UGeometryCache` Surface RMSE & Pre-vs-Post Deformation Diff Optics (`ADO_DeformationDiff`, opt-in `AgentDataOpticsGeoCache` when `GeometryCache` is enabled)**
    - `CompareMeshToGeometryCacheOptics`: Measures live GPU SkinCache / mesh component error against a ground-truth `UGeometryCache` sample (`RmseMm`, `MeanErrorMm`, `P95ErrorMm`, `MaxErrorMm`, `MeanNormalErrorDeg`, `MaxNormalErrorDeg`, exact 1:1 pairing with automatic spatial nearest-point fallback) + error heatmap strip — built for **ML Deformer**, MorphTarget compression, LOD baking, and Alembic parity QA.
    - `CompareMeshSurfaceDeformationOptics`: Compares any Baseline vs. Deformed mesh/component (denting, muscle bulge, morph sculpt, DynamicMesh edits) for `PeakDisplacementMm`, `P95DisplacementMm`, area-weighted `DisplacedVolumeCm3`, `RimNormalTiltGainDeg`, `FoldedOrDegenerateTriangleCount`, and optional `PinnedBorderMaxDriftMm`.
18. **Skeletal Pose Integrity, MetaHuman Whole-Rig Head Drift, UAF Editor Pose & Stretched-Limb Optics (`ADO_PoseIntegrity`, zero extra UE plugins)**
    - `AuditMetaHumanFaceBodyPoseDrift` & `AutoFixMetaHumanWholeRigHeadPose`: Detects and works around UE 5.9's *"Head Pose Driven by Body When Importing Head as a Whole Rig"* bug, measuring RefSkeleton vs. live head shift (mm), neck shear (mm), and RBF driver neutral rotation offsets (deg), then detaching/re-parenting Face (preserving child Grooms) and snapping back to clean DNA RefPose for static-pose / lookdev inspection (note: detaching Face also stops `ABP_Face_PostProcess`'s `CopyPoseFromMesh(bCopyCurves=true)` from copying body pose or body-sourced facial curves).
    - `AuditUafMetaHumanEditorPose` & `AutoFixUafMetaHumanEditorPose`: Zero-link reflection audit & AutoFix for UE 5.9's *"Face Deformation When Dropping a UAF MetaHuman Blueprint Into the Scene"* bug (upstream **UE PR #15590**) — flagging unfinalized `bHasValidBoneTransform`, neutral `FACIAL_*` drift, Body↔Face neck desync, unbound editor mesh variables, stale `/MetaHumanCharacter/Animation/UAF/` override paths, and ControlRig RefPose sync flags.
    - `AuditSkeletalBoneStretchAndProportions`: Compares live evaluated bone-to-parent segment lengths against `RefSkeleton` bind lengths to detect ControlRig / Preview stretched or compressed limbs (`SKELETAL_POSE_BONE_STRETCH_DETECTED`, `SKELETAL_POSE_BONE_COMPRESSION_DETECTED`; companion to UE 5.9's *"Preview Animation When Using a MetaHuman Appears Stretched"* known issue).
19. **Frame Performance, GPU Pass Attribution & Bottleneck Isolation Optics (`ADO_PerfOptics`, zero extra UE plugins)**
    - `RunFramePerformanceDataOptics`: Deterministic frame-drop & bottleneck metrology across **Live Editor viewports**, **active PIE worlds**, and **headless `-RenderOffscreen`** runs (with clean `-NullRHI` CPU & active-work inventory fallback). Measures unclamped `p50/p90/p99/max` Frame, Game, Render, RHI, and GPU timings (`33.33 ms` / `30 FPS` default floor + hardware-invariant `HitchRatio` & `TopSelfPassDominancePct`), captures UE 5.9's hierarchical in-memory `ProfileGPU` JSON tree with inclusive + exclusive (self) durations and per-frame dispatch counts, reads `GNumDrawCallsRHI` / `GNumPrimitivesDrawnRHI` / VRAM / Texture Streaming Pool overflow / PSO precompile backlog, captures raw float32 Shader Complexity & Quad Overdraw hotspot fractions, inventories out-of-frustum active `UMeshDeformer` / Chaos Cloth / Groom / Niagara / shadow lights, supports opt-in reversible subsystem ablation (`bRunSubsystemAblation=true`, restored via `ON_SCOPE_EXIT`), and emits a pure-C++ 4-panel **Perf Optics Strip PNG** (`Beauty | Shader Complexity | Quad Overdraw | Threads & Top GPU Passes`).
    - `CompareFramePerformanceOptics`: Wave-to-wave before/after comparison of two JSON reports returning `SpeedupFactor`, `DeltaMedianFrameMs`, `DeltaMedianGpuMs`, `TopImprovedPasses`, `TopRegressedPasses`, and `bRegressed`.
20. **Skeletal Skin-Weight Contamination & 3-Stage Deformation Attribution Optics (`ADO_SkinWeightOptics`, zero extra UE plugins)**
    - `AuditSkeletalSkinWeightsAndDeformationStages`: Isolates folded/inverted triangles, edge stretch/compression, and UV-seam-safe 27-neighbor welded dihedral creases across **Stage A (`RestPose`)**, **Stage B (`PosedLBS` — live pose, optional `UAnimSequence`/`UAnimComposite`, and skeleton-derived synthetic stress poses `ArmsDown_Idle`, `ArmsOverhead`, `Stride`)**, and **Stage C (`LiveGPU_VRAM` / Chaos Cloth / MeshDeformer / MorphTarget when a live `USkinnedMeshComponent` is supplied)**, emitting a deterministic `PrimaryDefectStage` (`CLEAN`, `STAGE_A_REST_POSE`, `STAGE_B_LBS_SKIN_WEIGHTS`, `STAGE_C_CLOTH_OR_DEFORMER`, or `INVALID_INPUT`).
    - Detects **both** co-weighted kinematically disjoint bone pairs (e.g., `lowerarm_l <-> spine_03`, `thigh_l <-> thigh_r` below crotch, `upperarm_l <-> pelvis`) **and** 3D bone-capsule spatial host mismatches (catching even 100%-overwritten sleeve/cuff vertices) + unnormalized/zero-weight vertices, ranks `TopBonePairOffenders` with Stage-B pose-strain verification, and emits a pure-C++ 4-panel orthographic diagnostic strip PNG (works in Live GPU and `-NullRHI`).
21. **PhysicsAsset Collider-vs-Skin & Motion Envelope Optics (`ADO_PhysicsAssetOptics`, zero extra UE plugins)**
    - `AuditPhysicsAssetColliders`: Audits a `USkeletalMesh` or `USkeletalMeshComponent`'s `UPhysicsAsset` (plus an optional companion/follower `UPhysicsAsset`) across all 5 UE 5.9 primitive types (`Sphere`, `Sphyl`, `TaperedCapsule`, `Box`, `Convex`) against the real skinned surface in rest pose **and** across an optional `UAnimSequence`/`UAnimComposite` or live pose — catching oversized protruding capsules (`COLLIDER_SKIN_OVERSHOOT_BULGE`), uncovered skin gaps on covered bones (`COLLIDER_UNCOVERED_LIMB_GAP`), skin-referenced longitudinal multi-capsule stair-steps (`COLLIDER_LONGITUDINAL_STEP_CLIFF`), stacked duplicate overlaps within a PA or across Base+Companion PAs (`COLLIDER_DUPLICATE_OVERLAP`), and mid-air capsules sweeping away from posed skin during wide strides (`COLLIDER_MIDAIR_PROTRUSION_IN_MOTION`), paired with a pure-C++ 4-panel orthographic strip PNG (Live GPU & `-NullRHI`).
22. **Vertical Silhouette Continuity & Garment Trim / Hem / Fold-Rim Fidelity Optics (`ADO_SilhouetteAndTrimOptics`, zero extra UE plugins)**
    - `AuditSilhouetteAndTrimFidelity`: Traces outer vertical silhouette profiles (`R_left(Z)`, `R_right(Z)`, `Y_front(Z)`, `Y_back(Z)`) and opening/trim/hem rim loops across **both** single-walled 1-manifold open borders and watertight double-walled `155°–180°` fold rims — catching horizontal hip/sub-gluteal shelves (`SILHOUETTE_SLOPE_REVERSAL_SHELF`), sustained high-frequency shin/skirt ripple oscillations (`SILHOUETTE_LIMB_RIPPLE_OSCILLATION`), neckline/V-neck opening width drift vs. an optional stature-normalized unaltered reference mesh or anterior apex bowtie crossovers (`TRIM_OPENING_WIDTH_DRIFT_OR_CROSSOVER`), and localized hem snag arches or rolled-back hem curls (`HEM_LEVELNESS_OR_SNAG_ARCH`), paired with a pure-C++ 4-panel orthographic strip PNG (Live GPU & `-NullRHI`).
23. **Chaos Cloth Weight-Map / Tether Graph, Self-Fold Gash, Sub-Cloth Slip & Stride Suction Optics (`ADO_ClothSolverOptics`, zero extra UE plugins)**
    - `AuditClothSolverAndSubClothSlip`: Audits compiled `UClothingAssetCommon` weight maps, Geodesic/Euclidean tether anchor graphs, zero-link reflected `ChaosClothConfig` properties (`FrictionCoefficient`, `CollisionThickness`, `TetherScale`, `TetherStiffness`, `FlatnessRatio`, `AnimDriveStiffness`), and live simulated `FClothSimulData` (`GetCurrentClothingData_AnyThread()` transformed via `ComponentRelativeTransform`) / GPU VRAM — catching limb-anchored torso/skirt tethers (`CLOTH_TETHER_ANCHORED_TO_LIMB`), double-wall kinematic/dynamic pin desync (`CLOTH_DOUBLE_WALL_PIN_DESYNC`), zero-slack pinning over dynamic tissue (`CLOTH_ZERO_SLACK_OVER_DYNAMIC_TISSUE`), dynamic outer-shell self-fold gashes or rolled-hem curls (`CLOTH_SELF_FOLD_GASH_OR_HEM_CURL`), glued sub-cloth tangential slip against a moving body (`CLOTH_SUBCLOTH_SLIP_GLUED`), and stride-coplanar inter-thigh vacuum suction (`CLOTH_STRIDE_INTER_THIGH_SUCTION`, smoothly scaling allowance with live sagittal thigh split so wide strides never false-fire), paired with a pure-C++ 4-panel orthographic strip PNG (Live GPU & `-NullRHI`).
24. **Woven Garment Drape, Two-Sided Sternum Bridge, Walk-Cycle Bodice Sway & Cinch-Belt Layering Optics (`ADO_DrapeAndLayering`, zero extra UE plugins)**
    - `RunDrapeAndLayeringDataOptics`: Evaluates two-sided woven sternum-bridge tension (`WOVEN_BUST_VACUUM_CLEFT` `< 0.25` AND `STERNUM_BRIDGE_OUTWARD_BOW` `> 1.04` / `+3.0 mm`), unbelted underbust drape-lip departure angle (`UNBELTED_IMF_SHRINK_WRAP`), stride-weighted inter-thigh curtain concavity (`SKIRT_INTER_THIGH_SUCTION`), azimuthal gore-flute convexity, 120 Hz ribcage-relative walk-cycle breast-vs-bodice lateral slip (`BODICE_LATERAL_SWAY_GLUE`), and optional cinch-belt waist hoop flushness & inner poke-through (`CINCH_FLOATING_BAND`, `CINCH_INNER_POKE_THROUGH`), paired with a pure-C++ 4-panel Polar Slice & Sagittal Cutaway PNG.
25. **Exact 3D Triangle-Plane Anatomical Cross-Sections & MorphTarget Volume Continuum Optics (`ADO_MorphologyOptics`, zero extra UE plugins)**
    - `AuditAnatomicalCrossSectionsAndContinuumOptics`: Slices exact 3D mesh triangles (excluding arm-weighted & lateral arm-island triangles) into arm-free horizontal torso loops (`MORPH_EXCESSIVE_LATERAL_APEX_SPLAY`, `MORPH_INTRA_MOUND_CONCAVE_SADDLE_DENT`, `MORPH_PERIPHERAL_SIDE_CURVE_DEFLATION`, `MORPH_TORPEDO_FLAT_SIDE_WALLS`) and double-valued overhang sagittal meridian chains (`MORPH_FLAT_HORIZONTAL_UNDERSIDE_PLANK`, `MORPH_UPPER_PECTORAL_C1_SLOPE_KINK`, `MORPH_SAGITTAL_SKI_RAMP_BEAK`, `ImfOverhangDropCm`), plus sweeps ordered `MorphTarget` tiers in one `FCaptureSession` to verify monotonic enclosed `mL` prism volume growth (`MORPH_CONTINUUM_VOLUME_NON_MONOTONIC`) + 4-panel scientific cross-section overlay PNG.
26. **Character Bare-Skin & Texture Purity Optics (`ADO_BareSkinOptics`, zero extra UE plugins)**
    - `AuditCharacterBareSkinAndTexturePurity`: Evaluates 5 skeleton-derived anatomical bare-skin zones across unlit G-Buffers (`BaseColor`, `WorldNormal`, `Roughness`) and CPU `TextureSource` UV0/UDIM fallbacks to catch baked MetaHuman grey underwear albedo (`SKIN_BAKED_GREY_UNDERWEAR_ALBEDO`), baked tank-top/bra/waistband normal & SRMF roughness impressions along smooth 3D mesh horizons (`SKIN_BAKED_GARMENT_NORMAL_OR_ROUGHNESS_IMPRESSION`), active `Underwear_Mask` / `Use Body Hider` material parameters (`SKIN_ACTIVE_UNDERWEAR_MASK_OR_BODY_HIDER`), and localized `8×8` micro-normal stucco hotspots (`SKIN_LOCALIZED_NORMAL_STUCCO_HOTSPOT`) + 4-panel Bare-Skin Purity PNG.
27. **Dual-State Transitional Garment / Body-Glove Conformity & "Digital Sheer X-Ray" Optics (`ADO_BodyGloveOptics`, zero extra UE plugins)**
    - `RunTransitionalGarmentConformityOptics`: Evaluates `State A <-> State B` macro GPU VRAM & G-Buffers for circumferential radial slack-wedge bunching (`CONFORM_RADIAL_SLACK_WEDGE_BUNCHING`), 3D apex tip air-pockets & medial ledges (`CONFORM_APEX_TIP_AIR_POCKET_OR_LEDGE`), bottle-cap crown plateaus (`CONFORM_BOTTLE_CAP_CROWN_PLATEAU`), `< 4`-edge coarse origami faceting (`CONFORM_COARSE_ORIGAMI_APEX_FACETING`), `> 75°` vacuum-button base undercuts (`CONFORM_VACUUM_BUTTON_BASE_UNDERCUT`), unrotated LBS shading normals (`CONFORM_UNROTATED_SHADING_NORMALS`), cross-LOD `MorphLODModels` survival (`CONFORM_MORPH_LOD_REMAP_COLLAPSE`), and `BaseColor` pigment-to-sulcus drift (`CONFORM_PIGMENT_TO_SULCUS_DRIFT`), compositing a Panel-4 **Digital Sheer X-Ray** cutaway even on 100% opaque fabrics.
28. **AnimBlueprint, Linked PostProcess Pin-Clobber, RBF Liveness & Girdle Plunge Optics (`ADO_AnimPipelineOptics`, zero extra UE plugins)**
    - `AuditAnimBlueprintAndCorrectivePipelineOptics`: Zero-link reflection audit of `AnimScriptInstance`, `PostProcessAnimInstance`, and `FAnimNode_CustomProperty` / `FAnimNode_LinkedAnimGraph` sub-instances — catching UE 5.9 `FCustomPropertyOptionalPinManager` CDO zero-pin clobbering (`ANIM_LINKED_GRAPH_CDO_ZERO_PIN_CLOBBER`), `PostProcessAnimBlueprint` skeleton mismatches (`ANIM_POSTPROCESS_SKELETON_MISMATCH`), `EBoneTranslationRetargetingMode::Skeleton` corrective translation starvation (`ANIM_SKELETON_RETARGET_STARVES_CORRECTIVE_TRANSLATION`), dead RBF/`UPoseAsset` correctives in a synthetic limb ROM sweep (`ANIM_CORRECTIVE_RBF_OR_POSE_DEAD_IN_ROM`), twist-bone counter-rotation collapse (`ANIM_TWIST_BONE_COUNTER_ROTATION_COLLAPSE`), and downward shoulder-girdle clavicle plunge (`ANIM_SHOULDER_GIRDLE_PLUNGE_OR_PEC_SKEW`) + 4-panel skeletal & graph PNG.
29. **Single-Mesh Intra-Component Self-Collision, 120 Hz Soft-Tissue Dynamics & PIE Lifecycle Sync Optics (`ADO_IntraMeshDynamicsOptics`, zero extra UE plugins)**
    - `AuditIntraMeshCollisionAndTissueDynamicsOptics`: Partitions a single `USkinnedMeshComponent` into Core Body Hull, Auxiliary Dangling Bone-Chains (`INTRAMESH_AUX_CHAIN_BODY_PENETRATION`), Embedded Cloth Sections (`INTRAMESH_EMBEDDED_CLOTH_BODY_PENETRATION`), and Paired Double-Wall Shells (`INTRAMESH_DOUBLE_WALL_INNER_LINING_BLEED`), plus runs a 120 Hz temporal sweep measuring excursion-to-relief (`TISSUE_EXCURSION_EXCEEDS_ANATOMICAL_RELIEF`), damping ratio $\zeta$ (`TISSUE_UNDERDAMPED_OSCILLATION_JIGGLE`), core-vs-periphery blister shear (`TISSUE_BLISTER_SHEAR_CORE_DECOHESION`), and flush panel flapping (`TISSUE_FLUSH_PANEL_FLAPPING`) + 4-panel PNG.
    - `AuditPieLifecycleAndPackageSyncOptics`: Audits dirty unsaved `/Game/` packages (`PIE_DIRTY_UNSAVED_GAME_PACKAGES`), stale cached `.png`/`.json` verification files (`PIE_STALE_VERIFICATION_ARTIFACTS`), non-idempotent duplicate `pp_*` rigging (`PIE_NON_IDEMPOTENT_DUPLICATE_RIG_ARTIFACTS`), missing modular follower `LeaderPoseComponent` (`PIE_FOLLOWER_MISSING_LEADER_POSE_SYNC`), and `AController` `IgnoreLookInput`/`IgnoreMoveInput` counter leaks (`PIE_CONTROLLER_INPUT_LOCK_LEAK`).

### Native UE 5.9 MCP Toolset, Auto-Discovered Skill & Source-Less Self-Discovery

An AI agent connecting through **Unreal Engine 5.9's native MCP server (`ToolsetRegistry`, experimental UE 5.9 plugin — completely optional)** or UE Python without C++ source access discovers and calls `AgentDataOptics` automatically (with **zero** plugin dependency on `ToolsetRegistry`, via core Engine `ToolsetCore`):
- **Native UE 5.9 MCP Toolset (`IToolsetProvider` / `AICallable`):** All 57 lenses & AutoFixes on `UAgentDataOpticsSubsystem` auto-register as `AgentDataOpticsEditor.AgentDataOpticsSubsystem` with full JSON schemas and `Read` / `Write` / `Execute` `AIAccessMode` annotations whenever UE 5.9's `ToolsetRegistry` / MCP server is enabled (and stay silently dormant when disabled).
- **Native UE 5.9 MCP Skill (`/Skills/AgentDataOptics`):** **[Skills/SKILL.md](Skills/SKILL.md)** is automatically discovered by UE 5.9's `AgentSkillToolset.ListSkills()` / `GetSkills()` for every enabled plugin (also mirrored at **[AgentSkills/agent-data-optics/SKILL.md](AgentSkills/agent-data-optics/SKILL.md)** for IDE agent harnesses and staged automatically by [Config/FilterPlugin.ini](Config/FilterPlugin.ini) in Fab builds).
- **Runtime Introspection:** `ado.get_agent_capabilities_json()` returns live UE version, GPU vs. `-NullRHI` status, `optional_plugins` status, `native_ue59_mcp` registration status, UE Python quirks, every lens method with units/sign conventions, and exact failure codes; `ado.get_agent_quickstart_guide()` returns a concise Markdown quickstart cheat-sheet.

### Optional External Python Bridge (GameAssetPipeline Integration)

While `AgentDataOptics` has **zero** runtime Python or ML dependencies, `UAgentDataOpticsSubsystem` also exposes three optional Editor bridge `UFUNCTION`s for teams pairing UE with [GameAssetPipeline](https://github.com/BrianCLowe/GameAssetPipeline):
- `RunExternalLearnedCharacterOptics(...)` — invokes `scripts/data_optics.py character` (optional Tier-2 InsightFace + MediaPipe + DSINE + DINOv2 + Aesthetic) and parses the structured JSON report.
- `BuildBlindCriticPacket(...)` — invokes `scripts/blind_critic.py --backend packet` to strip all pass/fail banners and build a zero-bias inspection packet.
- `RouteDataOpticsEscalation(...)` — invokes `scripts/blind_critic.py route` to enforce the `SHIP` / `FIX_DOWNSTREAM` / `REJECT_UPSTREAM_REROLL` / `ESCALATE_BLIND_CRITIC` decision router (including the 2-iteration "Stop Polishing Garbage" cap).

---

## Standalone UE 5.9 Build & Test

**Windows (Win64 — D3D12 / NullRHI):**

```powershell
& "C:\Program Files\Epic Games\UE_5.9\Engine\Build\BatchFiles\RunUAT.bat" BuildPlugin `
    -Plugin="$PWD\AgentDataOptics.uplugin" `
    -Package="$PWD\Saved\StagedPlugin" `
    -TargetPlatforms=Win64 -Rocket
```

**macOS (Apple Silicon / Universal — Metal / NullRHI):**

```bash
"/Users/Shared/Epic Games/UE_5.9/Engine/Build/BatchFiles/RunUAT.sh" BuildPlugin \
    -Plugin="$PWD/AgentDataOptics.uplugin" \
    -Package="$PWD/Saved/StagedPlugin" \
    -TargetPlatforms=Mac -Rocket
```

Run the built-in UE Automation Test suite (`AgentDataOptics.*`) inside any UE 5.9 host project that enables `AgentDataOptics`:

```powershell
& "C:\Program Files\Epic Games\UE_5.9\Engine\Binaries\Win64\UnrealEditor-Cmd.exe" `
    "Path\To\YourProject.uproject" `
    -ExecCmds="Automation RunTests AgentDataOptics;Quit" `
    -NullRHI -Unattended -NoSplash -NoSound -Log
```

Run the repeatable **live hardware-RHI (D3D12) GPU test suite** (optional developer harness available in the GitHub repository at `tools/run_live_d3d12_tests.py`; not bundled in Fab packages — default offscreen `UnrealEditor.exe -RenderOffscreen -ExecutePythonScript=...`, or pass `--commandlet` for headless `-AllowCommandletRendering`) to exercise real GPU `RTF_RGBA32f` G-Buffers, 4-angle Mesh Optics, 8-angle full-sphere MultiComponent sweep, Modular Seam Differential attribution, multi-layer garment fit + Tailor's Cutaway PNGs, 512 px Glossy Face ROI Matcap, 4-angle polar Lumen Lookdev (+ coal/snow traps), 25° sloped-ramp Level Grounding, live Slate UMG `FWidgetRenderer` + 32:9 HUD WCAG, and real built-in Niagara VFX (`DefaultSystem` + `SimpleExplosion`):

```powershell
python tools/run_live_d3d12_tests.py `
    --uproject "Path\To\YourProject.uproject" `
    --out-dir "Saved\ADO_LiveGPU"
```

---

## Vendoring into a Host Plugin (Zero External Dependencies)

See **[docs/vendoring-guide.md](docs/vendoring-guide.md)** for the full step-by-step vendoring guide, feature-flag matrix, slice reference (`core`, `multicomp`, `garment`, `contour`, `groom`, `destructible`, `seam_diff`, `lod_pose_parity`, `nanite_optics`, `pose_integrity`, `topology_audit`, `deformation_diff`, `level_grounding`, `locomotion_vat`, `lumen_lookdev`, `umg_hud`, `niagara_vfx`, `perf_optics`, `skin_weight_optics`, `physics_asset_optics`, `silhouette_trim_optics`, `cloth_solver_optics`, `drape_and_layering`, `morphology_optics`, `bare_skin_optics`, `body_glove_optics`, `anim_pipeline_optics`, `intramesh_dynamics_optics`), and side-by-side coexistence checklist. The optional `tools/vendor_ado.py` CLI lives in the GitHub repository (`https://github.com/Solarian-Industries/AgentDataOptics`).

```bash
python tools/vendor_ado.py \
    --dest "path/to/MyPlugin/Source/MyPluginEditor/Private/ThirdParty/AgentDataOptics" \
    --namespace MyPluginADO \
    --slices core,multicomp,garment,contour,groom,destructible
```

Verify zero drift in CI:

```bash
python tools/vendor_ado.py \
    --dest "path/to/MyPlugin/Source/MyPluginEditor/Private/ThirdParty/AgentDataOptics" \
    --namespace MyPluginADO \
    --slices core,multicomp,garment,contour,groom,destructible \
    --check
```

---

Copyright 2026 Solarian Industries LLC. All Rights Reserved.
