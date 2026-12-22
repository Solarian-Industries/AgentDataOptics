#!/usr/bin/env python3
"""Fail when SKILL.md, capabilities JSON, or headers advertise failure codes the lenses never emit.

Fix: either emit the code from Source/**/*.cpp or *.inl as TEXT("CODE"), or remove the
phantom code from Skills/SKILL.md, GetAgentCapabilitiesJson(), and the header comments.
"""

from __future__ import annotations

import argparse
import re
import sys
from pathlib import Path

CODE_RE = re.compile(r"\b[A-Z][A-Z0-9]+(?:_[A-Z0-9]+)+\b")

# Router / bridge tokens documented for the optional GameAssetPipeline, not ADO lenses.
ALLOWLIST = {
    "ESCALATE_BLIND_CRITIC",
    "FIX_DOWNSTREAM",
    "REJECT_UPSTREAM_REROLL",
    "FACE_DETECTION_COLLAPSE",
    "FACE_IDENTITY_DRIFT",
    "FACE_NORMAL_RELIEF_CAMOUFLAGE",
    "HAND_ANATOMY_COLLAPSE",
    "PASS",
    "NONE",
    "SHIP",
}


def collect_codes(text: str) -> set[str]:
    return {code for code in CODE_RE.findall(text) if code not in ALLOWLIST}


def collect_skill_codes(text: str) -> set[str]:
    # Strip fenced examples first so ```python blocks cannot desynchronize scans.
    stripped = re.sub(r"```.*?```", "", text, flags=re.S)
    return collect_codes(stripped)


def collect_capability_codes(text: str) -> set[str]:
    codes: set[str] = set()
    for failure_field in re.findall(r'MakeLens\(TEXT\("[^"]+"\).*?TEXT\("([^"]*)"\)\)', text):
        codes.update(collect_codes(failure_field))
    return codes


def collect_header_codes(text: str) -> set[str]:
    codes: set[str] = set()
    lines = text.splitlines()
    for i, line in enumerate(lines):
        window = " ".join(lines[i : i + 4])
        if re.search(r"[Ff]ailure codes?", window):
            codes.update(collect_codes(line))
    return codes


def implemented_codes(root: Path) -> set[str]:
    found: set[str] = set()
    for path in (root / "Source").rglob("*"):
        if path.suffix not in {".cpp", ".inl"}:
            continue
        text = path.read_text(encoding="utf-8", errors="ignore")
        # Capabilities JSON advertises codes; it does not implement them.
        text = re.sub(r'MakeLens\(TEXT\("[^"]+"\).*?TEXT\("[^"]*"\)\)', "", text)
        found.update(re.findall(r'TEXT\("([A-Z][A-Z0-9_]+)"\)', text))
    return found


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--root", type=Path, default=Path(__file__).resolve().parents[2])
    args = parser.parse_args()
    root: Path = args.root.resolve()

    advertised = {
        "Skills/SKILL.md": collect_skill_codes((root / "Skills/SKILL.md").read_text(encoding="utf-8")),
        "GetAgentCapabilitiesJson": collect_capability_codes(
            (root / "Source/AgentDataOpticsEditor/Private/AgentDataOpticsSubsystem.cpp").read_text(encoding="utf-8")
        ),
        "AgentDataOpticsSubsystem.h": collect_header_codes(
            (root / "Source/AgentDataOpticsEditor/Public/AgentDataOpticsSubsystem.h").read_text(encoding="utf-8")
        ),
        "AgentDataOpticsTypes.h": collect_header_codes(
            (root / "Source/AgentDataOpticsEditor/Public/AgentDataOpticsTypes.h").read_text(encoding="utf-8")
        ),
    }

    implemented = implemented_codes(root)
    errors: list[str] = []
    phantom_total = 0
    for label, codes in advertised.items():
        missing = sorted(code for code in codes if code not in implemented)
        phantom_total += len(missing)
        if missing:
            errors.append(
                f"{label} advertises unimplemented failure codes: "
                + ", ".join(missing)
                + '. Fix: emit each code as TEXT("CODE") in a lens .cpp/.inl, or delete the phantom code from the docs/headers/capabilities JSON.'
            )

    if errors:
        print("Failure-code implementation check failed:", file=sys.stderr)
        for error in errors:
            print(f"  - {error}", file=sys.stderr)
        print(f"Counts: phantom_mentions={phantom_total} implemented={len(implemented)}", file=sys.stderr)
        return 1

    advertised_count = len(set().union(*advertised.values()))
    print(
        f"OK: {advertised_count} advertised failure codes are implemented in lens sources "
        f"({len(implemented)} TEXT codes found)."
    )
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
