#!/usr/bin/env python3
"""
Vendor AgentDataOpticsCore into a host Unreal Engine plugin with zero UHT/symbol collisions.

Because AgentDataOpticsCore contains ZERO UCLASS/USTRUCT/UENUM macros and puts every symbol
inside configurable namespace ADO_NS with export macro ADO_API, any host plugin (including
FAB/Marketplace plugins that must ship zero external plugin dependencies) can embed a
private, collision-proof copy in one command:

    python tools/vendor_ado.py \
        --dest "path/to/MyPlugin/Source/MyPluginEditor/Private/ThirdParty/AgentDataOptics" \
        --namespace MyPluginADO \
        --slices core,garment,multicomp,contour

Use --check in CI to verify a vendored copy has no unexpected drift from upstream.
"""

from __future__ import annotations

import argparse
import hashlib
import json
import re
import shutil
import subprocess
import sys
from pathlib import Path
from typing import Dict, List, Set

VALID_NAMESPACE_RE = re.compile(r"^[A-Za-z_][A-Za-z0-9_]*$")

REPO_ROOT = Path(__file__).resolve().parent.parent
CORE_PUBLIC = REPO_ROOT / "Source" / "AgentDataOpticsCore" / "Public" / "ADO"
CORE_PRIVATE = REPO_ROOT / "Source" / "AgentDataOpticsCore" / "Private" / "ADO"

SLICE_FILES: Dict[str, List[str]] = {
    "core": [
        "ADO_Types.h",
        "ADO_OptionalBackends.h",
        "ADO_OptionalBackends.cpp",
        "ADO_OpticsShared.h",
        "ADO_OpticsShared.cpp",
        "ADO_PngStrip.h",
        "ADO_PngStrip.cpp",
        "ADO_RhiGuards.h",
        "ADO_RhiGuards.cpp",
        "ADO_SkinCache.h",
        "ADO_SkinCache.cpp",
    ],
    "multicomp": [
        "ADO_MultiComponent.h",
        "ADO_MultiComponent.cpp",
    ],
    "garment": [
        "ADO_GarmentFit.h",
        "ADO_GarmentFit.cpp",
    ],
    "contour": [
        "ADO_ContourSymmetry.h",
        "ADO_ContourSymmetry.cpp",
    ],
    "groom": [
        "ADO_Groom.h",
        "ADO_GroomImpl.inl",
        "ADO_Groom.cpp",
    ],
    "destructible": [
        "ADO_Destructible.h",
        "ADO_Destructible.cpp",
    ],
    "level_grounding": [
        "ADO_LevelGrounding.h",
        "ADO_LevelGrounding.cpp",
    ],
    "locomotion_vat": [
        "ADO_LocomotionVat.h",
        "ADO_LocomotionVat.cpp",
    ],
    "lumen_lookdev": [
        "ADO_LumenLookdev.h",
        "ADO_LumenLookdev.cpp",
    ],
    "umg_hud": [
        "ADO_UiLayout.h",
        "ADO_UiLayout.cpp",
        "ADO_UmgHud.h",
        "ADO_UmgHud.cpp",
    ],
    "niagara_vfx": [
        "ADO_NiagaraVfx.h",
        "ADO_NiagaraVfx.cpp",
    ],
    "seam_diff": [
        "ADO_SeamDiff.h",
        "ADO_SeamDiff.cpp",
    ],
    "topology_audit": [
        "ADO_TopologyAudit.h",
        "ADO_TopologyAudit.cpp",
    ],
    "deformation_diff": [
        "ADO_DeformationDiff.h",
        "ADO_GeoCacheImpl.inl",
        "ADO_DeformationDiff.cpp",
    ],
    "lod_pose_parity": [
        "ADO_LodPoseParity.h",
        "ADO_LodPoseParity.cpp",
    ],
    "nanite_optics": [
        "ADO_NaniteOptics.h",
        "ADO_NaniteOptics.cpp",
    ],
    "pose_integrity": [
        "ADO_PoseIntegrity.h",
        "ADO_PoseIntegrity.cpp",
    ],
    "scene_labels": [
        "ADO_SceneLabels.h",
        "ADO_SceneLabels.cpp",
    ],
    "perf_optics": [
        "ADO_PerfOptics.h",
        "ADO_PerfOptics.cpp",
    ],
    "skin_weight_optics": [
        "ADO_SkinWeightOptics.h",
        "ADO_SkinWeightOptics.cpp",
    ],
    "physics_asset_optics": [
        "ADO_PhysicsAssetOptics.h",
        "ADO_PhysicsAssetOptics.cpp",
    ],
    "silhouette_trim_optics": [
        "ADO_SilhouetteAndTrimOptics.h",
        "ADO_SilhouetteAndTrimOptics.cpp",
    ],
    "cloth_solver_optics": [
        "ADO_ClothSolverOptics.h",
        "ADO_ClothSolverOptics.cpp",
    ],
    "drape_and_layering": [
        "ADO_DrapeAndLayering.h",
        "ADO_DrapeAndLayering.cpp",
    ],
    "morphology_optics": [
        "ADO_MorphologyOptics.h",
        "ADO_MorphologyOptics.cpp",
        "ADO_ShapeDescription.h",
        "ADO_ShapeDescription.cpp",
        "ADO_ShapeDescriptionMath.h",
    ],
    "bare_skin_optics": [
        "ADO_BareSkinOptics.h",
        "ADO_BareSkinOptics.cpp",
    ],
    "body_glove_optics": [
        "ADO_BodyGloveOptics.h",
        "ADO_BodyGloveOptics.cpp",
    ],
    "anim_pipeline_optics": [
        "ADO_AnimPipelineOptics.h",
        "ADO_AnimPipelineOptics.cpp",
    ],
    "intramesh_dynamics_optics": [
        "ADO_IntraMeshDynamicsOptics.h",
        "ADO_IntraMeshDynamicsOptics.cpp",
    ],
    "cloth_morph_transient": [
        "ADO_ClothMorphTransientOptics.h",
        "ADO_ClothMorphTransientOptics.cpp",
    ],
    "stride_ratchet_optics": [
        "ADO_StrideRatchetOptics.h",
        "ADO_StrideRatchetOptics.cpp",
    ],
    "cloth_temporal_jitter": [
        "ADO_ClothTemporalJitterOptics.h",
        "ADO_ClothTemporalJitterOptics.cpp",
    ],
    "extreme_pose_optics": [
        "ADO_ExtremePoseOptics.h",
        "ADO_ExtremePoseOptics.cpp",
    ],
}


def sha256_bytes(data: bytes) -> str:
    return hashlib.sha256(data).hexdigest()


def git_head_sha() -> str:
    try:
        out = subprocess.check_output(
            ["git", "-C", str(REPO_ROOT), "rev-parse", "HEAD"],
            stderr=subprocess.DEVNULL,
            text=True,
        ).strip()
        return out
    except Exception:
        return "unknown"


def render_vendored_config_h(
    namespace: str,
    with_chaos_cloth: bool,
    with_groom: bool,
    with_geometry_collection: bool,
    with_geometry_cache: bool,
) -> str:
    return f"""// Copyright 2026 Solarian Industries LLC. All Rights Reserved.
// Auto-generated by AgentDataOptics/tools/vendor_ado.py — DO NOT EDIT MANUALLY.
// Re-run vendor_ado.py to update from upstream AgentDataOptics.

#pragma once

#define ADO_VENDORED 1

#ifndef ADO_NS
\t#define ADO_NS {namespace}
#endif

#ifndef ADO_API
\t#define ADO_API
#endif

#ifndef ADO_WITH_CHAOS_CLOTH
\t#define ADO_WITH_CHAOS_CLOTH {1 if with_chaos_cloth else 0}
#endif

#ifndef ADO_WITH_GROOM
\t#define ADO_WITH_GROOM {1 if with_groom else 0}
#endif

#ifndef ADO_WITH_GEOMETRY_COLLECTION
\t#define ADO_WITH_GEOMETRY_COLLECTION {1 if with_geometry_collection else 0}
#endif

#ifndef ADO_WITH_GEOMETRY_CACHE
\t#define ADO_WITH_GEOMETRY_CACHE {1 if with_geometry_cache else 0}
#endif
"""


def _norm_newlines(raw: bytes) -> bytes:
    return raw.replace(b"\r\n", b"\n")


def collect_files(
    selected_slices: Set[str],
    with_groom: bool = True,
    with_geometry_cache: bool = True,
) -> Dict[str, Path]:
    ordered_slices = ["core"] + sorted(s for s in selected_slices if s != "core")
    files: Dict[str, Path] = {}
    for sl in ordered_slices:
        if sl not in SLICE_FILES:
            raise ValueError(f"Unknown slice '{sl}'. Valid slices: {', '.join(SLICE_FILES.keys())}")
        for fname in SLICE_FILES[sl]:
            if fname == "ADO_GroomImpl.inl" and not with_groom:
                continue
            if fname == "ADO_GeoCacheImpl.inl" and not with_geometry_cache:
                continue
            is_public = fname.endswith((".h", ".inl"))
            src = (CORE_PUBLIC / fname) if is_public else (CORE_PRIVATE / fname)
            if not src.exists():
                raise FileNotFoundError(f"Expected upstream file missing: {src}")
            files[fname] = src
    return files


def build_target_tree(
    namespace: str,
    selected_slices: Set[str],
    with_chaos_cloth: bool,
    with_groom: bool,
    with_geometry_collection: bool,
    with_geometry_cache: bool,
) -> Dict[str, bytes]:
    source_files = collect_files(
        selected_slices,
        with_groom=with_groom,
        with_geometry_cache=with_geometry_cache,
    )
    out: Dict[str, bytes] = {}
    out["ADO/ADO_Config.h"] = render_vendored_config_h(
        namespace=namespace,
        with_chaos_cloth=with_chaos_cloth,
        with_groom=with_groom,
        with_geometry_collection=with_geometry_collection,
        with_geometry_cache=with_geometry_cache,
    ).encode("utf-8")

    for fname, src_path in source_files.items():
        rel = f"ADO/{fname}" if fname.endswith((".h", ".inl")) else fname
        out[rel] = src_path.read_bytes()

    file_hashes = {k: sha256_bytes(_norm_newlines(v)) for k, v in sorted(out.items())}
    stamp = {
        "upstream_repo": "Solarian-Industries/AgentDataOptics",
        "upstream_commit": git_head_sha(),
        "namespace": namespace,
        "slices": sorted(selected_slices | {"core"}),
        "flags": {
            "ADO_WITH_CHAOS_CLOTH": int(with_chaos_cloth),
            "ADO_WITH_GROOM": int(with_groom),
            "ADO_WITH_GEOMETRY_COLLECTION": int(with_geometry_collection),
            "ADO_WITH_GEOMETRY_CACHE": int(with_geometry_cache),
        },
        "files": file_hashes,
    }
    out["ADO_VENDOR_STAMP.json"] = (json.dumps(stamp, indent=2, sort_keys=True) + "\n").encode("utf-8")
    return out


def main() -> int:
    parser = argparse.ArgumentParser(description="Vendor AgentDataOpticsCore into a host UE plugin.")
    parser.add_argument("--dest", required=True, type=Path, help="Destination directory inside host plugin.")
    parser.add_argument("--namespace", required=True, help="C++ namespace override for ADO_NS (e.g. PhysicsPainterADO).")
    parser.add_argument(
        "--slices",
        default="core,multicomp,garment,contour,groom,destructible",
        help="Comma-separated slices to include (core is always included).",
    )
    parser.add_argument("--no-chaos-cloth", action="store_true", help="Disable ADO_WITH_CHAOS_CLOTH.")
    parser.add_argument("--no-groom", action="store_true", help="Disable ADO_WITH_GROOM.")
    parser.add_argument("--no-destructible", action="store_true", help="Disable ADO_WITH_GEOMETRY_COLLECTION.")
    parser.add_argument("--no-geometry-cache", action="store_true", help="Disable ADO_WITH_GEOMETRY_CACHE.")
    parser.add_argument("--check", action="store_true", help="Verify destination matches upstream without modifying files.")
    args = parser.parse_args()

    if not VALID_NAMESPACE_RE.match(args.namespace):
        print(
            f"ERROR: Invalid C++ namespace '{args.namespace}'. Must match ^[A-Za-z_][A-Za-z0-9_]*$.",
            file=sys.stderr,
        )
        return 2

    raw_slices = {s.strip().lower() for s in args.slices.split(",") if s.strip()}
    unknown_slices = sorted(s for s in raw_slices if s != "all" and s not in SLICE_FILES)
    if unknown_slices:
        print(
            f"ERROR: Unknown slice(s): {', '.join(unknown_slices)}. Valid slices: all, {', '.join(SLICE_FILES.keys())}",
            file=sys.stderr,
        )
        return 2
    if "all" in raw_slices:
        selected = set(SLICE_FILES.keys())
    else:
        selected = raw_slices | {"core"}
    if args.no_destructible:
        selected.discard("destructible")
    with_groom = (not args.no_groom) and ("groom" in selected)
    with_gc = (not args.no_destructible) and ("destructible" in selected)
    with_cloth = not args.no_chaos_cloth
    with_geocache = (not args.no_geometry_cache) and ("deformation_diff" in selected)

    expected = build_target_tree(
        namespace=args.namespace,
        selected_slices=selected,
        with_chaos_cloth=with_cloth,
        with_groom=with_groom,
        with_geometry_collection=with_gc,
        with_geometry_cache=with_geocache,
    )

    dest: Path = args.dest.resolve()
    if args.check:
        mismatches: List[str] = []
        expected_non_stamp = {rel for rel in expected.keys() if rel != "ADO_VENDOR_STAMP.json"}
        for rel, content in expected.items():
            if rel == "ADO_VENDOR_STAMP.json":
                continue
            target = dest / rel
            if not target.exists():
                mismatches.append(f"MISSING: {rel}")
            elif _norm_newlines(target.read_bytes()) != _norm_newlines(content):
                mismatches.append(f"MODIFIED: {rel}")
        stamp_target = dest / "ADO_VENDOR_STAMP.json"
        if not stamp_target.exists():
            mismatches.append("MISSING: ADO_VENDOR_STAMP.json")
        else:
            try:
                actual_stamp = json.loads(stamp_target.read_text(encoding="utf-8"))
                expected_stamp = json.loads(expected["ADO_VENDOR_STAMP.json"].decode("utf-8"))
                for key in ("namespace", "slices", "flags", "files"):
                    if actual_stamp.get(key) != expected_stamp.get(key):
                        mismatches.append(f"STAMP_MISMATCH: ADO_VENDOR_STAMP.json[{key}]")
            except Exception as exc:
                mismatches.append(f"INVALID_STAMP: ADO_VENDOR_STAMP.json ({exc})")
        if dest.exists():
            for existing_cpp in sorted(dest.glob("ADO_*.cpp")):
                rel = existing_cpp.name
                if rel not in expected_non_stamp:
                    mismatches.append(f"ORPHAN: {rel}")
            ado_inc = dest / "ADO"
            if ado_inc.exists():
                for existing_inc in sorted(ado_inc.rglob("*")):
                    if existing_inc.is_file():
                        rel = existing_inc.relative_to(dest).as_posix()
                        if rel not in expected_non_stamp:
                            mismatches.append(f"ORPHAN: {rel}")
        if mismatches:
            print("AgentDataOptics vendor drift detected:", file=sys.stderr)
            for m in mismatches:
                print(f"  - {m}", file=sys.stderr)
            return 1
        print(f"OK: {dest} matches upstream AgentDataOpticsCore ({len(expected) - 1} files).")
        return 0

    if dest.exists():
        # Clean previously vendored ADO headers AND ADO_*.cpp files without nuking unrelated files
        ado_inc = dest / "ADO"
        if ado_inc.exists():
            shutil.rmtree(ado_inc)
        for old_cpp in dest.glob("ADO_*.cpp"):
            old_cpp.unlink()
    dest.mkdir(parents=True, exist_ok=True)

    for rel, content in expected.items():
        target = dest / rel
        target.parent.mkdir(parents=True, exist_ok=True)
        target.write_bytes(content)

    print(
        f"Vendored AgentDataOpticsCore -> {dest}\n"
        f"  ADO_NS={args.namespace}, slices={sorted(selected)}, files={len(expected) - 1}"
    )
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
