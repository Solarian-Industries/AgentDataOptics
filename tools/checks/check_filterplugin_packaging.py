#!/usr/bin/env python3
"""Fail when Fab/plugin packaging omits agent skills/docs or ships disallowed files.

Evaluates Config/FilterPlugin.ini [FilterPlugin] rules in order using Unreal Engine's
FileFilter semantics (last matching rule wins, '...' matches zero or more path segments)
so later excludes or re-includes cannot silently defeat packaging invariants.

Fix Config/FilterPlugin.ini [FilterPlugin] so it includes /README.md, /Skills/...,
/AgentSkills/..., /docs/... and excludes external license files (/LICENSE), Python
scripts outside Content/Python/ (/tools/...), and Python caches.
"""

from __future__ import annotations

import argparse
import sys
from pathlib import Path

REQUIRED_DISK_FILES = (
    "README.md",
    "Skills/SKILL.md",
    "AgentSkills/agent-data-optics/SKILL.md",
    "docs/vendoring-guide.md",
)

REQUIRED_INCLUDED_PROBES = (
    "README.md",
    "Skills/SKILL.md",
    "Skills/sub/SKILL.md",
    "AgentSkills/agent-data-optics/SKILL.md",
    "docs/vendoring-guide.md",
)

REQUIRED_EXCLUDED_PROBES = (
    # Fab rejects external license/EULA/conduct files inside distributed products.
    "LICENSE",
    "LICENSE.md",
    "LICENSE.txt",
    "EULA.txt",
    "CODE_OF_CONDUCT.md",
    "COPYING",
    # Fab requires all packaged Python scripts to live under Content/Python/.
    "tools/vendor_ado.py",
    "tools/run_live_d3d12_tests.py",
    "tools/ue_live_d3d12_optics_suite.py",
    "tools/package_fab_zip.py",
    "tools/checks/check_filterplugin_packaging.py",
    "tools/__pycache__/vendor_ado.cpython-312.pyc",
    "tools/__pycache__/cache.tmp",
    "tools/vendor_ado.pyc",
    "tools/checks/__pycache__/check_filterplugin_packaging.cpython-312.pyc",
    "tools/checks/__pycache__/cache.tmp",
    "tools/checks/helper.pyc",
)


def normalize_ue_filter_pattern(pattern: str) -> list[str]:
    """Mirror EpicGames.Core.FileFilter.AddRule pattern normalization."""
    norm = pattern.replace("\\", "/")
    if norm.startswith("/"):
        norm = norm[1:]
    elif "/" not in norm and not norm.startswith("..."):
        norm = ".../" + norm
    if norm.endswith("/"):
        norm += "..."

    idx = 0
    while True:
        idx = norm.find("...", idx)
        if idx == -1:
            break
        if idx > 0 and norm[idx - 1] != "/":
            norm = norm[:idx] + "*/" + norm[idx:]
            idx += 2
        idx += 3
        if idx < len(norm) and norm[idx] != "/":
            norm = norm[:idx] + "/*" + norm[idx:]
            idx += 2

    return norm.split("/")


def _match_ue_wildcard(token: str, pattern: str) -> bool:
    """Case-insensitive '*' / '?' matcher mirroring UE 5.9 FileFilterNode.IsMatch (literal '[' and ']')."""
    t = token.lower()
    p = pattern.lower()
    ti = 0
    pi = 0
    star_pi = -1
    star_ti = 0
    while ti < len(t):
        if pi < len(p) and (p[pi] == "?" or p[pi] == t[ti]):
            ti += 1
            pi += 1
        elif pi < len(p) and p[pi] == "*":
            star_pi = pi
            star_ti = ti
            pi += 1
        elif star_pi != -1:
            pi = star_pi + 1
            star_ti += 1
            ti = star_ti
        else:
            return False
    while pi < len(p) and p[pi] == "*":
        pi += 1
    return pi == len(p)


def match_ue_segment(token: str, seg: str) -> bool:
    """Mirror UE 5.9 EpicGames.Core.FileFilterNode.IsMatch (trailing '.' matches extensionless tokens only)."""
    if seg.endswith("."):
        return "." not in token and _match_ue_wildcard(token, seg[:-1])
    return _match_ue_wildcard(token, seg)


def match_segments(pattern_segs: list[str], pi: int, path_segs: list[str], ti: int) -> bool:
    if pi == len(pattern_segs):
        return ti == len(path_segs)
    seg = pattern_segs[pi]
    if seg == "...":
        for next_ti in range(len(path_segs), ti - 1, -1):
            if match_segments(pattern_segs, pi + 1, path_segs, next_ti):
                return True
        return False
    if ti >= len(path_segs):
        return False
    if not match_ue_segment(path_segs[ti], seg):
        return False
    return match_segments(pattern_segs, pi + 1, path_segs, ti + 1)


def parse_filterplugin_rules(
    ini_text: str,
    parse_errors: list[str] | None = None,
) -> tuple[bool, list[tuple[frozenset[str] | None, bool, list[str]]]]:
    """Return (found_section, rules) where each rule is (tags_or_None, is_include, normalized_segments)."""
    in_section = False
    found_section = False
    rules: list[tuple[frozenset[str] | None, bool, list[str]]] = []

    for line_num, raw_line in enumerate(ini_text.splitlines(), start=1):
        line = raw_line.strip()
        if not line or line.startswith(";"):
            continue
        if line.startswith("[") and line.endswith("]"):
            in_section = line == "[FilterPlugin]"
            if in_section:
                found_section = True
            continue
        if not in_section:
            continue
        tags: frozenset[str] | None = None
        if line.startswith("{"):
            brace_end = line.find("}")
            if brace_end == -1:
                if parse_errors is not None:
                    parse_errors.append(
                        f"Config/FilterPlugin.ini line {line_num}: malformed unclosed '{{' tag rule "
                        f"({line!r}) — UE 5.9 RunUAT BuildPlugin throws on unclosed tags."
                    )
                continue
            raw_tags = {t.strip() for t in line[1:brace_end].split(",") if t.strip()}
            tags = frozenset(raw_tags)
            line = line[brace_end + 1 :].strip()
            if not line:
                continue
        if line.startswith("-"):
            pattern = line[1:].lstrip()
            if pattern:
                rules.append((tags, False, normalize_ue_filter_pattern(pattern)))
        else:
            rules.append((tags, True, normalize_ue_filter_pattern(line)))

    return found_section, rules


def evaluate_path(
    rules: list[tuple[frozenset[str] | None, bool, list[str]]],
    rel_path: str,
    active_tag: str | None = None,
) -> bool:
    tokens = rel_path.replace("\\", "/").lstrip("/").split("/")
    included = False
    for tags, is_include, segs in rules:
        if tags is not None and (active_tag is None or active_tag not in tags):
            continue
        if match_segments(segs, 0, tokens, 0):
            included = is_include
    return included


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--root", type=Path, default=Path(__file__).resolve().parents[2])
    args = parser.parse_args()
    root: Path = args.root.resolve()
    ini_path = root / "Config/FilterPlugin.ini"

    errors: list[str] = []
    if not ini_path.is_file():
        errors.append("Config/FilterPlugin.ini is missing.")
        found_section, rules = False, []
    else:
        found_section, rules = parse_filterplugin_rules(
            ini_path.read_text(encoding="utf-8-sig"),
            parse_errors=errors,
        )

    if not found_section:
        errors.append(
            "Config/FilterPlugin.ini is missing the [FilterPlugin] section header. "
            "Fix: place packaging rules under [FilterPlugin]."
        )

    all_tags = sorted({tag for tags, _, _ in rules if tags is not None for tag in tags})
    tag_scenarios: list[str | None] = [None, *all_tags]

    missing_includes: list[str] = []
    leaked_caches: list[str] = []
    for tag in tag_scenarios:
        suffix = f" (tag {{{tag}}})" if tag is not None else ""
        for p in REQUIRED_INCLUDED_PROBES:
            if not evaluate_path(rules, p, active_tag=tag):
                missing_includes.append(f"{p}{suffix}")
        for p in REQUIRED_EXCLUDED_PROBES:
            if evaluate_path(rules, p, active_tag=tag):
                leaked_caches.append(f"{p}{suffix}")

    if missing_includes:
        errors.append(
            "Config/FilterPlugin.ini does not effectively package required paths: "
            + ", ".join(missing_includes)
            + ". Fix: include /README.md, /Skills/..., /AgentSkills/..., and /docs/... "
            "under [FilterPlugin] without later excludes overriding them."
        )
    if leaked_caches:
        errors.append(
            "Config/FilterPlugin.ini effectively includes Fab-disallowed paths (external licenses, "
            "Python scripts outside Content/Python/, or Python caches): "
            + ", ".join(leaked_caches)
            + ". Fix: remove /LICENSE and /tools/... from [FilterPlugin] (and never package .py "
            "files outside Content/Python/ or __pycache__/*.pyc files)."
        )

    for rel in REQUIRED_DISK_FILES:
        if not (root / rel).is_file():
            errors.append(f"{rel} is missing on disk. Fix: restore {rel} before packaging.")

    if errors:
        print("FilterPlugin packaging check failed:", file=sys.stderr)
        for error in errors:
            print(f"  - {error}", file=sys.stderr)
        print(
            f"Counts: missing_includes={len(missing_includes)} leaked_caches={len(leaked_caches)}",
            file=sys.stderr,
        )
        return 1

    print(
        "OK: [FilterPlugin] effectively packages Skills, AgentSkills, docs, README "
        "and excludes LICENSE, tools/ Python scripts, and Python caches."
    )
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
