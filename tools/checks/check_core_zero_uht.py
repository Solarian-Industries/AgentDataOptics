#!/usr/bin/env python3
"""Fail when Core or optional adapter modules gain UHT reflection macros.

Vendoring depends on AgentDataOpticsCore staying UCLASS/USTRUCT/UENUM-free so
host plugins can embed it under a private ADO_NS without reflection collisions.
README also requires the Groom and GeoCache adapters to stay UHT-free.

Fix: keep UHT types in AgentDataOpticsEditor. Move any new UCLASS/USTRUCT/UENUM
or .generated.h include out of Core and the optional adapter modules.
"""

from __future__ import annotations

import argparse
import re
import sys
from pathlib import Path

FORBIDDEN = re.compile(r"\b(UCLASS|USTRUCT|UENUM|GENERATED_BODY)\b|#include\s+\".*\.generated\.h\"")
MODULES = (
    "Source/AgentDataOpticsCore",
    "Source/AgentDataOpticsGroom",
    "Source/AgentDataOpticsGeoCache",
)


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--root", type=Path, default=Path(__file__).resolve().parents[2])
    args = parser.parse_args()
    root: Path = args.root.resolve()
    hits: list[str] = []
    files = 0
    scanned_modules = 0
    for module in MODULES:
        module_dir = root / module
        if not module_dir.exists():
            continue
        scanned_modules += 1
        for path in sorted(module_dir.rglob("*")):
            if path.suffix not in {".h", ".hpp", ".inl", ".cpp"}:
                continue
            files += 1
            for lineno, line in enumerate(path.read_text(encoding="utf-8", errors="ignore").splitlines(), 1):
                if FORBIDDEN.search(line):
                    rel = path.relative_to(root).as_posix()
                    hits.append(f"{rel}:{lineno}: {line.strip()}")

    if hits or files == 0:
        print("Zero-UHT module check failed:", file=sys.stderr)
        if files == 0:
            print("  - no Core/adapter source files found", file=sys.stderr)
        for hit in hits:
            print(f"  - {hit}", file=sys.stderr)
        print(
            "Fix: remove UCLASS/USTRUCT/UENUM/GENERATED_BODY/.generated.h from "
            "AgentDataOpticsCore, AgentDataOpticsGroom, and AgentDataOpticsGeoCache. "
            "Keep reflection types in AgentDataOpticsEditor.",
            file=sys.stderr,
        )
        print(
            f"Counts: modules={scanned_modules} files={files} uht_hits={len(hits)}",
            file=sys.stderr,
        )
        return 1

    print(f"OK: {files} Core/adapter files across {scanned_modules} modules contain zero UHT macros.")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
