#!/usr/bin/env python3
"""Fail when an agent-facing UFUNCTION lacks a preceding /** ... */ docstring.

Source-less MCP/Python agents only see reflection tooltips. Every UFUNCTION on
UAgentDataOpticsSubsystem must carry a docstring stating purpose, units, and
failure interpretation.

Fix: add a /** ... */ comment immediately above the UFUNCTION.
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


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--root", type=Path, default=Path(__file__).resolve().parents[2])
    args = parser.parse_args()
    root: Path = args.root.resolve()
    path = root / HEADER
    text = path.read_text(encoding="utf-8")

    missing: list[str] = []
    empty: list[str] = []
    total = 0
    for match in UFUNCTION_RE.finditer(text):
        total += 1
        name = match.group(2)
        before = text[: match.start()].rstrip()
        if not before.endswith("*/"):
            missing.append(name)
            continue
        start = before.rfind("/**")
        end = before.rfind("*/")
        comment = before[start + 3 : end].strip() if start != -1 and end > start else ""
        if len(comment) < 20:
            empty.append(name)

    if missing or empty or total == 0:
        print("UFUNCTION docstring check failed:", file=sys.stderr)
        if total == 0:
            print("  - no UFUNCTION methods found in AgentDataOpticsSubsystem.h", file=sys.stderr)
        for name in missing:
            print(f"  - {name} has no preceding /** ... */ docstring", file=sys.stderr)
        for name in empty:
            print(f"  - {name} docstring is empty or too short", file=sys.stderr)
        print(
            "Fix: add a /** ... */ docstring immediately above every UFUNCTION on "
            "UAgentDataOpticsSubsystem, covering purpose, units, and failure interpretation.",
            file=sys.stderr,
        )
        print(
            f"Counts: ufunctions={total} missing_docstrings={len(missing)} short_docstrings={len(empty)}",
            file=sys.stderr,
        )
        return 1

    print(f"OK: {total} UAgentDataOpticsSubsystem UFUNCTIONs have docstrings.")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
