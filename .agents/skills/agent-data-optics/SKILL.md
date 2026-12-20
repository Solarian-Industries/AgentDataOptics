---
name: agent-data-optics
description: Runbook and UE 5.9+ MCP/Python reference for Solarian-Industries/AgentDataOptics (UAgentDataOpticsSubsystem) — deterministic GPU SkinCache VRAM, float32 G-Buffer, 4-angle complementary mesh optics, 8-angle full-sphere multi-component sweep with auto worst-offender surfacing, two-sided garment fit, Chaos Cloth settle delta, 3D mirrored face symmetry & glossy matcap ROI, modular character / MetaHuman multi-LOD seam differential AOV attribution, Groom, Destructible, Level Grounding, Locomotion/VAT, 4-angle polar Lumen Lookdev, ultrawide 32:9 UMG/HUD, Niagara VFX, and optional GameAssetPipeline Tier-2/3 bridge. Activate whenever automating or verifying Unreal Engine assets with AgentDataOptics.
---

# AgentDataOptics — UE 5.9+ AI / MCP Runbook

Use `ado = unreal.get_editor_subsystem(unreal.AgentDataOpticsSubsystem)` in UE Python or `unreal-mcp` to verify rendered GPU buffers, geometry, garment fit, symmetry, lighting, HUD safe-zones, and VFX deterministically — with **zero** C++ source access required.

## 1. Always Call Runtime Self-Discovery First
```python
ado = unreal.get_editor_subsystem(unreal.AgentDataOpticsSubsystem)
caps_json = ado.get_agent_capabilities_json()   # UE version, GPU vs -NullRHI, compiled slices, units, failure codes
guide_md  = ado.get_agent_quickstart_guide()    # concise copy-paste cheat-sheet
```

## 2. Critical UE 5.9 Python & RHI Gotchas
- **Leading `b` Stripped on `bool` Fields:** UE Python reflection strips `b` from C++ `bool` properties (`bPassed` → `passed`, `bDetectedFloatingGarment` → `detected_floating_garment`, `bDetectedFrozenRigidCloth` → `detected_frozen_rigid_cloth`, `bUsedHardwareRhi` → `used_hardware_rhi`).
- **Forward Slashes in `-script="..."`:** Always pass `-script="C:/path/to/ue_script.py"` on Windows so `\u` is never parsed as a Unicode escape.
- **GPU vs. `-NullRHI`:**
  - Use `-AllowCommandletRendering` (or `-ExecutePythonScript=...`) for live D3D12/Metal G-Buffer, SkinCache, Lumen glare, Niagara HDR, and live `UUserWidget` (`run_umg_widget_data_optics`) captures.
  - `-NullRHI -DDC-ForceMemoryCache` runs deterministic CPU software fallbacks for headless CI (note `run_umg_widget_data_optics` returns `HUD_REQUIRES_HARDWARE_RHI` under `-NullRHI`; use `run_umg_hud_png_data_optics` for PNGs).
- **Signed Clearance Convention (`mm`):** Negative (`< -0.25 mm` screen-space or `< -1.0 mm` 3D) = **skin poke-through**; positive above a support-zone bound (`collar_max_p90_mm`, `shoulder_max_p90_mm`) = **floating / hovering garment**.
- **Blueprint `set_editor_property` Construction-Script Trap:** Never call `comp.set_editor_property(...)` on components of a spawned Blueprint actor (e.g., `BP_TinaAssembled`) inside Python diagnostic loops — UE 5.9 triggers `AActor::RerunConstructionScripts()`, destroying and renaming live components to `TRASH_SkeletalMeshComponent_*`. Use explicit C++ `UFUNCTION`s (`set_forced_lod()`, `run_modular_seam_differential_optics()`, etc.) instead.

## 3. Lens Catalog & Failure Codes

| Domain | Python Method (`ado.*`) | Key Failure Codes |
| :--- | :--- | :--- |
| **Discovery** | `get_agent_capabilities_json()`, `get_agent_quickstart_guide()` | *(introspection)* |
| **Mesh & SkinCache (4-Angle)** | `run_mesh_data_optics(...)`, `run_mesh_four_angle_data_optics(comp, focus_world, front_dir, radius_cm, out_dir, prefix, fov_deg, ref_comp, 384)`, `run_animation_data_optics(...)`, `render_data_optics_diagnostic_strip(...)` | `WORLD_GRID_FALLBACK_MATERIAL`; `run_mesh_four_angle_data_optics` captures `Front`, `Side` (60°), `Overhead` (-75°), and `UnderView` (+60°) in one call |
| **Showcase Capture** | `capture_full_detail_showcase_screenshot(world, png, loc, rot, ...)` | *(sync PSO + VT mip-0 convergence)* |
| **Multi-Component (8-Angle Sphere)** | `run_actor_multi_component_data_optics(actor, 384, True, strip_png, 25.0, 22.0)` | `UE_MULTI_COMP_HOVERING_GARMENT`, `UE_MULTI_COMP_POKE_THROUGH` *(sweeps full 8-angle sphere: Front, FrontLeft45, FrontRight45, Left, Right, Back, Overhead -70°, UnderView +55°; auto-emits `worst_defect_strip_png_path` & tight 1:1 `worst_defect_zoom_png_path` whenever an off-axis view beats Front)* |
| **Modular Seam Differential (LOD0–3 + AOVs)** | `run_modular_seam_differential_optics(comp_a, comp_b, 384, strip_png, True)` | `SEAM_POSE_OR_BONE_DESYNC`, `SEAM_GEOMETRY_CRACK`, `SEAM_LOD_TOPOLOGY_DIVERGENCE`, `SEAM_VERTEX_NORMAL_DISCONTINUITY`, `SEAM_TANGENT_FRAME_TWIST`, `SEAM_CONTACT_SHADOW_LINE`, `SEAM_SSS_PROFILE_MISMATCH`, `SEAM_SSS_SCREENSPACE_DISCONTINUITY`, `SEAM_BASECOLOR_OR_VT_TILE_STEP`, `SEAM_SPECULAR_OR_ROUGHNESS_STEP`, `SEAM_NO_VISIBLE_BOUNDARY_PIXELS` |
| **Garment Fit (Two-Sided)** | `run_garment_fit_data_optics(body_comp, garment_comp, cutaway_png, ..., garment_style="fitted")`, `run_multi_layer_garment_fit_data_optics(body_comp, outer_comp, [inner_comp], cutaway_png, 384, "fitted")` | `GARMENT_FLOATING_AND_POKE_THROUGH`, `COLLAR_RING_HOVER`, `GARMENT_FLOATING_SHOULDERS`, `GARMENT_FLOATING_SUPPORT_ZONE`, `GARMENT_BODY_POKE_THROUGH`, `GARMENT_SKIRT_LAMPSHADE_BALLOON` *(plus `underbust_drape_p50_mm` / `detected_underbust_shrink_wrap`)* |
| **Cloth Settle Delta** | `run_cloth_settle_delta_optics(body_comp, cloth_comp)` | `COLLIDER_CAPSULE_INFLATION_HOVER`, `FROZEN_RIGID_CLOTH_SIM` |
| **Contour & Face ROI** | `run_contour_and_symmetry_data_optics(target, 384, strip_png, face_matcap_png, 512)` | Check `face3d_mirror_asymmetry_p95_mm`, `face_laplacian_roughness_p90_mm`, `surface3d_mirror_asymmetry_p95_mm` |
| **Groom / HairStrands** | `inspect_groom_data_optics(groom_comp, helmet_comp, 384, strip_png)` | Check `exploded_strand_segment_count`, `headgear_exterior_poke_through_point_count`, `hair_material_valid` |
| **Destructible** | `inspect_destructible_data_optics(gc_or_comp, 384, strip_png)` | Check `intact_root_proxy_pinhole_pixels`, `root_proxy_to_collection_surface_pop_mm`, `internal_fracture_face_fallback_detected` |
| **Level Grounding** | `run_level_grounding_data_optics(world, actors, 15.0, 25.0, 200.0, strip_png)` | Check `floating_actor_count`, `sunk_actor_count`, `unsupported_actor_count`, `worst_floating_gap_mm` |
| **Locomotion / VAT** | `run_locomotion_vat_data_optics(comp, anim_seq, 8, 1.0, 0.5, 120.0, 45.0, strip_png)` | `SKINNING_OR_VAT_SPIKE_EXPLOSION`, `FROZEN_LOCOMOTION_OR_VAT`, `FOOT_SKATE_SLIP` *(tracks `foot_l`/`foot_r` independently on planted stance)* |
| **Lumen Lookdev (4-Angle Polar)** | `run_lumen_lookdev_data_optics(actor, 384, 0.20, 0.15, 0.05, 0.12, strip_png)` | `LUMEN_NAN_OR_INF_FIREFLIES`, `WORLD_GRID_FALLBACK_MATERIAL`, `LUMEN_GRAZING_FRESNEL_GLARE`, `LUMEN_HDR_HIGHLIGHT_CLIPPING`, `LUMEN_COAL_ALBEDO_TRAP`, `LUMEN_SNOW_ALBEDO_TRAP` *(evaluates `Front_0deg`, `Rim_120deg`, `Shadow_240deg`, `Overhead_65deg`; reports `worst_view_name` + auto-emits `worst_view_strip_png_path`)* |
| **UMG / HUD (32:9 + WCAG)** | `run_umg_widget_data_optics(widget, 3840, 1080)` / `run_umg_hud_png_data_optics(png, hover_png)` | `HUD_EMPTY_TRANSPARENT_CANVAS`, `ULTRAWIDE_OUTER_WING_SAFEZONE_LEAK`, `HUD_HOVER_LAYOUT_JITTER`, `HUD_LOW_INTERNAL_TEXT_CONTRAST`, `HUD_LOW_WCAG_CONTRAST` |
| **Niagara / VFX** | `run_niagara_vfx_data_optics(vfx_comp, 256, 5000.0, 50.0, 0.15, strip_png)` | `VFX_NAN_OR_INF_SHADER_EXPLOSION`, `VFX_BOUNDS_EXPLOSION`, `VFX_INVISIBLE_OR_DEAD_EMITTER`, `VFX_HDR_BLOOM_BLOWOUT` |
| **Optional Tier-2/3 Bridge** | `run_external_learned_character_optics(...)`, `build_blind_critic_packet(...)`, `route_data_optics_escalation(...)` | Routes: `SHIP` (0), `FIX_DOWNSTREAM` (1), `REJECT_UPSTREAM_REROLL` (3), `ESCALATE_BLIND_CRITIC` (4); pass `state_file_path` to enforce max-2-iteration cap |

## 4. Canonical Character + Outfit QA Workflow
1. Run `run_garment_fit_data_optics(body_comp, garment_comp, cutaway_png, 384, 18.0, 14.0, 22.0, 28.0, -1.0, "fitted")` (or `"tunic"` / `"robe"` / `"cape"`; for layered outfits like a coat over a shirt, call `run_multi_layer_garment_fit_data_optics(body_comp, coat_comp, [shirt_comp], cutaway_png, 384, "fitted")`) → verify `passed == True`, `collar_rim_gap_p90_mm <= 18.0`, `total_poke_through_vertex_count == 0`, `total_support_hover_vertex_count == 0`, no `GARMENT_SKIRT_LAMPSHADE_BALLOON` or underbust shrink-wrap, and inspect the 4-panel Tailor's Cutaway PNG.
2. Run `run_cloth_settle_delta_optics(body_comp, cloth_comp)` → verify no `COLLIDER_CAPSULE_INFLATION_HOVER` or `FROZEN_RIGID_CLOTH_SIM`.
3. Run `run_actor_multi_component_data_optics(actor, 384, True, multi_png)` → sweeps all 8 angles (`Front`, `FrontLeft45`, `FrontRight45`, `Left`, `Right`, `Back`, `Overhead`, `UnderView`); verify `total_screen_space_poke_through_pixels == 0`, `total_hovering_floating_pixels == 0`, and inspect `worst_defect_strip_png_path` / `worst_defect_zoom_png_path` whenever an off-axis defect surfaces.
4. For modular characters / MetaHumans (`Body` + `Face`), run `run_modular_seam_differential_optics(body_comp, face_comp, 384, seam_png, True)` → audits paired 3D open-boundary VRAM across `LOD0..LOD3` (gaps + split-normal divergence) and toggles `ContactShadows`, `SubsurfaceScattering`, and `Specular` ON vs. OFF on `SCS_SceneColorHDR` across `FrontCollar`, `SideNeck`, `OverheadTrap`, and `BackNeck` to isolate the exact offending stage (`primary_seam_cause`).
5. Run `run_contour_and_symmetry_data_optics(actor, 384, contour_png, face_matcap_png, 512)` (and `run_mesh_four_angle_data_optics(...)` for tight anatomical ROIs) → verify `face3d_mirror_asymmetry_p95_mm` & `face_laplacian_roughness_p90_mm` and visually inspect the 512 px Glossy Matcap strip.
6. If paired with `GameAssetPipeline`, call `build_blind_critic_packet(...)` + `route_data_optics_escalation(..., state_file_path=..., max_fix_iterations=2)` so a zero-history critic confirms before shipping and downstream fixes stop after 2 attempts.

## 5. Repeatable Live Hardware-RHI (D3D12) GPU Test Suite
Run `python tools/run_live_d3d12_tests.py --uproject "Path/To/YourProject.uproject" --out-dir "C:/tmp/ado_live_gpu"` to verify live GPU G-Buffers, 4-angle Mesh Optics, 8-angle full-sphere MultiComponent sweep, Modular Seam Differential attribution, multi-layer garment fit + Tailor's Cutaway PNGs, Glossy Face ROI Matcap, 4-angle polar Lumen Lookdev, Level Grounding, 32:9 HUD WCAG, and differential HDR VFX under `-AllowCommandletRendering`.
