#!/usr/bin/env python3
"""Fail when an AICallable WorldContext parameter is not the last argument.

UE Python/MCP callers omit optional world context. If WorldContext is first, a call
such as run_level_grounding_data_optics(actors, ...) binds the actor array to the
world slot.

Fix: move the WorldContext parameter to the end of the UFUNCTION and give it a
default of nullptr. CaptureFullDetailShowcaseScreenshot is the documented exception:
its Python signature starts with world_or_none.
"""

from __future__ import annotations

import argparse
import re
import sys
from pathlib import Path

# Documented Python signature starts with world_or_none.
ALLOW_WORLD_FIRST = {"CaptureFullDetailShowcaseScreenshot"}


def parse_ufunctions(header_text: str) -> list[tuple[str, str, list[str]]]:
    parsed: list[tuple[str, str, list[str]]] = []
    pattern = re.compile(
        r"UFUNCTION\((.*?)\)\s*\n\s*[\w:<>\*]+\s+(\w+)\s*\((.*?)\)\s*(?:const)?\s*;",
        re.S,
    )
    for match in pattern.finditer(header_text):
        meta, name, args = match.group(1), match.group(2), match.group(3)
        params: list[str] = []
        if args.strip():
            for raw in args.split(","):
                decl = raw.split("=")[0].strip()
                if not decl:
                    continue
                params.append(decl.split()[-1].replace("*", "").replace("&", ""))
        parsed.append((name, meta, params))
    return parsed


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--root", type=Path, default=Path(__file__).resolve().parents[2])
    args = parser.parse_args()
    root: Path = args.root.resolve()
    header = (root / "Source/AgentDataOpticsEditor/Public/AgentDataOpticsSubsystem.h").read_text(encoding="utf-8")

    errors: list[str] = []
    checked = 0
    for name, meta, params in parse_ufunctions(header):
        world_match = re.search(r'WorldContext\s*=\s*"([^"]+)"', meta)
        world_params = [p for p in params if p in {"OptionalWorldContext", "WorldContextObject"}]
        if world_match:
            world_params.append(world_match.group(1))
        world_params = list(dict.fromkeys(world_params))
        if not world_params:
            continue
        checked += 1
        world_param = world_params[0]
        if world_param not in params:
            errors.append(
                f"{name} declares WorldContext={world_param} but that parameter is missing. "
                f"Fix: add {world_param} as the last parameter with a nullptr default."
            )
            continue
        if name in ALLOW_WORLD_FIRST:
            if params[0] != world_param:
                errors.append(
                    f"{name} is the documented world-first capture helper, but {world_param} is not first. "
                    "Fix: keep OptionalWorldContext as the first parameter of CaptureFullDetailShowcaseScreenshot."
                )
            continue
        if params[-1] != world_param:
            errors.append(
                f"{name} has world-context parameter {world_param} at position "
                f"{params.index(world_param) + 1} of {len(params)}. "
                f"Fix: move {world_param} to the end of {name} so existing MCP/Python positional "
                "calls keep working when world context is omitted."
            )

    if errors:
        print("WorldContext parameter-order check failed:", file=sys.stderr)
        for error in errors:
            print(f"  - {error}", file=sys.stderr)
        print(f"Counts: worldcontext_ufunctions={checked} violations={len(errors)}", file=sys.stderr)
        return 1

    print(f"OK: {checked} world-context UFUNCTIONs keep world context trailing or documented world-first.")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
