#!/usr/bin/env python3
"""Fail when an agent-facing UFUNCTION lacks an immediately preceding /** ... */ docstring.

Source-less MCP/Python agents only see reflection tooltips. Every UFUNCTION on
UAgentDataOpticsSubsystem must carry a docstring stating purpose, units, and
failure interpretation.

Fix: add a /** ... */ comment immediately above the UFUNCTION.
"""

from __future__ import annotations

import argparse
from dataclasses import dataclass
import re
import sys
from pathlib import Path

HEADER = Path("Source/AgentDataOpticsEditor/Public/AgentDataOpticsSubsystem.h")
MIN_PROSE_LEN = 20


@dataclass(frozen=True)
class ParsedUFunction:
    name: str
    doc_comment: str | None
    line: int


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


def _skip_string(text: str, i: int) -> int:
    if text[i] == "'" and _is_digit_separator(text, i):
        return i + 1
    quote = text[i]
    i += 1
    n = len(text)
    while i < n:
        ch = text[i]
        if ch == "\\":
            i += 2
            continue
        if ch == quote:
            return i + 1
        i += 1
    return n


def _try_skip_literal(text: str, i: int) -> int:
    ch = text[i]
    if ch in ("R", "L", "u", "U"):
        return _match_raw_string(text, i)
    if ch == "'" and _is_digit_separator(text, i):
        return -1
    if ch in ('"', "'"):
        return _skip_string(text, i)
    return -1


def _skip_ws_and_comments(text: str, i: int) -> int:
    n = len(text)
    while i < n:
        if text[i].isspace():
            i += 1
        elif text.startswith("//", i):
            nl = text.find("\n", i + 2)
            i = n if nl == -1 else nl + 1
        elif text.startswith("/*", i):
            end = text.find("*/", i + 2)
            i = n if end == -1 else end + 2
        else:
            break
    return i


def _match_balanced(text: str, open_idx: int, open_ch: str = "(", close_ch: str = ")") -> int:
    if open_idx >= len(text) or text[open_idx] != open_ch:
        return -1
    depth = 0
    i = open_idx
    n = len(text)
    while i < n:
        ch = text[i]
        lit_end = _try_skip_literal(text, i)
        if lit_end != -1:
            i = lit_end
            continue
        if text.startswith("//", i):
            nl = text.find("\n", i + 2)
            i = n if nl == -1 else nl + 1
            continue
        if text.startswith("/*", i):
            end = text.find("*/", i + 2)
            if end == -1:
                return -1
            i = end + 2
            continue
        if ch == open_ch:
            depth += 1
        elif ch == close_ch:
            depth -= 1
            if depth == 0:
                return i
        i += 1
    return -1


def parse_header_ufunctions(header_text: str) -> tuple[list[ParsedUFunction], list[str]]:
    parsed: list[ParsedUFunction] = []
    parse_errors: list[str] = []
    last_block_comment: str | None = None
    i = 0
    n = len(header_text)

    while i < n:
        ch = header_text[i]
        if ch.isspace():
            i += 1
            continue
        lit_end = _try_skip_literal(header_text, i)
        if lit_end != -1:
            last_block_comment = None
            i = lit_end
            continue
        if header_text.startswith("//", i):
            last_block_comment = None
            nl = header_text.find("\n", i + 2)
            i = n if nl == -1 else nl + 1
            continue
        if header_text.startswith("/*", i):
            end = header_text.find("*/", i + 2)
            if end == -1:
                line_no = header_text.count("\n", 0, i) + 1
                parse_errors.append(f"line {line_no}: unterminated block comment '/*'")
                break
            last_block_comment = header_text[i : end + 2]
            i = end + 2
            continue

        if (ch.isalpha() or ch == "_") and header_text.startswith("UFUNCTION", i):
            after_kw = i + len("UFUNCTION")
            if after_kw >= n or not (header_text[after_kw].isalnum() or header_text[after_kw] == "_"):
                line_no = header_text.count("\n", 0, i) + 1
                doc_comment = last_block_comment
                last_block_comment = None
                open_paren = _skip_ws_and_comments(header_text, after_kw)
                if open_paren >= n or header_text[open_paren] != "(":
                    parse_errors.append(f"line {line_no}: UFUNCTION is missing '('")
                    i = after_kw
                    continue
                close_paren = _match_balanced(header_text, open_paren)
                if close_paren == -1:
                    parse_errors.append(f"line {line_no}: UFUNCTION has unbalanced parentheses")
                    break

                pos = _skip_ws_and_comments(header_text, close_paren + 1)
                while pos < n:
                    if header_text.startswith("[[", pos):
                        attr_end = header_text.find("]]", pos + 2)
                        if attr_end == -1:
                            break
                        pos = _skip_ws_and_comments(header_text, attr_end + 2)
                        continue
                    dep_match = re.match(r"UE_DEPRECATED\b", header_text[pos:])
                    if dep_match:
                        dep_open = _skip_ws_and_comments(header_text, pos + dep_match.end())
                        dep_close = _match_balanced(header_text, dep_open)
                        if dep_close != -1:
                            pos = _skip_ws_and_comments(header_text, dep_close + 1)
                            continue
                    break

                angle = 0
                last_ident = ""
                param_open = -1
                decl_failed = False
                scan = pos
                while scan < n:
                    c = header_text[scan]
                    if c.isspace():
                        scan += 1
                        continue
                    lit_end = _try_skip_literal(header_text, scan)
                    if lit_end != -1:
                        scan = lit_end
                        continue
                    if header_text.startswith("//", scan):
                        nl = header_text.find("\n", scan + 2)
                        scan = n if nl == -1 else nl + 1
                        continue
                    if header_text.startswith("/*", scan):
                        end = header_text.find("*/", scan + 2)
                        if end == -1:
                            decl_failed = True
                            break
                        scan = end + 2
                        continue
                    if c == "<":
                        angle += 1
                        scan += 1
                        continue
                    if c == ">":
                        angle = max(0, angle - 1)
                        scan += 1
                        continue
                    if angle == 0 and c == "(":
                        param_open = scan
                        break
                    if angle == 0 and c in (";", "{", "}"):
                        decl_failed = True
                        break
                    if c.isalpha() or c == "_":
                        start_id = scan
                        while scan < n and (header_text[scan].isalnum() or header_text[scan] == "_"):
                            scan += 1
                        ident = header_text[start_id:scan]
                        if angle == 0:
                            if ident in ("UFUNCTION", "UPROPERTY", "UCLASS", "USTRUCT", "UENUM"):
                                decl_failed = True
                                break
                            last_ident = ident
                        continue
                    scan += 1

                if decl_failed or param_open == -1 or not last_ident:
                    parse_errors.append(
                        f"line {line_no}: failed to parse C++ declaration after UFUNCTION(...)"
                    )
                    i = close_paren + 1
                    continue

                param_close = _match_balanced(header_text, param_open)
                if param_close == -1:
                    parse_errors.append(
                        f"line {line_no}: UFUNCTION {last_ident} has unbalanced parameter parentheses"
                    )
                    i = param_open + 1
                    continue

                tail = _skip_ws_and_comments(header_text, param_close + 1)
                term_ok = False
                while tail < n:
                    tc = header_text[tail]
                    if tc == ";":
                        term_ok = True
                        tail += 1
                        break
                    if tc == "{":
                        body_end = _match_balanced(header_text, tail, "{", "}")
                        if body_end == -1:
                            break
                        term_ok = True
                        tail = body_end + 1
                        break
                    if tc == "}":
                        break
                    if tc.isalpha() or tc == "_":
                        s_id = tail
                        while tail < n and (header_text[tail].isalnum() or header_text[tail] == "_"):
                            tail += 1
                        if header_text[s_id:tail] in ("UFUNCTION", "UPROPERTY", "UCLASS", "USTRUCT", "UENUM"):
                            break
                    else:
                        tail += 1
                    tail = _skip_ws_and_comments(header_text, tail)

                if not term_ok:
                    parse_errors.append(
                        f"line {line_no}: UFUNCTION {last_ident} declaration missing terminating ';' or '{{...}}'"
                    )
                    i = param_close + 1
                    continue

                parsed.append(ParsedUFunction(name=last_ident, doc_comment=doc_comment, line=line_no))
                i = tail
                continue

        if ch.isalpha() or ch == "_":
            last_block_comment = None
            while i < n and (header_text[i].isalnum() or header_text[i] == "_"):
                i += 1
            continue
        last_block_comment = None
        i += 1

    return parsed, parse_errors


def extract_docstring_prose(raw_comment: str | None) -> str | None:
    """Return cleaned prose if raw_comment is a /** ... */ docstring, else None."""
    if raw_comment is None:
        return None
    if not raw_comment.startswith("/**") or raw_comment.startswith("/**/") or not raw_comment.endswith("*/"):
        return None
    inner = raw_comment[3:-2]
    lines: list[str] = []
    for line in inner.splitlines():
        cleaned = line.strip().lstrip("*").strip()
        if cleaned:
            lines.append(cleaned)
    return " ".join(lines)


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--root", type=Path, default=Path(__file__).resolve().parents[2])
    args = parser.parse_args()
    root: Path = args.root.resolve()
    path = root / HEADER
    text = path.read_text(encoding="utf-8")

    ufunctions, parse_errors = parse_header_ufunctions(text)
    missing: list[str] = []
    empty: list[str] = []

    for fn in ufunctions:
        prose = extract_docstring_prose(fn.doc_comment)
        if prose is None:
            missing.append(f"{fn.name} (line {fn.line})")
        elif len(prose) < MIN_PROSE_LEN:
            empty.append(f"{fn.name} (line {fn.line}, len={len(prose)})")

    if parse_errors or missing or empty or not ufunctions:
        print("UFUNCTION docstring check failed:", file=sys.stderr)
        if not ufunctions:
            print("  - no UFUNCTION methods found in AgentDataOpticsSubsystem.h", file=sys.stderr)
        for err in parse_errors:
            print(f"  - parse error: {err}", file=sys.stderr)
        for name in missing:
            print(f"  - {name} has no immediately preceding /** ... */ docstring", file=sys.stderr)
        for name in empty:
            print(f"  - {name} docstring is empty or too short (< {MIN_PROSE_LEN} chars)", file=sys.stderr)
        print(
            "Fix: add a /** ... */ docstring immediately above every UFUNCTION on "
            "UAgentDataOpticsSubsystem, covering purpose, units, and failure interpretation.",
            file=sys.stderr,
        )
        print(
            f"Counts: ufunctions={len(ufunctions)} parse_errors={len(parse_errors)} "
            f"missing_docstrings={len(missing)} short_docstrings={len(empty)}",
            file=sys.stderr,
        )
        return 1

    print(f"OK: {len(ufunctions)} UAgentDataOpticsSubsystem UFUNCTIONs have docstrings.")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
