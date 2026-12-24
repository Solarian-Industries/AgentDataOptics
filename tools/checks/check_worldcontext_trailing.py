#!/usr/bin/env python3
"""Fail when an AICallable WorldContext parameter is not the last argument.

UE Python/MCP callers omit optional world context. If WorldContext is first, a call
such as run_level_grounding_data_optics(actors, ...) binds the actor array to the
world slot.

Fix: move the WorldContext parameter to the end of the UFUNCTION and give it a
default of nullptr. CaptureFullDetailShowcaseScreenshot is the documented exception:
its Python signature starts with world_or_none.
"""

from __future__ import annotations

import argparse
from dataclasses import dataclass
import re
import sys
from pathlib import Path

# Documented Python signature starts with world_or_none.
ALLOW_WORLD_FIRST = {"CaptureFullDetailShowcaseScreenshot"}


@dataclass(frozen=True)
class ParsedParam:
    name: str
    default: str | None


@dataclass(frozen=True)
class ParsedUFunction:
    name: str
    specifiers: str
    params: list[ParsedParam]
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


def extract_meta_entries(specifiers: str) -> list[tuple[str, str | None]]:
    meta_entries: list[tuple[str, str | None]] = []
    for item in split_top_level(specifiers, ","):
        key, val = split_first_top_level_eq(item)
        if key.lower() == "meta" and val is not None and val.startswith("(") and val.endswith(")"):
            for mitem in split_top_level(val[1:-1], ","):
                mkey, mval = split_first_top_level_eq(mitem)
                if mkey:
                    meta_entries.append((mkey, mval))
    return meta_entries


def unquote_string(raw: str | None) -> str | None:
    if raw is None:
        return None
    s = raw.strip()
    if len(s) >= 2 and s[0] == '"' and s[-1] == '"':
        return s[1:-1]
    return None


def parse_params(params_raw: str) -> list[ParsedParam]:
    params: list[ParsedParam] = []
    for raw in split_top_level(params_raw, ","):
        decl, default = split_first_top_level_eq(raw)
        if not decl or decl == "void":
            continue
        ident_match = re.findall(r"\b([A-Za-z_][A-Za-z0-9_]*)\b", decl)
        if not ident_match:
            continue
        params.append(ParsedParam(name=ident_match[-1], default=default))
    return params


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
                        params=parse_params(params_raw),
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


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--root", type=Path, default=Path(__file__).resolve().parents[2])
    args = parser.parse_args()
    root: Path = args.root.resolve()
    header = (root / "Source/AgentDataOpticsEditor/Public/AgentDataOpticsSubsystem.h").read_text(encoding="utf-8")

    ufunctions, parse_errors = parse_header_ufunctions(header)
    errors: list[str] = list(parse_errors)
    if not ufunctions:
        errors.append("No UFUNCTION methods found in AgentDataOpticsSubsystem.h.")

    checked = 0
    for fn in ufunctions:
        param_names = [p.name for p in fn.params]
        param_by_name = {p.name: p for p in fn.params}
        meta_entries = extract_meta_entries(fn.specifiers)

        world_params = [p for p in param_names if p in {"OptionalWorldContext", "WorldContextObject"}]
        for mkey, mval in meta_entries:
            if mkey.lower() == "worldcontext":
                unquoted = unquote_string(mval)
                if unquoted:
                    world_params.append(unquoted)
                else:
                    errors.append(f"{fn.name} has invalid WorldContext metadata value {mval!r}")
        world_params = list(dict.fromkeys(world_params))
        if not world_params:
            continue
        checked += 1

        if len(world_params) > 1:
            errors.append(
                f"{fn.name} declares multiple world-context parameters: {', '.join(world_params)}. "
                "Fix: keep a single trailing world-context parameter defaulted to nullptr."
            )

        for world_param in world_params:
            if world_param not in param_by_name:
                errors.append(
                    f"{fn.name} declares WorldContext={world_param} but that parameter is missing. "
                    f"Fix: add {world_param} as the last parameter with a nullptr default."
                )
                continue
            if fn.name in ALLOW_WORLD_FIRST:
                if param_names[0] != world_param:
                    errors.append(
                        f"{fn.name} is the documented world-first capture helper, but {world_param} is not first. "
                        "Fix: keep OptionalWorldContext as the first parameter of CaptureFullDetailShowcaseScreenshot."
                    )
                elif param_by_name[world_param].default != "nullptr":
                    errors.append(
                        f"{fn.name} world-context parameter {world_param} must default to nullptr "
                        f"(found {param_by_name[world_param].default!r})."
                    )
                continue
            if param_names[-1] != world_param:
                errors.append(
                    f"{fn.name} has world-context parameter {world_param} at position "
                    f"{param_names.index(world_param) + 1} of {len(param_names)}. "
                    f"Fix: move {world_param} to the end of {fn.name} so existing MCP/Python positional "
                    "calls keep working when world context is omitted."
                )
            elif param_by_name[world_param].default != "nullptr":
                errors.append(
                    f"{fn.name} trailing world-context parameter {world_param} must default to nullptr "
                    f"(found {param_by_name[world_param].default!r})."
                )

    if errors:
        print("WorldContext parameter-order check failed:", file=sys.stderr)
        for error in errors:
            print(f"  - {error}", file=sys.stderr)
        print(f"Counts: worldcontext_ufunctions={checked} violations={len(errors)}", file=sys.stderr)
        return 1

    print(f"OK: {checked} world-context UFUNCTIONs keep world context trailing or documented world-first.")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
