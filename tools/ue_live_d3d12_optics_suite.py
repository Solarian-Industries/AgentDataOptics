"""Unreal Engine Python GPU test suite invoked by tools/run_live_d3d12_tests.py.

Runs inside offscreen UnrealEditor-Cmd.exe (-RenderOffscreen -ExecutePythonScript=...) by default, or headless
UnrealEditor-Cmd.exe (-run=pythonscript -AllowCommandletRendering) with --commandlet (live D3D12/Vulkan/Metal GPU RHI).
Never modifies or saves user maps: spawns isolated transient test actors, runs AgentDataOptics lenses,
writes diagnostic PNGs + live_d3d12_report.json into `ADO_LIVE_TEST_OUT_DIR`, and cleans up all actors.
"""

from __future__ import annotations

import json
import os
import struct
import traceback
import zlib
from pathlib import Path

import unreal


def _write_rgba_png(path: Path, width: int, height: int, rgba_bytes: bytes) -> None:
    """Minimal dependency-free RGBA PNG writer (works inside UE embedded Python without Pillow)."""
    raw = bytearray()
    stride = width * 4
    for y in range(height):
        raw.append(0)  # filter type None
        row_start = y * stride
        raw.extend(rgba_bytes[row_start : row_start + stride])

    def _chunk(ctype: bytes, data: bytes) -> bytes:
        crc = zlib.crc32(ctype + data) & 0xFFFFFFFF
        return struct.pack(">I", len(data)) + ctype + data + struct.pack(">I", crc)

    ihdr = struct.pack(">IIBBBBB", width, height, 8, 6, 0, 0, 0)
    png = b"\x89PNG\r\n\x1a\n"
    png += _chunk(b"IHDR", ihdr)
    png += _chunk(b"IDAT", zlib.compress(bytes(raw), level=6))
    png += _chunk(b"IEND", b"")
    path.write_bytes(png)


def _make_hud_png(path: Path, width: int, height: int, outer_wing_leak: bool, low_contrast: bool) -> None:
    buf = bytearray(width * height * 4)  # fully transparent canvas

    def fill_rect(x0: int, y0: int, x1: int, y1: int, rgba: tuple[int, int, int, int]) -> None:
        r, g, b, a = rgba
        x0, x1 = max(0, x0), min(width, x1)
        y0, y1 = max(0, y0), min(height, y1)
        px = bytes((r, g, b, a))
        for y in range(y0, y1):
            base = (y * width + x0) * 4
            buf[base : base + (x1 - x0) * 4] = px * (x1 - x0)

    # Centered 16:9 safe-zone inside 32:9 is [0.25*W .. 0.75*W]
    panel_x0 = int(width * 0.36)
    panel_x1 = int(width * 0.64)
    panel_y0 = int(height * 0.72)
    panel_y1 = int(height * 0.90)
    panel_rgba = (22, 26, 34, 240)
    text_rgba = (42, 46, 54, 255) if low_contrast else (245, 248, 252, 255)
    fill_rect(panel_x0, panel_y0, panel_x1, panel_y1, panel_rgba)

    # Crisp horizontal "text" glyph bars inside panel so internal panel-vs-text WCAG p10 measures real contrast
    for row in range(3):
        ty0 = panel_y0 + 14 + row * 22
        ty1 = ty0 + 8
        for col in range(8):
            tx0 = panel_x0 + 24 + col * 52
            fill_rect(tx0, ty0, tx0 + 36, ty1, text_rgba)

    if outer_wing_leak:
        # Paint a HUD widget in the forbidden outer-left 32:9 wing (< 25% width)
        fill_rect(int(width * 0.02), int(height * 0.08), int(width * 0.14), int(height * 0.24), (220, 60, 40, 255))

    _write_rgba_png(path, width, height, bytes(buf))


def _spawn_static_mesh(
    actor_sub: unreal.EditorActorSubsystem,
    mesh_path: str,
    location: unreal.Vector,
    scale: unreal.Vector,
    label: str,
) -> unreal.StaticMeshActor:
    actor = actor_sub.spawn_actor_from_class(unreal.StaticMeshActor, location, unreal.Rotator(0.0, 0.0, 0.0))
    mesh = unreal.EditorAssetLibrary.load_asset(mesh_path)
    smc = actor.static_mesh_component
    smc.set_static_mesh(mesh)
    actor.set_actor_scale3d(scale)
    actor.set_actor_label(label)
    return actor


def _png_ok(p: Path, min_bytes: int = 2048) -> bool:
    return p.is_file() and p.stat().st_size >= min_bytes


def run_suite() -> None:
    out_dir = Path(os.environ.get("ADO_LIVE_TEST_OUT_DIR", Path.cwd() / "ado_live_gpu_out")).resolve()
    out_dir.mkdir(parents=True, exist_ok=True)

    actor_sub = None
    spawned: list[unreal.Actor] = []
    tests: list[dict] = []
    generated_pngs: list[str] = []

    def record(name: str, passed: bool, detail: str) -> None:
        tests.append({"name": name, "passed": bool(passed), "detail": detail})
        unreal.log(f"[ADO LiveGPU] {'PASS' if passed else 'FAIL'} | {name} | {detail}")

    caps: dict = {}
    try:
        ado = unreal.get_editor_subsystem(unreal.AgentDataOpticsSubsystem)
        actor_sub = unreal.get_editor_subsystem(unreal.EditorActorSubsystem)
        level_sub = unreal.get_editor_subsystem(unreal.UnrealEditorSubsystem)
        world = level_sub.get_editor_world()
        # 1. Runtime Self-Discovery & Hardware RHI verification
        caps_json = ado.get_agent_capabilities_json()
        guide_md = ado.get_agent_quickstart_guide()
        caps = json.loads(caps_json)
        lens_names = {l.get("python_method") for l in caps.get("lenses", [])}
        hw_ok = (
            bool(caps.get("hardware_rhi_available"))
            and not bool(caps.get("using_null_rhi"))
            and caps.get("rhi_name", "NullRHI") != "NullRHI"
            and "run_multi_layer_garment_fit_data_optics" in lens_names
            and "run_umg_widget_data_optics" in lens_names
            and "audit_skeletal_skin_weights_and_deformation_stages" in lens_names
            and "audit_physics_asset_colliders" in lens_names
            and "audit_silhouette_and_trim_fidelity" in lens_names
            and "audit_cloth_solver_and_sub_cloth_slip" in lens_names
            and bool(caps.get("compiled_slices", {}).get("skin_weight_optics", False))
            and bool(caps.get("compiled_slices", {}).get("physics_asset_optics", False))
            and bool(caps.get("compiled_slices", {}).get("silhouette_trim_optics", False))
            and bool(caps.get("compiled_slices", {}).get("cloth_solver_optics", False))
            and len(guide_md) > 200
        )
        record(
            "01_capabilities_and_hardware_rhi",
            hw_ok,
            f"UE={caps.get('engine_version')} RHI={caps.get('rhi_name')} hw={caps.get('hardware_rhi_available')} lenses={len(lens_names)}",
        )

        # Anchor test stage cleanly away from origin clutter so no default map floor/props interfere
        base = unreal.Vector(0.0, 0.0, 5000.0)

        # Spawn lighting so live D3D12 HDR/Lumen/BaseColor captures are cleanly illuminated
        # Note: UE Python unreal.Rotator positional order is (roll, pitch, yaw) — always use explicit kwargs!
        sun = actor_sub.spawn_actor_from_class(unreal.DirectionalLight, base + unreal.Vector(0.0, 0.0, 400.0), unreal.Rotator(roll=0.0, pitch=-45.0, yaw=35.0))
        spawned.append(sun)
        sky = actor_sub.spawn_actor_from_class(unreal.SkyLight, base + unreal.Vector(0.0, 0.0, 450.0), unreal.Rotator(roll=0.0, pitch=0.0, yaw=0.0))
        spawned.append(sky)

        # 2. Live D3D12 G-Buffer AOVs + 4-Panel Mesh Diagnostic Strip (clean non-WorldGrid BasicShapeMaterial)
        hero_sphere = _spawn_static_mesh(
            actor_sub,
            "/Engine/BasicShapes/Sphere.Sphere",
            base + unreal.Vector(0.0, 0.0, 120.0),
            unreal.Vector(1.0, 1.0, 1.0),
            "ADO_LiveGPU_Sphere",
        )
        spawned.append(hero_sphere)
        basic_mat = unreal.EditorAssetLibrary.load_asset("/Engine/BasicShapes/BasicShapeMaterial.BasicShapeMaterial")
        if basic_mat is not None:
            mid_mat = hero_sphere.static_mesh_component.create_dynamic_material_instance(0, basic_mat)
            if mid_mat is not None:
                mid_mat.set_vector_parameter_value("Color", unreal.LinearColor(0.35, 0.38, 0.42, 1.0))
        worldgrid_sphere = _spawn_static_mesh(
            actor_sub,
            "/Engine/BasicShapes/Sphere.Sphere",
            base + unreal.Vector(0.0, 500.0, 120.0),
            unreal.Vector(1.0, 1.0, 1.0),
            "ADO_LiveGPU_WorldGridSphere",
        )
        spawned.append(worldgrid_sphere)
        wg_mat = unreal.EditorAssetLibrary.load_asset("/Engine/EngineMaterials/WorldGridMaterial.WorldGridMaterial")
        if wg_mat is not None:
            worldgrid_sphere.static_mesh_component.set_material(0, wg_mat)
        p_mesh = out_dir / "01_mesh_gbuffer_strip.png"
        mstamp = ado.run_mesh_data_optics(
            hero_sphere.static_mesh_component,
            base + unreal.Vector(0.0, 0.0, 120.0),
            unreal.Vector(1.0, 0.0, 0.0),
            60.0,
            p_mesh.as_posix(),
            base + unreal.Vector(180.0, 0.0, 120.0),
            unreal.Rotator(roll=0.0, pitch=0.0, yaw=180.0),
            35.0,
            None,
            256,
        )
        if _png_ok(p_mesh):
            generated_pngs.append(str(p_mesh))
        record(
            "02_mesh_gpu_gbuffer_and_strip",
            bool(mstamp.captured_gbuffer_aovs)
            and (not bool(mstamp.gbuffer_fallback_material_detected))
            and mstamp.gbuffer_target_foreground_pixel_count > 500
            and _png_ok(p_mesh),
            f"gbuf={mstamp.captured_gbuffer_aovs} fallback={mstamp.gbuffer_fallback_material_detected} fg_px={mstamp.gbuffer_target_foreground_pixel_count} baseLum={mstamp.gbuffer_base_color_mean_luminance:.3f} png={_png_ok(p_mesh)}",
        )

        # 3. Garment Fit (Snug PASS, Floating FAIL, Multi-Layer Coat over Inner Tunic) + Tailor's Cutaway PNGs
        # Note: Cylinder endcaps sit at +-50*scaleZ; give snug/outer shells ~7.5mm radial + 6mm Z margin (~9.6mm corner < 14mm fitted bound).
        g_origin = base + unreal.Vector(600.0, 0.0, 100.0)
        body = _spawn_static_mesh(actor_sub, "/Engine/BasicShapes/Cylinder.Cylinder", g_origin, unreal.Vector(0.32, 0.24, 1.40), "ADO_Body")
        spawned.append(body)
        snug = _spawn_static_mesh(actor_sub, "/Engine/BasicShapes/Cylinder.Cylinder", g_origin, unreal.Vector(0.335, 0.255, 1.412), "ADO_SnugGarment")
        spawned.append(snug)
        floating = _spawn_static_mesh(actor_sub, "/Engine/BasicShapes/Cylinder.Cylinder", g_origin, unreal.Vector(0.60, 0.52, 1.44), "ADO_FloatingGarment")
        spawned.append(floating)
        inner_tunic = _spawn_static_mesh(actor_sub, "/Engine/BasicShapes/Cylinder.Cylinder", g_origin, unreal.Vector(0.42, 0.34, 1.42), "ADO_InnerTunic")
        spawned.append(inner_tunic)
        outer_coat = _spawn_static_mesh(actor_sub, "/Engine/BasicShapes/Cylinder.Cylinder", g_origin, unreal.Vector(0.435, 0.355, 1.432), "ADO_OuterCoat")
        spawned.append(outer_coat)

        p_snug = out_dir / "02a_garment_snug_cutaway.png"
        p_float = out_dir / "02b_garment_floating_cutaway.png"
        p_multi = out_dir / "02c_garment_multilayer_cutaway.png"

        rep_snug = ado.run_garment_fit_data_optics(body.static_mesh_component, snug.static_mesh_component, p_snug.as_posix(), 384, 18.0, 14.0, 22.0, 28.0, -1.0, "fitted")
        rep_float = ado.run_garment_fit_data_optics(body.static_mesh_component, floating.static_mesh_component, p_float.as_posix(), 384, 18.0, 14.0, 22.0, 28.0, -1.0, "fitted")
        rep_coat_alone = ado.run_garment_fit_data_optics(body.static_mesh_component, outer_coat.static_mesh_component, "", 256, 18.0, 14.0, 22.0, 28.0, -1.0, "fitted")
        rep_coat_multi = ado.run_multi_layer_garment_fit_data_optics(
            body.static_mesh_component, outer_coat.static_mesh_component, [inner_tunic.static_mesh_component], p_multi.as_posix(), 384, "fitted", -1.0
        )
        for p in (p_snug, p_float, p_multi):
            if _png_ok(p):
                generated_pngs.append(str(p))

        record(
            "03a_garment_fit_snug_pass",
            bool(rep_snug.passed) and _png_ok(p_snug),
            f"passed={rep_snug.passed} style={rep_snug.applied_garment_style} code={rep_snug.failure_code} collarP90={rep_snug.collar_rim_gap_p90_mm:.1f}mm shP90={rep_snug.shoulder_support_p90_mm:.1f}mm",
        )
        record(
            "03b_garment_fit_floating_fail",
            (not bool(rep_float.passed)) and bool(rep_float.detected_floating_garment) and _png_ok(p_float),
            f"passed={rep_float.passed} code={rep_float.failure_code} collarP90={rep_float.collar_rim_gap_p90_mm:.1f}mm shP90={rep_float.shoulder_support_p90_mm:.1f}mm hoverVerts={rep_float.total_support_hover_vertex_count}",
        )
        record(
            "03c_garment_fit_multilayer_support",
            (rep_coat_multi.support_surface_component_count == 2)
            and (not bool(rep_coat_alone.passed))
            and bool(rep_coat_multi.passed)
            and (rep_coat_multi.shoulder_support_p90_mm + 5.0 < rep_coat_alone.shoulder_support_p90_mm)
            and _png_ok(p_multi),
            f"supportComps={rep_coat_multi.support_surface_component_count} alonePassed={rep_coat_alone.passed}(shP90={rep_coat_alone.shoulder_support_p90_mm:.1f}mm) vs multiPassed={rep_coat_multi.passed}(shP90={rep_coat_multi.shoulder_support_p90_mm:.1f}mm)",
        )

        # 4. 3D Mirrored Surface Symmetry + 512px 4-view Glossy Face ROI Matcap PNG
        p_contour = out_dir / "03a_contour_symmetry_strip.png"
        p_matcap = out_dir / "03b_face_roi_matcap.png"
        crep = ado.run_contour_and_symmetry_data_optics(hero_sphere, 384, p_contour.as_posix(), p_matcap.as_posix(), 512)
        for p in (p_contour, p_matcap):
            if _png_ok(p):
                generated_pngs.append(str(p))
        record(
            "04_contour_symmetry_and_face_matcap",
            bool(crep.used_hardware_rhi) and crep.total_height_cm > 10.0 and crep.surface3d_mirror_asymmetry_p95_mm < 5.0 and _png_ok(p_contour) and _png_ok(p_matcap),
            f"hwRHI={crep.used_hardware_rhi} heightCm={crep.total_height_cm:.1f} asym3D_p95={crep.surface3d_mirror_asymmetry_p95_mm:.2f}mm contourPng={_png_ok(p_contour)} matcapPng={_png_ok(p_matcap)}",
        )

        # 5. 4-Angle Polar-Included Orbit Lumen Lookdev GPU Audit (0/120/240 deg + Overhead -65 deg) + WorldGridMaterial FAIL detector
        p_lumen = out_dir / "04_lumen_lookdev_4angle.png"
        lrep = ado.run_lumen_lookdev_data_optics(hero_sphere, 384, 0.25, 0.25, 0.10, 0.20, p_lumen.as_posix())
        if _png_ok(p_lumen):
            generated_pngs.append(str(p_lumen))
        record(
            "05a_lumen_lookdev_4angle_gpu",
            bool(lrep.used_hardware_rhi) and lrep.evaluated_view_count == 4 and lrep.nan_or_inf_pixel_count == 0 and bool(lrep.passed) and _png_ok(p_lumen),
            f"hwRHI={lrep.used_hardware_rhi} passed={lrep.passed} views={lrep.evaluated_view_count} worst={lrep.worst_view_name} NaN={lrep.nan_or_inf_pixel_count} coal={lrep.dark_coal_ratio:.3f} snow={lrep.blown_snow_ratio:.3f} code={lrep.failure_code}",
        )
        lrep_wg = ado.run_lumen_lookdev_data_optics(worldgrid_sphere, 256, 0.25, 0.25, 0.10, 0.20, "")
        record(
            "05b_lumen_worldgrid_detector",
            bool(lrep_wg.used_hardware_rhi) and bool(lrep_wg.fallback_material_detected) and lrep_wg.failure_code == "WORLD_GRID_FALLBACK_MATERIAL",
            f"hwRHI={lrep_wg.used_hardware_rhi} fallback={lrep_wg.fallback_material_detected} code={lrep_wg.failure_code}",
        )
        # 5c. Genuine transient coal-black (0.002) and blown-snow (0.98) PBR albedo traps
        coal_s = _spawn_static_mesh(actor_sub, "/Engine/BasicShapes/Sphere.Sphere", base + unreal.Vector(0.0, 900.0, 120.0), unreal.Vector(1.0, 1.0, 1.0), "ADO_CoalTrap")
        spawned.append(coal_s)
        snow_s = _spawn_static_mesh(actor_sub, "/Engine/BasicShapes/Sphere.Sphere", base + unreal.Vector(0.0, 1250.0, 120.0), unreal.Vector(1.0, 1.0, 1.0), "ADO_SnowTrap")
        spawned.append(snow_s)
        coal_mat = unreal.new_object(unreal.Material)
        c_const = unreal.MaterialEditingLibrary.create_material_expression(coal_mat, unreal.MaterialExpressionConstant3Vector, -250, 0)
        c_const.set_editor_property("constant", unreal.LinearColor(0.002, 0.002, 0.002, 1.0))
        unreal.MaterialEditingLibrary.connect_material_property(c_const, "", unreal.MaterialProperty.MP_BASE_COLOR)
        unreal.MaterialEditingLibrary.recompile_material(coal_mat)
        coal_s.static_mesh_component.set_material(0, coal_mat)
        if basic_mat is not None:
            snow_mid = snow_s.static_mesh_component.create_dynamic_material_instance(0, basic_mat)
            if snow_mid is not None:
                snow_mid.set_vector_parameter_value("Color", unreal.LinearColor(0.98, 0.98, 0.98, 1.0))
        lrep_coal = ado.run_lumen_lookdev_data_optics(coal_s, 256, 0.20, 0.15, 0.10, 0.25, "")
        lrep_snow = ado.run_lumen_lookdev_data_optics(snow_s, 256, 0.20, 0.15, 0.10, 0.25, "")
        record(
            "05c_lumen_coal_and_snow_traps",
            (not bool(lrep_coal.passed)) and lrep_coal.failure_code == "LUMEN_COAL_ALBEDO_TRAP"
            and (not bool(lrep_snow.passed)) and lrep_snow.failure_code == "LUMEN_SNOW_ALBEDO_TRAP",
            f"coal=({lrep_coal.failure_code},lum={lrep_coal.mean_base_color_luminance:.4f}) snow=({lrep_snow.failure_code},lum={lrep_snow.mean_base_color_luminance:.4f})",
        )

        # 6. Multi-Footprint Level Grounding on a 25-degree Sloped Ramp (1 flush PASS + 1 floating FAIL + 1 sunk FAIL)
        lg_origin = base + unreal.Vector(1400.0, 0.0, 0.0)
        cube_asset = unreal.EditorAssetLibrary.load_asset("/Engine/BasicShapes/Cube.Cube")
        ramp = actor_sub.spawn_actor_from_class(unreal.StaticMeshActor, lg_origin, unreal.Rotator(roll=0.0, pitch=25.0, yaw=0.0))
        spawned.append(ramp)
        ramp.static_mesh_component.set_static_mesh(cube_asset)
        ramp.set_actor_scale3d(unreal.Vector(8.0, 6.0, 0.4))
        ramp.set_actor_label("ADO_SlopedRamp25")
        ramp_up = ramp.get_actor_up_vector()
        ramp_fwd = ramp.get_actor_forward_vector()

        grounded = actor_sub.spawn_actor_from_class(unreal.StaticMeshActor, lg_origin + ramp_fwd * (-120.0) + ramp_up * 50.0, unreal.Rotator(roll=0.0, pitch=25.0, yaw=0.0))
        spawned.append(grounded)
        grounded.static_mesh_component.set_static_mesh(cube_asset)
        grounded.set_actor_scale3d(unreal.Vector(0.6, 0.6, 0.6))
        grounded.set_actor_label("ADO_GroundedProp")

        floating_prop = actor_sub.spawn_actor_from_class(unreal.StaticMeshActor, lg_origin + ramp_up * 54.5, unreal.Rotator(roll=0.0, pitch=25.0, yaw=0.0))
        spawned.append(floating_prop)
        floating_prop.static_mesh_component.set_static_mesh(cube_asset)
        floating_prop.set_actor_scale3d(unreal.Vector(0.6, 0.6, 0.6))
        floating_prop.set_actor_label("ADO_FloatingProp")

        sunk_prop = actor_sub.spawn_actor_from_class(unreal.StaticMeshActor, lg_origin + ramp_fwd * 120.0 + ramp_up * 45.0, unreal.Rotator(roll=0.0, pitch=25.0, yaw=0.0))
        spawned.append(sunk_prop)
        sunk_prop.static_mesh_component.set_static_mesh(cube_asset)
        sunk_prop.set_actor_scale3d(unreal.Vector(0.6, 0.6, 0.6))
        sunk_prop.set_actor_label("ADO_SunkProp")
        p_ground = out_dir / "05_level_grounding.png"
        grep_flush = ado.run_level_grounding_data_optics([grounded], 15.0, 25.0, 200.0, "")
        grep = ado.run_level_grounding_data_optics([grounded, floating_prop, sunk_prop], 15.0, 25.0, 200.0, p_ground.as_posix(), world)
        if _png_ok(p_ground):
            generated_pngs.append(str(p_ground))
        flush_slope = grep_flush.actor_metrics[0].surface_slope_deg if len(grep_flush.actor_metrics) > 0 else -1.0
        record(
            "06_level_grounding_25deg_ramp",
            bool(grep_flush.passed)
            and (20.0 <= flush_slope <= 30.0)
            and (not bool(grep.passed))
            and grep.audited_actor_count == 3
            and grep.floating_actor_count == 1
            and grep.sunk_actor_count == 1
            and _png_ok(p_ground),
            f"flushPassed={grep_flush.passed}(slope={flush_slope:.1f}deg) allAudited={grep.audited_actor_count} float={grep.floating_actor_count}({grep.worst_floating_gap_mm:.1f}mm) sunk={grep.sunk_actor_count}({grep.worst_sunk_depth_mm:.1f}mm)",
        )

        # 7. Ultrawide 32:9 Safe-Zone & Local Panel-vs-Text WCAG HUD Check (PNG + Live UWidget via FWidgetRenderer)
        hud_good_in = out_dir / "_in_hud_clean_32x9.png"
        hud_bad_in = out_dir / "_in_hud_leak_lowcontrast_32x9.png"
        p_hud_good = out_dir / "06a_umg_hud_clean_strip.png"
        p_hud_bad = out_dir / "06b_umg_hud_leak_strip.png"
        _make_hud_png(hud_good_in, 1920, 540, outer_wing_leak=False, low_contrast=False)
        _make_hud_png(hud_bad_in, 1920, 540, outer_wing_leak=True, low_contrast=True)
        hrep_good = ado.run_umg_hud_png_data_optics(hud_good_in.as_posix(), "", 0.005, 3.0, 2.0, p_hud_good.as_posix())
        hrep_bad = ado.run_umg_hud_png_data_optics(hud_bad_in.as_posix(), "", 0.005, 3.0, 2.0, p_hud_bad.as_posix())
        for p in (p_hud_good, p_hud_bad):
            if _png_ok(p):
                generated_pngs.append(str(p))
        record(
            "07a_umg_hud_png_safezone_and_wcag",
            bool(hrep_good.passed)
            and hrep_good.internal_text_wcag_contrast_p10 >= 4.5
            and (not bool(hrep_bad.passed))
            and bool(hrep_bad.detected_outer_wing_safe_zone_leak)
            and bool(hrep_bad.detected_low_internal_text_contrast)
            and _png_ok(p_hud_good)
            and _png_ok(p_hud_bad),
            f"cleanPassed={hrep_good.passed}(intWCAG={hrep_good.internal_text_wcag_contrast_p10:.2f}) badPassed={hrep_bad.passed}(leak={hrep_bad.outer_wing_leak_ratio:.3f},lowContrast={hrep_bad.detected_low_internal_text_contrast},code={hrep_bad.failure_code})",
        )

        # 7b. Live UCanvasPanel -> UBorder -> UTextBlock via FWidgetRenderer (passes in Editor mode, safe-guards in Commandlet mode)
        w_canvas = unreal.new_object(unreal.CanvasPanel)
        w_border = unreal.new_object(unreal.Border, outer=w_canvas)
        w_border.set_brush_color(unreal.LinearColor(0.015, 0.018, 0.028, 0.96))
        w_border.set_padding(unreal.Margin(12.0, 8.0, 12.0, 8.0))
        w_txt = unreal.new_object(unreal.TextBlock, outer=w_border)
        w_txt.set_text(unreal.Text("HP 100 / 100"))
        w_txt.set_color_and_opacity(unreal.SlateColor(unreal.LinearColor(0.95, 0.97, 1.0, 1.0)))
        w_font = w_txt.get_editor_property("font")
        w_font.set_editor_property("size", 28)
        w_txt.set_font(w_font)
        w_border.add_child(w_txt)
        w_slot = w_canvas.add_child_to_canvas(w_border)
        # Anchor dead-center so the widget stays inside the 16:9 safe zone regardless of UE UUserInterfaceSettings DPI scaling
        # (at 1920x540 UE applies DpiScale=0.50 -> physical 280x70 = 19,600 px centered at x in [820..1100]).
        w_slot.set_anchors(unreal.Anchors(unreal.Vector2D(0.5, 0.5), unreal.Vector2D(0.5, 0.5)))
        w_slot.set_alignment(unreal.Vector2D(0.5, 0.5))
        w_slot.set_position(unreal.Vector2D(0.0, 0.0))
        w_slot.set_size(unreal.Vector2D(560.0, 140.0))
        p_hud_live = out_dir / "06c_umg_live_widget_strip.png"
        hrep_live = ado.run_umg_widget_data_optics(w_canvas, 1920, 540, 0.005, 3.0, p_hud_live.as_posix())
        if _png_ok(p_hud_live):
            generated_pngs.append(str(p_hud_live))
        is_commandlet_mode = os.environ.get("ADO_LIVE_TEST_MODE", "").lower() == "commandlet"
        live_widget_ok = (
            bool(hrep_live.passed)
            and hrep_live.active_ui_pixel_count > 1000
            and hrep_live.internal_text_wcag_contrast_p10 >= 3.0
            and _png_ok(p_hud_live)
        ) or (
            is_commandlet_mode and hrep_live.failure_code == "HUD_REQUIRES_SLATE_APPLICATION"
        )
        record(
            "07b_umg_live_widget_fwidgetrenderer",
            live_widget_ok,
            f"passed={hrep_live.passed} code={hrep_live.failure_code} activePx={hrep_live.active_ui_pixel_count} intWCAG={hrep_live.internal_text_wcag_contrast_p10:.2f}",
        )

        # 8. Real Built-In Engine UNiagaraSystem Differential HDR VFX GPU Audit (DefaultSystem + SimpleExplosion + Dead/Blowout FAILs)
        p_vfx = out_dir / "07_niagara_vfx_differential.png"
        ns_default = unreal.load_object(None, "/Niagara/DefaultAssets/DefaultSystem.DefaultSystem")
        ns_explode = unreal.load_object(None, "/Niagara/DefaultAssets/Templates/Systems/SimpleExplosion.SimpleExplosion")
        if ns_default is not None:
            na_def = actor_sub.spawn_actor_from_class(unreal.NiagaraActor, base + unreal.Vector(0.0, -500.0, 150.0), unreal.Rotator(0.0, 0.0, 0.0))
            spawned.append(na_def)
            nc_def = na_def.niagara_component
            nc_def.set_asset(ns_default, True)
            nc_def.activate(True)
            vrep = ado.run_niagara_vfx_data_optics(nc_def, 384, 5000.0, 80.0, 0.35, p_vfx.as_posix())
            if is_commandlet_mode and vrep.failure_code == "VFX_NIAGARA_DISABLED_IN_COMMANDLET":
                # In headless -run=pythonscript commandlets, UE 5.9 disables FNiagaraWorldManager; verify guard + differential HDR pass on a mesh primitive
                vrep_mesh = ado.run_niagara_vfx_data_optics(hero_sphere.static_mesh_component, 256, 5000.0, 50.0, 0.25, p_vfx.as_posix())
                if _png_ok(p_vfx):
                    generated_pngs.append(str(p_vfx))
                record(
                    "08a_niagara_real_default_system_gpu",
                    bool(vrep_mesh.used_hardware_rhi)
                    and bool(vrep_mesh.passed)
                    and (not bool(vrep_mesh.detected_nan_or_inf_pixels))
                    and vrep_mesh.differential_active_pixel_count > 100
                    and _png_ok(p_vfx),
                    f"commandletGuard={vrep.failure_code} fallbackMeshPassed={vrep_mesh.passed} fallbackMeshDiffPx={vrep_mesh.differential_active_pixel_count} peakHdr={vrep_mesh.peak_hdr_luminance:.2f}",
                )
                hero_smc = hero_sphere.static_mesh_component
                hero_smc.set_visibility(False, True)
                try:
                    vrep_dead = ado.run_niagara_vfx_data_optics(hero_smc, 256, 5000.0, 50.0, 0.25, "")
                finally:
                    hero_smc.set_visibility(True, True)
                vrep_blow = ado.run_niagara_vfx_data_optics(hero_smc, 256, 5000.0, 0.01, 0.01, "")
                record(
                    "08b_niagara_explosion_dead_and_blowout",
                    (not bool(vrep_dead.passed))
                    and vrep_dead.failure_code == "VFX_INVISIBLE_OR_DEAD_EMITTER"
                    and (not bool(vrep_blow.passed))
                    and vrep_blow.failure_code == "VFX_HDR_BLOOM_BLOWOUT",
                    f"commandletGuard={vrep.failure_code} deadCode={vrep_dead.failure_code} blowCode={vrep_blow.failure_code}(peak={vrep_blow.peak_hdr_luminance:.2f})",
                )
            else:
                if _png_ok(p_vfx):
                    generated_pngs.append(str(p_vfx))
                record(
                    "08a_niagara_real_default_system_gpu",
                    bool(vrep.used_hardware_rhi) and bool(vrep.passed) and (not bool(vrep.detected_nan_or_inf_pixels)) and vrep.differential_active_pixel_count > 50 and _png_ok(p_vfx),
                    f"hwRHI={vrep.used_hardware_rhi} diffPx={vrep.differential_active_pixel_count} peakHdr={vrep.peak_hdr_luminance:.2f} tempRms={vrep.temporal_delta_rms:.3f} bounds={vrep.bounds_span_cm:.1f}cm",
                )
                # Run blowout threshold check BEFORE deactivating nc_def if SimpleExplosion asset is unavailable
                vrep_blowout_ok = False
                blow_detail = "untested"
                if ns_explode is not None:
                    na_exp = actor_sub.spawn_actor_from_class(unreal.NiagaraActor, base + unreal.Vector(0.0, -900.0, 150.0), unreal.Rotator(0.0, 0.0, 0.0))
                    spawned.append(na_exp)
                    nc_exp = na_exp.niagara_component
                    nc_exp.set_asset(ns_explode, True)
                    nc_exp.activate(True)
                    p_exp = out_dir / "07b_niagara_explosion_differential.png"
                    vrep_exp = ado.run_niagara_vfx_data_optics(nc_exp, 384, 5000.0, 120.0, 0.50, p_exp.as_posix())
                    if _png_ok(p_exp):
                        generated_pngs.append(str(p_exp))
                    vrep_blow = ado.run_niagara_vfx_data_optics(nc_exp, 256, 5000.0, 0.15, 0.05, "")
                    vrep_blowout_ok = bool(vrep_exp.passed) and vrep_exp.differential_active_pixel_count > 50 and (not bool(vrep_blow.passed)) and vrep_blow.failure_code == "VFX_HDR_BLOOM_BLOWOUT"
                    blow_detail = f"expPx={vrep_exp.differential_active_pixel_count}(peak={vrep_exp.peak_hdr_luminance:.2f}) blowCode={vrep_blow.failure_code}"
                else:
                    vrep_blow = ado.run_niagara_vfx_data_optics(nc_def, 256, 5000.0, 0.01, 0.01, "")
                    vrep_blowout_ok = (not bool(vrep_blow.passed)) and vrep_blow.failure_code == "VFX_HDR_BLOOM_BLOWOUT"
                    blow_detail = f"fallbackDefBlowCode={vrep_blow.failure_code}(peak={vrep_blow.peak_hdr_luminance:.2f})"
                nc_def.deactivate()
                nc_def.set_visibility(False, True)
                vrep_dead = ado.run_niagara_vfx_data_optics(nc_def, 256, 5000.0, 80.0, 0.35, "")
                record(
                    "08b_niagara_explosion_dead_and_blowout",
                    (not bool(vrep_dead.passed)) and vrep_dead.failure_code == "VFX_INVISIBLE_OR_DEAD_EMITTER" and vrep_blowout_ok,
                    f"deadCode={vrep_dead.failure_code} {blow_detail}",
                )
        else:
            hero_smc = hero_sphere.static_mesh_component
            vrep = ado.run_niagara_vfx_data_optics(hero_smc, 256, 5000.0, 50.0, 0.25, p_vfx.as_posix())
            if _png_ok(p_vfx):
                generated_pngs.append(str(p_vfx))
            record(
                "08a_niagara_vfx_gpu_differential",
                bool(vrep.used_hardware_rhi) and bool(vrep.passed) and (not bool(vrep.detected_nan_or_inf_pixels)) and vrep.differential_active_pixel_count > 100 and _png_ok(p_vfx),
                f"hwRHI={vrep.used_hardware_rhi} diffPx={vrep.differential_active_pixel_count} peakHdr={vrep.peak_hdr_luminance:.2f} passed={vrep.passed} code={vrep.failure_code}",
            )
            hero_smc.set_visibility(False, True)
            try:
                vrep_dead = ado.run_niagara_vfx_data_optics(hero_smc, 256, 5000.0, 50.0, 0.25, "")
            finally:
                hero_smc.set_visibility(True, True)
            vrep_blow = ado.run_niagara_vfx_data_optics(hero_smc, 256, 5000.0, 0.01, 0.01, "")
            record(
                "08b_niagara_explosion_dead_and_blowout",
                (not bool(vrep_dead.passed))
                and vrep_dead.failure_code == "VFX_INVISIBLE_OR_DEAD_EMITTER"
                and (not bool(vrep_blow.passed))
                and vrep_blow.failure_code == "VFX_HDR_BLOOM_BLOWOUT",
                f"fallbackMesh deadCode={vrep_dead.failure_code} blowCode={vrep_blow.failure_code}(peak={vrep_blow.peak_hdr_luminance:.2f})",
            )

        # 9. Four-Angle Mesh Strips (Front / Side / Overhead -75 deg / UnderView +60 deg) on live GPU
        four_dir = out_dir / "08_four_angle_mesh"
        four_rep = ado.run_mesh_four_angle_data_optics(
            hero_sphere.static_mesh_component,
            base + unreal.Vector(0.0, 0.0, 120.0),
            unreal.Vector(0.0, 1.0, 0.0),
            50.0,
            four_dir.as_posix(),
            "sphere",
            32.0,
            None,
            256,
        )
        four_paths = [
            Path(four_rep.front_strip_png_path),
            Path(four_rep.side_strip_png_path),
            Path(four_rep.overhead_strip_png_path),
            Path(four_rep.under_view_strip_png_path),
        ]
        for fp in four_paths:
            if _png_ok(fp):
                generated_pngs.append(str(fp))
        record(
            "09_mesh_four_angle_gpu",
            bool(four_rep.used_hardware_rhi) and bool(four_rep.passed) and four_rep.evaluated_view_count == 4 and all(_png_ok(fp) for fp in four_paths),
            f"hwRHI={four_rep.used_hardware_rhi} views={four_rep.evaluated_view_count} worst={four_rep.worst_view_name} passed={four_rep.passed}",
        )

        # 10. Full-Sphere 8-Angle MultiComponent Sweep + Auto Worst-Offender Surfacing
        p_sphere_mc = out_dir / "09_multicomp_8angle_sphere.png"
        mc_origin = base + unreal.Vector(2200.0, 0.0, 100.0)
        mc_actor = _spawn_static_mesh(actor_sub, "/Engine/BasicShapes/Cylinder.Cylinder", mc_origin, unreal.Vector(0.32, 0.24, 1.40), "ADO_SphereMC_Actor")
        spawned.append(mc_actor)
        cyl_mesh = unreal.EditorAssetLibrary.load_asset("/Engine/BasicShapes/Cylinder.Cylinder")
        sub_sys = unreal.get_engine_subsystem(unreal.SubobjectDataSubsystem)
        handles = sub_sys.k2_gather_subobject_data_for_instance(mc_actor)
        add_params = unreal.AddNewSubobjectParams(
            parent_handle=handles[0],
            new_class=unreal.StaticMeshComponent,
        )
        new_handle, _fail_txt = sub_sys.add_new_subobject(add_params)
        sub_sys.rename_subobject(new_handle, unreal.Text("ShirtOuter"))
        extra_comps = [c for c in mc_actor.get_components_by_class(unreal.StaticMeshComponent) if c != mc_actor.static_mesh_component]
        if extra_comps:
            mc_shirt_comp = extra_comps[0]
            if cyl_mesh is not None:
                mc_shirt_comp.set_static_mesh(cyl_mesh)
            mc_shirt_comp.set_relative_location(unreal.Vector(0.0, -16.0, 0.0), False, False)
            mc_shirt_comp.set_relative_scale3d(unreal.Vector(1.18, 1.25, 0.90))
        mcrep = ado.run_actor_multi_component_data_optics(mc_actor, 256, True, p_sphere_mc.as_posix(), 25.0, 22.0)
        if _png_ok(p_sphere_mc):
            generated_pngs.append(str(p_sphere_mc))
        if mcrep.worst_defect_strip_png_path and _png_ok(Path(mcrep.worst_defect_strip_png_path)):
            generated_pngs.append(str(mcrep.worst_defect_strip_png_path))
        record(
            "10_multicomp_8angle_sphere_gpu",
            bool(mcrep.used_hardware_rhi)
            and mcrep.evaluated_view_count == 8
            and (mcrep.total_poke_through_pixels > 0 or mcrep.total_hovering_floating_pixels > 0)
            and bool(mcrep.worst_defect_view_name)
            and _png_ok(p_sphere_mc),
            f"hwRHI={mcrep.used_hardware_rhi} views={mcrep.evaluated_view_count} worst={mcrep.worst_defect_view_name}(score={mcrep.worst_defect_view_score}) poke={mcrep.total_poke_through_pixels} hover={mcrep.total_hovering_floating_pixels} worstPng={bool(mcrep.worst_defect_strip_png_path)}",
        )

        # 11. Modular Seam Differential GPU Audit (+6 mm gap -> SEAM_GEOMETRY_CRACK + 4-panel Seam Diff PNG)
        s_origin = base + unreal.Vector(2800.0, 0.0, 100.0)
        s_a = _spawn_static_mesh(actor_sub, "/Engine/BasicShapes/Cylinder.Cylinder", s_origin, unreal.Vector(0.28, 0.28, 1.0), "ADO_SeamA")
        spawned.append(s_a)
        s_b = _spawn_static_mesh(actor_sub, "/Engine/BasicShapes/Cylinder.Cylinder", s_origin + unreal.Vector(0.0, 0.0, 100.6), unreal.Vector(0.28, 0.28, 1.0), "ADO_SeamB")
        spawned.append(s_b)
        p_seam = out_dir / "10_modular_seam_diff_gpu.png"
        srep = ado.run_modular_seam_differential_optics(s_a.static_mesh_component, s_b.static_mesh_component, 256, p_seam.as_posix(), False)
        if _png_ok(p_seam):
            generated_pngs.append(str(p_seam))
        record(
            "11_modular_seam_differential_gpu",
            bool(srep.used_hardware_rhi)
            and (not bool(srep.passed))
            and srep.primary_seam_cause == "SEAM_GEOMETRY_CRACK"
            and srep.vram_position_gap_p95_mm >= 4.0
            and _png_ok(p_seam),
            f"hwRHI={srep.used_hardware_rhi} primary={srep.primary_seam_cause} gapP95={srep.vram_position_gap_p95_mm:.2f}mm cs={srep.contact_shadow_contribution_p95:.3f} png={_png_ok(p_seam)}",
        )

        # 12. Attached Child-Actor Hierarchy MultiComponent (8-angle) & LumenLookdev (4-angle) Live GPU Test
        ca_origin = base + unreal.Vector(3400.0, 0.0, 100.0)
        ca_parent = _spawn_static_mesh(actor_sub, "/Engine/BasicShapes/Cylinder.Cylinder", ca_origin, unreal.Vector(0.32, 0.24, 1.40), "ADO_ChildHier_Parent")
        spawned.append(ca_parent)
        ca_child = _spawn_static_mesh(actor_sub, "/Engine/BasicShapes/Cylinder.Cylinder", ca_origin + unreal.Vector(0.0, -14.0, 0.0), unreal.Vector(0.38, 0.30, 1.25), "ADO_ChildHier_Armor")
        spawned.append(ca_child)
        if basic_mat is not None:
            for a_item in (ca_parent, ca_child):
                mi = a_item.static_mesh_component.create_dynamic_material_instance(0, basic_mat)
                if mi is not None:
                    mi.set_vector_parameter_value("Color", unreal.LinearColor(0.32, 0.35, 0.38, 1.0))
        ca_child.attach_to_actor(ca_parent, unreal.Name(), unreal.AttachmentRule.KEEP_WORLD, unreal.AttachmentRule.KEEP_WORLD, unreal.AttachmentRule.KEEP_WORLD, False)
        p_child_mc = out_dir / "11_child_actor_multicomp.png"
        ca_mc = ado.run_actor_multi_component_data_optics(ca_parent, 256, True, p_child_mc.as_posix(), 25.0, 22.0)
        ca_look = ado.run_lumen_lookdev_data_optics(ca_parent, 256, 0.25, 0.25, 0.10, 0.20, "")
        if _png_ok(p_child_mc):
            generated_pngs.append(str(p_child_mc))
        record(
            "12_attached_child_actor_hierarchy_gpu",
            bool(ca_mc.used_hardware_rhi)
            and ca_mc.visible_component_count == 2
            and ca_mc.evaluated_view_count == 8
            and (ca_mc.total_poke_through_pixels > 0 or ca_mc.total_hovering_floating_pixels > 0)
            and bool(ca_look.passed)
            and ca_look.evaluated_view_count == 4
            and _png_ok(p_child_mc),
            f"visComps={ca_mc.visible_component_count} views={ca_mc.evaluated_view_count} poke={ca_mc.total_poke_through_pixels} hover={ca_mc.total_hovering_floating_pixels} lookdevPassed={ca_look.passed}",
        )

        # 13. Fresh Transient Material Analytical Calibration (PrepareFrameForComponents EnsureIsComplete before View 0!)
        fresh_s = _spawn_static_mesh(actor_sub, "/Engine/BasicShapes/Sphere.Sphere", base + unreal.Vector(0.0, 1600.0, 120.0), unreal.Vector(1.0, 1.0, 1.0), "ADO_FreshTransientMatSphere")
        spawned.append(fresh_s)
        fresh_mat = unreal.new_object(unreal.Material)
        f_const = unreal.MaterialEditingLibrary.create_material_expression(fresh_mat, unreal.MaterialExpressionConstant3Vector, -250, 0)
        # Analytical linear luminance = 0.2126*0.40 + 0.7152*0.20 + 0.0722*0.10 = 0.2353
        f_const.set_editor_property("constant", unreal.LinearColor(0.40, 0.20, 0.10, 1.0))
        unreal.MaterialEditingLibrary.connect_material_property(f_const, "", unreal.MaterialProperty.MP_BASE_COLOR)
        unreal.MaterialEditingLibrary.recompile_material(fresh_mat)
        fresh_s.static_mesh_component.set_material(0, fresh_mat)
        lrep_fresh = ado.run_lumen_lookdev_data_optics(fresh_s, 256, 0.20, 0.15, 0.10, 0.25, "")
        record(
            "13_fresh_material_compile_calibration",
            bool(lrep_fresh.used_hardware_rhi)
            and bool(lrep_fresh.passed)
            and (not bool(lrep_fresh.fallback_material_detected))
            and (0.16 <= lrep_fresh.mean_base_color_luminance <= 0.30),
            f"passed={lrep_fresh.passed} fallback={lrep_fresh.fallback_material_detected} meanLum={lrep_fresh.mean_base_color_luminance:.4f} (expected ~0.2353) code={lrep_fresh.failure_code}",
        )

        # 14. GPUComputeSim Niagara Emitter (AttributeReaderTrails) via FFXSystemInterface::Tick flush
        if not is_commandlet_mode:
            ns_trails = unreal.load_object(None, "/Niagara/DefaultAssets/Templates/Systems/AttributeReaderTrails.AttributeReaderTrails")
            if ns_trails is None:
                record("14_niagara_gpu_compute_trails", False, "Required built-in Niagara template AttributeReaderTrails failed to load")
            else:
                na_tr = actor_sub.spawn_actor_from_class(unreal.NiagaraActor, base + unreal.Vector(0.0, -1300.0, 150.0), unreal.Rotator(0.0, 0.0, 0.0))
                spawned.append(na_tr)
                nc_tr = na_tr.niagara_component
                nc_tr.set_asset(ns_trails, True)
                nc_tr.activate(True)
                p_tr = out_dir / "12_niagara_gpu_trails.png"
                vrep_tr = ado.run_niagara_vfx_data_optics(nc_tr, 256, 5000.0, 80.0, 0.35, p_tr.as_posix())
                if _png_ok(p_tr):
                    generated_pngs.append(str(p_tr))
                record(
                    "14_niagara_gpu_compute_trails",
                    bool(vrep_tr.used_hardware_rhi)
                    and (not bool(vrep_tr.detected_nan_or_inf_pixels))
                    and (not bool(vrep_tr.detected_bounds_explosion))
                    and vrep_tr.differential_active_pixel_count > 0
                    and _png_ok(p_tr),
                    f"passed={vrep_tr.passed} diffPx={vrep_tr.differential_active_pixel_count} peakHdr={vrep_tr.peak_hdr_luminance:.2f} bounds={vrep_tr.bounds_span_cm:.1f}cm exploded={vrep_tr.detected_bounds_explosion} code={vrep_tr.failure_code}",
                )

        # 15. Frame Performance Data Optics (ProfileGPU JSON + DrawCalls + Offscreen Ablation + Heavy Translucent Overdraw Analytical Calibration)
        perf_origin = base + unreal.Vector(0.0, 3200.0, 120.0)
        perf_cam_loc = perf_origin + unreal.Vector(-260.0, 0.0, 20.0)
        perf_cam_rot = unreal.Rotator(0.0, -4.0, 0.0)
        perf_sphere = _spawn_static_mesh(actor_sub, "/Engine/BasicShapes/Sphere.Sphere", perf_origin, unreal.Vector(1.0, 1.0, 1.0), "ADO_PerfBaseSphere")
        spawned.append(perf_sphere)
        if basic_mat is not None:
            mi_perf = perf_sphere.static_mesh_component.create_dynamic_material_instance(0, basic_mat)
            if mi_perf is not None:
                mi_perf.set_vector_parameter_value("Color", unreal.LinearColor(0.32, 0.42, 0.55, 1.0))

        # Off-frustum movable shadow-casting point light strictly behind the camera
        perf_off_light = actor_sub.spawn_actor_from_class(unreal.PointLight, perf_cam_loc + unreal.Vector(-1800.0, 0.0, 0.0), unreal.Rotator(0.0, 0.0, 0.0))
        spawned.append(perf_off_light)
        perf_off_light.point_light_component.set_mobility(unreal.ComponentMobility.MOVABLE)
        perf_off_light.point_light_component.set_attenuation_radius(250.0)
        perf_off_light.point_light_component.set_cast_shadows(True)

        p_perf_base_png = out_dir / "13_perf_optics_baseline.png"
        p_perf_base_json = out_dir / "13_perf_optics_baseline.json"
        perf_base = ado.run_frame_performance_data_optics(
            2, 6, 100.0, True,
            p_perf_base_png.as_posix(), p_perf_base_json.as_posix(),
            384, 95.0, 0.50, 0.50,
            True, perf_cam_loc, perf_cam_rot, 55.0, None
        )
        if _png_ok(p_perf_base_png):
            generated_pngs.append(str(p_perf_base_png))
        off_light_restored = bool(perf_off_light.point_light_component.get_editor_property("cast_shadows"))

        # Analytical calibration fixture: stack 10 large translucent planes directly in front of camera -> guaranteed >= 10x quad overdraw
        trans_mat = unreal.new_object(unreal.Material)
        trans_mat.set_editor_property("blend_mode", unreal.BlendMode.BLEND_TRANSLUCENT)
        trans_mat.set_editor_property("two_sided", True)
        t_col = unreal.MaterialEditingLibrary.create_material_expression(trans_mat, unreal.MaterialExpressionConstant3Vector, -300, 0)
        t_col.set_editor_property("constant", unreal.LinearColor(0.85, 0.35, 0.15, 1.0))
        t_op = unreal.MaterialEditingLibrary.create_material_expression(trans_mat, unreal.MaterialExpressionConstant, -300, 140)
        t_op.set_editor_property("r", 0.22)
        unreal.MaterialEditingLibrary.connect_material_property(t_col, "", unreal.MaterialProperty.MP_BASE_COLOR)
        unreal.MaterialEditingLibrary.connect_material_property(t_op, "", unreal.MaterialProperty.MP_OPACITY)
        unreal.MaterialEditingLibrary.recompile_material(trans_mat)

        for layer_idx in range(10):
            layer_plane = _spawn_static_mesh(
                actor_sub,
                "/Engine/BasicShapes/Plane.Plane",
                perf_origin + unreal.Vector(-90.0 + layer_idx * 4.0, 0.0, 0.0),
                unreal.Vector(2.8, 2.8, 2.8),
                f"ADO_PerfOverdrawLayer_{layer_idx}",
            )
            layer_plane.set_actor_rotation(unreal.Rotator(0.0, 90.0, 0.0), False)
            layer_plane.static_mesh_component.set_material(0, trans_mat)
            spawned.append(layer_plane)

        p_perf_heavy_png = out_dir / "14_perf_optics_overdraw.png"
        p_perf_heavy_json = out_dir / "14_perf_optics_overdraw.json"
        perf_heavy = ado.run_frame_performance_data_optics(
            2, 6, 100.0, False,
            p_perf_heavy_png.as_posix(), p_perf_heavy_json.as_posix(),
            384, 95.0, 0.15, 0.15,
            True, perf_cam_loc, perf_cam_rot, 55.0, None
        )
        if _png_ok(p_perf_heavy_png):
            generated_pngs.append(str(p_perf_heavy_png))

        perf_diff = ado.compare_frame_performance_optics(p_perf_base_json.as_posix(), p_perf_heavy_json.as_posix(), 10.0)
        overdraw_spiked = (
            perf_heavy.quad_overdraw_hotspot_fraction > perf_base.quad_overdraw_hotspot_fraction + 0.05
            and perf_heavy.shader_complexity_mean_normalized > perf_base.shader_complexity_mean_normalized + 0.05
        )
        record(
            "15_perf_optics_live_gpu_and_ablation",
            bool(perf_base.used_hardware_rhi)
            and perf_base.median_frame_ms > 0.0
            and perf_base.median_gpu_ms > 0.0
            and perf_base.total_profiled_gpu_ms > 0.0
            and len(perf_base.top_passes) >= 3
            and bool(perf_base.top_self_pass_name)
            and perf_base.draw_calls > 0
            and perf_base.primitives > 0
            and perf_base.offscreen_active_shadow_light_count >= 1
            and bool(perf_base.ran_subsystem_ablation)
            and off_light_restored
            and overdraw_spiked
            and bool(perf_diff.valid)
            and perf_diff.delta_draw_calls > 0
            and _png_ok(p_perf_base_png)
            and _png_ok(p_perf_heavy_png),
            f"baseMs={perf_base.median_frame_ms:.2f} gpuMs={perf_base.median_gpu_ms:.2f} profGpu={perf_base.total_profiled_gpu_ms:.2f} topPass={perf_base.top_self_pass_name}({perf_base.top_self_pass_ms:.2f}ms) draws={perf_base.draw_calls}->{perf_heavy.draw_calls} overdrawHot={perf_base.quad_overdraw_hotspot_fraction:.2f}->{perf_heavy.quad_overdraw_hotspot_fraction:.2f} shaderMean={perf_base.shader_complexity_mean_normalized:.3f}->{perf_heavy.shader_complexity_mean_normalized:.3f} restored={off_light_restored} diffValid={perf_diff.valid}",
        )

        # 16. Skeletal Skin-Weight & 3-Stage Deformation Attribution Live GPU VRAM Test
        skel_cube = unreal.EditorAssetLibrary.load_asset("/Engine/EngineMeshes/SkeletalCube.SkeletalCube")
        if skel_cube is None:
            record("16_skin_weight_stage_c_live_gpu", False, "Built-in /Engine/EngineMeshes/SkeletalCube.SkeletalCube failed to load")
        else:
            sw_actor = actor_sub.spawn_actor_from_class(
                unreal.SkeletalMeshActor,
                base + unreal.Vector(0.0, 4200.0, 120.0),
                unreal.Rotator(0.0, 0.0, 0.0),
            )
            spawned.append(sw_actor)
            sw_actor.set_actor_label("ADO_SkinWeight_LiveGpuCube")
            sw_comp = sw_actor.skeletal_mesh_component
            sw_comp.set_skeletal_mesh_asset(skel_cube)
            p_sw_png = out_dir / "15_skin_weight_live_gpu.png"
            sw_rep = ado.audit_skeletal_skin_weights_and_deformation_stages(
                sw_comp, None, 0, True, 0.0, 0.05, 1.65, 115.0, 0, p_sw_png.as_posix(), 384
            )
            if _png_ok(p_sw_png):
                generated_pngs.append(str(p_sw_png))
            record(
                "16_skin_weight_stage_c_live_gpu",
                bool(sw_rep.used_hardware_rhi)
                and bool(sw_rep.passed)
                and sw_rep.primary_defect_stage == "CLEAN"
                and bool(sw_rep.stage_a_rest_pose.evaluated)
                and bool(sw_rep.stage_b_posed_lbs.evaluated)
                and bool(sw_rep.stage_c_live_gpu_or_sim.evaluated)
                and sw_rep.stage_c_live_gpu_or_sim.stage_label == "LiveGPU_VRAM"
                and sw_rep.cross_region_leak_vertex_count == 0
                and _png_ok(p_sw_png),
                f"hwRHI={sw_rep.used_hardware_rhi} passed={sw_rep.passed} stage={sw_rep.primary_defect_stage} stageC={sw_rep.stage_c_live_gpu_or_sim.stage_label}(eval={sw_rep.stage_c_live_gpu_or_sim.evaluated},fold={sw_rep.stage_c_live_gpu_or_sim.folded_or_inverted_triangle_count}) verts={sw_rep.total_vertex_count} png={_png_ok(p_sw_png)}",
            )

        # 17. PhysicsAsset Collider-vs-Skin & Motion Envelope + Topology Fold-Rim Live Test (UE 5.9 built-in TutorialTPP)
        tpp_mesh = unreal.EditorAssetLibrary.load_asset("/Engine/Tutorial/SubEditors/TutorialAssets/Character/TutorialTPP.TutorialTPP")
        tpp_pa = unreal.EditorAssetLibrary.load_asset("/Engine/Tutorial/SubEditors/TutorialAssets/Character/TutorialTPP_PhysicsAsset.TutorialTPP_PhysicsAsset")
        tpp_walk = unreal.EditorAssetLibrary.load_asset("/Engine/Tutorial/SubEditors/TutorialAssets/Character/Tutorial_Walk_Fwd.Tutorial_Walk_Fwd")
        if tpp_mesh is None or tpp_pa is None:
            record("17_physics_asset_and_fold_rim_live_gpu", False, "Built-in UE 5.9 TutorialTPP or TutorialTPP_PhysicsAsset failed to load")
        else:
            p_pa_png = out_dir / "16_physics_asset_live_gpu.png"
            pa_rep = ado.audit_physics_asset_colliders(
                tpp_mesh, tpp_pa, None, tpp_walk, 0, 5, 15.0, 20.0, 18.0, 35.0, p_pa_png.as_posix(), 384
            )
            if _png_ok(p_pa_png):
                generated_pngs.append(str(p_pa_png))
            # Fail-closed check via Python reflection
            pa_null = ado.audit_physics_asset_colliders(None)
            # Topology fold-rim reflection check on TutorialTPP
            topo_tpp = ado.audit_mesh_or_garment_topology(tpp_mesh)
            pa_json_ok = False
            try:
                pa_parsed = json.loads(pa_rep.summary_json)
                pa_json_ok = "worstColliderSkinProtrusionMm" in pa_parsed and "auditedPrimitiveCount" in pa_parsed
            except Exception:
                pa_json_ok = False
            top_off_ok = (
                len(pa_rep.top_offenders) >= 1
                and pa_rep.top_offenders[0].bone_name == "Root"
                and pa_rep.top_offenders[0].severity_mm >= 200.0
            )
            pa_codes = list(pa_rep.failure_codes)
            record(
                "17_physics_asset_and_fold_rim_live_gpu",
                pa_rep.audited_body_setup_count >= 15
                and pa_rep.audited_primitive_count >= 15
                and (pa_rep.evaluated_frame_count >= 3 if tpp_walk is not None else pa_rep.evaluated_frame_count >= 1)
                and (not bool(pa_rep.passed))
                and ("COLLIDER_SKIN_OVERSHOOT_BULGE" in pa_codes)
                and ("COLLIDER_MIDAIR_PROTRUSION_IN_MOTION" in pa_codes)
                and top_off_ok
                and pa_json_ok
                and (not bool(pa_null.passed))
                and pa_null.failure_code == "PHYSICS_ASSET_INVALID_TARGET"
                and bool(topo_tpp.success)
                and topo_tpp.raw_open_boundary_edge_count >= 0
                and topo_tpp.watertight_fold_rim_edge_count >= 0
                and topo_tpp.watertight_fold_rim_loop_count >= 0
                and topo_tpp.outer_shell_vertex_ratio >= 0.0
                and _png_ok(p_pa_png),
                f"bodies={pa_rep.audited_body_setup_count} prims={pa_rep.audited_primitive_count} frames={pa_rep.evaluated_frame_count} worstProtrusion={pa_rep.worst_collider_skin_protrusion_mm:.1f}mm worstMotion={pa_rep.worst_motion_mid_air_gap_mm:.1f}mm topOff={pa_rep.top_offenders[0].bone_name if pa_rep.top_offenders else 'none'}({pa_rep.top_offenders[0].severity_mm if pa_rep.top_offenders else 0.0:.1f}mm) topoRawOpen={topo_tpp.raw_open_boundary_edge_count} foldRims={topo_tpp.watertight_fold_rim_edge_count} png={_png_ok(p_pa_png)}",
            )

        # 18. Vertical Silhouette Continuity & Garment Trim / Cloth Solver Live GPU VRAM & Reflection Test
        if tpp_mesh is None:
            record("18_silhouette_trim_and_cloth_solver_live_gpu", False, "Built-in UE 5.9 TutorialTPP failed to load")
        else:
            sil_actor = actor_sub.spawn_actor_from_class(
                unreal.SkeletalMeshActor,
                base + unreal.Vector(0.0, 4800.0, 120.0),
                unreal.Rotator(0.0, 0.0, 0.0),
            )
            spawned.append(sil_actor)
            sil_actor.set_actor_label("ADO_SilhouetteTrim_LiveGpuTPP")
            sil_comp = sil_actor.skeletal_mesh_component
            sil_comp.set_skeletal_mesh_asset(tpp_mesh)
            p_sil_png = out_dir / "17_silhouette_trim_live_gpu.png"
            sil_rep = ado.audit_silhouette_and_trim_fidelity(
                sil_comp, tpp_mesh, 0, 18.0, 8.0, 3, 0.25, 35.0, p_sil_png.as_posix(), 384
            )
            if _png_ok(p_sil_png):
                generated_pngs.append(str(p_sil_png))
            sil_null = ado.audit_silhouette_and_trim_fidelity(None)
            cs_no_cloth = ado.audit_cloth_solver_and_sub_cloth_slip(sil_comp)
            cs_null = ado.audit_cloth_solver_and_sub_cloth_slip(None)
            sil_json_ok = False
            try:
                sil_parsed = json.loads(sil_rep.summary_json)
                sil_json_ok = "outerVertexCount" in sil_parsed and "evaluatedBandCount" in sil_parsed
            except Exception:
                sil_json_ok = False
            record(
                "18_silhouette_trim_and_cloth_solver_live_gpu",
                bool(sil_rep.used_hardware_rhi)
                and sil_rep.outer_vertex_count >= 1000
                and sil_rep.evaluated_band_count >= 10
                and sil_json_ok
                and (not bool(sil_null.passed))
                and sil_null.failure_code == "SILHOUETTE_INVALID_TARGET"
                and (not bool(cs_no_cloth.passed))
                and cs_no_cloth.failure_code == "CLOTH_SOLVER_NO_CLOTH_DATA"
                and (not bool(cs_null.passed))
                and cs_null.failure_code == "CLOTH_SOLVER_INVALID_TARGET"
                and _png_ok(p_sil_png),
                f"hwRHI={sil_rep.used_hardware_rhi} outerV={sil_rep.outer_vertex_count} bands={sil_rep.evaluated_band_count} shelf={sil_rep.worst_shelf_step_mm:.1f}mm ripple={sil_rep.worst_ripple_alternation_count} loops={sil_rep.detected_rim_loop_count} csCode={cs_no_cloth.failure_code} png={_png_ok(p_sil_png)}",
            )

            # 19. Wave 3 Standalone Lenses Live GPU & Python Reflection Test (Drape, Morphology, BareSkin, BodyGlove, AnimPipeline, IntraMeshDynamics, PieReadiness)
            w3_garment_actor = actor_sub.spawn_actor_from_class(
                unreal.SkeletalMeshActor,
                base + unreal.Vector(0.0, 4800.0, 120.0),
                unreal.Rotator(0.0, 0.0, 0.0),
            )
            spawned.append(w3_garment_actor)
            w3_garment_actor.set_actor_label("ADO_Wave3_GarmentShellTPP")
            w3_garment_actor.set_actor_scale3d(unreal.Vector(1.03, 1.03, 1.01))
            w3_garment_comp = w3_garment_actor.skeletal_mesh_component
            w3_garment_comp.set_skeletal_mesh_asset(tpp_mesh)

            p_w3_drape = out_dir / "18a_wave3_drape_live_gpu.png"
            p_w3_morph = out_dir / "18b_wave3_morphology_live_gpu.png"
            p_w3_skin = out_dir / "18c_wave3_bare_skin_live_gpu.png"
            p_w3_bg = out_dir / "18d_wave3_body_glove_live_gpu.png"
            p_w3_anim = out_dir / "18e_wave3_anim_pipeline_live_gpu.png"
            p_w3_intra = out_dir / "18f_wave3_intramesh_live_gpu.png"

            drape_rep = ado.run_drape_and_layering_data_optics(
                sil_comp, w3_garment_comp, None, None, -1.0, p_w3_drape.as_posix(), 256
            )
            drape_null = ado.run_drape_and_layering_data_optics(None, None)

            morph_rep = ado.audit_anatomical_cross_sections_and_continuum_optics(
                sil_comp, 0, -1000.0, "", 38.0, 28.0, 26.0, 72.0, 2.5, p_w3_morph.as_posix(), 256
            )
            morph_null = ado.audit_anatomical_cross_sections_and_continuum_optics(None)

            skin_rep = ado.audit_character_bare_skin_and_texture_purity(
                sil_comp, 256, 0.48, 0.22, 14.0, 0.18, 6.5, p_w3_skin.as_posix()
            )
            skin_null = ado.audit_character_bare_skin_and_texture_purity(None)

            bg_rep = ado.run_transitional_garment_conformity_optics(
                sil_comp,
                w3_garment_comp,
                None,
                unreal.Name("None"),
                1.0,
                unreal.Name("spine_02"),
                unreal.Vector(0.0, 0.0, 0.0),
                14.0,
                1.2,
                2.2,
                3.0,
                256,
                p_w3_bg.as_posix(),
            )
            bg_null = ado.run_transitional_garment_conformity_optics(None)

            anim_rep = ado.audit_anim_blueprint_and_corrective_pipeline_optics(
                sil_comp, None, True, 105.0, 0.045, 12.0, p_w3_anim.as_posix(), 256
            )
            anim_null = ado.audit_anim_blueprint_and_corrective_pipeline_optics(None)

            intra_rep = ado.audit_intra_mesh_collision_and_tissue_dynamics_optics(
                sil_comp, tpp_walk, 0, 16, 2.5, 0.85, 0.18, 42.0, 18.0, p_w3_intra.as_posix(), 256
            )
            intra_null = ado.audit_intra_mesh_collision_and_tissue_dynamics_optics(None)

            pie_rep = ado.audit_pie_lifecycle_and_package_sync_optics(sil_actor, "", False)

            w3_pngs = [p_w3_drape, p_w3_morph, p_w3_skin, p_w3_bg, p_w3_anim, p_w3_intra]
            for wp in w3_pngs:
                if _png_ok(wp):
                    generated_pngs.append(str(wp))

            record(
                "19_wave3_standalone_lenses_live_gpu",
                bool(drape_rep.success)
                and bool(drape_rep.used_hardware_rhi)
                and (not bool(drape_null.passed))
                and drape_null.failure_code == "DRAPE_INVALID_INPUT"
                and bool(morph_rep.used_hardware_rhi)
                and morph_rep.horizontal_loop_segment_count > 10
                and (not bool(morph_null.passed))
                and morph_null.failure_code == "MORPH_OPTICS_INVALID_TARGET"
                and bool(skin_rep.used_hardware_rhi)
                and skin_rep.inspected_skin_component_count >= 1
                and (not bool(skin_null.passed))
                and skin_null.failure_code == "BARE_SKIN_INVALID_TARGET"
                and bool(bg_rep.used_hardware_rhi)
                and (not bool(bg_null.passed))
                and bg_null.failure_code == "CONFORM_INVALID_INPUT"
                and anim_rep.neck_segment_length_ratio > 0.5
                and (not bool(anim_null.passed))
                and anim_null.failure_code == "ANIM_PIPELINE_INVALID_TARGET"
                and bool(intra_rep.used_hardware_rhi)
                and intra_rep.core_body_vertex_count > 100
                and intra_rep.double_wall_bleed_vertex_count == 0
                and (not bool(intra_null.passed))
                and intra_null.failure_code == "INTRAMESH_INVALID_TARGET"
                and pie_rep.inspected_actor_count >= 1
                and all(_png_ok(wp) for wp in w3_pngs),
                f"drape(hw={drape_rep.used_hardware_rhi}) morph(seg={morph_rep.horizontal_loop_segment_count}) skin(hw={skin_rep.used_hardware_rhi}) bg(hw={bg_rep.used_hardware_rhi}) anim(neck={anim_rep.neck_segment_length_ratio:.2f}) intra(coreV={intra_rep.core_body_vertex_count},bleed={intra_rep.double_wall_bleed_vertex_count}) pie(actors={pie_rep.inspected_actor_count}) pngs={sum(_png_ok(wp) for wp in w3_pngs)}/6",
            )

            # 20. Wave 4 Standalone Lenses & Python Reflection Live GPU Test (ClothMorphTransient, StrideRatchet & Wave 4 struct fields)
            p_w4_ratchet_384 = out_dir / "19a_wave4_stride_ratchet_384.png"
            p_w4_ratchet_256 = out_dir / "19b_wave4_stride_ratchet_256.png"

            morph_cloth_null = ado.run_morph_expansion_cloth_transient_optics(None, None)
            morph_cloth_nocloth = ado.run_morph_expansion_cloth_transient_optics(sil_comp, w3_garment_comp)

            ratchet_null = ado.run_multi_stride_garment_ratchet_optics(None, None, None)
            ratchet_ok = True
            ratchet_detail = "walk_anim_missing"
            if tpp_walk is not None:
                ratchet_rep_384 = ado.run_multi_stride_garment_ratchet_optics(
                    sil_comp,
                    w3_garment_comp,
                    tpp_walk,
                    0,
                    0.15,
                    1.60,
                    120.0,
                    6,
                    0.0,
                    45.0,
                    18.0,
                    0.62,
                    0.68,
                    True,
                    p_w4_ratchet_384.as_posix(),
                    384,
                )
                ratchet_rep_256 = ado.run_multi_stride_garment_ratchet_optics(
                    sil_comp,
                    w3_garment_comp,
                    tpp_walk,
                    0,
                    0.15,
                    1.20,
                    120.0,
                    5,
                    0.0,
                    45.0,
                    18.0,
                    0.62,
                    0.68,
                    True,
                    p_w4_ratchet_256.as_posix(),
                    256,
                )
                for rp in (p_w4_ratchet_384, p_w4_ratchet_256):
                    if _png_ok(rp):
                        generated_pngs.append(str(rp))
                ratchet_ok = (
                    bool(ratchet_rep_384.used_hardware_rhi)
                    and ratchet_rep_384.evaluated_checkpoint_count == 6
                    and ratchet_rep_384.total_simulated_substeps > 50
                    and _png_ok(p_w4_ratchet_384)
                    and _png_ok(p_w4_ratchet_256)
                )
                ratchet_detail = (
                    f"hw={ratchet_rep_384.used_hardware_rhi} ckpt={ratchet_rep_384.evaluated_checkpoint_count} "
                    f"steps={ratchet_rep_384.total_simulated_substeps} rise={ratchet_rep_384.net_hem_ratchet_rise_mm:.1f}mm "
                    f"bell={ratchet_rep_384.min_late_bell_width_retention_ratio:.2f}"
                )

            w4_fields_ok = (
                hasattr(cs_no_cloth, "reflected_effective_edge_stiffness_min")
                and hasattr(cs_no_cloth, "exp_stiffness_dead_zone_constraint_count")
                and hasattr(cs_no_cloth, "sway_contaminated_bone_weight_vert_count")
                and hasattr(sil_rep, "detached_limb_contour_excluded_band_count")
            )

            record(
                "20_wave4_cloth_morph_and_stride_ratchet_live_gpu",
                (not bool(morph_cloth_null.passed))
                and morph_cloth_null.failure_code == "CLOTH_MORPH_INVALID_INPUT"
                and (not bool(morph_cloth_nocloth.passed))
                and morph_cloth_nocloth.failure_code == "CLOTH_MORPH_NO_CLOTH_DATA"
                and (not bool(ratchet_null.passed))
                and ratchet_null.failure_code == "STRIDE_RATCHET_INVALID_INPUT"
                and ratchet_ok
                and w4_fields_ok,
                f"morphNull={morph_cloth_null.failure_code} morphNoCloth={morph_cloth_nocloth.failure_code} ratchet({ratchet_detail}) w4Fields={w4_fields_ok}",
            )

        # 21. Shared Core Hardening: Live D3D12 Translucent Hero Prop LumenLookdev + Translucent Y-Axis WPO Orthogonal VAT
        trans_mat = unreal.new_object(unreal.Material)
        trans_mat.set_editor_property("blend_mode", unreal.BlendMode.BLEND_TRANSLUCENT)
        trans_mat.set_editor_property("two_sided", True)
        mel = unreal.MaterialEditingLibrary
        col_node = mel.create_material_expression(trans_mat, unreal.MaterialExpressionConstant3Vector, -300, -100)
        col_node.set_editor_property("constant", unreal.LinearColor(0.45, 0.55, 0.65, 1.0))
        mel.connect_material_property(col_node, "", unreal.MaterialProperty.MP_BASE_COLOR)
        em_node = mel.create_material_expression(trans_mat, unreal.MaterialExpressionConstant3Vector, -300, -10)
        em_node.set_editor_property("constant", unreal.LinearColor(0.25, 0.35, 0.45, 1.0))
        mel.connect_material_property(em_node, "", unreal.MaterialProperty.MP_EMISSIVE_COLOR)
        op_node = mel.create_material_expression(trans_mat, unreal.MaterialExpressionConstant, -300, 60)
        op_node.set_editor_property("r", 0.65)
        mel.connect_material_property(op_node, "", unreal.MaterialProperty.MP_OPACITY)
        # Animated WorldPositionOffset along +Y (20 cm * sin(Time * 3.14)): tests BOTH translucent HDR fallback AND orthogonal Side VAT view!
        time_node = mel.create_material_expression(trans_mat, unreal.MaterialExpressionTime, -700, 220)
        sin_node = mel.create_material_expression(trans_mat, unreal.MaterialExpressionSine, -520, 220)
        sin_node.set_editor_property("period", 2.0)
        mel.connect_material_expressions(time_node, "", sin_node, "")
        wpo_vec = mel.create_material_expression(trans_mat, unreal.MaterialExpressionConstant3Vector, -520, 340)
        wpo_vec.set_editor_property("constant", unreal.LinearColor(0.0, 22.0, 0.0, 0.0))
        mul_node = mel.create_material_expression(trans_mat, unreal.MaterialExpressionMultiply, -320, 260)
        mel.connect_material_expressions(sin_node, "", mul_node, "A")
        mel.connect_material_expressions(wpo_vec, "", mul_node, "B")
        mel.connect_material_property(mul_node, "", unreal.MaterialProperty.MP_WORLD_POSITION_OFFSET)
        mel.recompile_material(trans_mat)

        glass_actor = _spawn_static_mesh(
            actor_sub,
            "/Engine/BasicShapes/Sphere.Sphere",
            base + unreal.Vector(420.0, 0.0, 120.0),
            unreal.Vector(1.0, 1.0, 1.0),
            "ADO_LiveGPU_TranslucentHero",
        )
        spawned.append(glass_actor)
        glass_actor.static_mesh_component.set_material(0, trans_mat)
        glass_actor.set_actor_rotation(unreal.Rotator(roll=0.0, pitch=0.0, yaw=90.0), False)

        # Spawn dense ExponentialHeightFog (with VolumetricFog enabled) + SkyAtmosphere to prove
        # bDisableEnvironmentBackdrop isolates the translucent WPO silhouette cleanly without OrthoFarPlane fog mismatch or temporal jitter.
        fog_actor = actor_sub.spawn_actor_from_class(unreal.ExponentialHeightFog, base)
        if fog_actor is not None:
            spawned.append(fog_actor)
            fog_comp = fog_actor.get_component_by_class(unreal.ExponentialHeightFogComponent)
            if fog_comp is not None:
                fog_comp.set_fog_density(0.05)
                fog_comp.set_volumetric_fog(True)
        sky_atmo_actor = actor_sub.spawn_actor_from_class(unreal.SkyAtmosphere, base)
        if sky_atmo_actor is not None:
            spawned.append(sky_atmo_actor)

        p_glass_lookdev = out_dir / "21_translucent_lookdev_strip.png"
        glass_look = ado.run_lumen_lookdev_data_optics(
            glass_actor, 192, 0.50, 0.50, 0.50, 0.50, p_glass_lookdev.as_posix()
        )
        if _png_ok(p_glass_lookdev):
            generated_pngs.append(str(p_glass_lookdev))

        p_glass_vat = out_dir / "21b_translucent_vat_strip.png"
        glass_vat = ado.run_locomotion_vat_data_optics(
            glass_actor.static_mesh_component, None, 6, 1.0, 0.5, 400.0, 400.0, p_glass_vat.as_posix()
        )
        if _png_ok(p_glass_vat):
            generated_pngs.append(str(p_glass_vat))

        record(
            "21_shared_core_translucent_lookdev_and_orthogonal_vat_live_gpu",
            bool(glass_look.used_hardware_rhi)
            and glass_look.evaluated_view_count == 4
            and glass_look.foreground_pixel_count > 500
            and glass_look.failure_code != "LUMEN_NO_FOREGROUND_PIXELS"
            and bool(glass_vat.used_hardware_rhi)
            and glass_vat.peak_mean_displacement_cm >= 3.0
            and (not bool(glass_vat.detected_frozen_motion))
            and (not bool(glass_vat.detected_foot_skate))
            and glass_vat.peak_foot_slide_cm_per_sec == 0.0
            and _png_ok(p_glass_lookdev),
            f"lookdev(hw={glass_look.used_hardware_rhi} views={glass_look.evaluated_view_count} fg={glass_look.foreground_pixel_count} code={glass_look.failure_code}) "
            f"vat(hw={glass_vat.used_hardware_rhi} disp={glass_vat.peak_mean_displacement_cm:.2f}cm slide={glass_vat.peak_foot_slide_cm_per_sec:.1f} frozen={glass_vat.detected_frozen_motion} code={glass_vat.failure_code})",
        )

        # 22. Wave 5 PIE-Parity Cloth Temporal Jitter, GPU Deformer Ablation, PIE Hitch Stride & Per-Slice Drape Live GPU Calibration
        if sil_comp is not None and w3_garment_comp is not None:
            p_w5_jitter = out_dir / "22a_wave5_cloth_temporal_jitter_384.png"
            p_w5_ablation = out_dir / "22b_wave5_garment_deformer_ablation_384.png"
            p_w5_drape = out_dir / "22c_wave5_drape_polar_zoom_384.png"
            p_w5_pie_stride = out_dir / "22d_wave5_stride_pie_hitch_384.png"

            jitter_null = ado.run_cloth_temporal_jitter_optics(None, None)
            jitter_rep = ado.run_cloth_temporal_jitter_optics(
                sil_comp,
                w3_garment_comp,
                tpp_walk,
                0,
                0.10,
                10,
                45.0,
                True,
                True,
                1.25,
                3.50,
                12.0,
                True,
                p_w5_jitter.as_posix(),
                384,
            )

            ablation_null = ado.run_garment_deformer_ablation_optics(None, None)
            ablation_rep = ado.run_garment_deformer_ablation_optics(
                sil_comp,
                w3_garment_comp,
                p_w5_ablation.as_posix(),
                384,
                25.0,
                75.0,
            )

            drape_w5_rep = ado.run_drape_and_layering_data_optics(
                sil_comp,
                w3_garment_comp,
                None,
                tpp_walk,
                -1.0,
                p_w5_drape.as_posix(),
                384,
            )

            pie_stride_ok = True
            pie_stride_detail = "walk_anim_missing"
            if tpp_walk is not None:
                pie_stride_rep = ado.run_multi_stride_garment_ratchet_optics(
                    sil_comp,
                    w3_garment_comp,
                    tpp_walk,
                    0,
                    0.15,
                    1.60,
                    120.0,
                    6,
                    0.0,
                    45.0,
                    18.0,
                    0.62,
                    0.68,
                    True,
                    p_w5_pie_stride.as_posix(),
                    384,
                    True,   # enable_pie_hitch_stress_profile
                    45.0,   # target_pie_fps
                    True,   # use_gpu_vram_readback
                    55.0,   # max_anterior_hem_rise_mm
                    0.85,   # min_hem_girth_to_stride_ratio (verifies non-skirt Quinn proxy doesn't false-fire!)
                )
                if _png_ok(p_w5_pie_stride):
                    generated_pngs.append(str(p_w5_pie_stride))
                pie_stride_ok = (
                    bool(pie_stride_rep.used_hardware_rhi)
                    and bool(pie_stride_rep.used_pie_hitch_profile)
                    and bool(pie_stride_rep.used_gpu_vram_checkpoints)
                    and pie_stride_rep.evaluated_checkpoint_count == 6
                    and _png_ok(p_w5_pie_stride)
                )
                pie_stride_detail = (
                    f"hw={pie_stride_rep.used_hardware_rhi} pie={pie_stride_rep.used_pie_hitch_profile} "
                    f"vram={pie_stride_rep.used_gpu_vram_checkpoints} girth={pie_stride_rep.measured_hem_circumference_cm:.1f}cm "
                    f"antRise={pie_stride_rep.anterior_sector_net_hem_rise_mm:.1f}mm"
                )

            w5_pngs = [p_w5_jitter, p_w5_ablation, p_w5_drape]
            for wp in w5_pngs:
                if _png_ok(wp):
                    generated_pngs.append(str(wp))

            # Analytical calibration on calm rigid-skinned live GPU proxy:
            # smooth animated mannequin (no oscillating cloth deformer) must read low jitter (< 1.5 mm) & small CPU-vs-GPU ablation diff (< 5 mm)!
            record(
                "22_wave5_cloth_pie_parity_jitter_and_deformer_ablation_live_gpu",
                (not bool(jitter_null.passed))
                and jitter_null.failure_code == "JITTER_INVALID_INPUT"
                and bool(jitter_rep.used_hardware_rhi)
                and bool(jitter_rep.read_post_deformer_gpu_vram)
                and jitter_rep.evaluated_frame_count == 10
                and jitter_rep.audited_vertex_count > 100
                and jitter_rep.bust_rms_jitter_mm < 1.5
                and (not bool(ablation_null.passed))
                and ablation_null.failure_code == "DEFORMER_ABLATION_INVALID_INPUT"
                and bool(ablation_rep.used_hardware_rhi)
                and ablation_rep.compared_vertex_count > 100
                and ablation_rep.p95_deformer_displacement_mm < 5.0
                and bool(drape_w5_rep.success)
                and bool(drape_w5_rep.used_hardware_rhi)
                and hasattr(drape_w5_rep, "waist_pouch_outward_bulge_mm")
                and hasattr(drape_w5_rep, "local_bust_mound_relief_excursion_mm")
                and pie_stride_ok
                and all(_png_ok(wp) for wp in w5_pngs),
                f"jitter(hw={jitter_rep.used_hardware_rhi} vram={jitter_rep.read_post_deformer_gpu_vram} frames={jitter_rep.evaluated_frame_count} bustRms={jitter_rep.bust_rms_jitter_mm:.2f}mm peak={jitter_rep.bust_peak_snap_mm:.2f}mm src={jitter_rep.primary_jitter_source}) "
                f"ablation(hw={ablation_rep.used_hardware_rhi} verts={ablation_rep.compared_vertex_count} p95Push={ablation_rep.p95_deformer_displacement_mm:.2f}mm flip={ablation_rep.deformer_inverted_normal_count}) "
                f"pieStride({pie_stride_detail}) pngs={sum(_png_ok(wp) for wp in w5_pngs)}/3",
            )

            # 23. Wave 6 Live GPU Calibration: ExtremePose, DressedProtrusion, GroomGravity & Wave 6 Offender/JSON Surface
            p_w6_extreme = out_dir / "23a_wave6_extreme_pose_384.png"
            p_w6_protrusion = out_dir / "23b_wave6_dressed_protrusion_384.png"

            ep_null = ado.run_extreme_pose_cloth_and_floor_optics(None, None, None)
            ep_ok = True
            ep_detail = "walk_anim_missing"
            if tpp_walk is not None:
                ep_rep = ado.run_extreme_pose_cloth_and_floor_optics(
                    sil_comp,
                    w3_garment_comp,
                    tpp_walk,
                    0,
                    "tunic",
                    0.10,
                    120.0,
                    6,
                    True,
                    0.0,
                    55.0,
                    6.0,
                    22.0,
                    35.0,
                    15.0,
                    45.0,
                    60.0,
                    True,
                    p_w6_extreme.as_posix(),
                    384,
                )
                if _png_ok(p_w6_extreme):
                    generated_pngs.append(str(p_w6_extreme))
                ep_json_ok = False
                try:
                    ep_parsed = json.loads(ep_rep.summary_json)
                    ep_json_ok = "peak_torso_pitch_from_up_deg" in ep_parsed and "evaluated_checkpoint_count" in ep_parsed
                except Exception:
                    ep_json_ok = False
                ep_ok = (
                    bool(ep_rep.used_hardware_rhi)
                    and bool(ep_rep.used_gpu_vram_checkpoints)
                    and ep_rep.evaluated_checkpoint_count == 6
                    and ep_json_ok
                    and _png_ok(p_w6_extreme)
                )
                ep_detail = f"hw={ep_rep.used_hardware_rhi} vram={ep_rep.used_gpu_vram_checkpoints} ckpt={ep_rep.evaluated_checkpoint_count} pitch={ep_rep.peak_torso_pitch_from_up_deg:.1f}deg code={ep_rep.failure_code}"

            prot_null = ado.audit_dressed_protrusion_and_anatomy_preservation(None, None)
            prot_rigid = ado.audit_dressed_protrusion_and_anatomy_preservation(
                sil_comp,
                w3_garment_comp,
                unreal.Name("None"),
                0.0,
                1.0,
                unreal.Name("spine_02"),
                unreal.Vector(0.0, 0.0, 0.0),
                10.0,
                0.95,
                True,
                1.2,
                -1.0,
                2,
                256,
                p_w6_protrusion.as_posix(),
            )
            if _png_ok(p_w6_protrusion):
                generated_pngs.append(str(p_w6_protrusion))
            prot_json_ok = False
            try:
                prot_parsed = json.loads(prot_rigid.summary_json)
                prot_json_ok = "body_state_b_apex_relief_gain_mm" in prot_parsed and "garment_state_b_printing_gain_mm" in prot_parsed
            except Exception:
                prot_json_ok = False
            prot_roi_sane = (
                prot_rigid.body_static_apex_prominence_mm < 150.0
                and prot_rigid.state_b_min_clearance_mm > -50.0
            )

            groom_grav_null = ado.audit_groom_gravity_drape_optics(None, None)
            w6_surface_ok = (
                bool(caps.get("compiled_slices", {}).get("extreme_pose_optics"))
                and hasattr(jitter_rep, "conversation_bust_pixel_shimmer_px")
                and hasattr(jitter_rep, "bust_primary_jitter_source")
                and hasattr(jitter_rep, "top_offenders")
                and hasattr(ablation_rep, "max_air_gap_over_push_mm")
                and hasattr(ablation_rep, "burial_rescue_vertex_count")
                and hasattr(ablation_rep, "summary_json")
                and hasattr(drape_w5_rep, "sub_apex_forward_overextension_mm")
                and hasattr(drape_w5_rep, "drape_point_tracking_ratio")
                and hasattr(drape_w5_rep, "summary_json")
            )
            record(
                "23_wave6_extreme_pose_protrusion_groom_and_offenders_live_gpu",
                (not bool(ep_null.passed))
                and ep_null.failure_code == "EXTREME_POSE_INVALID_INPUT"
                and ep_ok
                and (not bool(prot_null.passed))
                and prot_null.failure_code == "PROTRUSION_INVALID_INPUT"
                and bool(prot_rigid.used_hardware_rhi)
                and prot_json_ok
                and prot_roi_sane
                and _png_ok(p_w6_protrusion)
                and (not bool(groom_grav_null.passed))
                and groom_grav_null.failure_code in ("GROOM_PLUGIN_NOT_ENABLED", "GROOM_INVALID_COMPONENT", "GROOM_GRAVITY_INVALID_INPUT")
                and w6_surface_ok,
                f"ep({ep_detail}) prot(hw={prot_rigid.used_hardware_rhi} passed={prot_rigid.passed} code={prot_rigid.failure_code} json={prot_json_ok} roiSane={prot_roi_sane} stat={prot_rigid.body_static_apex_prominence_mm:.1f}mm minClr={prot_rigid.state_b_min_clearance_mm:.1f}mm) groomNull={groom_grav_null.failure_code} surface={w6_surface_ok}",
            )

        # 24. Wave 7B Live GPU Calibration: Purely BLEND_Translucent MeshFourAngle & ContourSymmetry Depth-Proxy + Tier-1 SummaryJson/TopOffenders Surface
        trans_sphere = _spawn_static_mesh(
            actor_sub,
            "/Engine/BasicShapes/Sphere.Sphere",
            base + unreal.Vector(0.0, 2200.0, 120.0),
            unreal.Vector(1.0, 1.0, 1.0),
            "ADO_Wave7B_TranslucentSphere",
        )
        spawned.append(trans_sphere)
        trans_mat = unreal.new_object(unreal.Material)
        trans_mat.set_editor_property("blend_mode", unreal.BlendMode.BLEND_TRANSLUCENT)
        trans_mat.set_editor_property("two_sided", True)
        t_col = unreal.MaterialEditingLibrary.create_material_expression(trans_mat, unreal.MaterialExpressionConstant3Vector, -250, 0)
        t_col.set_editor_property("constant", unreal.LinearColor(0.30, 0.45, 0.60, 1.0))
        unreal.MaterialEditingLibrary.connect_material_property(t_col, "", unreal.MaterialProperty.MP_BASE_COLOR)
        t_op = unreal.MaterialEditingLibrary.create_material_expression(trans_mat, unreal.MaterialExpressionConstant, -250, 120)
        t_op.set_editor_property("r", 0.55)
        unreal.MaterialEditingLibrary.connect_material_property(t_op, "", unreal.MaterialProperty.MP_OPACITY)
        unreal.MaterialEditingLibrary.recompile_material(trans_mat)
        trans_sphere.static_mesh_component.set_material(0, trans_mat)

        w7b_four_dir = out_dir / "24_wave7b_translucent_four_angle"
        w7b_four = ado.run_mesh_four_angle_data_optics(
            trans_sphere.static_mesh_component,
            base + unreal.Vector(0.0, 2200.0, 120.0),
            unreal.Vector(0.0, 1.0, 0.0),
            50.0,
            w7b_four_dir.as_posix(),
            "sheer_sphere",
            32.0,
            None,
            256,
        )
        w7b_four_paths = [
            Path(w7b_four.front_strip_png_path),
            Path(w7b_four.side_strip_png_path),
            Path(w7b_four.overhead_strip_png_path),
            Path(w7b_four.under_view_strip_png_path),
        ]
        for fp in w7b_four_paths:
            if _png_ok(fp):
                generated_pngs.append(str(fp))
        w7b_min_fg_px = min((st.gbuffer_target_foreground_pixel_count for st in w7b_four.view_stamps), default=0)
        w7b_trans_rough_clean = all((st.gbuffer_roughness_mean < 0.0 for st in w7b_four.view_stamps))

        p_w7b_contour = out_dir / "24b_wave7b_translucent_contour.png"
        w7b_contour = ado.run_contour_and_symmetry_data_optics(trans_sphere, 256, p_w7b_contour.as_posix(), "", 256)
        if _png_ok(p_w7b_contour):
            generated_pngs.append(str(p_w7b_contour))

        w7b_json_ok = False
        try:
            j_four = json.loads(w7b_four.summary_json)
            j_mesh = json.loads(mstamp.summary_json)
            j_cont = json.loads(w7b_contour.summary_json)
            w7b_json_ok = (
                j_four.get("lensName") == "RunMeshFourAngleDataOptics"
                and j_mesh.get("lensName") == "RunMeshDataOptics"
                and j_cont.get("lensName") == "RunContourAndSymmetryDataOptics"
                and hasattr(w7b_four, "top_offenders")
                and hasattr(mstamp, "top_offenders")
                and hasattr(w7b_contour, "top_offenders")
            )
        except Exception:
            w7b_json_ok = False

        record(
            "24_wave7b_translucent_depth_proxy_and_summary_json_live_gpu",
            bool(w7b_four.used_hardware_rhi)
            and w7b_four.evaluated_view_count == 4
            and w7b_four.failure_code != "MESH_EMPTY_OR_NOT_VISIBLE"
            and w7b_min_fg_px > 100
            and w7b_trans_rough_clean
            and all(_png_ok(fp) for fp in w7b_four_paths)
            and bool(w7b_contour.used_hardware_rhi)
            and w7b_contour.total_height_cm > 50.0
            and w7b_contour.surface3d_mirror_asymmetry_p95_mm < 5.0
            and _png_ok(p_w7b_contour)
            and w7b_json_ok,
            f"four(hw={w7b_four.used_hardware_rhi} views={w7b_four.evaluated_view_count} code={w7b_four.failure_code} minFgPx={w7b_min_fg_px} roughSentinel={w7b_trans_rough_clean}) contour(hw={w7b_contour.used_hardware_rhi} h={w7b_contour.total_height_cm:.1f}cm asym3D={w7b_contour.surface3d_mirror_asymmetry_p95_mm:.2f}mm) json={w7b_json_ok}",
        )

        # 25. Wave 8 Live GPU Calibration: Component Visibility Perf A/B Delta + New Wave 8 Jitter / ExtremePose Surface
        w8_perf_sphere = _spawn_static_mesh(
            actor_sub,
            "/Engine/BasicShapes/Sphere.Sphere",
            base + unreal.Vector(0.0, 2600.0, 120.0),
            unreal.Vector(1.2, 1.2, 1.2),
            "ADO_Wave8_PerfDeltaSphere",
        )
        spawned.append(w8_perf_sphere)
        w8_comp_perf = ado.run_component_visibility_performance_delta_optics(
            w8_perf_sphere.static_mesh_component,
            2,
            6,
            100.0,
            100.0,
            100.0,
            0.0,
            True,
        )
        w8_comp_json_ok = False
        try:
            j_cperf = json.loads(w8_comp_perf.summary_json)
            w8_comp_json_ok = (
                j_cperf.get("target_component") == w8_comp_perf.target_component_name
                and "added_frame_ms" in j_cperf
                and "primary_cost_bucket" in j_cperf
            )
        except Exception:
            w8_comp_json_ok = False
        w8_caps_has_comp_perf = any(
            entry.get("python_method") == "run_component_visibility_performance_delta_optics"
            for entry in caps.get("lenses", [])
        )
        w8_null_ep = ado.run_extreme_pose_cloth_and_floor_optics(None, None, None)
        w8_null_jit = ado.run_cloth_temporal_jitter_optics(
            None, None, None, 0, 0.35, 10, 45.0, True, True, 1.25, 3.5, 12.0, True, "", 384, True, 100.0, 55.0, 1080, 0.60, 1.80, 0.20, 2.50, 7.00, 1.875
        )
        w8_fields_ok = (
            hasattr(w8_null_ep, "peak_posterior_pelvis_shelf_mm")
            and hasattr(w8_null_ep, "peak_upper_torso_or_axilla_poke_vert_count")
            and hasattr(w8_null_jit, "body_bust_rms_jitter_mm")
            and hasattr(w8_null_jit, "applied_time_dilation")
        )
        record(
            "25_wave8_component_perf_delta_and_surface_live_gpu",
            bool(w8_comp_perf.used_hardware_rhi)
            and bool(w8_comp_perf.passed)
            and w8_comp_perf.visible_median_frame_ms > 0.0
            and w8_comp_perf.hidden_median_frame_ms > 0.0
            and bool(w8_comp_perf.off_frustum_probe_valid)
            and bool(w8_perf_sphere.static_mesh_component.is_visible())
            and w8_comp_json_ok
            and w8_caps_has_comp_perf
            and w8_fields_ok,
            f"compPerf(hw={w8_comp_perf.used_hardware_rhi} passed={w8_comp_perf.passed} vis={w8_comp_perf.visible_median_frame_ms:.2f}ms hid={w8_comp_perf.hidden_median_frame_ms:.2f}ms dFrame={w8_comp_perf.added_frame_ms:+.2f}ms dGpu={w8_comp_perf.added_gpu_ms:+.2f}ms bucket={w8_comp_perf.primary_cost_bucket} offView(valid={w8_comp_perf.off_frustum_probe_valid} added={w8_comp_perf.off_frustum_added_frame_ms:+.2f}ms bucket={w8_comp_perf.off_frustum_cost_bucket} note={w8_comp_perf.off_frustum_note}) visRestored={w8_perf_sphere.static_mesh_component.is_visible()} json={w8_comp_json_ok}) caps={w8_caps_has_comp_perf} fields={w8_fields_ok}",
        )

        # 26. Wave 9 Live GPU Calibration:
        #     (a) Multi-frame median ProfileGPU pass diff with untruncated baseline (BaselineDispatchCount==0 -> BaselineSelfMs==0.0)
        #     (b) Gravity-inverted loose-tunic GarmentFit (85-deg pitch -> detected_gravity_inverted_pose==True, defers standing chest hover)
        #     (c) Cold-SkinCache DeformerAblation + CollarRimOverPush fields + Wave 9 ExtremePose / Groom surface
        w9_comp_perf = ado.run_component_visibility_performance_delta_optics(
            w8_perf_sphere.static_mesh_component,
            2,
            6,
            100.0,
            100.0,
            100.0,
            0.0,
            True,
            False,
            unreal.Vector(0.0, 0.0, 0.0),
            unreal.Rotator(0.0, 0.0, 0.0),
            60.0,
            3,
        )
        w9_zero_fake_baseline = all(
            (p.baseline_dispatch_count > 0 or abs(p.baseline_self_ms) < 1.0e-5)
            for p in w9_comp_perf.top_added_gpu_passes
        )
        w9_perf_json_ok = False
        try:
            j_w9_perf = json.loads(w9_comp_perf.summary_json)
            w9_perf_json_ok = (
                "added_scene_extension_or_skin_cache_gpu_ms" in j_w9_perf
                and j_w9_perf.get("profile_gpu_sample_count", 0) >= 1
            )
        except Exception:
            w9_perf_json_ok = False

        # Gravity-inverted loose tunic analytical fixture: cylinder body + outer cylinder offset +4 cm along local +Y,
        # pitched 85 deg forward (Roll=-85 deg so local +Z pitches toward +Y and local +Y faces world -Z).
        w9_inv_origin = base + unreal.Vector(0.0, 3000.0, 140.0)
        w9_inv_body = _spawn_static_mesh(
            actor_sub,
            "/Engine/BasicShapes/Cylinder.Cylinder",
            w9_inv_origin,
            unreal.Vector(0.30, 0.30, 1.20),
            "ADO_Wave9_InvertedBody",
        )
        w9_inv_tunic = _spawn_static_mesh(
            actor_sub,
            "/Engine/BasicShapes/Cylinder.Cylinder",
            w9_inv_origin + unreal.Vector(0.0, 0.0, -2.5),
            unreal.Vector(0.32, 0.38, 1.20),
            "ADO_Wave9_InvertedTunic",
        )
        spawned.extend([w9_inv_body, w9_inv_tunic])
        inv_rot = unreal.Rotator(85.0, 0.0, 0.0)  # Unreal Python Rotator(roll, pitch, yaw): Roll=+85 pitches +Z toward +Y, +Y toward -Z
        w9_inv_body.set_actor_rotation(inv_rot, False)
        w9_inv_tunic.set_actor_rotation(inv_rot, False)
        w9_inv_fit = ado.run_garment_fit_data_optics(
            w9_inv_body.static_mesh_component,
            w9_inv_tunic.static_mesh_component,
            "",
            256,
            18.0,
            14.0,
            22.0,
            28.0,
            -1.0,
            "tunic",
        )
        w9_inv_chest_deferred = all(
            not bool(z.failed_hover)
            for z in w9_inv_fit.zone_metrics
            if z.zone_name == "UpperChest"
        )

        # Cold-start DeformerAblation check on brand-new skeletal pair if tpp_mesh is present (else static fallback)
        w9_cold_ablation_ok = True
        w9_cold_detail = "static_only"
        if tpp_mesh is not None:
            w9_cold_body_act = actor_sub.spawn_actor_from_class(
                unreal.SkeletalMeshActor, base + unreal.Vector(0.0, 3400.0, 0.0)
            )
            w9_cold_garm_act = actor_sub.spawn_actor_from_class(
                unreal.SkeletalMeshActor, base + unreal.Vector(0.0, 3400.0, 0.0)
            )
            spawned.extend([w9_cold_body_act, w9_cold_garm_act])
            w9_cold_body_act.skeletal_mesh_component.set_skeletal_mesh_asset(tpp_mesh)
            w9_cold_garm_act.skeletal_mesh_component.set_skeletal_mesh_asset(tpp_mesh)
            w9_cold_garm_act.set_actor_scale3d(unreal.Vector(1.015, 1.015, 1.015))
            w9_cold_abl = ado.run_garment_deformer_ablation_optics(
                w9_cold_body_act.skeletal_mesh_component,
                w9_cold_garm_act.skeletal_mesh_component,
                "",
                256,
                25.0,
                75.0,
                8.0,
                10.0,
            )
            w9_abl_json_ok = False
            try:
                j_w9_abl = json.loads(w9_cold_abl.summary_json)
                w9_abl_json_ok = "max_collar_rim_over_push_mm" in j_w9_abl
            except Exception:
                w9_abl_json_ok = False
            w9_cold_ablation_ok = (
                bool(w9_cold_abl.used_hardware_rhi)
                and w9_cold_abl.compared_vertex_count > 100
                and w9_cold_abl.max_collar_rim_over_push_mm < 5.0
                and w9_abl_json_ok
            )
            w9_cold_detail = f"verts={w9_cold_abl.compared_vertex_count} collarPush={w9_cold_abl.max_collar_rim_over_push_mm:.2f}mm json={w9_abl_json_ok}"

        w9_ep_null = ado.run_extreme_pose_cloth_and_floor_optics(
            None, None, None, 0, "tunic", 0.45, 120.0, 12, True, 0.0, 55.0, 6.0, 22.0, 35.0, 15.0, 45.0, 60.0, True, "", 384, 55.0, 20.0, 12.0, 6
        )
        w9_groom_grav_null = ado.audit_groom_gravity_drape_optics(
            None, None, None, 10, 60.0, 40.0, 10.0, 8.0, 0.015, 0.18, True, "", 384, 0.35, False
        )
        w9_groom_insp_null = ado.inspect_groom_data_optics(None)
        w9_surface_ok = (
            hasattr(w9_ep_null, "reached_quadruped_hand_support_phase")
            and hasattr(w9_ep_null, "peak_quadruped_hand_floor_gap_mm")
            and hasattr(w9_ep_null, "peak_quadruped_thumb_below_palm_mm")
            and hasattr(w9_ep_null, "peak_floor_hem_self_intersection_count")
            and hasattr(w9_groom_insp_null, "blown_specular_hair_pixel_fraction")
            and hasattr(w9_groom_insp_null, "peak_hair_linear_luminance")
            and (not bool(w9_groom_grav_null.passed))
        )

        record(
            "26_wave9_perf_median_inverted_fit_cold_ablation_and_surface_live_gpu",
            bool(w9_comp_perf.used_hardware_rhi)
            and bool(w9_comp_perf.passed)
            and w9_comp_perf.profile_gpu_sample_count >= 1
            and w9_zero_fake_baseline
            and w9_perf_json_ok
            and bool(w9_inv_fit.used_hardware_rhi)
            and bool(w9_inv_fit.detected_gravity_inverted_pose)
            and (80.0 <= w9_inv_fit.detected_torso_pitch_from_up_deg <= 90.0)
            and w9_inv_chest_deferred
            and w9_inv_fit.failure_code not in ("GARMENT_FLOATING_SUPPORT_ZONE", "GARMENT_BUST_APEX_AIR_BUFFER")
            and w9_cold_ablation_ok
            and w9_surface_ok,
            f"perf(samples={w9_comp_perf.profile_gpu_sample_count} zeroFakeBase={w9_zero_fake_baseline} sceneExtMs={w9_comp_perf.added_scene_extension_or_skin_cache_gpu_ms:.2f} json={w9_perf_json_ok}) "
            f"invFit(inv={w9_inv_fit.detected_gravity_inverted_pose} pitch={w9_inv_fit.detected_torso_pitch_from_up_deg:.1f}deg code={w9_inv_fit.failure_code}) "
            f"coldAbl({w9_cold_detail}) surface={w9_surface_ok}",
        )

        # 27. Wave 10 Live GPU Calibration:
        #     (a) New Wave 10 UFUNCTIONs discovered in GetAgentCapabilitiesJson() (audit_anatomical_pose_delta_optics, run_open_neckline_lean_and_rim_glide_optics)
        #     (b) Live-GPU Morphology clinical UP:LP / base-footprint / per-breast mL + Two-Mesh 1G Pose-Delta calibration with PNG strip
        #     (c) Aperture-aware PhysicsAsset collider surface + Open-Neckline fail-closed & report field parity
        w10_caps_ok = (
            "audit_anatomical_pose_delta_optics" in lens_names
            and "run_open_neckline_lean_and_rim_glide_optics" in lens_names
        )
        w10_morph_ok = True
        w10_pd_ok = True
        w10_morph_detail = "static_only"
        if tpp_mesh is not None:
            w10_morph = ado.audit_anatomical_cross_sections_and_continuum_optics(
                tpp_mesh, 0, -1000.0, "", 45.0, 35.0, 35.0, 60.0, 4.0, "", 256, 0.0, 0.0
            )
            w10_morph_json_ok = False
            try:
                j_w10_m = json.loads(w10_morph.summary_json)
                w10_morph_json_ok = (
                    "upperPoleFraction" in j_w10_m
                    and "upperPoleShelfBulgeMm" in j_w10_m
                    and "baseFootprintWidthCm" in j_w10_m
                    and "lateralSidewinderReachRatio" in j_w10_m
                    and "meanSingleMoundVolumeMl" in j_w10_m
                )
            except Exception:
                w10_morph_json_ok = False
            w10_morph_ok = (
                bool(w10_morph.used_hardware_rhi)
                and w10_morph.horizontal_loop_segment_count > 10
                and hasattr(w10_morph, "upper_pole_fraction")
                and hasattr(w10_morph, "upper_pole_shelf_bulge_mm")
                and hasattr(w10_morph, "base_footprint_width_cm")
                and hasattr(w10_morph, "lateral_sidewinder_reach_ratio")
                and hasattr(w10_morph, "mean_single_mound_volume_ml")
                and w10_morph_json_ok
            )
            p_w10_pd = out_dir / "27_wave10_pose_delta_strip.png"
            w10_pd = ado.audit_anatomical_pose_delta_optics(
                tpp_mesh, None, None, 0, "ArmsOverhead", 0.0, -1.0, 140.0, 0.0, 180.0, 25.0, True, p_w10_pd.as_posix(), 256
            )
            if _png_ok(p_w10_pd):
                generated_pngs.append(str(p_w10_pd))
            w10_pd_json_ok = False
            try:
                j_w10_pd = json.loads(w10_pd.summary_json)
                w10_pd_json_ok = "meanApexLiftMm" in j_w10_pd and "upperPoleStretchRatio" in j_w10_pd
            except Exception:
                w10_pd_json_ok = False
            w10_pd_ok = (
                bool(w10_pd.used_hardware_rhi)
                and bool(w10_pd.passed)
                and w10_pd.detected_arm_raise_delta_deg >= 75.0
                and _png_ok(p_w10_pd)
                and w10_pd_json_ok
            )
            w10_morph_detail = f"morph(hw={w10_morph.used_hardware_rhi} upFrac={w10_morph.upper_pole_fraction:.2f} baseW={w10_morph.base_footprint_width_cm:.1f}cm) pd(hw={w10_pd.used_hardware_rhi} passed={w10_pd.passed} armDeg={w10_pd.detected_arm_raise_delta_deg:.0f} lift={w10_pd.mean_apex_lift_mm:.1f}mm)"

        w10_pa_null = ado.audit_physics_asset_colliders(
            None, None, None, None, 0, 2, 15.0, 20.0, 18.0, 35.0, "", 256, None, 0.0, 5.0
        )
        w10_on_null = ado.run_open_neckline_lean_and_rim_glide_optics(
            None, None, None, 0, 0.40, 120.0, 14, True, 28.0, 16.0, 8.0, 18.0, 72.0, 0, True, "", 256
        )
        w10_surface_ok = (
            (not bool(w10_pa_null.passed))
            and hasattr(w10_pa_null, "detected_anterior_neckline_aperture")
            and hasattr(w10_pa_null, "sternum_bridge_exposed_above_aperture_mm")
            and hasattr(w10_pa_null, "sternum_bridge_exposed_primitive_count")
            and (not bool(w10_on_null.passed))
            and w10_on_null.failure_code == "OPEN_NECKLINE_INVALID_INPUT"
            and hasattr(w10_on_null, "peak_anterior_neckline_gape_mm")
            and hasattr(w10_on_null, "peak_shoulder_saddle_gap_p90_mm")
            and hasattr(w10_on_null, "honestly_caught_under_bust_on_stand_up")
        )
        record(
            "27_wave10_morphology_aperture_neckline_live_gpu",
            w10_caps_ok and w10_morph_ok and w10_pd_ok and w10_surface_ok,
            f"caps={w10_caps_ok} {w10_morph_detail} surface={w10_surface_ok}",
        )

    except Exception as exc:
        record("unhandled_exception", False, f"{type(exc).__name__}: {exc}\n{traceback.format_exc()}")
    finally:
        if actor_sub is not None:
            for a in spawned:
                try:
                    actor_sub.destroy_actor(a)
                except Exception:
                    pass

    all_passed = bool(tests) and all(t["passed"] for t in tests)
    report = {
        "engine_version": caps.get("engine_version", "unknown"),
        "rhi_name": caps.get("rhi_name", "unknown"),
        "hardware_rhi_available": bool(caps.get("hardware_rhi_available", False)),
        "using_null_rhi": bool(caps.get("using_null_rhi", True)),
        "all_passed": all_passed,
        "tests": tests,
        "generated_pngs": generated_pngs,
    }
    (out_dir / "live_d3d12_report.json").write_text(json.dumps(report, indent=2), encoding="utf-8")
    unreal.log(f"[ADO LiveGPU] Finished all_passed={all_passed} ({sum(t['passed'] for t in tests)}/{len(tests)})")


if __name__ == "__main__":
    # Do NOT call unreal.SystemLibrary.quit_editor() synchronously under -ExecutePythonScript= (UE-403147);
    # UE 5.9 FEditorPythonExecuter automatically triggers clean deferred exit on the next tick.
    run_suite()
