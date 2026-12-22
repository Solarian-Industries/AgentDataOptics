#!/usr/bin/env python3
"""Fail when Fab/plugin packaging omits agent skills or ships Python cache files.

Fix Config/FilterPlugin.ini so it contains:
  /Skills/...
  /AgentSkills/...
  /docs/...
  /README.md
  -/tools/__pycache__/...
  -/tools/.../*.pyc
"""

from __future__ import annotations

import argparse
import sys
from pathlib import Path

REQUIRED = (
    "/README.md",
    "/Skills/...",
    "/AgentSkills/...",
    "/docs/...",
)
REQUIRED_EXCLUDES = (
    "-/tools/__pycache__/...",
    "-/tools/.../*.pyc",
)


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--root", type=Path, default=Path(__file__).resolve().parents[2])
    args = parser.parse_args()
    root: Path = args.root.resolve()
    ini_path = root / "Config/FilterPlugin.ini"
    text = ini_path.read_text(encoding="utf-8")
    lines = {line.strip() for line in text.splitlines() if line.strip() and not line.strip().startswith(";")}

    errors: list[str] = []
    missing = [item for item in REQUIRED if item not in lines]
    missing_excludes = [item for item in REQUIRED_EXCLUDES if item not in lines]
    if missing:
        errors.append(
            "Config/FilterPlugin.ini is missing packaged paths: "
            + ", ".join(missing)
            + ". Fix: add those /Path entries so RunUAT BuildPlugin ships the agent skill and docs."
        )
    if missing_excludes:
        errors.append(
            "Config/FilterPlugin.ini is missing Python cache excludes: "
            + ", ".join(missing_excludes)
            + ". Fix: add -/tools/__pycache__/... and -/tools/.../*.pyc so Fab packages do not ship bytecode."
        )

    if not (root / "Skills/SKILL.md").is_file():
        errors.append("Skills/SKILL.md is missing. Fix: restore Skills/SKILL.md before packaging /Skills/...")
    if not (root / "AgentSkills/agent-data-optics/SKILL.md").is_file():
        errors.append(
            "AgentSkills/agent-data-optics/SKILL.md is missing. "
            "Fix: restore AgentSkills/agent-data-optics/SKILL.md before packaging /AgentSkills/..."
        )

    if errors:
        print("FilterPlugin packaging check failed:", file=sys.stderr)
        for error in errors:
            print(f"  - {error}", file=sys.stderr)
        print(
            f"Counts: missing_includes={len(missing)} missing_excludes={len(missing_excludes)}",
            file=sys.stderr,
        )
        return 1

    print("OK: FilterPlugin.ini packages Skills, AgentSkills, docs, README and excludes Python caches.")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
