#!/usr/bin/env python3
"""Fail when UAgentDataOpticsSubsystem tools drift from capabilities JSON, SKILL.md, or README counts.

Fix:
  1. Add every non-discovery UFUNCTION python name to GetAgentCapabilitiesJson() lenses.
  2. Document that same python name in Skills/SKILL.md.
  3. Set README 'All N lenses' and SKILL 'all N tools' to the UFUNCTION count.

Discovery methods get_agent_capabilities_json and get_agent_quickstart_guide stay outside
the lenses array; they are still counted in the N tools / N lenses claims.
"""

from __future__ import annotations

import argparse
from collections import Counter
from dataclasses import dataclass
import re
import sys
from pathlib import Path

DISCOVERY_METHODS = {
    "get_agent_capabilities_json",
    "get_agent_quickstart_guide",
}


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


# Exact UE 5.9 PyGenUtil::PythonizeName ReservedKeywords table (PyGenUtil.cpp:2492-2526).
PYTHON_RESERVED_KEYWORDS = frozenset(
    {
        "and", "as", "assert", "async", "break", "class", "continue", "def", "del",
        "elif", "else", "except", "finally", "for", "from", "global", "if", "import",
        "in", "is", "lambda", "nonlocal", "not", "or", "pass", "raise", "return",
        "try", "while", "with", "yield", "property",
    }
)


def to_python_name(cpp_name: str) -> str:
    """Mirror UE 5.9 PyGenUtil::PythonizeName + FCamelCaseBreakIterator (CamelCaseBreakIterator.cpp:97-158)."""
    if not cpp_name:
        return ""
    tokens: list[tuple[int, str]] = []
    for idx, ch in enumerate(cpp_name):
        if ch.isupper():
            ttype = "U"
        elif ch.islower():
            ttype = "L"
        elif ch.isdigit():
            ttype = "D"
        else:
            ttype = "O"
        tokens.append((idx, ttype))
    tokens.append((len(cpp_name), "N"))

    breaks: list[int] = [0]
    run_type = "O"
    for tidx, (str_idx, ttype) in enumerate(tokens):
        if ttype == "N":
            if str_idx > breaks[-1]:
                breaks.append(str_idx)
            break
        if run_type in ("D", "U", "L") and (ttype == "D") != (run_type == "D"):
            run_type = ttype
        if run_type != ttype:
            break_tok = tidx - (1 if (run_type == "U" and ttype == "L") else 0)
            if break_tok > 0:
                bpos = tokens[break_tok][0]
                if bpos > breaks[-1]:
                    breaks.append(bpos)
        if ttype == "O" and str_idx > breaks[-1]:
            breaks.append(str_idx)
        run_type = ttype

    out: list[str] = []
    for a, b in zip(breaks[:-1], breaks[1:]):
        part = cpp_name[a:b]
        if not part:
            continue
        orig_len = len(out)
        if orig_len > 0 and out[-1] != "_":
            out.append("_")
        out.extend(part)
        while len(out) > orig_len and out[-1] == "_":
            out.pop()
    result = "".join(out).lower()
    if result in PYTHON_RESERVED_KEYWORDS:
        result += "_"
    return result


def parse_capability_lenses(cpp_text: str) -> list[str]:
    stripped = strip_cpp_comments(cpp_text)
    return re.findall(r'MakeLens\s*\(\s*TEXT\(\s*"([^"]+)"\s*\)', stripped)


def parse_skill_methods(skill_text: str) -> set[str]:
    return set(re.findall(r"`([a-z][a-z0-9_]*)\(", skill_text))


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--root", type=Path, default=Path(__file__).resolve().parents[2])
    args = parser.parse_args()
    root: Path = args.root.resolve()

    header = (root / "Source/AgentDataOpticsEditor/Public/AgentDataOpticsSubsystem.h").read_text(encoding="utf-8")
    cpp = (root / "Source/AgentDataOpticsEditor/Private/AgentDataOpticsSubsystem.cpp").read_text(encoding="utf-8")
    readme = (root / "README.md").read_text(encoding="utf-8")

    parsed_ufunctions, parse_errors = parse_header_ufunctions(header)
    ufunctions = [to_python_name(fn.name) for fn in parsed_ufunctions]
    lenses = parse_capability_lenses(cpp)
    errors: list[str] = list(parse_errors)

    if not ufunctions:
        errors.append("No UFUNCTION methods found in AgentDataOpticsSubsystem.h.")
    dup_ufuncs = sorted(name for name, count in Counter(ufunctions).items() if count > 1)
    if dup_ufuncs:
        errors.append("Duplicate UFUNCTION python names in AgentDataOpticsSubsystem.h: " + ", ".join(dup_ufuncs))

    dup_lenses = sorted(name for name, count in Counter(lenses).items() if count > 1)
    if dup_lenses:
        errors.append("Duplicate MakeLens entries in GetAgentCapabilitiesJson(): " + ", ".join(dup_lenses))

    expected_lenses = [name for name in ufunctions if name not in DISCOVERY_METHODS]
    lens_set = set(lenses)
    expected_set = set(expected_lenses)
    missing_lenses = [name for name in expected_lenses if name not in lens_set]
    extra_lenses = [name for name in lenses if name not in expected_set]
    if missing_lenses:
        errors.append(
            "GetAgentCapabilitiesJson() is missing lens entries for: "
            + ", ".join(missing_lenses)
            + '. Fix: add MakeLens(TEXT("<python_method>"), ...) for each missing UFUNCTION.'
        )
    if extra_lenses:
        errors.append(
            "GetAgentCapabilitiesJson() lists methods that are not UFUNCTIONs: "
            + ", ".join(extra_lenses)
            + ". Fix: remove the stale MakeLens entries or restore the UFUNCTION."
        )
    if len(lenses) != len(expected_lenses):
        errors.append(
            f"Capabilities lenses={len(lenses)} but non-discovery UFUNCTIONs={len(expected_lenses)}. "
            "Fix: keep GetAgentCapabilitiesJson() lenses in 1:1 parity with subsystem UFUNCTIONs "
            "except get_agent_capabilities_json and get_agent_quickstart_guide."
        )

    skill_path = root / "Skills/SKILL.md"
    if skill_path.is_file():
        skill_text = skill_path.read_text(encoding="utf-8")
        skill_methods = parse_skill_methods(skill_text)
        missing_skill = [name for name in ufunctions if name not in skill_methods]
        if missing_skill:
            errors.append(
                "Skills/SKILL.md does not document UFUNCTION python methods: "
                + ", ".join(missing_skill)
                + ". Fix: add each method to the Lens Catalog in Skills/SKILL.md and mirror the copies."
            )
        skill_count = re.search(r"all (\d+) tools", skill_text)
        if not skill_count:
            errors.append(
                "Skills/SKILL.md is missing the 'all N tools' claim. "
                "Fix: write 'Inspect all N tools' with N equal to the UFUNCTION count."
            )
        elif int(skill_count.group(1)) != len(ufunctions):
            errors.append(
                f"Skills/SKILL.md claims {skill_count.group(1)} tools but the subsystem exposes "
                f"{len(ufunctions)} UFUNCTIONs. Fix: update the skill count to {len(ufunctions)}."
            )
    else:
        errors.append("Skills/SKILL.md is missing. Fix: restore the UE 5.9 MCP skill copy.")

    readme_count = re.search(r"All (\d+) lenses", readme)
    if not readme_count:
        errors.append(
            "README.md is missing the 'All N lenses' claim. "
            "Fix: write 'All N lenses & AutoFixes' with N equal to the UFUNCTION count."
        )
    elif int(readme_count.group(1)) != len(ufunctions):
        errors.append(
            f"README.md claims {readme_count.group(1)} lenses but the subsystem exposes "
            f"{len(ufunctions)} UFUNCTIONs. Fix: update the README count to {len(ufunctions)}."
        )

    if errors:
        print("Agent surface parity check failed:", file=sys.stderr)
        for error in errors:
            print(f"  - {error}", file=sys.stderr)
        print(
            f"Counts: ufunctions={len(ufunctions)} capabilities_lenses={len(lenses)} "
            f"expected_lenses={len(expected_lenses)}",
            file=sys.stderr,
        )
        return 1

    print(
        f"OK: {len(ufunctions)} UFUNCTIONs, {len(lenses)} capabilities lenses, "
        "SKILL.md methods, and README/SKILL counts match."
    )
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
