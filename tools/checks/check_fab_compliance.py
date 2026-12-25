#!/usr/bin/env python3
"""Enforce Epic Fab Technical Review Checklist compliance for AgentDataOptics.

Validates all rules flagged by Fab review plus core Code Plugin packaging invariants:
  1. Every file under Source/ or Shaders/ (.h, .hpp, .inl, .cpp, .c, .cc, .cxx, .cs,
     .usf, .ush) starts with a commented copyright notice containing Publisher name AND
     4-digit year (e.g. `// Copyright 2026 Solarian Industries LLC. All Rights Reserved.`)
     and no external license declaration.
  2. Zero Python (.py) files are packaged outside `Content/Python/` (and zero .pyc /
     __pycache__ files anywhere).
  3. Zero external license / EULA / conduct files (LICENSE, EULA, COPYING, CODE_OF_CONDUCT)
     and zero external license notices (MIT License, Apache License / Apache-2.0, GPL,
     BSD, MPL, Creative Commons, SPDX-License-Identifier, `## License`, EULA, Code of
     Conduct) appear in any Fab-packaged text/source/doc file (including extensionless
     text files).
  4. .uplugin specifies EngineVersion and PlatformAllowList/PlatformDenyList per module,
     and every declared code module has its own Build.cs, Public/, and Private/ folders
     directly inside Source/<ModuleName>/ (Fab Technical Requirements 4.3.7.3.a).
  5. Every Fab-packaged path starting from `<PluginName>/...` is <= 170 characters
     (and Content/ asset paths <= 140 characters).
  6. In `--zip` mode, validates POSIX zip structure (rejects zip-slip `..`/`.`/leading
     `/`/backslashes, duplicate members, symlinks, and empty or populated Binaries,
     Build, Intermediate, Saved, .git, .github, .agents, FabMedia folders).

Usage:
  python tools/checks/check_fab_compliance.py
  python tools/checks/check_fab_compliance.py --staged-dir Saved/StagedPlugin
  python tools/checks/check_fab_compliance.py --zip Saved/Releases/AgentDataOptics_1.0.0_UE5.9_Fab.zip
"""

from __future__ import annotations

import argparse
import importlib.util
import json
import os
import re
import stat
import struct
import sys
import zipfile
from pathlib import Path
from typing import Callable, Iterable

# Import UE FileFilter evaluator from sibling check_filterplugin_packaging.py
_CHECKS_DIR = Path(__file__).resolve().parent
if str(_CHECKS_DIR) not in sys.path:
    sys.path.insert(0, str(_CHECKS_DIR))
import check_filterplugin_packaging as filter_check  # noqa: E402

PUBLISHER_NAME = "Solarian Industries LLC"
MAX_CODE_PLUGIN_PATH_LEN = 170
MAX_CONTENT_ASSET_PATH_LEN = 140

SOURCE_EXTS = {".h", ".hpp", ".inl", ".cpp", ".c", ".cc", ".cxx", ".cs", ".usf", ".ush"}
TEXT_SCAN_EXTS = SOURCE_EXTS | {
    ".md",
    ".txt",
    ".ini",
    ".json",
    ".uplugin",
    ".py",
    ".yaml",
    ".yml",
    ".rst",
    ".html",
    ".htm",
    ".xml",
    ".toml",
}

# Copyright notice must be a // comment on line 1 with 4-digit year (or range) + publisher,
# and no trailing external license declaration.
COPYRIGHT_HEADER_RE = re.compile(
    r"^//\s*Copyright\s+20\d{2}(?:\s*[-–]\s*20\d{2})?\s+"
    + re.escape(PUBLISHER_NAME)
    + r"\.\s+All Rights Reserved\.\s*$"
)

FORBIDDEN_LICENSE_FILENAMES_RE = re.compile(
    r"^(?:licen[cs]e(?:[._-].*)?|copying(?:[._-].*)?|.*eula.*|.*code_of_conduct.*|conduct(?:\.[^/]+)?|notice(?:\.txt|\.md)?|third[_-]?party[_-]?notices?(?:\.[^/]+)?)$",
    re.IGNORECASE,
)

FORBIDDEN_LICENSE_PATTERNS: tuple[tuple[str, re.Pattern[str]], ...] = (
    ("SPDX license identifier", re.compile(r"\bSPDX-License-Identifier\b", re.IGNORECASE)),
    ("MIT license reference", re.compile(r"\bMIT\s+License\b", re.IGNORECASE)),
    ("Apache license reference", re.compile(r"\bApache(?:[- ]+2\.0|\s+License)\b", re.IGNORECASE)),
    (
        "GPL/LGPL/AGPL reference",
        re.compile(
            r"\bGNU\s+(?:Lesser\s+|Affero\s+)?General\s+Public\s+License\b|"
            r"\b(?:L|A)?GPL(?:[- ]?v?[23](?:\.0)?)\b",
            re.IGNORECASE,
        ),
    ),
    ("BSD license reference", re.compile(r"\bBSD(?:[- ][23]-Clause|\s+License)\b", re.IGNORECASE)),
    ("MPL license reference", re.compile(r"\bMozilla\s+Public\s+License\b|\bMPL[- ]?2\.0\b", re.IGNORECASE)),
    ("Creative Commons reference", re.compile(r"\bCreative\s+Commons\b", re.IGNORECASE)),
    ("Markdown License heading", re.compile(r"(?m)^[ \t]*#{1,6}[ \t]+License\b", re.IGNORECASE)),
    ("EULA reference", re.compile(r"\bEnd[- ]User\s+License\s+Agreement\b|\bEULA\b", re.IGNORECASE)),
    ("Code of Conduct reference", re.compile(r"\bCode\s+of\s+Conduct\b", re.IGNORECASE)),
)

# Directories that UE's RunUAT BuildPlugin / Fab code plugins package implicitly alongside .uplugin.
UE_IMPLICIT_PLUGIN_ROOTS = ("Source", "Shaders", "Content", "Resources", "Config")

# Lowercased local/dev folders forbidden in a Fab submission zip (and skipped when scanning repo root).
LOCAL_NON_PACKAGE_ROOTS_LOWER = frozenset(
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
    }
)

FORBIDDEN_OS_JUNK_FILENAMES_LOWER = frozenset({".ds_store", "thumbs.db", "desktop.ini"})
FORBIDDEN_NESTED_DEV_DIRS_LOWER = frozenset({"__pycache__", ".git", ".vscode", ".idea", ".vs"})

STAGED_BUILD_OUTPUT_ROOTS_LOWER = frozenset({"binaries", "intermediate", "hostproject"})

ENGINE_VERSION_RE = re.compile(r"^\d+\.\d+\.\d+$")


def _validate_rel_segments(raw_rel: str, *, require_posix: bool = False) -> tuple[str | None, str | None]:
    """Validate and normalize a relative path; return (normalized, error_or_None)."""
    if not raw_rel:
        return None, "Empty relative path."
    if require_posix and "\\" in raw_rel:
        return None, f"Non-POSIX backslash path separator in zip entry: {raw_rel!r}"
    if raw_rel.startswith(("/", "\\")) or re.match(r"^[A-Za-z]:", raw_rel):
        return None, f"Absolute path is not allowed: {raw_rel!r}"

    norm = raw_rel.replace("\\", "/")
    parts = norm.split("/")
    for seg in parts:
        if seg in ("", ".", ".."):
            return None, f"Unsafe or malformed path segment ({seg!r}) in: {raw_rel!r}"
    return "/".join(parts), None


def _is_under_content_python(rel: str) -> bool:
    parts = [p.lower() for p in rel.split("/")]
    return len(parts) >= 3 and parts[0] == "content" and parts[1] == "python"


def _looks_like_extensionless_text(raw_data: bytes) -> bool:
    if b"\x00" in raw_data:
        return False
    try:
        raw_data.decode("utf-8-sig")
        return True
    except UnicodeDecodeError:
        return False


def _check_uplugin_json(
    plugin_name: str,
    raw_text: str,
    errors: list[str],
) -> list[str]:
    module_names: list[str] = []
    try:
        data = json.loads(raw_text)
    except json.JSONDecodeError as exc:
        errors.append(f"{plugin_name}.uplugin is not valid JSON: {exc}")
        return module_names

    engine_ver = data.get("EngineVersion")
    if not isinstance(engine_ver, str) or not ENGINE_VERSION_RE.match(engine_ver):
        errors.append(
            f"{plugin_name}.uplugin must set \"EngineVersion\" to an Unreal Engine version "
            f"(e.g. \"5.9.0\"); got {engine_ver!r}."
        )

    modules = data.get("Modules")
    if not isinstance(modules, list) or not modules:
        errors.append(f"{plugin_name}.uplugin must declare at least one module in \"Modules\".")
        return module_names

    for mod in modules:
        if not isinstance(mod, dict):
            errors.append(f"{plugin_name}.uplugin contains non-object module entry: {mod!r}")
            continue
        raw_mod_name = mod.get("Name")
        if (
            not isinstance(raw_mod_name, str)
            or not raw_mod_name
            or raw_mod_name != raw_mod_name.strip()
            or "/" in raw_mod_name
            or "\\" in raw_mod_name
            or ".." in raw_mod_name
        ):
            errors.append(
                f"{plugin_name}.uplugin contains a module entry with invalid or empty \"Name\": {raw_mod_name!r}"
            )
            mod_name = "<unnamed>"
        else:
            mod_name = raw_mod_name
            module_names.append(mod_name)
        allow = mod.get("PlatformAllowList")
        deny = mod.get("PlatformDenyList")
        has_allow = isinstance(allow, list) and len(allow) > 0
        has_deny = isinstance(deny, list) and len(deny) > 0
        if not (has_allow or has_deny):
            errors.append(
                f"{plugin_name}.uplugin module '{mod_name}' is missing a non-empty "
                "\"PlatformAllowList\" or \"PlatformDenyList\" key."
            )

    return module_names


def _check_packaged_entries(
    plugin_name: str,
    entries: Iterable[tuple[str, Callable[[], bytes]]],
    *,
    forbid_build_dirs: bool,
    errors: list[str],
) -> dict[str, int]:
    stats = {
        "total_files": 0,
        "source_files": 0,
        "text_files_scanned": 0,
        "py_files_in_content_python": 0,
    }
    saw_uplugin = False
    uplugin_module_names: list[str] = []
    seen_rels: set[str] = set()

    for raw_rel, read_bytes in sorted(entries, key=lambda item: item[0].lower()):
        rel, path_err = _validate_rel_segments(raw_rel, require_posix=False)
        if path_err or rel is None:
            errors.append(path_err or f"Invalid path: {raw_rel!r}")
            continue

        seen_rels.add(rel)
        stats["total_files"] += 1
        parts = rel.split("/")
        lower_parts = [p.lower() for p in parts]
        top_lower = lower_parts[0]
        base = parts[-1]
        suffix = Path(base).suffix.lower()

        # 1. Check forbidden local/build folders & nested dev/OS junk (case-insensitive, any depth)
        if forbid_build_dirs and top_lower in LOCAL_NON_PACKAGE_ROOTS_LOWER:
            errors.append(
                f"Forbidden local/build folder in Fab package: {rel}. "
                "Remove Binaries, Build, Intermediate, Saved, and VCS/IDE folders before submitting."
            )
            continue
        nested_bad_dirs = [seg for seg in lower_parts[:-1] if seg in FORBIDDEN_NESTED_DEV_DIRS_LOWER]
        if nested_bad_dirs:
            errors.append(
                f"Forbidden nested dev/cache directory ({nested_bad_dirs[0]}/) in Fab package: {rel}. "
                "Exclude __pycache__, .git, .vscode, .idea, and .vs at any path depth."
            )
        if base.lower() in FORBIDDEN_OS_JUNK_FILENAMES_LOWER:
            errors.append(
                f"Forbidden OS metadata file in Fab package: {rel}. "
                "Remove or exclude .DS_Store, Thumbs.db, and desktop.ini files."
            )

        # 2. Check path length limits (starting with overarching plugin folder)
        full_plugin_rel = f"{plugin_name}/{rel}"
        if len(full_plugin_rel) > MAX_CODE_PLUGIN_PATH_LEN:
            errors.append(
                f"Path exceeds Fab 170-character Code Plugin limit ({len(full_plugin_rel)} chars): "
                f"{full_plugin_rel}"
            )
        if top_lower == "content" and len(full_plugin_rel) > MAX_CONTENT_ASSET_PATH_LEN:
            errors.append(
                f"Content path exceeds Fab 140-character asset limit ({len(full_plugin_rel)} chars): "
                f"{full_plugin_rel}"
            )

        # 3. Check Python script location & bytecode caches
        if "__pycache__" in lower_parts or suffix in {".pyc", ".pyo"}:
            errors.append(f"Python cache artifact packaged: {rel}. Exclude __pycache__ and *.pyc.")
        if suffix == ".py":
            if _is_under_content_python(rel):
                stats["py_files_in_content_python"] += 1
            else:
                errors.append(
                    f"Python script outside Content/Python/: {rel}. "
                    "Fab requires packaged Python scripts to live under Content/Python/ "
                    "(or remove unused scripts from the Fab package)."
                )

        # 4. Check external license / EULA / conduct filenames
        if FORBIDDEN_LICENSE_FILENAMES_RE.match(base):
            errors.append(
                f"Forbidden external license/EULA/conduct file in Fab package: {rel}. "
                "Do not ship LICENSE, EULA, COPYING, or CODE_OF_CONDUCT files in Fab packages."
            )

        # 5. Check Source/Shaders copyright header & text content (including extensionless text files)
        is_source_file = top_lower in {"source", "shaders"} and suffix in SOURCE_EXTS
        is_known_text = suffix in TEXT_SCAN_EXTS or base.lower() == f"{plugin_name}.uplugin".lower()
        is_extensionless = suffix == ""
        if not (is_source_file or is_known_text or is_extensionless):
            continue

        raw_data = read_bytes()
        if is_extensionless and not (is_source_file or is_known_text):
            if not _looks_like_extensionless_text(raw_data):
                continue

        try:
            text = raw_data.decode("utf-8-sig")
        except UnicodeDecodeError:
            if is_source_file or is_known_text:
                errors.append(f"Packaged text/source file is not valid UTF-8: {rel}")
            continue

        stats["text_files_scanned"] += 1

        if rel.lower() == f"{plugin_name}.uplugin".lower():
            saw_uplugin = True
            uplugin_module_names = _check_uplugin_json(plugin_name, text, errors)

        if is_source_file:
            stats["source_files"] += 1
            lines = text.splitlines()
            first_line = lines[0] if lines else ""
            if not COPYRIGHT_HEADER_RE.match(first_line):
                errors.append(
                    f"Source file missing compliant dated copyright notice on line 1: {rel} "
                    f"(found: {first_line!r}; expected e.g. "
                    f"'// Copyright 2026 {PUBLISHER_NAME}. All Rights Reserved.')"
                )

        # Scan all packaged text/source/doc files for forbidden external license/EULA/conduct text
        for label, pattern in FORBIDDEN_LICENSE_PATTERNS:
            m = pattern.search(text)
            if m:
                line_no = text.count("\n", 0, m.start()) + 1
                errors.append(
                    f"Forbidden external license/policy notice ({label}) in packaged file "
                    f"{rel}:{line_no}: {m.group(0)!r}"
                )

    if not saw_uplugin:
        errors.append(f"Missing {plugin_name}.uplugin at plugin root.")
    if stats["source_files"] == 0:
        errors.append("No source/header files found under Source/.")

    # Fab Technical Requirements 4.3.7.3.a / TRC Project Files check:
    # Every code module declared in <Plugin>.uplugin must have its own <Module>.Build.cs,
    # Public/, and Private/ folders directly inside Source/<Module>/ with real files so
    # both folders survive git checkouts, RunUAT BuildPlugin staging, and .zip packaging.
    for mod_name in dict.fromkeys(uplugin_module_names):
        mod_prefix = f"Source/{mod_name}/"
        has_build_cs = f"{mod_prefix}{mod_name}.Build.cs" in seen_rels
        has_public = any(r.startswith(f"{mod_prefix}Public/") for r in seen_rels)
        has_private = any(r.startswith(f"{mod_prefix}Private/") for r in seen_rels)
        if not has_build_cs:
            errors.append(
                f"{plugin_name}.uplugin module '{mod_name}' ({mod_prefix}) is missing "
                f"{mod_name}.Build.cs directly inside the module folder."
            )
        if not has_public:
            errors.append(
                f"{plugin_name}.uplugin module '{mod_name}' ({mod_prefix}) is missing a "
                "non-empty Public/ folder directly beside its .Build.cs."
            )
        if not has_private:
            errors.append(
                f"{plugin_name}.uplugin module '{mod_name}' ({mod_prefix}) is missing a "
                "non-empty Private/ folder directly beside its .Build.cs."
            )

    return stats


def _build_ue_effective_rules(
    plugin_name: str,
    filterplugin_rules: list[tuple[frozenset[str] | None, bool, list[str]]],
) -> list[tuple[frozenset[str] | None, bool, list[str]]]:
    """Build UE's single ordered FileFilter rule list (implicit plugin roots + FilterPlugin.ini)."""
    implicit_patterns = [
        f"/{plugin_name}.uplugin",
        *[f"/{root}/..." for root in UE_IMPLICIT_PLUGIN_ROOTS],
    ]
    combined: list[tuple[frozenset[str] | None, bool, list[str]]] = [
        (None, True, filter_check.normalize_ue_filter_pattern(pat))
        for pat in implicit_patterns
    ]
    combined.extend(filterplugin_rules)
    return combined


def _is_symlink_or_junction(path: Path) -> bool:
    if path.is_symlink():
        return True
    is_junc = getattr(path, "is_junction", None)
    if callable(is_junc):
        return bool(is_junc())
    # Fallback for Windows Python < 3.12 (including UE 5.9's bundled Python 3.11)
    if os.name == "nt":
        try:
            st = os.lstat(path)
            return getattr(st, "st_reparse_tag", 0) == getattr(stat, "IO_REPARSE_TAG_MOUNT_POINT", 0xA0000003)
        except OSError:
            return False
    return False


def _audit_filterplugin_ini_text(
    plugin_name: str,
    ini_text: str,
    errors: list[str],
    *,
    source_label: str = "Config/FilterPlugin.ini",
    base_fp_rules: list[tuple[frozenset[str] | None, bool, list[str]]] | None = None,
    require_section: bool = True,
) -> tuple[bool, list[tuple[frozenset[str] | None, bool, list[str]]], list[tuple[frozenset[str] | None, bool, list[str]]], list[str]]:
    found_section, fp_rules = filter_check.parse_filterplugin_rules(
        ini_text,
        parse_errors=errors,
        source_label=source_label,
    )
    if require_section and not found_section:
        errors.append(f"{source_label} is missing [FilterPlugin] section.")
        return False, [], [], []

    effective_fp_rules = [*(base_fp_rules or []), *fp_rules]
    rules = _build_ue_effective_rules(plugin_name, effective_fp_rules)
    all_tags = sorted({tag for tags, _, _ in effective_fp_rules if tags is not None for tag in tags})
    all_tag_scenarios: list[str | None] = [None, *all_tags]

    for local_root in sorted(LOCAL_NON_PACKAGE_ROOTS_LOWER):
        probes = (f"{local_root}/probe.bin", f"{local_root}/sub/probe.bin")
        for tag in all_tag_scenarios:
            if any(filter_check.evaluate_path(rules, probe, active_tag=tag) for probe in probes):
                tag_suffix = f" (under tag {{{tag}}})" if tag is not None else ""
                errors.append(
                    f"{source_label} includes forbidden local/dev folder '{local_root}/'"
                    f"{tag_suffix}. Remove /{local_root}/... from [FilterPlugin]."
                )
                break

    for probe in filter_check.REQUIRED_EXCLUDED_PROBES:
        for tag in all_tag_scenarios:
            if filter_check.evaluate_path(rules, probe, active_tag=tag):
                tag_suffix = f" (under tag {{{tag}}})" if tag is not None else ""
                errors.append(
                    f"{source_label} includes Fab-disallowed path '{probe}'"
                    f"{tag_suffix}."
                )
                break

    # Instantiate concrete probes from every parsed include rule so single-file forbidden includes
    # (e.g. /FabMedia/hero.png, /tools/new.py, /docs/.DS_Store) are caught even if absent on disk.
    seen_probes: set[str] = set()
    for _tags, is_include, segs in fp_rules:
        if not is_include:
            continue
        probe = filter_check.instantiate_probe_from_pattern(segs)
        if not probe or probe.lower() in seen_probes:
            continue
        reason = filter_check.check_probe_disallowed_reason(probe)
        if reason is None:
            continue
        seen_probes.add(probe.lower())
        for tag in all_tag_scenarios:
            if filter_check.evaluate_path(rules, probe, active_tag=tag):
                tag_suffix = f" (under tag {{{tag}}})" if tag is not None else ""
                errors.append(
                    f"{source_label} includes Fab-disallowed path '{probe}' ({reason})"
                    f"{tag_suffix}."
                )
                break

    return True, effective_fp_rules, rules, all_tags


def _is_platform_filterplugin_rel(rel: str) -> bool:
    norm = rel.replace("\\", "/").lower()
    if not norm.startswith("config/") or "/" in norm[len("config/") :]:
        return False
    fname = norm[len("config/") :]
    return fname.startswith("filterplugin") and fname.endswith(".ini") and fname != "filterplugin.ini"


def collect_repo_packaged_files(
    root: Path,
    plugin_name: str,
    errors: list[str],
    *,
    include_all_tags: bool = False,
) -> list[tuple[str, Path]]:
    """Simulate the exact set of files RunUAT BuildPlugin / Fab packaging ships from `root`.

    Uses a single ordered FileFilter combining UE implicit plugin roots and Config/FilterPlugin.ini
    (plus any platform-specific Config/FilterPlugin{Platform}.ini overlays matching UE 5.9
    BuildPluginCommand.Automation.cs:465-470). When `include_all_tags=True`, includes files
    matched under ANY tag or platform-overlay scenario so tagged/platform rules cannot hide leaks.
    """
    config_dir = root / "Config"
    ini_path = config_dir / "FilterPlugin.ini"
    if not ini_path.is_file():
        errors.append("Config/FilterPlugin.ini is missing.")
        return []

    ok, base_fp_rules, base_rules, base_tags = _audit_filterplugin_ini_text(
        plugin_name,
        ini_path.read_text(encoding="utf-8-sig"),
        errors,
        source_label="Config/FilterPlugin.ini",
        require_section=True,
    )
    if not ok:
        return []

    rule_sets: list[tuple[list[tuple[frozenset[str] | None, bool, list[str]]], list[str | None]]] = [
        (base_rules, [None, *base_tags] if include_all_tags else [None])
    ]
    all_fp_rules = list(base_fp_rules)

    for ov_path in filter_check.discover_platform_filterplugin_files(config_dir):
        ov_label = f"Config/{ov_path.name}"
        _, ov_eff_fp_rules, ov_rules, ov_tags = _audit_filterplugin_ini_text(
            plugin_name,
            ov_path.read_text(encoding="utf-8-sig"),
            errors,
            source_label=ov_label,
            base_fp_rules=base_fp_rules,
            require_section=False,
        )
        all_fp_rules.extend(ov_eff_fp_rules)
        if include_all_tags:
            rule_sets.append((ov_rules, [None, *ov_tags]))

    def _matches_any_scenario(rel_probe: str) -> bool:
        for rlist, tags_for_rlist in rule_sets:
            if any(filter_check.evaluate_path(rlist, rel_probe, active_tag=t) for t in tags_for_rlist):
                return True
        return False

    # Before pruning local/dev roots for directory-walk speed, check whether FilterPlugin*.ini
    # targets any forbidden local/dev folder (either wildcard /FabMedia/... or single file /FabMedia/hero.png).
    explicitly_targeted_local_roots: set[str] = set()
    for _tags, is_include, segs in all_fp_rules:
        if not is_include or not segs:
            continue
        first_seg = segs[0].lower()
        if first_seg in LOCAL_NON_PACKAGE_ROOTS_LOWER:
            explicitly_targeted_local_roots.add(first_seg)
        elif first_seg == "..." or "*" in first_seg or "?" in first_seg:
            explicitly_targeted_local_roots.update(LOCAL_NON_PACKAGE_ROOTS_LOWER)

    packaged: list[tuple[str, Path]] = []
    for dirpath, dirnames, filenames in os.walk(root, topdown=True, followlinks=False):
        cur_dir = Path(dirpath)
        dirnames.sort()
        filenames.sort()

        kept_dirs: list[str] = []
        for dname in dirnames:
            dpath = cur_dir / dname
            rel_dir = str(dpath.relative_to(root)).replace("\\", "/")
            top_lower = rel_dir.split("/", 1)[0].lower()
            if top_lower in LOCAL_NON_PACKAGE_ROOTS_LOWER and top_lower not in explicitly_targeted_local_roots:
                continue
            if _is_symlink_or_junction(dpath):
                probes = (rel_dir, f"{rel_dir}/probe.bin")
                if any(_matches_any_scenario(pr) for pr in probes):
                    errors.append(f"Symlink or directory junction inside packaged plugin path is not allowed: {rel_dir}")
                continue
            kept_dirs.append(dname)
        dirnames[:] = kept_dirs

        for fname in filenames:
            fpath = cur_dir / fname
            rel_raw = str(fpath.relative_to(root)).replace("\\", "/")
            top_lower = rel_raw.split("/", 1)[0].lower()
            if top_lower in LOCAL_NON_PACKAGE_ROOTS_LOWER and top_lower not in explicitly_targeted_local_roots:
                continue
            if _is_symlink_or_junction(fpath):
                if _matches_any_scenario(rel_raw):
                    errors.append(f"Symlink inside packaged plugin path is not allowed: {rel_raw}")
                continue
            if not fpath.is_file():
                continue
            if _matches_any_scenario(rel_raw):
                packaged.append((rel_raw, fpath))

    packaged.sort(key=lambda item: item[0])
    return packaged


def _check_vendor_generated_config_header(root: Path, errors: list[str]) -> None:
    vendor_py = root / "tools" / "vendor_ado.py"
    if not vendor_py.is_file():
        return
    spec = importlib.util.spec_from_file_location("_ado_vendor_check", vendor_py)
    if spec is None or spec.loader is None:
        return
    mod = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(mod)
    render_fn = getattr(mod, "render_vendored_config_h", None)
    if render_fn is None:
        return
    rendered = render_fn("TestADO", True, False, True, False)
    first_line = rendered.splitlines()[0] if rendered else ""
    if not COPYRIGHT_HEADER_RE.match(first_line):
        errors.append(
            "tools/vendor_ado.py render_vendored_config_h() does not emit a compliant dated "
            f"copyright header on line 1 (got: {first_line!r})."
        )


def check_repo(root: Path) -> tuple[list[str], dict[str, int]]:
    errors: list[str] = []
    uplugins = sorted(root.glob("*.uplugin"))
    if len(uplugins) != 1:
        errors.append(f"Expected exactly 1 .uplugin at {root}, found {len(uplugins)}.")
        return errors, {}
    plugin_name = uplugins[0].stem

    packaged = collect_repo_packaged_files(root, plugin_name, errors, include_all_tags=True)
    stats = _check_packaged_entries(
        plugin_name,
        [(rel, path.read_bytes) for rel, path in packaged],
        forbid_build_dirs=True,
        errors=errors,
    )
    _check_vendor_generated_config_header(root, errors)
    return errors, stats


def check_staged_dir(staged_dir: Path) -> tuple[list[str], dict[str, int]]:
    errors: list[str] = []
    uplugins = sorted(staged_dir.glob("*.uplugin"))
    if len(uplugins) != 1:
        errors.append(f"Expected exactly 1 .uplugin at staged dir {staged_dir}, found {len(uplugins)}.")
        return errors, {}
    plugin_name = uplugins[0].stem

    entries: list[tuple[str, Callable[[], bytes]]] = []
    for dirpath, dirnames, filenames in os.walk(staged_dir, topdown=True, followlinks=False):
        cur_dir = Path(dirpath)
        dirnames.sort()
        filenames.sort()

        kept_dirs: list[str] = []
        for dname in dirnames:
            dpath = cur_dir / dname
            rel = str(dpath.relative_to(staged_dir)).replace("\\", "/")
            top_lower = rel.split("/", 1)[0].lower()
            # RunUAT BuildPlugin emits compiled Binaries/, Intermediate/, and HostProject/ inside Saved/StagedPlugin.
            if top_lower in STAGED_BUILD_OUTPUT_ROOTS_LOWER:
                continue
            if _is_symlink_or_junction(dpath):
                errors.append(f"Symlink or directory junction found in staged plugin directory: {rel}")
                continue
            if top_lower in LOCAL_NON_PACKAGE_ROOTS_LOWER and "/" not in rel:
                errors.append(
                    f"Forbidden local/dev directory leaked into staged plugin: {rel}"
                )
            elif dname.lower() in FORBIDDEN_NESTED_DEV_DIRS_LOWER:
                errors.append(
                    f"Forbidden nested dev/cache directory leaked into staged plugin: {rel}"
                )
            kept_dirs.append(dname)
        dirnames[:] = kept_dirs

        for fname in filenames:
            fpath = cur_dir / fname
            rel = str(fpath.relative_to(staged_dir)).replace("\\", "/")
            top_lower = rel.split("/", 1)[0].lower()
            if top_lower in STAGED_BUILD_OUTPUT_ROOTS_LOWER:
                continue
            if _is_symlink_or_junction(fpath):
                errors.append(f"Symlink found in staged plugin directory: {rel}")
                continue
            if fpath.is_file():
                entries.append((rel, fpath.read_bytes))

    entries.sort(key=lambda item: item[0])

    base_staged_fp_rules: list[tuple[frozenset[str] | None, bool, list[str]]] | None = None
    for rel, reader in entries:
        if rel.lower() == "config/filterplugin.ini":
            _, base_staged_fp_rules, _, _ = _audit_filterplugin_ini_text(
                plugin_name,
                reader().decode("utf-8-sig", errors="replace"),
                errors,
                source_label="Config/FilterPlugin.ini",
                require_section=True,
            )
            break
    for rel, reader in entries:
        if _is_platform_filterplugin_rel(rel):
            _audit_filterplugin_ini_text(
                plugin_name,
                reader().decode("utf-8-sig", errors="replace"),
                errors,
                source_label=rel,
                base_fp_rules=base_staged_fp_rules,
                require_section=False,
            )

    stats = _check_packaged_entries(
        plugin_name,
        entries,
        forbid_build_dirs=True,
        errors=errors,
    )
    return errors, stats


def check_zip(zip_path: Path) -> tuple[list[str], dict[str, int]]:
    errors: list[str] = []
    if not zip_path.is_file():
        return [f"Zip archive not found: {zip_path}"], {}

    try:
        zf = zipfile.ZipFile(zip_path, "r")
    except zipfile.BadZipFile as exc:
        return [f"Invalid or corrupted zip archive {zip_path}: {exc}"], {}

    with zf:
        all_infos = zf.infolist()
        if not all_infos:
            return [f"Zip archive is empty: {zip_path}"], {}

        top_dirs: set[str] = set()
        validated_entries: list[tuple[zipfile.ZipInfo, str, bool]] = []
        seen_paths_lower: set[str] = set()
        seen_files_lower: set[str] = set()
        seen_dirs_lower: set[str] = set()

        with zip_path.open("rb") as raw_fp:
            for info in all_infos:
                raw_fp.seek(info.header_offset)
                lh = raw_fp.read(30)
                if len(lh) == 30 and lh[:4] == b"PK\x03\x04":
                    fname_len = struct.unpack_from("<H", lh, 26)[0]
                    raw_name_bytes = raw_fp.read(fname_len)
                    if b"\\" in raw_name_bytes:
                        errors.append(
                            f"Non-POSIX backslash path separator in zip entry: "
                            f"{raw_name_bytes.decode('utf-8', errors='replace')!r}"
                        )
                        continue

                raw_name = info.filename
                is_dir = info.is_dir()
                stripped = raw_name[:-1] if is_dir and raw_name.endswith("/") else raw_name

                norm, path_err = _validate_rel_segments(stripped, require_posix=True)
                if path_err or norm is None:
                    errors.append(path_err or f"Invalid zip member: {raw_name!r}")
                    continue

                # Reject symlinks inside zip archives (Unix mode stored in upper 16 bits of external_attr)
                unix_mode = info.external_attr >> 16
                if stat.S_ISLNK(unix_mode):
                    errors.append(f"Symlink entry is not allowed in Fab zip: {raw_name}")
                    continue

                # Reject case-insensitive duplicate paths AND explicit or implicit file-vs-directory collisions
                dedup_key = norm.lower()
                if dedup_key in seen_paths_lower:
                    errors.append(f"Duplicate zip entry (case-insensitive or file/dir collision): {raw_name}")
                    continue
                seen_paths_lower.add(dedup_key)

                parts = norm.split("/")
                if is_dir:
                    seen_dirs_lower.add(dedup_key)
                else:
                    seen_files_lower.add(dedup_key)
                for k in range(1, len(parts)):
                    seen_dirs_lower.add("/".join(parts[:k]).lower())

                top_dirs.add(parts[0])
                if not is_dir and len(parts) < 2:
                    errors.append(
                        f"Zip file entry is not inside a single overarching plugin folder: {raw_name}"
                    )
                    continue

                validated_entries.append((info, norm, is_dir))

        for collision_path in sorted(seen_files_lower & seen_dirs_lower):
            errors.append(
                f"Zip file-vs-directory collision (file conflicts with implicit or explicit directory): {collision_path}"
            )

        if len(top_dirs) != 1:
            errors.append(
                f"Fab zip must contain exactly one top-level plugin folder; found: {sorted(top_dirs)}"
            )
            return errors, {}

        plugin_name = next(iter(top_dirs))
        prefix = f"{plugin_name}/"

        file_blobs: list[tuple[str, bytes]] = []
        reported_empty_bad_dirs: set[str] = set()
        for info, norm, is_dir in validated_entries:
            if not norm.startswith(prefix):
                continue
            rel = norm[len(prefix) :]
            if not rel:
                continue
            if is_dir:
                rel_parts_lower = [p.lower() for p in rel.split("/")]
                top_lower = rel_parts_lower[0]
                if top_lower in LOCAL_NON_PACKAGE_ROOTS_LOWER and top_lower not in reported_empty_bad_dirs:
                    reported_empty_bad_dirs.add(top_lower)
                    errors.append(
                        f"Forbidden local/build directory in Fab zip: {rel}/. "
                        "Remove Binaries, Build, Intermediate, Saved, and VCS/IDE folders before submitting."
                    )
                else:
                    for seg in rel_parts_lower:
                        if seg in FORBIDDEN_NESTED_DEV_DIRS_LOWER:
                            key = f"nested:{rel.lower()}"
                            if key not in reported_empty_bad_dirs:
                                reported_empty_bad_dirs.add(key)
                                errors.append(
                                    f"Forbidden nested dev/cache directory in Fab zip: {rel}/. "
                                    "Exclude __pycache__, .git, .vscode, .idea, and .vs at any path depth."
                                )
                            break
                continue
            file_blobs.append((rel, zf.read(info.filename)))

    if not file_blobs:
        errors.append(f"Zip archive contains no files inside {plugin_name}/.")
        return errors, {}

    base_zip_fp_rules: list[tuple[frozenset[str] | None, bool, list[str]]] | None = None
    for rel, blob in file_blobs:
        if rel.lower() == "config/filterplugin.ini":
            _, base_zip_fp_rules, _, _ = _audit_filterplugin_ini_text(
                plugin_name,
                blob.decode("utf-8-sig", errors="replace"),
                errors,
                source_label="Config/FilterPlugin.ini",
                require_section=True,
            )
            break
    for rel, blob in file_blobs:
        if _is_platform_filterplugin_rel(rel):
            _audit_filterplugin_ini_text(
                plugin_name,
                blob.decode("utf-8-sig", errors="replace"),
                errors,
                source_label=rel,
                base_fp_rules=base_zip_fp_rules,
                require_section=False,
            )

    stats = _check_packaged_entries(
        plugin_name,
        [(rel, (lambda b=blob: b)) for rel, blob in file_blobs],
        forbid_build_dirs=True,
        errors=errors,
    )
    return errors, stats


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument(
        "--root",
        type=Path,
        default=Path(__file__).resolve().parents[2],
        help="Plugin repository root (default: auto-detected).",
    )
    mode_group = parser.add_mutually_exclusive_group()
    mode_group.add_argument(
        "--staged-dir",
        type=Path,
        default=None,
        help="Audit an existing staged plugin directory (e.g. Saved/StagedPlugin).",
    )
    mode_group.add_argument(
        "--zip",
        dest="zip_path",
        type=Path,
        default=None,
        help="Audit a Fab submission .zip archive directly.",
    )
    args = parser.parse_args(argv)

    if args.zip_path is not None:
        errors, stats = check_zip(args.zip_path.resolve())
        mode_desc = f"Fab zip {args.zip_path}"
    elif args.staged_dir is not None:
        errors, stats = check_staged_dir(args.staged_dir.resolve())
        mode_desc = f"staged dir {args.staged_dir}"
    else:
        errors, stats = check_repo(args.root.resolve())
        mode_desc = f"repo {args.root.resolve()}"

    if errors:
        print(f"Fab compliance check FAILED ({mode_desc}):", file=sys.stderr)
        for err in errors:
            print(f"  - {err}", file=sys.stderr)
        print(f"Counts: errors={len(errors)}", file=sys.stderr)
        return 1

    print(
        f"OK: Fab compliance passed ({mode_desc}) — "
        f"{stats['source_files']} Source/ files with dated copyright headers, "
        f"{stats['text_files_scanned']} packaged text files clean of external licenses/EULAs, "
        f"{stats['py_files_in_content_python']} .py files in Content/Python/ (0 outside), "
        f"{stats['total_files']} total packaged files <= {MAX_CODE_PLUGIN_PATH_LEN} chars."
    )
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
