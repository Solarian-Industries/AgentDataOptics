# Fab Listing Reference — Agent Data Optics

> **Upload Bot / Maintainer Note:** This file lives under `FabMedia/` and is **excluded from packaged Fab `.zip` archives** by `Config/FilterPlugin.ini`. Use the fields below when populating or updating the Fab product listing. Supporting gallery PNGs live in the sibling folders `FabMedia/metahuman_stress_proof/`, `FabMedia/bounty_hunt_proofs/`, and `FabMedia/ado_real_torture/`.

---

## Product Title

```text
Agent Data Optics
```

## Short Summary / Tagline

```text
Deterministic GPU render-data, VRAM, G-Buffer, garment fit, 3D symmetry, MetaHuman seam/LOD, and Lumen/VSM lighting metrology for AI agents and automated QA in Unreal Engine 5.9+. 100% native C++, zero required UE plugins.
```

---

## Description (Copy-Paste Ready for Fab)

Deterministic GPU render-data, VRAM buffer, float32 G-Buffer, two-sided garment fit and drape, 3D symmetry, Stage-0 topology audit, GeometryCache RMSE, MetaHuman seam and LOD parity, Lumen/VSM/RayTracing scene hazards, Groom, and Destructible metrology for Unreal Engine 5.9+. Built for AI coding and 3D agents, automated QA gates, and zero-collision plugin vendoring.

### Built for AI agents — sharp enough to trace 27 Unreal Engine bugs

Named Data Optics because it lets AI agents inspect actual GPU geometry, skinning, material, and lighting data they cannot reliably catch from beauty screenshots alone. Agent Data Optics was built to stop coding and 3D agents from missing obvious geometry, seam, cloth, and rendering defects in AI-generated or procedurally rigged assets.

When pointed at long-standing Unreal Engine 5.9 Known Issues and rendering hazards, ADO helped uncover and verify **27 upstream pull requests to `EpicGames/UnrealEngine`** (**22 paired directly with live ADO detectors** plus **5 companion engine-side fixes**) across MetaHuman, Groom, Nanite, Lumen, Virtual Shadow Maps, DFAO, Ray Tracing, Local Exposure, and HZB occlusion — while shipping **7 one-call stock-UE-5.9 AutoFixes** your agent can run immediately today:

- **MetaHuman & Groom:** Collar-seam normals (`PR #15578` + `AutoFixModularCharacterSeams`), baked skin UV-gutter bleed (`PR #15584` + `AutoFixMetaHumanBakedTextureSeams`), breast LOD pose & pectoral weight drop (`PR #15585` + `AutoFixMetaHumanBreastLodParity`), Medium-quality Card Groom RBF collapse (`PR #15589` + `AutoFixMetaHumanMediumGroomCardBinding`), whole-rig head pose drift (static-pose/lookdev workaround `AutoFixMetaHumanWholeRigHeadPose`), UAF editor face deformation (`PR #15590` + `AutoFixUafMetaHumanEditorPose`), and MetaHumanAnimator darkened View A backdrop shadows/DFAO (`PR #15592`), plus companion MetaHumanAnimator Control Rig fix (`PR #15593`).
- **Nanite, Lumen & Scene Rendering:** Nanite Assembly negative-scale inverted winding (`PR #15583`), Nanite hidden-shadow VSM drops (`PR #15582`), Lumen `UE-313528` Custom Primitive Data Card Sharing (`PR #15600` + `AutoFixLumenCardSharingForCustomPrimitiveData`), Substrate reflection black spots via `RunLumenLookdevDataOptics` (`PR #15602`), and HWRT/RT-Shadows/VSM/Local Exposure/Water/DFAO/HZB hazards via `AuditLumenAndRayTracingSceneHazards` (`PR #15601`, `#15603`, `#15604`, `#15611`–`#15613`, `#15616`, `#15618`–`#15622`), plus 4 companion upstream engine fixes (`PR #15610`, `#15614`, `#15615`, `#15617`).

Full tracker and detector/AutoFix mapping (note: direct `EpicGames/UnrealEngine` PR links require an Epic-linked GitHub account): https://github.com/Solarian-Industries/AgentDataOptics/blob/main/docs/upstream-ue-prs.md

### 23 Metrology Lens Families (50 Native UE 5.9 MCP Tools)

- **Mesh & GPU SkinCache:** Compares CPU vs. GPU geometry across 4 angles (`Front`, `Side`, `Overhead`, `UnderView`) and 120 Hz sub-stepped animation sweeps (with bone-local jump/speed checks and showcase keyframes) to catch folded triangles, UV-seam-safe dihedral creases, strain, pinholes, unprojected G-Buffer relief and micro-normal roughness, and `WorldGridMaterial` fallbacks.
- **Two-Sided Garment Fit & Cloth Settle:** Signed clearance across 7 anatomical zones with style presets (`custom`, `fitted`, `tunic`, `robe`, `cape`), underbust drape and skirt lampshade checks, multi-layer support unions, pure-C++ 4-panel tailor's cutaway PNGs, and Chaos Cloth settle-delta checks for collider inflation hover or frozen sims.
- **Multi-Component 8-Angle Full-Sphere Sweep:** Clearance percentiles, hovering pixel metrics, whole-actor fallback/`WorldGridMaterial` sweep, and automatic surfacing of the worst off-axis view plus tight 1:1 defect zoom strip.
- **Contour & True 3D Mirrored Symmetry:** Measures true 3D mirrored-surface asymmetry, face Laplacian lumpiness with a 512 px glossy face matcap strip, and 5 horizontal Pass-1 cross-section contour bands (catching central ridges, flat shelves, and vertical weight cliffs).
- **Stage-0 Topology Audit & Zero-Spawn Asset Views:** Audits raw `USkeletalMesh` and `UStaticMesh` assets before spawning (double walls + watertight `155°–180°` fold-rim loop classification, unwelded sewing seams, slivers, sharp creases, spikes, collapsed UVs, initial body penetration, aggressive LOD ScreenSize) and renders 4-view orthographic diagnostic previews with zero level setup.
- **GeometryCache RMSE & Surface Deformation Diff:** Compares live or deformed meshes against ground-truth `UGeometryCache` (Alembic / ML Deformer parity with exact imported-vertex pairing) and measures pre-vs-post deformation displacement, displaced volume (cm³), rim normal tilt gain, folded triangles, and pinned-border drift.
- **Modular Character / MetaHuman Seams & Baked Skin AutoFixes:** Audits paired open-boundary VRAM across `LOD0`–`LOD3` with 4-angle differential AOV attribution (`ContactShadows`, `SubsurfaceScattering`, `Specular`, `BaseColor`, `WorldNormal`), audits unpadded UV-gutter bleed and Head/Body indirect-lighting & micro-tiling parity, and ships one-call `AutoFixModularCharacterSeams` and `AutoFixMetaHumanBakedTextureSeams`.
- **Skeletal / MetaHuman Breast & Corrective-Bone LOD Pose Parity:** Sweeps `LOD0`–`N-1` for corrective-bone pose drift, stripped `BonesToRemove`, and dropped pectoral skin weights, with one-call `AutoFixMetaHumanBreastLodParity` for stock UE 5.9.
- **Nanite Assembly & Hidden-Shadow VSM Optics:** Audits meshes, components, actors, or entire worlds for negative-determinant Nanite Assembly winding inversions and `(bOwnerNoSee || bOnlyOwnerSee) && bCastHiddenShadow` VSM shadow drops (works under `-NullRHI`).
- **Pose Integrity, Whole-Rig Head Drift, UAF Editor Pose & Stretched Limbs:** Audits MetaHuman whole-rig body-driven head drift (with static-pose/lookdev workaround `AutoFixMetaHumanWholeRigHeadPose`), audits and repairs UAF MetaHuman editor face deformation (`AutoFixUafMetaHumanEditorPose`), and audits ControlRig / Preview stretched or compressed limb proportions (`AuditSkeletalBoneStretchAndProportions`).
- **Groom / HairStrands & Medium Card Binding RBF:** Detects exploded strands and headgear poke-through via live GPU VRAM readback, plus `AuditGroomCardBindingAndRbfHealth` and `AutoFixMetaHumanMediumGroomCardBinding` for collapsed Generated guides and degenerate coplanar RBF bindings.
- **Destructible / GeometryCollection:** Audits intact root proxies for UV-seam pinholes, proxy-to-collection depth pops, and internal fracture-face fallback materials (zero extra UE plugins required).
- **Lumen Lookdev (4-Angle Polar) & Scene-Wide Lighting Hazard Audit:** Audits HDR exposure, NaN/Inf fireflies, clipped highlights, crushed shadows, coal/snow PBR albedo traps, grazing Fresnel glare, normal-vs-depth reflection black spots (`UE-350323`), and shadow-casting unlit backdrops — plus `AuditLumenAndRayTracingSceneHazards` (14 deterministic Lumen/VSM/Local Exposure/HWRT/RT-Shadows/DFAO/Water/HZB checks) and `AutoFixLumenCardSharingForCustomPrimitiveData` (`UE-313528`).
- **Full-Detail Showcase Capture:** Synchronous PSO guard plus measured Virtual Texture mip-0 Laplacian sharpness convergence before capture.
- **Level Grounding:** Multi-footprint vertical raycast detecting floating, sunk, and unsupported actors (works under `-NullRHI`).
- **Locomotion / VAT:** Independent left/right stance tracking for foot sliding, frozen motion, and skinning or VAT vertex-jump explosions.
- **UMG / HUD:** Live offscreen `UWidget` (`FWidgetRenderer`) and PNG checks for `32:9` ultrawide `16:9` safe zones, hover layout jitter, and backdrop + internal text WCAG contrast.
- **Niagara VFX:** Cold-start PSO flush + differential HDR capture detecting NaN/Inf shader explosions, bounds blowouts, dead emitters, and HDR bloom blowout with zero link dependency on Niagara.
- **Frame Performance & GPU Pass Attribution:** Deterministic frame-drop and bottleneck metrology across PIE, Editor viewports, and headless `-RenderOffscreen` (with `-NullRHI` CPU/inventory fallback) — measuring unclamped Frame/Game/Render/RHI/GPU timings, hierarchical UE 5.9 `ProfileGPU` inclusive & self-time pass trees + dispatch counts, draw calls/VRAM/Texture Streaming Pool overflow/PSO backlog, Shader Complexity & Quad Overdraw heatmaps, out-of-frustum active work (`UMeshDeformer`/Cloth/Groom/VFX/lights), opt-in reversible subsystem ablation, 4-panel Perf Optics strips, and wave-to-wave before/after diffs.
- **Skeletal Skin-Weight Contamination & 3-Stage Deformation Attribution:** Isolates folded triangles, edge stretch/compression, and UV-seam-safe dihedral creases across Stage A (`RestPose`), Stage B (`PosedLBS` via live pose, animation, or skeleton-derived synthetic stress poses `ArmsDown_Idle`, `ArmsOverhead`, `Stride`), and Stage C (`LiveGPU_VRAM` / Chaos Cloth / MeshDeformer / MorphTarget), while detecting both co-weighted kinematically disjoint bone pairs and 3D bone-capsule spatial host mismatches + unnormalized/zero weights with a pure-C++ 4-panel orthographic diagnostic strip PNG.
- **PhysicsAsset Collider-vs-Skin & Motion Envelope Optics:** Audits `Sphere`, `Sphyl`, `TaperedCapsule`, `Box`, and `Convex` primitives in a `UPhysicsAsset` (plus optional companion/follower PA) against the real skinned surface in rest pose and across an animation or live pose — detecting oversized protruding capsules, uncovered skin gaps, skin-referenced longitudinal multi-capsule step cliffs, stacked duplicate overlaps, and mid-air motion protrusion with a pure-C++ 4-panel orthographic strip PNG.
- **Vertical Silhouette Continuity & Garment Trim / Hem / Fold-Rim Fidelity:** Traces outer vertical silhouette profiles (`R_left(Z)`, `R_right(Z)`, `Y_front(Z)`, `Y_back(Z)`) and opening/trim/hem rim loops across both single-walled 1-manifold borders and watertight double-walled `155°–180°` fold rims — detecting horizontal hip/sub-gluteal shelves, high-frequency shin/skirt ripples, neckline/V-neck width drift (vs. optional stature-normalized reference) or apex bowtie crossovers, and localized hem snag arches or rolled-back hem curls with a pure-C++ 4-panel orthographic strip PNG.
- **Chaos Cloth Weight-Map / Tether Graph, Self-Fold Gash, Sub-Cloth Slip & Stride Suction:** Audits compiled `UClothingAssetCommon` weight maps, Geodesic/Euclidean tether anchor graphs, zero-link reflected `ChaosClothConfig` parameters, and live simulated cloth / GPU VRAM for limb-anchored torso/skirt tethers, double-wall kinematic/dynamic pin desync, zero-slack pinning over dynamic tissue, dynamic self-fold gashes or rolled-hem curls, glued sub-cloth tangential slip, and stride-coplanar inter-thigh suction (attenuated by live sagittal thigh split) with a pure-C++ 4-panel orthographic strip PNG.

### Agent-Ready & Vendorable Architecture

- **Native UE 5.9 MCP Tool Discovery Out of the Box:** All 50 lenses and AutoFixes auto-register via `IToolsetProvider` / `AICallable` (`Read` / `Write` / `Execute` access modes) when Unreal Engine 5.9's optional experimental `ToolsetRegistry` / MCP server plugin is enabled (and remain available via UE Python, Blueprint, and C++ with zero plugin dependencies when disabled), paired with runtime self-discovery (`get_agent_capabilities_json()`, `get_agent_quickstart_guide()`) and bundled agent skills (`Skills/SKILL.md` and `AgentSkills/agent-data-optics/SKILL.md`).
- **Zero-Collision Vendoring:** `AgentDataOpticsCore` has zero UHT reflection types and exports **22** modular C++ slices under a configurable namespace via `tools/vendor_ado.py` (available in the companion GitHub repository).
- **GPU-Agnostic + Headless CI Ready:** Runs on NVIDIA, AMD, and Intel GPUs with deterministic `-NullRHI` software fallbacks for headless automation.

---

## Technical Details (Copy-Paste Ready for Fab)

- **Engine Version:** Unreal Engine 5.9+
- **Modules:** `AgentDataOpticsCore` (Editor), `AgentDataOpticsEditor` (Editor), plus opt-in `LoadingPhase=None` adapters `AgentDataOpticsGroom` and `AgentDataOpticsGeoCache`
- **Verified Platforms:** Windows (Win64), macOS (Mac)
- **Supported Target Platforms (`PlatformAllowList`):** Win64, Mac, Linux
- **Dependencies:** 100% native Unreal Engine C++ with zero required Unreal Engine plugins, no third-party dependencies, external SDKs, ML models, or runtime Python. Optional Groom and GeometryCache lenses auto-activate only when Unreal's built-in `HairStrands` or `GeometryCache` plugins are already enabled in your project; optional native UE 5.9 MCP auto-discovery activates when Unreal Engine 5.9's experimental `ToolsetRegistry` plugin is enabled (zero dependency when disabled).
- **Documentation & Support:** https://github.com/Solarian-Industries/AgentDataOptics
- **Upstream UE PR Tracker:** https://github.com/Solarian-Industries/AgentDataOptics/blob/main/docs/upstream-ue-prs.md

---

## Suggested Fab Tags / Keywords

`AI Agent`, `MCP`, `QA`, `Validation`, `Metrology`, `MetaHuman`, `Lumen`, `Nanite`, `Groom`, `Cloth`, `Shader`, `G-Buffer`, `Automation`, `Editor Tool`, `C++`

---

## Curated Gallery Media Map (`FabMedia/`)

Recommended screenshots already staged in `FabMedia/` for the Fab listing carousel:

1. **MetaHuman Collar Seam Before / After (`LOD0`–`LOD3` + Animation):**
   - `FabMedia/metahuman_stress_proof/BEFORE_LOD0_seam.png` & `FabMedia/metahuman_stress_proof/AFTER_LOD0_seam.png`
   - `FabMedia/metahuman_stress_proof/BEFORE_LOD2_seam.png` & `FabMedia/metahuman_stress_proof/AFTER_LOD2_seam.png`
   - `FabMedia/metahuman_stress_proof/BEFORE_LOD3_seam.png` & `FabMedia/metahuman_stress_proof/AFTER_LOD3_seam.png`
   - `FabMedia/metahuman_stress_proof/BEFORE_ANIM_t1_12.71s_seam.png` & `FabMedia/metahuman_stress_proof/AFTER_ANIM_t1_12.71s_seam.png`
2. **MetaHuman Baked Skin UV-Gutter Seam Before / After:**
   - `FabMedia/bounty_hunt_proofs/B1_MetaHuman_BakedSkinSeams_BackShoulders_BEFORE.png` & `FabMedia/bounty_hunt_proofs/B1_MetaHuman_BakedSkinSeams_BackShoulders_AFTER.png`
   - `FabMedia/bounty_hunt_proofs/B1_MetaHuman_SeamDiff_ADOStrip_BEFORE.png` & `FabMedia/bounty_hunt_proofs/B1_MetaHuman_SeamDiff_ADOStrip_AFTER.png`
3. **MetaHuman Breast LOD Drift (`LOD1` vs `LOD2` vs `LOD3`):**
   - `FabMedia/bounty_hunt_proofs/B2_MetaHuman_BreastLOD_LOD1_Correct_ADOStrip.png`
   - `FabMedia/bounty_hunt_proofs/B2_MetaHuman_BreastLOD_LOD2_Drifted_ADOStrip.png`
   - `FabMedia/bounty_hunt_proofs/B2_MetaHuman_BreastLOD_LOD3_Stripped_ADOStrip.png`
4. **Nanite Assembly Negative-Scale & Hidden-Shadow VSM Proofs:**
   - `FabMedia/bounty_hunt_proofs/B3_NaniteAssembly_NegScale_BEFORE.png` & `FabMedia/bounty_hunt_proofs/B3_NaniteAssembly_NegScale_AFTER.png`
   - `FabMedia/bounty_hunt_proofs/B4_NaniteHiddenShadow_VSM_BEFORE.png` & `FabMedia/bounty_hunt_proofs/B4_NaniteHiddenShadow_VSM_AFTER.png`
5. **Garment Fit Tailor's Cutaway, 8-Angle Full-Sphere Worst-View Surfacing & 512 px Face Matcap:**
   - `FabMedia/ado_real_torture/17_garment_fit_real_tee.png`
   - `FabMedia/ado_real_torture/18_garment_fit_real_multilayer_armor_over_tee.png`
   - `FabMedia/ado_real_torture/19_multicomp_8angle_real_tina.png` & `FabMedia/ado_real_torture/19_multicomp_8angle_real_tina_worst_zoom_Overhead.png`
   - `FabMedia/ado_real_torture/16_face_matcap_512_real_tina.png`
6. **Lumen Lookdev, Groom, Destructible, Niagara VFX, Level Grounding & 32:9 UMG HUD:**
   - `FabMedia/ado_real_torture/10_lumen_lookdev_real_tina.png`
   - `FabMedia/ado_real_torture/20_groom_real_high_ponytail.png`
   - `FabMedia/ado_real_torture/21_destructible_real_showcase_crate.png`
   - `FabMedia/ado_real_torture/04_niagara_real_fountain.png`
   - `FabMedia/ado_real_torture/13_level_grounding_25deg_ramp.png`
   - `FabMedia/ado_real_torture/01_umg_live_clean.png` & `FabMedia/ado_real_torture/02_umg_live_outer_leak.png`
