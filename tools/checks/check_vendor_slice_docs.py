#!/usr/bin/env python3
"""Fail when vendor_ado.py slices drift from Core sources, the vendoring guide, or README.

Fix:
  1. Add every Source/AgentDataOpticsCore Public/Private ADO file except ADO_Config.h
     to tools/vendor_ado.py SLICE_FILES.
  2. List every SLICE_FILES key in docs/vendoring-guide.md section 2.
  3. List every SLICE_FILES key in the README slice reference.
"""

from __future__ import annotations

import argparse
import ast
from collections import Counter
import re
import sys
from pathlib import Path


def load_slice_files(vendor_py: Path) -> dict[str, list[str]]:
    module = ast.parse(vendor_py.read_text(encoding="utf-8"))
    for node in module.body:
        value = None
        if isinstance(node, ast.Assign):
            for target in node.targets:
                if isinstance(target, ast.Name) and target.id == "SLICE_FILES":
                    value = node.value
        elif isinstance(node, ast.AnnAssign) and isinstance(node.target, ast.Name) and node.target.id == "SLICE_FILES":
            value = node.value
        if value is not None:
            parsed = ast.literal_eval(value)
            if not isinstance(parsed, dict):
                raise TypeError("SLICE_FILES must be a dict")
            return parsed
    raise RuntimeError(f"SLICE_FILES not found in {vendor_py}")


def extract_guide_slices(guide_text: str) -> set[str] | None:
    section = re.search(
        r"^##\s+2\.\s+Available Slices\b.*?(?=^##\s+|\Z)",
        guide_text,
        flags=re.M | re.S,
    )
    if not section:
        return None
    return set(re.findall(r"^\|\s*`([a-z0-9_]+)`", section.group(0), flags=re.M))


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--root", type=Path, default=Path(__file__).resolve().parents[2])
    args = parser.parse_args()
    root: Path = args.root.resolve()

    slices = load_slice_files(root / "tools/vendor_ado.py")
    all_listed = [name for files in slices.values() for name in files]
    listed = set(all_listed)
    public = root / "Source/AgentDataOpticsCore/Public/ADO"
    private = root / "Source/AgentDataOpticsCore/Private/ADO"
    public_disk = {path.name for path in public.iterdir() if path.is_file()}
    private_disk = {path.name for path in private.iterdir() if path.is_file()}
    disk = public_disk | private_disk

    errors: list[str] = []
    dup_listed = sorted(name for name, count in Counter(all_listed).items() if count > 1)
    if dup_listed:
        errors.append(
            "SLICE_FILES lists duplicate files across slices: "
            + ", ".join(dup_listed)
            + ". Fix: assign each Core file to exactly one slice in tools/vendor_ado.py."
        )

    missing_from_vendor = sorted(disk - listed - {"ADO_Config.h"})
    missing_from_disk = sorted(listed - disk)
    if missing_from_vendor:
        errors.append(
            "Core files missing from tools/vendor_ado.py SLICE_FILES: "
            + ", ".join(missing_from_vendor)
            + ". Fix: add each file to the matching slice in SLICE_FILES so vendored copies stay complete."
        )
    if missing_from_disk:
        errors.append(
            "SLICE_FILES names files that are not in AgentDataOpticsCore: "
            + ", ".join(missing_from_disk)
            + ". Fix: restore the files or remove the stale SLICE_FILES entries."
        )

    wrong_dir: list[str] = []
    for name in sorted(listed & disk):
        if name.endswith((".h", ".inl")) and name not in public_disk:
            wrong_dir.append(f"{name} (expected in Public/ADO)")
        elif not name.endswith((".h", ".inl")) and name not in private_disk:
            wrong_dir.append(f"{name} (expected in Private/ADO)")
    if wrong_dir:
        errors.append(
            "Core files are in the wrong Public/Private folder for vendor_ado.py: "
            + ", ".join(wrong_dir)
            + ". Fix: keep .h/.inl in Public/ADO and .cpp in Private/ADO."
        )

    guide = (root / "docs/vendoring-guide.md").read_text(encoding="utf-8")
    guide_slices = extract_guide_slices(guide)
    if guide_slices is None:
        errors.append(
            "docs/vendoring-guide.md is missing the '## 2. Available Slices' section. "
            "Fix: restore section 2 with a table row for every vendor_ado.py slice."
        )
    else:
        missing_guide = sorted(set(slices) - guide_slices)
        extra_guide = sorted(guide_slices - set(slices))
        if missing_guide:
            errors.append(
                "docs/vendoring-guide.md is missing slices: "
                + ", ".join(missing_guide)
                + ". Fix: add a table row for each slice in section 2. Available Slices."
            )
        if extra_guide:
            errors.append(
                "docs/vendoring-guide.md lists unknown slices: "
                + ", ".join(extra_guide)
                + ". Fix: remove the stale rows or add the slices to vendor_ado.py."
            )

    readme = (root / "README.md").read_text(encoding="utf-8")
    readme_match = re.search(r"slice reference \(([^)]+)\)", readme)
    if not readme_match:
        errors.append(
            "README.md is missing the vendoring slice reference list. "
            "Fix: restore 'slice reference (`core`, ...)' with every vendor_ado.py slice."
        )
    else:
        readme_slices = set(re.findall(r"`([^`]+)`", readme_match.group(1)))
        missing_readme = sorted(set(slices) - readme_slices)
        extra_readme = sorted(readme_slices - set(slices))
        if missing_readme:
            errors.append(
                "README.md slice reference is missing: "
                + ", ".join(missing_readme)
                + ". Fix: add the missing slice names to the README vendoring sentence."
            )
        if extra_readme:
            errors.append(
                "README.md slice reference lists unknown slices: "
                + ", ".join(extra_readme)
                + ". Fix: remove the stale names or add the slices to vendor_ado.py."
            )

    if errors:
        print("Vendor slice/docs parity check failed:", file=sys.stderr)
        for error in errors:
            print(f"  - {error}", file=sys.stderr)
        print(
            f"Counts: slices={len(slices)} listed_files={len(listed)} core_files={len(disk)}",
            file=sys.stderr,
        )
        return 1

    print(
        f"OK: {len(slices)} slices, {len(listed)} vendored files, "
        "vendoring guide, and README slice lists match Core sources."
    )
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
