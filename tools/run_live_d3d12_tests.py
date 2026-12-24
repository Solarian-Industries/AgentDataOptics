#!/usr/bin/env python3
"""Repeatable live-D3D12 / Hardware-RHI GPU test runner for AgentDataOptics.

Runs `tools/ue_live_d3d12_optics_suite.py` inside offscreen `UnrealEditor-Cmd.exe -RenderOffscreen -ExecutePythonScript=...`
by default (or headless `UnrealEditor-Cmd.exe -run=pythonscript -AllowCommandletRendering` with `--commandlet`) on real
D3D12/Vulkan/Metal GPU RHI (NOT `-NullRHI`), capturing full logs via `-stdout -AllowStdOutLogVerbosity -UTF8Output -ABSLOG=...`
and failing on any UE `Ensure`, `Assertion`, `Fatal`, or `LogPython: Error:` line.

Exercises:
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
import re
import subprocess
import sys
import tempfile
from pathlib import Path


DEFAULT_UE_CMDS = [
    r"C:\Program Files\Epic Games\UE_5.9\Engine\Binaries\Win64\UnrealEditor-Cmd.exe",
    "/Users/Shared/Epic Games/UE_5.9/Engine/Binaries/Mac/UnrealEditor.app/Contents/MacOS/UnrealEditor",
    "/opt/UnrealEngine/UE_5.9/Engine/Binaries/Linux/UnrealEditor",
]

FATAL_LOG_PATTERNS = (
    re.compile(r"Ensure condition failed", re.IGNORECASE),
    re.compile(r"Assertion failed", re.IGNORECASE),
    re.compile(r"Fatal error:", re.IGNORECASE),
    re.compile(r"LogPython:\s*Error:", re.IGNORECASE),
)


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


def _find_fatal_log_lines(log_text: str) -> list[str]:
    hits: list[str] = []
    for line in log_text.splitlines():
        if any(pat.search(line) for pat in FATAL_LOG_PATTERNS):
            hits.append(line.strip())
    return hits


def main() -> int:
    ap = argparse.ArgumentParser(description="Run AgentDataOptics live hardware-RHI (D3D12) GPU test suite.")
    ap.add_argument("--uproject", required=True, help="Path to a UE 5.9+ .uproject with AgentDataOptics enabled.")
    ap.add_argument("--ue-cmd", default=None, help="Path to UnrealEditor-Cmd.exe (preferred on Windows so stdout is captured).")
    ap.add_argument("--commandlet", action="store_true", help="Run via headless UnrealEditor-Cmd.exe -run=pythonscript -AllowCommandletRendering instead of default offscreen -RenderOffscreen -ExecutePythonScript= (skips Slate UMG & Niagara world manager).")
    ap.add_argument("--out-dir", default=None, help="Directory for live GPU diagnostic PNGs & live_d3d12_report.json.")
    ap.add_argument("--timeout", type=int, default=300, help="Subprocess timeout in seconds (default: 300).")
    args = ap.parse_args()

    uproject = Path(args.uproject).resolve()
    if not uproject.is_file():
        print(f"ERROR: .uproject not found: {uproject}", file=sys.stderr)
        return 2

    ue_cmd = resolve_ue_cmd(args.ue_cmd)
    use_editor_mode = not args.commandlet
    # On Windows, UnrealEditor.exe is a GUI-subsystem binary that drops stdout pipes; always prefer
    # sibling UnrealEditor-Cmd.exe in BOTH offscreen editor and commandlet modes so logs stream cleanly.
    if ue_cmd.name.lower() == "unrealeditor.exe":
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
    abs_log_path = out_dir / "ue_live_d3d12_engine.log"
    if report_path.exists():
        report_path.unlink()
    if abs_log_path.exists():
        abs_log_path.unlink()
    # Remove stale PNGs (including subdirectories like 08_four_angle_mesh) so _png_ok() cannot pass on leftover files
    for stale_png in out_dir.rglob("*.png"):
        stale_png.unlink()

    # Forward slashes avoid UE -script="\u..." Unicode escape bug on Windows paths.
    script_arg = suite_script.as_posix()
    abs_log_arg = abs_log_path.as_posix()
    env = dict(os.environ)
    env["ADO_LIVE_TEST_OUT_DIR"] = out_dir.as_posix()
    env["ADO_LIVE_TEST_MODE"] = "editor" if use_editor_mode else "commandlet"
    env.pop("ADO_LIVE_TEST_QUIT_EDITOR", None)

    common_log_flags = [
        "-stdout",
        "-AllowStdOutLogVerbosity",
        "-UTF8Output",
    ]
    if use_editor_mode:
        raw_args = [
            str(ue_cmd),
            str(uproject),
            "/Engine/Maps/Entry",
            "-RenderOffscreen",
            "-Unattended",
            "-NoSplash",
            "-NoSound",
            "-NoPause",
            *common_log_flags,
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
            *common_log_flags,
        ]
        script_flag = f'-script="{script_arg}"'

    # On Windows, UE 5.9's -ExecutePythonScript= / -script= / -ABSLOG= parser requires quotes immediately AFTER '='
    # when the path has spaces (list2cmdline would instead emit "-ExecutePythonScript=C:/With Space/..."!).
    if os.name == "nt":
        abs_log_flag = f'-ABSLOG="{abs_log_arg}"'
        run_cmd: list[str] | str = subprocess.list2cmdline(raw_args) + " " + abs_log_flag + " " + script_flag
    else:
        run_cmd = raw_args + [
            f"-ABSLOG={abs_log_arg}",
            f"-ExecutePythonScript={script_arg}" if use_editor_mode else f"-script={script_arg}",
        ]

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
        if not out_txt.strip() and abs_log_path.is_file():
            out_txt = abs_log_path.read_text(encoding="utf-8", errors="replace")
        log_path.write_text(out_txt[-250000:] + "\n--- STDERR (TIMEOUT) ---\n" + err_txt[-50000:], encoding="utf-8")
        print(f"FAIL: UE timed out after {args.timeout}s. Partial log saved to {log_path}", file=sys.stderr)
        return 1

    stdout_txt = proc.stdout or ""
    abs_log_txt = abs_log_path.read_text(encoding="utf-8", errors="replace") if abs_log_path.is_file() else ""
    effective_log = stdout_txt if stdout_txt.strip() else abs_log_txt
    log_path.write_text(
        effective_log[-250000:] + "\n--- STDERR ---\n" + (proc.stderr or "")[-50000:],
        encoding="utf-8",
    )

    # Scan both stdout and -ABSLOG (commandlets or GUI binaries may route some lines only to -ABSLOG)
    combined_scan_text = stdout_txt + "\n" + abs_log_txt + "\n" + (proc.stderr or "")
    fatal_hits = _find_fatal_log_lines(combined_scan_text)

    if not report_path.is_file():
        print(f"FAIL: UE exited rc={proc.returncode} without writing {report_path}", file=sys.stderr)
        print(f"See log: {log_path}", file=sys.stderr)
        tail = "\n".join(effective_log.splitlines()[-40:])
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
    ok = (
        (proc.returncode == 0)
        and bool(rep.get("all_passed"))
        and bool(rep.get("hardware_rhi_available"))
        and (len(fatal_hits) == 0)
    )
    if proc.returncode != 0:
        print(f"FAIL: UE exited with non-zero return code {proc.returncode} (see {log_path})", file=sys.stderr)
    if fatal_hits:
        print(f"FAIL: Detected {len(fatal_hits)} UE Ensure/Assertion/Fatal/Python Error line(s) in log:", file=sys.stderr)
        for hit in fatal_hits[:10]:
            print(f"  - {hit}", file=sys.stderr)
    print(f"\nSUMMARY: {passed_n}/{total_n} passed | rc={proc.returncode} | fatal_log_hits={len(fatal_hits)} | overall={'PASS' if ok else 'FAIL'} | report={report_path}")
    return 0 if ok else 1


if __name__ == "__main__":
    raise SystemExit(main())
