#!/usr/bin/env python3
"""Fail when Editor GameThread code calls mutating material-usage APIs.

CheckMaterialUsage_Concurrent() and SetMaterialUsage() dirty UMaterial assets,
trigger shader compiles, and can return true after mutating usage flags. Fallback
material audits must stay read-only via GetUsageByFlag().

Fix: replace CheckMaterialUsage_Concurrent / SetMaterialUsage calls with
GetUsageByFlag(...) and leave the explanatory comment in ADO_RhiGuards.cpp.
"""

from __future__ import annotations

import argparse
import re
import sys
from pathlib import Path

FORBIDDEN = re.compile(r"\b(CheckMaterialUsage(?:_Concurrent)?|SetMaterialUsage|SetUsageByFlag)\s*\(")
SOURCE_SUFFIXES = {".h", ".hpp", ".inl", ".cpp"}


def _match_raw_string(text: str, i: int) -> int:
    if i > 0 and (text[i - 1].isalnum() or text[i - 1] == "_"):
        return -1
    if text.startswith('R"', i):
        r_pos = i
    elif text.startswith(('LR"', 'uR"', 'UR"'), i):
        r_pos = i + 1
    elif text.startswith('u8R"', i):
        r_pos = i + 2
    else:
        return -1
    open_paren = text.find("(", r_pos + 2)
    if open_paren == -1:
        return -1
    delim = text[r_pos + 2 : open_paren]
    if len(delim) > 16 or any(c.isspace() or c in ("\\", "(", ")") for c in delim):
        return -1
    closing = ")" + delim + '"'
    end = text.find(closing, open_paren + 1)
    return len(text) if end == -1 else end + len(closing)


def _is_digit_separator(text: str, i: int) -> bool:
    if i <= 0 or i + 1 >= len(text) or text[i] != "'":
        return False
    if not (text[i - 1].isalnum() and text[i + 1].isalnum()):
        return False
    j = i - 1
    while j > 0 and (text[j - 1].isalnum() or text[j - 1] in ("_", "'")):
        j -= 1
    return text[j].isdigit()


def strip_comments_and_strings(text: str) -> str:
    """Strip C/C++ comments and string/char literal contents while keeping line numbers aligned."""
    out: list[str] = []
    i = 0
    n = len(text)
    while i < n:
        ch = text[i]
        if ch in ("R", "L", "u", "U"):
            raw_end = _match_raw_string(text, i)
            if raw_end != -1:
                out.append('"' + ("\n" * text[i:raw_end].count("\n")) + '"')
                i = raw_end
                continue
        if ch == "'" and _is_digit_separator(text, i):
            out.append(ch)
            i += 1
            continue
        if ch in ('"', "'"):
            quote = ch
            start = i
            i += 1
            while i < n:
                c = text[i]
                if c == "\\":
                    i += 2
                    continue
                if c == quote:
                    i += 1
                    break
                i += 1
            out.append(quote + ("\n" * text[start:i].count("\n")) + quote)
            continue
        if text.startswith("//", i):
            while i < n and text[i] != "\n":
                i += 1
            continue
        if text.startswith("/*", i):
            end = text.find("*/", i + 2)
            if end == -1:
                break
            nl_count = text[i : end + 2].count("\n")
            out.append("\n" * nl_count if nl_count > 0 else " ")
            i = end + 2
            continue
        out.append(ch)
        i += 1
    return "".join(out)


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--root", type=Path, default=Path(__file__).resolve().parents[2])
    args = parser.parse_args()
    root: Path = args.root.resolve()
    source = root / "Source"
    hits: list[str] = []
    files = 0

    if source.is_dir():
        for path in sorted(source.rglob("*")):
            if not path.is_file() or path.suffix.lower() not in SOURCE_SUFFIXES:
                continue
            files += 1
            original = path.read_text(encoding="utf-8", errors="ignore")
            stripped = strip_comments_and_strings(original)
            for match in FORBIDDEN.finditer(stripped):
                lineno = stripped.count("\n", 0, match.start()) + 1
                rel = path.relative_to(root).as_posix()
                hits.append(f"{rel}:{lineno}: {match.group(1)}")

    if hits or files == 0:
        print("Read-only material usage check failed:", file=sys.stderr)
        if files == 0:
            print("  - no Source C++ files found under Source/", file=sys.stderr)
        for hit in hits:
            print(f"  - {hit}", file=sys.stderr)
        print(
            "Fix: use UMaterial::GetUsageByFlag(...) for fallback-material audits. "
            "Do not call CheckMaterialUsage_Concurrent() or SetMaterialUsage() on the Editor GameThread.",
            file=sys.stderr,
        )
        print(f"Counts: source_files={files} mutating_calls={len(hits)}", file=sys.stderr)
        return 1

    print(f"OK: {files} Source files contain zero CheckMaterialUsage/SetMaterialUsage calls.")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
