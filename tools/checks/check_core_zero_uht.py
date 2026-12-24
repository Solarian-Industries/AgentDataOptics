#!/usr/bin/env python3
"""Fail when Core or optional adapter modules gain UHT reflection macros.

Vendoring depends on AgentDataOpticsCore staying UCLASS/USTRUCT/UENUM-free so
host plugins can embed it under a private ADO_NS without reflection collisions.
README also requires the Groom and GeoCache adapters to stay UHT-free.

Fix: keep UHT types in AgentDataOpticsEditor. Move any new UCLASS/USTRUCT/UENUM
or .generated.h include out of Core and the optional adapter modules.
"""

from __future__ import annotations

import argparse
import re
import sys
from pathlib import Path

FORBIDDEN = re.compile(
    r"\b("
    r"UCLASS|USTRUCT|UENUM|UINTERFACE|UDELEGATE|UFUNCTION|UPROPERTY|"
    r"GENERATED_BODY|GENERATED_UCLASS_BODY|GENERATED_USTRUCT_BODY|"
    r"GENERATED_UINTERFACE_BODY|GENERATED_IINTERFACE_BODY"
    r")\b|"
    r"#\s*include\s*[<\"][^>\"]*\.generated\.h[>\"]"
)
MODULES = (
    "Source/AgentDataOpticsCore",
    "Source/AgentDataOpticsGroom",
    "Source/AgentDataOpticsGeoCache",
)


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
    """Strip C/C++ comments and string/char literal contents while preserving line numbers."""
    out: list[str] = []
    cur_line: list[str] = []
    i = 0
    n = len(text)

    def emit(piece: str) -> None:
        out.append(piece)
        nl_pos = piece.rfind("\n")
        if nl_pos != -1:
            cur_line.clear()
            tail = piece[nl_pos + 1 :]
            if tail:
                cur_line.append(tail)
        elif piece:
            cur_line.append(piece)

    while i < n:
        ch = text[i]
        if text.startswith("//", i):
            while i < n and text[i] != "\n":
                i += 1
            continue
        if text.startswith("/*", i):
            end = text.find("*/", i + 2)
            if end == -1:
                break
            nl_count = text[i : end + 2].count("\n")
            # C++ translation phase 3 replaces each comment with whitespace (never pastes adjacent tokens!)
            emit("\n" * nl_count if nl_count else " ")
            i = end + 2
            continue
        if ch in ("R", "L", "u", "U"):
            raw_end = _match_raw_string(text, i)
            if raw_end != -1:
                emit('"' + ("\n" * text[i:raw_end].count("\n")) + '"')
                i = raw_end
                continue
        if ch == "'" and _is_digit_separator(text, i):
            emit(ch)
            i += 1
            continue
        if ch in ('"', "'"):
            quote = ch
            # Preserve ONLY #include "...generated.h" string literals (inspecting comment-stripped current line
            # in O(line_len) so `#include "UCLASS.h"` never false-triggers while `#include/*c*/"Foo.generated.h"` catches!).
            prefix = "".join(cur_line).lstrip()
            is_include_line = quote == '"' and re.match(r"^#\s*include\s*$", prefix) is not None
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
            literal = text[start:i]
            if is_include_line and literal.lower().endswith('.generated.h"'):
                emit(literal)
            else:
                emit(quote + ("\n" * literal.count("\n")) + quote)
            continue
        emit(ch)
        i += 1
    return "".join(out)


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--root", type=Path, default=Path(__file__).resolve().parents[2])
    args = parser.parse_args()
    root: Path = args.root.resolve()
    hits: list[str] = []
    missing_modules: list[str] = []
    files = 0
    scanned_modules = 0

    for module in MODULES:
        module_dir = root / module
        if not module_dir.is_dir():
            missing_modules.append(f"{module} directory is missing")
            continue
        module_files = [
            path
            for path in sorted(module_dir.rglob("*"))
            if path.is_file() and path.suffix.lower() in {".h", ".hpp", ".inl", ".cpp"}
        ]
        if not module_files:
            missing_modules.append(f"{module} contains zero C++ source files")
            continue
        scanned_modules += 1
        for path in module_files:
            files += 1
            original = path.read_text(encoding="utf-8", errors="ignore")
            stripped = strip_comments_and_strings(original)
            orig_lines = original.splitlines()
            for lineno, line in enumerate(stripped.splitlines(), 1):
                if FORBIDDEN.search(line):
                    rel = path.relative_to(root).as_posix()
                    display = orig_lines[lineno - 1].strip() if lineno <= len(orig_lines) else line.strip()
                    hits.append(f"{rel}:{lineno}: {display}")

    if hits or missing_modules or files == 0:
        print("Zero-UHT module check failed:", file=sys.stderr)
        for msg in missing_modules:
            print(f"  - {msg}", file=sys.stderr)
        if files == 0:
            print("  - no Core/adapter source files found", file=sys.stderr)
        for hit in hits:
            print(f"  - {hit}", file=sys.stderr)
        print(
            "Fix: keep AgentDataOpticsCore, AgentDataOpticsGroom, and AgentDataOpticsGeoCache "
            "present and free of UCLASS/USTRUCT/UENUM/UINTERFACE/UFUNCTION/UPROPERTY/GENERATED_BODY/.generated.h. "
            "Keep reflection types in AgentDataOpticsEditor.",
            file=sys.stderr,
        )
        print(
            f"Counts: modules={scanned_modules}/{len(MODULES)} files={files} uht_hits={len(hits)}",
            file=sys.stderr,
        )
        return 1

    print(f"OK: {files} Core/adapter files across {scanned_modules} modules contain zero UHT macros.")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
