#!/usr/bin/env python3
"""Package a clean, source-only Epic Fab Code Plugin submission .zip and verify compliance.

Uses Config/FilterPlugin.ini [FilterPlugin] rules plus UE's standard plugin roots
(AgentDataOptics.uplugin, Config/, Resources/, Source/, Shaders/, and Content/ if present),
excluding Binaries/, Build/, Intermediate/, Saved/, tools/, LICENSE, VCS/IDE folders,
and Python caches. Writes atomically via a temp archive and runs
tools/checks/check_fab_compliance.py --zip before replacing the output path.
"""

from __future__ import annotations

import argparse
import json
import os
import sys
import tempfile
import zipfile
from pathlib import Path

_TOOLS_DIR = Path(__file__).resolve().parent
_CHECKS_DIR = _TOOLS_DIR / "checks"
if str(_CHECKS_DIR) not in sys.path:
    sys.path.insert(0, str(_CHECKS_DIR))
import check_fab_compliance as fab_check  # noqa: E402


def _is_inside_packaged_repo_tree(root: Path, candidate: Path) -> bool:
    """Return True if candidate lies inside `root` outside local-only folders (e.g. Saved/)."""
    try:
        rel = candidate.resolve().relative_to(root.resolve())
    except ValueError:
        return False
    if not rel.parts:
        return True
    return rel.parts[0].lower() not in fab_check.LOCAL_NON_PACKAGE_ROOTS_LOWER


def build_fab_zip(root: Path, out_zip: Path) -> tuple[int, list[str]]:
    root = root.resolve()
    out_zip = out_zip.resolve()

    if _is_inside_packaged_repo_tree(root, out_zip):
        return 0, [
            f"Refusing to write Fab archive inside packaged plugin tree ({out_zip}). "
            "Write under Saved/Releases/ or a directory outside the plugin root."
        ]

    uplugins = sorted(root.glob("*.uplugin"))
    if len(uplugins) != 1:
        return 0, [f"Expected exactly 1 .uplugin in {root}, found {len(uplugins)}."]
    plugin_name = uplugins[0].stem

    # Run full repository Fab compliance check first (including all FilterPlugin.ini tag scenarios
    # so tagged disallowed rules like {Win64} /tools/... cannot silently slip into a packaged zip).
    repo_errors, _ = fab_check.check_repo(root)
    if repo_errors:
        return 0, repo_errors

    errors: list[str] = []
    packaged = fab_check.collect_repo_packaged_files(root, plugin_name, errors, include_all_tags=False)
    if errors:
        return 0, errors

    out_zip.parent.mkdir(parents=True, exist_ok=True)
    fd, tmp_name = tempfile.mkstemp(prefix=f".{out_zip.stem}.", suffix=".tmp.zip", dir=str(out_zip.parent))
    os.close(fd)
    tmp_zip = Path(tmp_name)

    try:
        with zipfile.ZipFile(tmp_zip, "w", compression=zipfile.ZIP_DEFLATED, compresslevel=9) as zf:
            for rel, disk_path in packaged:
                if disk_path.resolve() in {out_zip, tmp_zip.resolve()}:
                    continue
                arcname = f"{plugin_name}/{rel}"
                zf.write(disk_path, arcname=arcname)

        zip_errors, _ = fab_check.check_zip(tmp_zip)
        if zip_errors:
            return 0, zip_errors

        os.replace(tmp_zip, out_zip)
        return len(packaged), []
    finally:
        tmp_zip.unlink(missing_ok=True)


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--root", type=Path, default=Path(__file__).resolve().parents[1])
    parser.add_argument(
        "--out",
        type=Path,
        default=None,
        help="Output .zip path (default: Saved/Releases/<PluginName>_<VersionName>_UE<EngineMajorMinor>_Fab.zip).",
    )
    args = parser.parse_args(argv)
    root = args.root.resolve()

    if args.out is None:
        uplugin_path = next(iter(sorted(root.glob("*.uplugin"))), None)
        if uplugin_path is None:
            print(f"ERROR: No .uplugin found in {root}", file=sys.stderr)
            return 1
        try:
            meta = json.loads(uplugin_path.read_text(encoding="utf-8-sig"))
        except json.JSONDecodeError as exc:
            print(f"ERROR: {uplugin_path} is not valid JSON: {exc}", file=sys.stderr)
            return 1
        ver = meta.get("VersionName", "1.0.0")
        eng = ".".join(str(meta.get("EngineVersion", "5.9.0")).split(".")[:2])
        out_zip = root / "Saved" / "Releases" / f"{uplugin_path.stem}_{ver}_UE{eng}_Fab.zip"
    else:
        out_zip = args.out.resolve()

    count, errors = build_fab_zip(root, out_zip)
    if errors:
        print("Fab zip packaging FAILED:", file=sys.stderr)
        for err in errors:
            print(f"  - {err}", file=sys.stderr)
        return 1

    print(f"OK: Built Fab-compliant archive {out_zip} ({count} files, verified by check_fab_compliance.py).")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
