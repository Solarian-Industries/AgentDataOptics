#!/usr/bin/env python3
"""Fail when runtime self-discovery entry points are missing.

Source-less MCP/Python agents orient through GetAgentCapabilitiesJson() and
GetAgentQuickstartGuide(). Both must stay declared on UAgentDataOpticsSubsystem
and implemented in the Editor module.

Fix: restore the two zero-argument discovery UFUNCTIONs and their implementations.
"""

from __future__ import annotations

import argparse
import re
import sys
from pathlib import Path

REQUIRED = (
    "GetAgentCapabilitiesJson",
    "GetAgentQuickstartGuide",
)
HEADER = Path("Source/AgentDataOpticsEditor/Public/AgentDataOpticsSubsystem.h")
CPP = Path("Source/AgentDataOpticsEditor/Private/AgentDataOpticsSubsystem.cpp")


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--root", type=Path, default=Path(__file__).resolve().parents[2])
    args = parser.parse_args()
    root: Path = args.root.resolve()
    header = (root / HEADER).read_text(encoding="utf-8")
    cpp = (root / CPP).read_text(encoding="utf-8")

    errors: list[str] = []
    for name in REQUIRED:
        if not re.search(rf"\b{name}\s*\(", header):
            errors.append(f"{HEADER.as_posix()} is missing {name}")
        if not re.search(rf"UAgentDataOpticsSubsystem::{name}\s*\(", cpp):
            errors.append(f"{CPP.as_posix()} is missing UAgentDataOpticsSubsystem::{name}")

    if not re.search(r"\bMakeLens\s*\(", cpp):
        errors.append(f"{CPP.as_posix()} is missing GetAgentCapabilitiesJson MakeLens entries")

    if errors:
        print("Discovery entry-point check failed:", file=sys.stderr)
        for err in errors:
            print(f"  - {err}", file=sys.stderr)
        print(
            "Fix: keep GetAgentCapabilitiesJson() and GetAgentQuickstartGuide() declared "
            "and implemented so source-less agents can orient in one call.",
            file=sys.stderr,
        )
        print(f"Counts: required={len(REQUIRED)} missing={len(errors)}", file=sys.stderr)
        return 1

    print("OK: GetAgentCapabilitiesJson and GetAgentQuickstartGuide are declared and implemented.")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
