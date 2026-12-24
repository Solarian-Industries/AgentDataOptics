#!/usr/bin/env python3
"""Fail when Fab/plugin packaging omits agent skills/docs or ships disallowed files.

Evaluates Config/FilterPlugin.ini and any platform-specific Config/FilterPlugin{Platform}.ini
[FilterPlugin] rules in order using Unreal Engine 5.9's FileFilter semantics (last matching
rule wins, '...' matches zero or more path segments, BuildPluginCommand.Automation.cs:465-470)
so later excludes, platform overlays, or explicit single-file includes cannot silently defeat
packaging invariants.

Fix Config/FilterPlugin.ini [FilterPlugin] so it includes /README.md, /Skills/...,
/AgentSkills/..., /docs/... and excludes external license files (/LICENSE), Python
scripts outside Content/Python/ (/tools/...), Python caches, and OS metadata junk.
"""

from __future__ import annotations

import argparse
import re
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
    # OS metadata junk and Python caches inside included directories must also be excluded.
    "Skills/.DS_Store",
    "docs/Thumbs.db",
    "AgentSkills/agent-data-optics/desktop.ini",
    "docs/__pycache__/cache.pyc",
    "Skills/helper.pyo",
)

FORBIDDEN_TOP_ROOTS_LOWER = frozenset(
    {
        ".git",
        ".github",
        ".agents",
        ".cursor",
        ".vs",
        ".vscode",
        ".idea",
        "binaries",
        "build",
        "deriveddatacache",
        "intermediate",
        "saved",
        "fabmedia",
        "tools",
    }
)

FORBIDDEN_NESTED_DIRS_LOWER = frozenset({"__pycache__", ".git", ".vscode", ".idea", ".vs"})
FORBIDDEN_OS_JUNK_LOWER = frozenset({".ds_store", "thumbs.db", "desktop.ini"})
FORBIDDEN_LICENSE_NAME_RE = re.compile(
    r"^(?:licen[cs]e(?:[._-].*)?|copying(?:[._-].*)?|.*eula.*|.*code_of_conduct.*|conduct(?:\.[^/]+)?|notice(?:\.txt|\.md)?|third[_-]?party[_-]?notices?(?:\.[^/]+)?)$",
    re.IGNORECASE,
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


def instantiate_probe_from_pattern(segs: list[str]) -> str | None:
    """Synthesize a concrete relative path matching normalized UE FileFilter segments."""
    if not segs:
        return None
    out: list[str] = []
    for idx, seg in enumerate(segs):
        if seg == "...":
            if idx == len(segs) - 1:
                out.append("probe.bin")
            else:
                out.append("sub")
            continue
        token = seg[:-1] if seg.endswith(".") else seg
        token = token.replace("*", "probe").replace("?", "x")
        if not token:
            token = "probe"
        out.append(token)
    return "/".join(out)


def check_probe_disallowed_reason(rel_path: str) -> str | None:
    """Return a concise reason string if `rel_path` violates Fab packaging prohibitions, else None."""
    norm = rel_path.replace("\\", "/").lstrip("/")
    if not norm:
        return None
    parts = norm.split("/")
    lower_parts = [p.lower() for p in parts]
    top = lower_parts[0]
    base = parts[-1]
    base_lower = base.lower()
    suffix = Path(base).suffix.lower()

    if top in FORBIDDEN_TOP_ROOTS_LOWER:
        return f"forbidden top-level folder '{parts[0]}/'"
    for seg in lower_parts[:-1]:
        if seg in FORBIDDEN_NESTED_DIRS_LOWER:
            return f"forbidden nested directory '{seg}/'"
    if base_lower in FORBIDDEN_OS_JUNK_LOWER:
        return f"OS metadata file '{base}'"
    if suffix in {".pyc", ".pyo"}:
        return f"Python bytecode file '{base}'"
    if suffix == ".py" and not (len(lower_parts) >= 3 and lower_parts[0] == "content" and lower_parts[1] == "python"):
        return "Python script outside Content/Python/"
    if FORBIDDEN_LICENSE_NAME_RE.match(base):
        return f"external license/EULA/conduct filename '{base}'"
    return None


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
    # Mirror UE 5.9 EpicGames.Core.FileFilter.FindMatchingNode (FileFilter.cs:584-618):
    # tokenIdx == tokens.Length is checked BEFORE descending into '...' branches, so a trailing '...'
    # NEVER matches zero trailing segments (e.g. '/docs/...' matches 'docs/a.md' but NOT 'docs'),
    # while a non-trailing '...' (e.g. '.../LICENSE.') still matches zero segments when ti < len(path_segs).
    if ti == len(path_segs):
        return pi == len(pattern_segs)
    if pi == len(pattern_segs):
        return False
    seg = pattern_segs[pi]
    if seg == "...":
        for next_ti in range(len(path_segs), ti - 1, -1):
            if match_segments(pattern_segs, pi + 1, path_segs, next_ti):
                return True
        return False
    if not match_ue_segment(path_segs[ti], seg):
        return False
    return match_segments(pattern_segs, pi + 1, path_segs, ti + 1)


def parse_filterplugin_rules(
    ini_text: str,
    parse_errors: list[str] | None = None,
    source_label: str = "Config/FilterPlugin.ini",
) -> tuple[bool, list[tuple[frozenset[str] | None, bool, list[str]]]]:
    """Return (found_section, rules) where each rule is (tags_or_None, is_include, normalized_segments)."""
    in_section = False
    found_section = False
    rules: list[tuple[frozenset[str] | None, bool, list[str]]] = []

    for line_num, raw_line in enumerate(ini_text.splitlines(), start=1):
        line = raw_line.strip()
        if not line or line.startswith(";"):
            continue
        # Mirror UE 5.9 EpicGames.Core.FileFilter.ReadRulesFromFile (FileFilter.cs:231): StartsWith('[')
        if line.startswith("["):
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
                        f"{source_label} line {line_num}: malformed unclosed '{{' tag rule "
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


def discover_platform_filterplugin_files(config_dir: Path) -> list[Path]:
    """Return sorted Config/FilterPlugin{Platform}.ini overlay files (excluding base FilterPlugin.ini)."""
    if not config_dir.is_dir():
        return []
    overlays: list[Path] = []
    for p in sorted(config_dir.iterdir(), key=lambda x: x.name.lower()):
        if not p.is_file():
            continue
        low = p.name.lower()
        if low.startswith("filterplugin") and low.endswith(".ini") and low != "filterplugin.ini":
            overlays.append(p)
    return overlays


def _audit_rule_set(
    label: str,
    effective_rules: list[tuple[frozenset[str] | None, bool, list[str]]],
    raw_rules: list[tuple[frozenset[str] | None, bool, list[str]]],
    missing_includes: list[str],
    leaked_caches: list[str],
) -> None:
    all_tags = sorted({tag for tags, _, _ in effective_rules if tags is not None for tag in tags})
    tag_scenarios: list[str | None] = [None, *all_tags]

    # Instantiate concrete probes from every parsed include rule so explicit single-file forbidden
    # includes (e.g. /FabMedia/hero.png, /tools/new.py) are caught even if absent on disk.
    explicit_disallowed_probes: list[tuple[str, str]] = []
    seen_probes: set[str] = set()
    for _tags, is_include, segs in raw_rules:
        if not is_include:
            continue
        probe = instantiate_probe_from_pattern(segs)
        if probe and probe.lower() not in seen_probes:
            reason = check_probe_disallowed_reason(probe)
            if reason is not None:
                seen_probes.add(probe.lower())
                explicit_disallowed_probes.append((probe, reason))

    for tag in tag_scenarios:
        suffix = f" (tag {{{tag}}}, {label})" if tag is not None else ("" if label == "Config/FilterPlugin.ini" else f" ({label})")
        for p in REQUIRED_INCLUDED_PROBES:
            if not evaluate_path(effective_rules, p, active_tag=tag):
                missing_includes.append(f"{p}{suffix}")
        for p in REQUIRED_EXCLUDED_PROBES:
            if evaluate_path(effective_rules, p, active_tag=tag):
                leaked_caches.append(f"{p}{suffix}")
        for probe, reason in explicit_disallowed_probes:
            if evaluate_path(effective_rules, probe, active_tag=tag):
                leaked_caches.append(f"{probe} [{reason}]{suffix}")


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--root", type=Path, default=Path(__file__).resolve().parents[2])
    args = parser.parse_args()
    root: Path = args.root.resolve()
    config_dir = root / "Config"
    ini_path = config_dir / "FilterPlugin.ini"

    errors: list[str] = []
    if not ini_path.is_file():
        errors.append("Config/FilterPlugin.ini is missing.")
        found_section, base_rules = False, []
    else:
        found_section, base_rules = parse_filterplugin_rules(
            ini_path.read_text(encoding="utf-8-sig"),
            parse_errors=errors,
            source_label="Config/FilterPlugin.ini",
        )

    if not found_section:
        errors.append(
            "Config/FilterPlugin.ini is missing the [FilterPlugin] section header. "
            "Fix: place packaging rules under [FilterPlugin]."
        )

    missing_includes: list[str] = []
    leaked_caches: list[str] = []
    _audit_rule_set("Config/FilterPlugin.ini", base_rules, base_rules, missing_includes, leaked_caches)

    # Also audit every platform-specific Config/FilterPlugin{Platform}.ini overlay (BuildPluginCommand.Automation.cs:465-470)
    overlay_files = discover_platform_filterplugin_files(config_dir)
    for ov_path in overlay_files:
        rel_label = f"Config/{ov_path.name}"
        _, ov_rules = parse_filterplugin_rules(
            ov_path.read_text(encoding="utf-8-sig"),
            parse_errors=errors,
            source_label=rel_label,
        )
        _audit_rule_set(rel_label, [*base_rules, *ov_rules], ov_rules, missing_includes, leaked_caches)

    if missing_includes:
        errors.append(
            "Config/FilterPlugin*.ini does not effectively package required paths: "
            + ", ".join(missing_includes)
            + ". Fix: include /README.md, /Skills/..., /AgentSkills/..., and /docs/... "
            "under [FilterPlugin] without later excludes overriding them."
        )
    if leaked_caches:
        errors.append(
            "Config/FilterPlugin*.ini effectively includes Fab-disallowed paths (external licenses, "
            "Python scripts outside Content/Python/, OS metadata junk, or Python caches): "
            + ", ".join(leaked_caches)
            + ". Fix: remove disallowed includes from [FilterPlugin] and exclude OS junk / Python caches."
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
        f"OK: [FilterPlugin] ({1 + len(overlay_files)} file(s)) effectively packages Skills, AgentSkills, docs, README "
        "and excludes LICENSE, tools/ Python scripts, OS junk, and Python caches."
    )
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
