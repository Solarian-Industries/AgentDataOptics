#!/usr/bin/env python3
"""Fail when UAgentDataOpticsSubsystem tools drift from capabilities JSON, SKILL.md, or README counts.

Fix:
  1. Add every non-discovery UFUNCTION python name to GetAgentCapabilitiesJson() lenses.
  2. Document that same python name in Skills/SKILL.md.
  3. Set README 'All N lenses' and SKILL 'all N tools' to the UFUNCTION count.

Discovery methods get_agent_capabilities_json and get_agent_quickstart_guide stay outside
the lenses array; they are still counted in the  N tools / N lenses claims.
"""

from __future__ import annotations

import argparse
import re
import sys
from pathlib import Path

DISCOVERY_METHODS = {
    "get_agent_capabilities_json",
    "get_agent_quickstart_guide",
}


def to_python_name(cpp_name: str) -> str:
    return re.sub(r"(?<!^)(?=[A-Z])", "_", cpp_name).lower()


def parse_ufunctions(header_text: str) -> list[str]:
    methods: list[str] = []
    lines = header_text.splitlines()
    for i, line in enumerate(lines):
        if "UFUNCTION" not in line:
            continue
        for follow in lines[i + 1 : i + 8]:
            match = re.search(r"\b([A-Z][A-Za-z0-9]+)\s*\(", follow)
            if match:
                methods.append(to_python_name(match.group(1)))
                break
    return methods


def parse_capability_lenses(cpp_text: str) -> list[str]:
    return re.findall(r'MakeLens\(TEXT\("([^"]+)"\)', cpp_text)


def parse_skill_methods(skill_text: str) -> set[str]:
    return set(re.findall(r"`([a-z][a-z0-9_]*)\(", skill_text))


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--root", type=Path, default=Path(__file__).resolve().parents[2])
    args = parser.parse_args()
    root: Path = args.root.resolve()

    header = (root / "Source/AgentDataOpticsEditor/Public/AgentDataOpticsSubsystem.h").read_text(encoding="utf-8")
    cpp = (root / "Source/AgentDataOpticsEditor/Private/AgentDataOpticsSubsystem.cpp").read_text(encoding="utf-8")
    readme = (root / "README.md").read_text(encoding="utf-8")

    ufunctions = parse_ufunctions(header)
    lenses = parse_capability_lenses(cpp)
    errors: list[str] = []

    if not ufunctions:
        errors.append("No UFUNCTION methods found in AgentDataOpticsSubsystem.h.")
    if len(ufunctions) != len(set(ufunctions)):
        errors.append("Duplicate UFUNCTION python names in AgentDataOpticsSubsystem.h.")

    expected_lenses = [name for name in ufunctions if name not in DISCOVERY_METHODS]
    missing_lenses = [name for name in expected_lenses if name not in lenses]
    extra_lenses = [name for name in lenses if name not in expected_lenses]
    if missing_lenses:
        errors.append(
            "GetAgentCapabilitiesJson() is missing lens entries for: "
            + ", ".join(missing_lenses)
            + ". Fix: add MakeLens(TEXT(\"<python_method>\"), ...) for each missing UFUNCTION."
        )
    if extra_lenses:
        errors.append(
            "GetAgentCapabilitiesJson() lists methods that are not UFUNCTIONs: "
            + ", ".join(extra_lenses)
            + ". Fix: remove the stale MakeLens entries or restore the UFUNCTION."
        )
    if len(lenses) != len(expected_lenses):
        errors.append(
            f"Capabilities lenses={len(lenses)} but non-discovery UFUNCTIONs={len(expected_lenses)}. "
            "Fix: keep GetAgentCapabilitiesJson() lenses in 1:1 parity with subsystem UFUNCTIONs "
            "except get_agent_capabilities_json and get_agent_quickstart_guide."
        )

    skill_path = root / "Skills/SKILL.md"
    if skill_path.is_file():
        skill_methods = parse_skill_methods(skill_path.read_text(encoding="utf-8"))
        missing_skill = [name for name in ufunctions if name not in skill_methods]
        if missing_skill:
            errors.append(
                "Skills/SKILL.md does not document UFUNCTION python methods: "
                + ", ".join(missing_skill)
                + ". Fix: add each method to the Lens Catalog in Skills/SKILL.md and mirror the copies."
            )
        skill_count = re.search(r"all (\d+) tools", skill_path.read_text(encoding="utf-8"))
        if not skill_count:
            errors.append(
                "Skills/SKILL.md is missing the 'all N tools' claim. "
                "Fix: write 'Inspect all N tools' with N equal to the UFUNCTION count."
            )
        elif int(skill_count.group(1)) != len(ufunctions):
            errors.append(
                f"Skills/SKILL.md claims {skill_count.group(1)} tools but the subsystem exposes "
                f"{len(ufunctions)} UFUNCTIONs. Fix: update the skill count to {len(ufunctions)}."
            )
    else:
        errors.append("Skills/SKILL.md is missing. Fix: restore the UE 5.9 MCP skill copy.")

    readme_count = re.search(r"All (\d+) lenses", readme)
    if not readme_count:
        errors.append(
            "README.md is missing the 'All N lenses' claim. "
            "Fix: write 'All N lenses & AutoFixes' with N equal to the UFUNCTION count."
        )
    elif int(readme_count.group(1)) != len(ufunctions):
        errors.append(
            f"README.md claims {readme_count.group(1)} lenses but the subsystem exposes "
            f"{len(ufunctions)} UFUNCTIONs. Fix: update the README count to {len(ufunctions)}."
        )

    if errors:
        print("Agent surface parity check failed:", file=sys.stderr)
        for error in errors:
            print(f"  - {error}", file=sys.stderr)
        print(
            f"Counts: ufunctions={len(ufunctions)} capabilities_lenses={len(lenses)} "
            f"expected_lenses={len(expected_lenses)}",
            file=sys.stderr,
        )
        return 1

    print(
        f"OK: {len(ufunctions)} UFUNCTIONs, {len(lenses)} capabilities lenses, "
        "SKILL.md methods, and README/SKILL counts match."
    )
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
