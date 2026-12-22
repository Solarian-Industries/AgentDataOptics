#!/usr/bin/env python3
"""Repeatable live-D3D12 / Hardware-RHI GPU test runner for AgentDataOptics.

Runs `tools/ue_live_d3d12_optics_suite.py` inside offscreen `UnrealEditor.exe -RenderOffscreen -ExecutePythonScript=...`
by default (or headless `UnrealEditor-Cmd.exe -run=pythonscript -AllowCommandletRendering` with `--commandlet`) on real
D3D12/Vulkan/Metal GPU RHI (NOT `-NullRHI`), exercising:
  - Runtime self-discovery (`GetAgentCapabilitiesJson` / `GetAgentQuickstartGuide`)
  - Real GPU `RTF_RGBA32f` G-Buffer AOVs (`RunMeshDataOptics`) & 4-Angle Mesh Optics (`RunMeshFourAngleDataOptics`)
  - 8-Angle Full-Sphere Multi-Component Sweep (`RunActorMultiComponentDataOptics`) & Modular Seam Differential (`RunModularSeamDifferentialOptics`)
  - Two-sided 3D Garment Fit + `GarmentStyle` presets + Multi-Layer Support (`RunMultiLayerGarmentFitDataOptics`)
    + 4-panel Tailor's Cutaway PNG generation
  - 3D Mirrored Surface Symmetry + 512px 4-view Glossy Face ROI Matcap PNG (`RunContourAndSymmetryDataOptics`)
  - 4-Angle Polar-Included Orbit Lumen Lookdev GPU Audit + NaN Firefly Guard & WorldGrid/Coal/Snow traps (`RunLumenLookdevDataOptics`)
  - Multi-Footprint Level Grounding on 25-deg Sloped Ramp (`RunLevelGroundingDataOptics`)
  - Live Slate UMG `FWidgetRenderer` + Ultrawide 32:9 Safe-Zone & Local Panel-vs-Text WCAG HUD Check (`RunUmgWidgetDataOptics` / `RunUmgHudPngDataOptics`)
  - Real Built-In Niagara Differential HDR VFX GPU Audit (`RunNiagaraVfxDataOptics`)

Example:
  python tools/run_live_d3d12_tests.py --uproject "C:/Path/To/MyProject.uproject" --out-dir "C:/tmp/ado_live_gpu"
"""

from __future__ import annotations

import argparse
import json
import os
import subprocess
import sys
import tempfile
from pathlib import Path


DEFAULT_UE_CMDS = [
    r"C:\Program Files\Epic Games\UE_5.9\Engine\Binaries\Win64\UnrealEditor-Cmd.exe",
    "/Users/Shared/Epic Games/UE_5.9/Engine/Binaries/Mac/UnrealEditor.app/Contents/MacOS/UnrealEditor",
    "/opt/UnrealEngine/UE_5.9/Engine/Binaries/Linux/UnrealEditor",
]


def resolve_ue_cmd(explicit: str | None) -> Path:
    if explicit:
        p = Path(explicit)
        if not p.is_file():
            raise FileNotFoundError(f"UnrealEditor-Cmd not found: {p}")
        return p
    env_p = os.environ.get("UE_EDITOR_CMD")
    if env_p and Path(env_p).is_file():
        return Path(env_p)
    for cand in DEFAULT_UE_CMDS:
        if Path(cand).is_file():
            return Path(cand)
    raise FileNotFoundError(
        "Could not locate UnrealEditor; pass --ue-cmd or set UE_EDITOR_CMD."
    )


def main() -> int:
    ap = argparse.ArgumentParser(description="Run AgentDataOptics live hardware-RHI (D3D12) GPU test suite.")
    ap.add_argument("--uproject", required=True, help="Path to a UE 5.9+ .uproject with AgentDataOptics enabled.")
    ap.add_argument("--ue-cmd", default=None, help="Path to UnrealEditor.exe (or UnrealEditor-Cmd.exe with --commandlet).")
    ap.add_argument("--commandlet", action="store_true", help="Run via headless UnrealEditor-Cmd.exe -run=pythonscript -AllowCommandletRendering instead of default offscreen UnrealEditor.exe (skips Slate UMG & Niagara world manager).")
    ap.add_argument("--out-dir", default=None, help="Directory for live GPU diagnostic PNGs & live_d3d12_report.json.")
    ap.add_argument("--timeout", type=int, default=300, help="Subprocess timeout in seconds (default: 300).")
    args = ap.parse_args()

    uproject = Path(args.uproject).resolve()
    if not uproject.is_file():
        print(f"ERROR: .uproject not found: {uproject}", file=sys.stderr)
        return 2

    ue_cmd = resolve_ue_cmd(args.ue_cmd)
    use_editor_mode = not args.commandlet
    cmd_name_lower = ue_cmd.name.lower()
    if use_editor_mode and cmd_name_lower == "unrealeditor-cmd.exe":
        gui_exe = ue_cmd.with_name("UnrealEditor.exe")
        if gui_exe.is_file():
            ue_cmd = gui_exe
    elif (not use_editor_mode) and cmd_name_lower == "unrealeditor.exe":
        cmd_exe = ue_cmd.with_name("UnrealEditor-Cmd.exe")
        if cmd_exe.is_file():
            ue_cmd = cmd_exe
    suite_script = (Path(__file__).resolve().parent / "ue_live_d3d12_optics_suite.py").resolve()
    if not suite_script.is_file():
        print(f"ERROR: suite script missing: {suite_script}", file=sys.stderr)
        return 2

    out_dir = Path(args.out_dir).resolve() if args.out_dir else Path(tempfile.mkdtemp(prefix="ado_live_gpu_"))
    out_dir.mkdir(parents=True, exist_ok=True)
    report_path = out_dir / "live_d3d12_report.json"
    if report_path.exists():
        report_path.unlink()
    # Remove stale PNGs (including subdirectories like 08_four_angle_mesh) so _png_ok() cannot pass on leftover files
    for stale_png in out_dir.rglob("*.png"):
        stale_png.unlink()

    # Forward slashes avoid UE -script="\u..." Unicode escape bug on Windows paths.
    script_arg = suite_script.as_posix()
    env = dict(os.environ)
    env["ADO_LIVE_TEST_OUT_DIR"] = out_dir.as_posix()
    env["ADO_LIVE_TEST_MODE"] = "editor" if use_editor_mode else "commandlet"
    if use_editor_mode:
        env["ADO_LIVE_TEST_QUIT_EDITOR"] = "1"
        raw_args = [
            str(ue_cmd),
            str(uproject),
            "/Engine/Maps/Entry",
            "-RenderOffscreen",
            "-Unattended",
            "-NoSplash",
            "-NoSound",
            "-NoPause",
        ]
        script_flag = f'-ExecutePythonScript="{script_arg}"'
    else:
        raw_args = [
            str(ue_cmd),
            str(uproject),
            "-run=pythonscript",
            "-AllowCommandletRendering",
            "-DDC-ForceMemoryCache",
            "-Unattended",
            "-NoSplash",
            "-NoSound",
            "-NoLogTimes",
        ]
        script_flag = f'-script="{script_arg}"'

    # On Windows, UE 5.9's -ExecutePythonScript= / -script= parser requires quotes immediately AFTER '='
    # when the path has spaces (list2cmdline would instead emit "-ExecutePythonScript=C:/With Space/..."!).
    if os.name == "nt":
        run_cmd: list[str] | str = subprocess.list2cmdline(raw_args) + " " + script_flag
    else:
        run_cmd = raw_args + [f"-ExecutePythonScript={script_arg}" if use_editor_mode else f"-script={script_arg}"]

    print(f"[AgentDataOptics Live GPU] UE: {ue_cmd}")
    print(f"[AgentDataOptics Live GPU] Project: {uproject}")
    print(f"[AgentDataOptics Live GPU] OutDir: {out_dir}")
    log_path = out_dir / "ue_live_d3d12_stdout.log"
    try:
        proc = subprocess.run(
            run_cmd,
            env=env,
            capture_output=True,
            text=True,
            encoding="utf-8",
            errors="replace",
            timeout=args.timeout,
        )
    except subprocess.TimeoutExpired as exc:
        out_txt = exc.stdout.decode("utf-8", errors="replace") if isinstance(exc.stdout, bytes) else (exc.stdout or "")
        err_txt = exc.stderr.decode("utf-8", errors="replace") if isinstance(exc.stderr, bytes) else (exc.stderr or "")
        log_path.write_text(out_txt[-250000:] + "\n--- STDERR (TIMEOUT) ---\n" + err_txt[-50000:], encoding="utf-8")
        print(f"FAIL: UE timed out after {args.timeout}s. Partial log saved to {log_path}", file=sys.stderr)
        return 1

    log_path.write_text(
        proc.stdout[-250000:] + "\n--- STDERR ---\n" + proc.stderr[-50000:],
        encoding="utf-8",
    )

    if not report_path.is_file():
        print(f"FAIL: UE exited rc={proc.returncode} without writing {report_path}", file=sys.stderr)
        print(f"See log: {log_path}", file=sys.stderr)
        tail = "\n".join(proc.stdout.splitlines()[-40:])
        print(tail, file=sys.stderr)
        return 1

    rep = json.loads(report_path.read_text(encoding="utf-8"))
    print(
        f"\n=== AgentDataOptics Live GPU Report (UE {rep.get('engine_version')} | RHI={rep.get('rhi_name')} "
        f"| HardwareRHI={rep.get('hardware_rhi_available')} | UE_RC={proc.returncode}) ==="
    )
    for t in rep.get("tests", []):
        tag = "PASS" if t.get("passed") else "FAIL"
        print(f"  [{tag}] {t.get('name'):38s} | {t.get('detail', '')}")
    if rep.get("generated_pngs"):
        print("\nGenerated diagnostic PNGs:")
        for p in rep["generated_pngs"]:
            sz = Path(p).stat().st_size if Path(p).is_file() else 0
            print(f"  - {p} ({sz:,} bytes)")

    passed_n = sum(1 for t in rep.get("tests", []) if t.get("passed"))
    total_n = len(rep.get("tests", []))
    ok = (proc.returncode == 0) and bool(rep.get("all_passed")) and bool(rep.get("hardware_rhi_available"))
    if proc.returncode != 0:
        print(f"FAIL: UE exited with non-zero return code {proc.returncode} (see {log_path})", file=sys.stderr)
    print(f"\nSUMMARY: {passed_n}/{total_n} passed | rc={proc.returncode} | overall={'PASS' if ok else 'FAIL'} | report={report_path}")
    return 0 if ok else 1


if __name__ == "__main__":
    raise SystemExit(main())
