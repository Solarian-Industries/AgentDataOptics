#!/usr/bin/env python3
"""Fail when a UAgentDataOpticsSubsystem UFUNCTION is missing MCP annotations.

UE 5.9 native MCP discovers tools through AICallable plus AIAccessMode
(Read / Write / Execute). Without those meta tags the toolset stays invisible
to source-less agents.

Fix: add meta = (AICallable, AIAccessMode = "Read"|"Write"|"Execute") to every
UFUNCTION on UAgentDataOpticsSubsystem. AutoFix* methods must use Write.
"""

from __future__ import annotations

import argparse
import re
import sys
from pathlib import Path

HEADER = Path("Source/AgentDataOpticsEditor/Public/AgentDataOpticsSubsystem.h")
UFUNCTION_RE = re.compile(
    r"UFUNCTION\s*\((.*?)\)\s*\n\s*[\w:<>\*]+\s+(\w+)\s*\(",
    re.S,
)
VALID_MODES = {"Read", "Write", "Execute"}


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--root", type=Path, default=Path(__file__).resolve().parents[2])
    args = parser.parse_args()
    root: Path = args.root.resolve()
    text = (root / HEADER).read_text(encoding="utf-8")

    errors: list[str] = []
    total = 0
    for match in UFUNCTION_RE.finditer(text):
        total += 1
        meta, name = match.group(1), match.group(2)
        if "AICallable" not in meta:
            errors.append(f"{name} is missing AICallable")
        mode_match = re.search(r'AIAccessMode\s*=\s*"(\w+)"', meta)
        if not mode_match:
            errors.append(f"{name} is missing AIAccessMode")
            continue
        mode = mode_match.group(1)
        if mode not in VALID_MODES:
            errors.append(f"{name} has invalid AIAccessMode {mode!r}")
        if name.startswith("AutoFix") and mode != "Write":
            errors.append(f"{name} must use AIAccessMode = \"Write\" (found {mode})")

    if total == 0:
        errors.append("no UFUNCTION methods found in AgentDataOpticsSubsystem.h")

    if errors:
        print("AICallable / AIAccessMode check failed:", file=sys.stderr)
        for err in errors:
            print(f"  - {err}", file=sys.stderr)
        print(
            "Fix: annotate every UAgentDataOpticsSubsystem UFUNCTION with "
            "AICallable and AIAccessMode = \"Read\", \"Write\", or \"Execute\". "
            "AutoFix methods must use Write.",
            file=sys.stderr,
        )
        print(f"Counts: ufunctions={total} annotation_errors={len(errors)}", file=sys.stderr)
        return 1

    print(f"OK: {total} UAgentDataOpticsSubsystem UFUNCTIONs are AICallable with AIAccessMode.")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
