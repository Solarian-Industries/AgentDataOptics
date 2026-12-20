"""Unreal Engine Python GPU test suite invoked by tools/run_live_d3d12_tests.py.

Runs inside UnrealEditor-Cmd.exe with `-AllowCommandletRendering` (live D3D12/Vulkan/Metal GPU RHI).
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

    ado = unreal.get_editor_subsystem(unreal.AgentDataOpticsSubsystem)
    actor_sub = unreal.get_editor_subsystem(unreal.EditorActorSubsystem)
    level_sub = unreal.get_editor_subsystem(unreal.UnrealEditorSubsystem)
    world = level_sub.get_editor_world()

    spawned: list[unreal.Actor] = []
    tests: list[dict] = []
    generated_pngs: list[str] = []

    def record(name: str, passed: bool, detail: str) -> None:
        tests.append({"name": name, "passed": bool(passed), "detail": detail})
        unreal.log(f"[ADO LiveGPU] {'PASS' if passed else 'FAIL'} | {name} | {detail}")

    caps: dict = {}
    try:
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
        sun = actor_sub.spawn_actor_from_class(unreal.DirectionalLight, base + unreal.Vector(0.0, 0.0, 400.0), unreal.Rotator(-45.0, 35.0, 0.0))
        sky = actor_sub.spawn_actor_from_class(unreal.SkyLight, base + unreal.Vector(0.0, 0.0, 450.0), unreal.Rotator(0.0, 0.0, 0.0))
        spawned.extend([sun, sky])

        # 2. Live D3D12 G-Buffer AOVs + 4-Panel Mesh Diagnostic Strip (clean non-WorldGrid BasicShapeMaterial)
        hero_sphere = _spawn_static_mesh(
            actor_sub,
            "/Engine/BasicShapes/Sphere.Sphere",
            base + unreal.Vector(0.0, 0.0, 120.0),
            unreal.Vector(1.0, 1.0, 1.0),
            "ADO_LiveGPU_Sphere",
        )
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
        wg_mat = unreal.EditorAssetLibrary.load_asset("/Engine/EngineMaterials/WorldGridMaterial.WorldGridMaterial")
        if wg_mat is not None:
            worldgrid_sphere.static_mesh_component.set_material(0, wg_mat)
        spawned.extend([hero_sphere, worldgrid_sphere])
        p_mesh = out_dir / "01_mesh_gbuffer_strip.png"
        mstamp = ado.run_mesh_data_optics(
            hero_sphere.static_mesh_component,
            base + unreal.Vector(0.0, 0.0, 120.0),
            unreal.Vector(1.0, 0.0, 0.0),
            60.0,
            p_mesh.as_posix(),
            base + unreal.Vector(180.0, 0.0, 120.0),
            unreal.Rotator(0.0, 180.0, 0.0),
            35.0,
            None,
            256,
        )
        if _png_ok(p_mesh):
            generated_pngs.append(str(p_mesh))
        record(
            "02_mesh_gpu_gbuffer_and_strip",
            bool(mstamp.captured_gbuffer_aovs) and mstamp.gbuffer_target_foreground_pixel_count > 500 and _png_ok(p_mesh),
            f"gbuf={mstamp.captured_gbuffer_aovs} fg_px={mstamp.gbuffer_target_foreground_pixel_count} baseLum={mstamp.gbuffer_base_color_mean_luminance:.3f} png={_png_ok(p_mesh)}",
        )

        # 3. Garment Fit (Snug PASS, Floating FAIL, Multi-Layer Coat over Inner Tunic) + Tailor's Cutaway PNGs
        # Note: Cylinder endcaps sit at +-50*scaleZ; give snug/outer shells ~7.5mm radial + 6mm Z margin (~9.6mm corner < 14mm fitted bound).
        g_origin = base + unreal.Vector(600.0, 0.0, 100.0)
        body = _spawn_static_mesh(actor_sub, "/Engine/BasicShapes/Cylinder.Cylinder", g_origin, unreal.Vector(0.32, 0.24, 1.40), "ADO_Body")
        snug = _spawn_static_mesh(actor_sub, "/Engine/BasicShapes/Cylinder.Cylinder", g_origin, unreal.Vector(0.335, 0.255, 1.412), "ADO_SnugGarment")
        floating = _spawn_static_mesh(actor_sub, "/Engine/BasicShapes/Cylinder.Cylinder", g_origin, unreal.Vector(0.60, 0.52, 1.44), "ADO_FloatingGarment")
        inner_tunic = _spawn_static_mesh(actor_sub, "/Engine/BasicShapes/Cylinder.Cylinder", g_origin, unreal.Vector(0.42, 0.34, 1.42), "ADO_InnerTunic")
        outer_coat = _spawn_static_mesh(actor_sub, "/Engine/BasicShapes/Cylinder.Cylinder", g_origin, unreal.Vector(0.435, 0.355, 1.432), "ADO_OuterCoat")
        spawned.extend([body, snug, floating, inner_tunic, outer_coat])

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
            and (rep_coat_multi.shoulder_support_p90_mm + 5.0 < rep_coat_alone.shoulder_support_p90_mm)
            and _png_ok(p_multi),
            f"supportComps={rep_coat_multi.support_surface_component_count} aloneShP90={rep_coat_alone.shoulder_support_p90_mm:.1f}mm vs multiShP90={rep_coat_multi.shoulder_support_p90_mm:.1f}mm passed={rep_coat_multi.passed}",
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

        # 6. Multi-Footprint Level Grounding (1 grounded PASS + 1 floating FAIL)
        lg_origin = base + unreal.Vector(1400.0, 0.0, 0.0)
        floor = _spawn_static_mesh(actor_sub, "/Engine/BasicShapes/Cube.Cube", lg_origin + unreal.Vector(0.0, 0.0, -50.0), unreal.Vector(12.0, 12.0, 1.0), "ADO_Floor")
        grounded = _spawn_static_mesh(actor_sub, "/Engine/BasicShapes/Cube.Cube", lg_origin + unreal.Vector(-150.0, 0.0, 50.0), unreal.Vector(1.0, 1.0, 1.0), "ADO_GroundedProp")
        floating_prop = _spawn_static_mesh(actor_sub, "/Engine/BasicShapes/Cube.Cube", lg_origin + unreal.Vector(150.0, 0.0, 75.0), unreal.Vector(1.0, 1.0, 1.0), "ADO_FloatingProp")
        spawned.extend([floor, grounded, floating_prop])
        p_ground = out_dir / "05_level_grounding.png"
        grep = ado.run_level_grounding_data_optics(world, [grounded, floating_prop], 15.0, 25.0, 200.0, p_ground.as_posix())
        if _png_ok(p_ground):
            generated_pngs.append(str(p_ground))
        record(
            "06_level_grounding_pass_and_fail",
            (not bool(grep.passed)) and grep.audited_actor_count == 2 and grep.floating_actor_count == 1 and grep.sunk_actor_count == 0 and _png_ok(p_ground),
            f"passed={grep.passed} audited={grep.audited_actor_count} floating={grep.floating_actor_count} sunk={grep.sunk_actor_count} maxGap={grep.worst_floating_gap_mm:.1f}mm",
        )

        # 7. Ultrawide 32:9 Safe-Zone & Local Panel-vs-Text WCAG HUD Check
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
            "07_umg_hud_safezone_and_wcag",
            bool(hrep_good.passed)
            and hrep_good.internal_text_wcag_contrast_p10 >= 4.5
            and (not bool(hrep_bad.passed))
            and bool(hrep_bad.detected_outer_wing_safe_zone_leak)
            and _png_ok(p_hud_good)
            and _png_ok(p_hud_bad),
            f"cleanPassed={hrep_good.passed}(intWCAG={hrep_good.internal_text_wcag_contrast_p10:.2f}) badPassed={hrep_bad.passed}(leak={hrep_bad.outer_wing_leak_ratio:.3f},code={hrep_bad.failure_code})",
        )

        # 8. Differential HDR VFX GPU Audit
        p_vfx = out_dir / "07_niagara_vfx_differential.png"
        vrep = ado.run_niagara_vfx_data_optics(hero_sphere.static_mesh_component, 256, 5000.0, 50.0, 0.25, p_vfx.as_posix())
        if _png_ok(p_vfx):
            generated_pngs.append(str(p_vfx))
        record(
            "08_niagara_vfx_gpu_differential",
            bool(vrep.used_hardware_rhi) and (not bool(vrep.detected_nan_or_inf_pixels)) and vrep.differential_active_pixel_count > 100 and _png_ok(p_vfx),
            f"hwRHI={vrep.used_hardware_rhi} diffPx={vrep.differential_active_pixel_count} peakHdr={vrep.peak_hdr_luminance:.2f} passed={vrep.passed} code={vrep.failure_code}",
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
            bool(four_rep.used_hardware_rhi) and four_rep.evaluated_view_count == 4 and all(_png_ok(fp) for fp in four_paths),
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
        s_b = _spawn_static_mesh(actor_sub, "/Engine/BasicShapes/Cylinder.Cylinder", s_origin + unreal.Vector(0.0, 0.0, 100.6), unreal.Vector(0.28, 0.28, 1.0), "ADO_SeamB")
        spawned.extend([s_a, s_b])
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

    except Exception as exc:
        record("unhandled_exception", False, f"{type(exc).__name__}: {exc}\n{traceback.format_exc()}")
    finally:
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
    run_suite()
