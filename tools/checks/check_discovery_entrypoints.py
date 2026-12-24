#!/usr/bin/env python3
"""Fail when runtime self-discovery entry points are missing or lose reflected exposure.

Source-less MCP/Python agents orient through GetAgentCapabilitiesJson() and
GetAgentQuickstartGuide(). Both must stay declared as zero-required-argument,
BlueprintCallable, AICallable UFUNCTIONs on UAgentDataOpticsSubsystem and
implemented in the Editor module.

Fix: restore the two zero-argument discovery UFUNCTIONs and their implementations.
"""

from __future__ import annotations

import argparse
from dataclasses import dataclass
import re
import sys
from pathlib import Path

REQUIRED = (
    "GetAgentCapabilitiesJson",
    "GetAgentQuickstartGuide",
)
HEADER = Path("Source/AgentDataOpticsEditor/Public/AgentDataOpticsSubsystem.h")
CPP = Path("Source/AgentDataOpticsEditor/Private/AgentDataOpticsSubsystem.cpp")


@dataclass(frozen=True)
class ParsedUFunction:
    name: str
    specifiers: str
    params_raw: str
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


def strip_cpp_comments(text: str) -> str:
    out: list[str] = []
    i = 0
    n = len(text)
    while i < n:
        ch = text[i]
        lit_end = _try_skip_literal(text, i)
        if lit_end != -1:
            out.append(text[i:lit_end])
            i = lit_end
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


def split_top_level(text: str, sep: str = ",") -> list[str]:
    parts: list[str] = []
    buf: list[str] = []
    paren = angle = brace = bracket = 0
    i = 0
    n = len(text)
    while i < n:
        ch = text[i]
        lit_end = _try_skip_literal(text, i)
        if lit_end != -1:
            buf.append(text[i:lit_end])
            i = lit_end
            continue
        if text.startswith("//", i):
            nl = text.find("\n", i + 2)
            i = n if nl == -1 else nl + 1
            continue
        if text.startswith("/*", i):
            end = text.find("*/", i + 2)
            if end == -1:
                break
            buf.append(" ")
            i = end + 2
            continue
        if ch == "(":
            paren += 1
        elif ch == ")":
            paren = max(0, paren - 1)
        elif ch == "<":
            angle += 1
        elif ch == ">":
            angle = max(0, angle - 1)
        elif ch == "{":
            brace += 1
        elif ch == "}":
            brace = max(0, brace - 1)
        elif ch == "[":
            bracket += 1
        elif ch == "]":
            bracket = max(0, bracket - 1)
        elif ch == sep and paren == 0 and angle == 0 and brace == 0 and bracket == 0:
            parts.append("".join(buf).strip())
            buf = []
            i += 1
            continue
        buf.append(ch)
        i += 1
    tail = "".join(buf).strip()
    if tail:
        parts.append(tail)
    return parts


def split_first_top_level_eq(item: str) -> tuple[str, str | None]:
    paren = angle = brace = bracket = 0
    i = 0
    while i < len(item):
        ch = item[i]
        lit_end = _try_skip_literal(item, i)
        if lit_end != -1:
            i = lit_end
            continue
        if ch == "(":
            paren += 1
        elif ch == ")":
            paren = max(0, paren - 1)
        elif ch == "<":
            angle += 1
        elif ch == ">":
            angle = max(0, angle - 1)
        elif ch == "{":
            brace += 1
        elif ch == "}":
            brace = max(0, brace - 1)
        elif ch == "[":
            bracket += 1
        elif ch == "]":
            bracket = max(0, bracket - 1)
        elif ch == "=" and paren == 0 and angle == 0 and brace == 0 and bracket == 0:
            return item[:i].strip(), item[i + 1 :].strip()
        i += 1
    return item.strip(), None


def parse_header_ufunctions(header_text: str) -> tuple[list[ParsedUFunction], list[str]]:
    parsed: list[ParsedUFunction] = []
    parse_errors: list[str] = []
    i = 0
    n = len(header_text)

    while i < n:
        ch = header_text[i]
        if ch.isspace():
            i += 1
            continue
        lit_end = _try_skip_literal(header_text, i)
        if lit_end != -1:
            i = lit_end
            continue
        if header_text.startswith("//", i):
            nl = header_text.find("\n", i + 2)
            i = n if nl == -1 else nl + 1
            continue
        if header_text.startswith("/*", i):
            end = header_text.find("*/", i + 2)
            if end == -1:
                line_no = header_text.count("\n", 0, i) + 1
                parse_errors.append(f"line {line_no}: unterminated block comment '/*'")
                break
            i = end + 2
            continue

        if (ch.isalpha() or ch == "_") and header_text.startswith("UFUNCTION", i):
            after_kw = i + len("UFUNCTION")
            if after_kw >= n or not (header_text[after_kw].isalnum() or header_text[after_kw] == "_"):
                line_no = header_text.count("\n", 0, i) + 1
                open_paren = _skip_ws_and_comments(header_text, after_kw)
                if open_paren >= n or header_text[open_paren] != "(":
                    parse_errors.append(f"line {line_no}: UFUNCTION is missing '('")
                    i = after_kw
                    continue
                close_paren = _match_balanced(header_text, open_paren)
                if close_paren == -1:
                    parse_errors.append(f"line {line_no}: UFUNCTION has unbalanced parentheses")
                    break
                specifiers = header_text[open_paren + 1 : close_paren]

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

                params_raw = header_text[param_open + 1 : param_close]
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

                parsed.append(
                    ParsedUFunction(
                        name=last_ident,
                        specifiers=specifiers,
                        params_raw=params_raw,
                        line=line_no,
                    )
                )
                i = tail
                continue

        if ch.isalpha() or ch == "_":
            while i < n and (header_text[i].isalnum() or header_text[i] == "_"):
                i += 1
            continue
        i += 1

    return parsed, parse_errors


def extract_cpp_method_body(cpp_stripped: str, method_name: str) -> str | None:
    pattern = re.compile(rf"\bUAgentDataOpticsSubsystem\s*::\s*{re.escape(method_name)}\s*\(")
    for match in pattern.finditer(cpp_stripped):
        param_open = match.end() - 1
        param_close = _match_balanced(cpp_stripped, param_open)
        if param_close == -1:
            continue
        brace_pos = _skip_ws_and_comments(cpp_stripped, param_close + 1)
        while brace_pos < len(cpp_stripped) and cpp_stripped[brace_pos] not in ("{", ";"):
            brace_pos += 1
        if brace_pos >= len(cpp_stripped) or cpp_stripped[brace_pos] != "{":
            continue
        brace_close = _match_balanced(cpp_stripped, brace_pos, "{", "}")
        if brace_close == -1:
            continue
        return cpp_stripped[brace_pos + 1 : brace_close]
    return None


def has_required_params(params_raw: str) -> bool:
    for item in split_top_level(params_raw, ","):
        decl, default = split_first_top_level_eq(item)
        if not decl or decl == "void":
            continue
        if default is None:
            return True
    return False


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--root", type=Path, default=Path(__file__).resolve().parents[2])
    args = parser.parse_args()
    root: Path = args.root.resolve()
    header = (root / HEADER).read_text(encoding="utf-8")
    cpp = (root / CPP).read_text(encoding="utf-8")
    cpp_stripped = strip_cpp_comments(cpp)

    ufunctions, parse_errors = parse_header_ufunctions(header)
    by_name = {fn.name: fn for fn in ufunctions}
    errors: list[str] = [f"parse error: {err}" for err in parse_errors]

    for name in REQUIRED:
        fn = by_name.get(name)
        if fn is None:
            errors.append(
                f"{HEADER.as_posix()} is missing a UFUNCTION declaration for {name}"
            )
        else:
            top_entries = [split_first_top_level_eq(item) for item in split_top_level(fn.specifiers, ",")]
            top_keys = {k.lower() for k, _ in top_entries if k}
            if "blueprintcallable" not in top_keys and "blueprintpure" not in top_keys:
                errors.append(
                    f"{name} (line {fn.line}) must be BlueprintCallable/BlueprintPure for UE Python reflection"
                )
            meta_entries: list[tuple[str, str | None]] = []
            for k, v in top_entries:
                if k.lower() == "meta" and v is not None and v.startswith("(") and v.endswith(")"):
                    for mitem in split_top_level(v[1:-1], ","):
                        mk, mv = split_first_top_level_eq(mitem)
                        if mk:
                            meta_entries.append((mk, mv))
            aicallable_vals = [mv for mk, mv in meta_entries if mk.lower() == "aicallable"]
            if not aicallable_vals or any(
                (mv or "").strip().strip('"').lower() in {"false", "0"} for mv in aicallable_vals
            ):
                errors.append(f"{name} (line {fn.line}) must include AICallable inside meta = (...)")
            if has_required_params(fn.params_raw):
                errors.append(f"{name} (line {fn.line}) must remain callable with zero required arguments")

        body = extract_cpp_method_body(cpp_stripped, name)
        if body is None:
            errors.append(f"{CPP.as_posix()} is missing implementation UAgentDataOpticsSubsystem::{name}")
        elif name == "GetAgentCapabilitiesJson" and not re.search(r"\bMakeLens\s*\(\s*TEXT\s*\(", body):
            errors.append(
                f"{CPP.as_posix()} GetAgentCapabilitiesJson() is missing MakeLens(TEXT(...)) lens entries"
            )

    if errors:
        print("Discovery entry-point check failed:", file=sys.stderr)
        for err in errors:
            print(f"  - {err}", file=sys.stderr)
        print(
            "Fix: keep GetAgentCapabilitiesJson() and GetAgentQuickstartGuide() declared as "
            "zero-argument BlueprintCallable + AICallable UFUNCTIONs and implemented in the Editor module.",
            file=sys.stderr,
        )
        print(f"Counts: required={len(REQUIRED)} errors={len(errors)}", file=sys.stderr)
        return 1

    print(
        "OK: GetAgentCapabilitiesJson and GetAgentQuickstartGuide are declared as "
        "zero-argument BlueprintCallable/AICallable UFUNCTIONs and implemented."
    )
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
