#!/usr/bin/env python3
"""Fail when the three AgentDataOptics skill copies are missing or not byte-identical.

UE 5.9 MCP reads Skills/SKILL.md (/Skills/AgentDataOptics), while IDE agents read
AgentSkills/ and .agents/skills/.
Fix: copy the updated skill to all three paths in the same change:
  Skills/SKILL.md
  AgentSkills/agent-data-optics/SKILL.md
  .agents/skills/agent-data-optics/SKILL.md
"""

from __future__ import annotations

import argparse
import hashlib
import os
import stat
import sys
from pathlib import Path

COPIES = (
    "Skills/SKILL.md",
    "AgentSkills/agent-data-optics/SKILL.md",
    ".agents/skills/agent-data-optics/SKILL.md",
)


def find_symlink_component(root: Path, rel: str) -> Path | None:
    cur = root
    for part in Path(rel).parts:
        cur = cur / part
        if cur.is_symlink():
            return cur
        is_junc = getattr(cur, "is_junction", None)
        if callable(is_junc):
            if is_junc():
                return cur
        elif os.name == "nt":
            try:
                st = os.lstat(cur)
                if getattr(st, "st_reparse_tag", 0) == getattr(stat, "IO_REPARSE_TAG_MOUNT_POINT", 0xA0000003):
                    return cur
            except OSError:
                pass
    return None


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--root", type=Path, default=Path(__file__).resolve().parents[2])
    args = parser.parse_args()
    root: Path = args.root.resolve()

    errors: list[str] = []
    hashes: dict[str, str] = {}
    missing = 0
    for rel in COPIES:
        sym = find_symlink_component(root, rel)
        if sym is not None:
            sym_rel = sym.relative_to(root).as_posix()
            errors.append(
                f"{rel} traverses symlink {sym_rel}. Fix: store independent regular directories "
                "and file copies so RunUAT BuildPlugin and Windows checkouts stage the skill reliably."
            )
            continue
        path = root / rel
        if not path.is_file():
            missing += 1
            errors.append(
                f"{rel} is missing. Fix: restore {rel} and keep "
                "Skills/SKILL.md, AgentSkills/agent-data-optics/SKILL.md, and "
                ".agents/skills/agent-data-optics/SKILL.md byte-identical."
            )
            continue
        data = path.read_bytes()
        if not data.strip():
            errors.append(f"{rel} is empty. Fix: restore the AgentDataOptics skill content.")
            continue
        hashes[rel] = hashlib.sha256(data).hexdigest()

    unique = set(hashes.values())
    if hashes and len(unique) != 1:
        errors.append(
            "Skill copies have drifted: "
            + ", ".join(f"{rel}={digest[:12]}" for rel, digest in hashes.items())
            + ". Fix: make Skills/SKILL.md, AgentSkills/agent-data-optics/SKILL.md, "
            "and .agents/skills/agent-data-optics/SKILL.md byte-identical."
        )

    if errors:
        print("Skill mirror check failed:", file=sys.stderr)
        for error in errors:
            print(f"  - {error}", file=sys.stderr)
        print(f"Counts: missing={missing} present={len(hashes)} unique_hashes={len(unique)}", file=sys.stderr)
        return 1

    print(f"OK: {len(COPIES)} skill copies exist and are byte-identical ({next(iter(unique))[:12]}).")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
