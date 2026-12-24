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
            # C++ translation phase 3 replaces each comment with whitespace (never pastes adjacent tokens!)
            nl_count = text[i : end + 2].count("\n")
            out.append("\n" * nl_count if nl_count else " ")
            i = end + 2
            continue
        out.append(ch)
        i += 1
    return "".join(out)


def strip_makelens_calls(text: str) -> str:
    out: list[str] = []
    i = 0
    n = len(text)
    while i < n:
        lit_end = _try_skip_literal(text, i)
        if lit_end != -1:
            out.append(text[i:lit_end])
            i = lit_end
            continue
        if text.startswith("MakeLens", i) and (i == 0 or not (text[i - 1].isalnum() or text[i - 1] == "_")):
            j = i + len("MakeLens")
            while j < n and text[j].isspace():
                j += 1
            if j < n and text[j] == "(":
                depth = 0
                k = j
                while k < n:
                    ch = text[k]
                    lit_end = _try_skip_literal(text, k)
                    if lit_end != -1:
                        k = lit_end
                        continue
                    if ch == "(":
                        depth += 1
                    elif ch == ")":
                        depth -= 1
                        if depth == 0:
                            k += 1
                            break
                    k += 1
                i = k
                continue
        out.append(text[i])
        i += 1
    return "".join(out)


def collect_codes(text: str) -> set[str]:
    return {code for code in CODE_RE.findall(text) if code not in ALLOWLIST}


def collect_skill_codes(text: str) -> set[str]:
    # Strip fenced examples first so ```python blocks cannot desynchronize scans.
    stripped = re.sub(r"```.*?```", "", text, flags=re.S)
    return collect_codes(stripped)


def collect_capability_codes(text: str) -> set[str]:
    stripped = strip_cpp_comments(text)
    codes: set[str] = set()
    str_lit = r'"(?:[^"\\]|\\.)*"'
    pattern = re.compile(
        rf'MakeLens\s*\(\s*TEXT\(\s*{str_lit}\s*\)\s*,\s*TEXT\(\s*{str_lit}\s*\)\s*,'
        rf'\s*TEXT\(\s*{str_lit}\s*\)\s*,\s*TEXT\(\s*"((?:[^"\\]|\\.)*)"\s*\)\s*\)',
        re.S,
    )
    matches = list(pattern.finditer(stripped))
    for match in matches:
        codes.update(collect_codes(match.group(1)))
    # Ensure no MakeLens(...) call was silently skipped due to formatting/escaping drift
    total_calls = len(re.findall(r"(?<!auto\s)\bMakeLens\s*\(", stripped))
    if total_calls != len(matches):
        raise ValueError(
            f"MakeLens parser matched {len(matches)}/{total_calls} MakeLens(...) calls in GetAgentCapabilitiesJson()"
        )
    return codes


def collect_header_codes(text: str) -> set[str]:
    codes: set[str] = set()

    # Scan full block comments (/* ... */ and /** ... */) so wrapped Failure codes: / failure code (...) lists stay intact.
    for match in re.finditer(r"/\*.*?\*/", text, re.S):
        block = match.group(0)
        fm = re.search(r"[Ff]ailure codes?\s*(?::|\()", block)
        if fm:
            codes.update(collect_codes(block[fm.end() :]))

    # Also scan consecutive // comment blocks containing Failure code(s): or failure code (...)
    lines = text.splitlines()
    i = 0
    while i < len(lines):
        if lines[i].lstrip().startswith("//"):
            block_lines: list[str] = []
            while i < len(lines) and lines[i].lstrip().startswith("//"):
                block_lines.append(lines[i])
                i += 1
            block = "\n".join(block_lines)
            fm = re.search(r"[Ff]ailure codes?\s*(?::|\()", block)
            if fm:
                codes.update(collect_codes(block[fm.end() :]))
        else:
            i += 1

    return codes


_PP_TOKEN_RE = re.compile(
    r"\s*(?:"
    r"(?P<op>\|\||&&|==|!=|<=|>=|[!()<>+\-~])"
    r"|(?P<num>0[xX][0-9a-fA-F]+|0[bB][01]+|\d+)(?:[uUlL]+)?"
    r"|(?P<ident>[A-Za-z_][A-Za-z0-9_]*)"
    r"|(?P<other>\S)"
    r")"
)


def _eval_pp_condition_without_automation_tests(expr: str) -> bool | None:
    """3-valued Kleene evaluator for C++ #if/#elif conditions with WITH_DEV_AUTOMATION_TESTS=0.

    Returns True (definitely taken), False (definitely dead), or None (unknown/depends on other macros).
    """
    tokens: list[tuple[str, str]] = []
    pos = 0
    n = len(expr)
    while pos < n:
        m = _PP_TOKEN_RE.match(expr, pos)
        if not m:
            break
        pos = m.end()
        kind = m.lastgroup
        if kind:
            tokens.append((kind, m.group(kind)))
    idx = 0

    def peek() -> tuple[str, str] | None:
        return tokens[idx] if idx < len(tokens) else None

    def advance() -> tuple[str, str]:
        nonlocal idx
        tok = tokens[idx]
        idx += 1
        return tok

    LOWER_OR_END_TOKS = {
        ("op", "&&"),
        ("op", "||"),
        ("op", ")"),
        ("other", "?"),
        ("other", ":"),
        ("other", ","),
    }

    def skip_balanced_until(stop_toks: set[tuple[str, str]]) -> None:
        """Advance past unparsed tokens (e.g. arithmetic/bitwise) at depth 0 until a stop token or unmatched ')'."""
        depth = 0
        while (tok := peek()) is not None:
            if tok == ("op", "("):
                depth += 1
                advance()
            elif tok == ("op", ")"):
                if depth == 0:
                    return
                depth -= 1
                advance()
            elif depth == 0 and tok in stop_toks:
                return
            else:
                advance()

    def parse_or() -> int | None:
        left = parse_and()
        while peek() == ("op", "||"):
            advance()
            right = parse_and()
            if (left is not None and left != 0) or (right is not None and right != 0):
                left = 1
            elif left == 0 and right == 0:
                left = 0
            else:
                left = None
        return left

    def parse_and() -> int | None:
        left = parse_and_operand()
        while peek() == ("op", "&&"):
            advance()
            right = parse_and_operand()
            if left == 0 or right == 0:
                left = 0
            elif left is not None and right is not None:
                left = 1
            else:
                left = None
        return left

    def parse_and_operand() -> int | None:
        val = parse_eq()
        tok = peek()
        if tok is not None and tok not in LOWER_OR_END_TOKS:
            # Unparsed higher-precedence continuation (arithmetic/bitwise/shift) inside this &&/|| operand:
            # skip cleanly to the next top-level && / || / ? / : / , / ) and treat this operand as Unknown (None).
            # Stopping at lower-precedence ? / : / , ensures ternary/comma expressions bail to None instead of inverting!
            skip_balanced_until(LOWER_OR_END_TOKS)
            return None
        return val

    def parse_eq() -> int | None:
        left = parse_rel()
        while (tok := peek()) is not None and tok[0] == "op" and tok[1] in ("==", "!="):
            op = advance()[1]
            right = parse_rel()
            if left is None or right is None:
                left = None
            elif op == "==":
                left = 1 if left == right else 0
            else:
                left = 1 if left != right else 0
        return left

    def parse_rel() -> int | None:
        left = parse_unary()
        while (tok := peek()) is not None and tok[0] == "op" and tok[1] in ("<", "<=", ">", ">="):
            op = advance()[1]
            right = parse_unary()
            if left is None or right is None:
                left = None
            elif op == "<":
                left = 1 if left < right else 0
            elif op == "<=":
                left = 1 if left <= right else 0
            elif op == ">":
                left = 1 if left > right else 0
            else:
                left = 1 if left >= right else 0
        return left

    def parse_unary() -> int | None:
        tok = peek()
        if tok is not None and tok[0] == "op" and tok[1] in ("!", "+", "-", "~"):
            op = advance()[1]
            val = parse_unary()
            if val is None:
                return None
            if op == "!":
                return 1 if val == 0 else 0
            if op == "+":
                return +val
            if op == "-":
                return -val
            return ~val
        return parse_primary()

    def parse_primary() -> int | None:
        tok = peek()
        if tok is None:
            return None
        if tok == ("op", "("):
            advance()
            val = parse_or()
            if peek() == ("op", ")"):
                advance()
                return val
            # Consume remainder of unknown parenthesized expression through its matching ')'
            skip_balanced_until(set())
            if peek() == ("op", ")"):
                advance()
            return None
        if tok == ("ident", "defined"):
            advance()
            has_paren = False
            if peek() == ("op", "("):
                advance()
                has_paren = True
            name_tok = peek()
            if name_tok is None or name_tok[0] != "ident":
                return None
            name = advance()[1]
            if has_paren:
                if peek() != ("op", ")"):
                    return None
                advance()
            return 0 if name == "WITH_DEV_AUTOMATION_TESTS" else None
        if tok[0] == "num":
            raw = advance()[1]
            try:
                return int(raw, 0)
            except ValueError:
                return None
        if tok[0] == "ident":
            name = advance()[1]
            # Skip function-like macro arguments e.g. MY_MACRO(a, b) cleanly as unknown
            if peek() == ("op", "("):
                depth = 0
                while (t := peek()) is not None:
                    advance()
                    if t == ("op", "("):
                        depth += 1
                    elif t == ("op", ")"):
                        depth -= 1
                        if depth == 0:
                            break
                return None
            return 0 if name == "WITH_DEV_AUTOMATION_TESTS" else None
        # Unknown operator/token: bail safely to unknown
        return None

    val = parse_or()
    if idx != len(tokens) or val is None:
        return None
    return val != 0


def strip_dev_automation_test_blocks(text: str) -> str:
    """Blank out lines inside `#if WITH_DEV_AUTOMATION_TESTS` preprocessor blocks (preserves line count)."""
    raw_lines = text.splitlines(keepends=True)
    out_lines: list[str] = []
    # Stack entries: (any_prior_branch_definitely_true, current_branch_definitely_dead)
    stack: list[tuple[bool, bool]] = []
    i = 0
    n = len(raw_lines)
    while i < n:
        raw_line = raw_lines[i]
        s = raw_line.lstrip()
        if s.startswith("#"):
            # Join backslash-continued preprocessor lines while preserving exact line count in output
            logical_parts = [s]
            group_lines = [raw_line]
            while logical_parts[-1].rstrip("\r\n").endswith("\\") and (i + 1) < n:
                logical_parts[-1] = logical_parts[-1].rstrip("\r\n")[:-1]
                i += 1
                group_lines.append(raw_lines[i])
                logical_parts.append(raw_lines[i])
            directive = "".join(logical_parts)[1:].lstrip()

            m_ifdef = re.match(r"ifdef\s+([A-Za-z_][A-Za-z0-9_]*)\b", directive)
            m_ifndef = re.match(r"ifndef\s+([A-Za-z_][A-Za-z0-9_]*)\b", directive)
            m_elifdef = re.match(r"elifdef\s+([A-Za-z_][A-Za-z0-9_]*)\b", directive)
            m_elifndef = re.match(r"elifndef\s+([A-Za-z_][A-Za-z0-9_]*)\b", directive)
            m_if = re.match(r"if\b(.*)", directive, re.DOTALL)
            m_elif = re.match(r"elif\b(.*)", directive, re.DOTALL)
            if m_ifdef:
                cond: bool | None = False if m_ifdef.group(1) == "WITH_DEV_AUTOMATION_TESTS" else None
                stack.append((cond is True, cond is False))
                out_lines.extend(group_lines)
                i += 1
                continue
            if m_ifndef:
                cond = True if m_ifndef.group(1) == "WITH_DEV_AUTOMATION_TESTS" else None
                stack.append((cond is True, cond is False))
                out_lines.extend(group_lines)
                i += 1
                continue
            if m_elifdef or m_elifndef:
                if stack:
                    any_prior_true, _ = stack[-1]
                    if any_prior_true:
                        stack[-1] = (True, True)
                    elif m_elifdef:
                        cond = False if m_elifdef.group(1) == "WITH_DEV_AUTOMATION_TESTS" else None
                        stack[-1] = (cond is True, cond is False)
                    else:
                        cond = True if m_elifndef.group(1) == "WITH_DEV_AUTOMATION_TESTS" else None
                        stack[-1] = (cond is True, cond is False)
                out_lines.extend(group_lines)
                i += 1
                continue
            if m_if:
                cond = _eval_pp_condition_without_automation_tests(m_if.group(1))
                stack.append((cond is True, cond is False))
                out_lines.extend(group_lines)
                i += 1
                continue
            if m_elif:
                if stack:
                    any_prior_true, _ = stack[-1]
                    if any_prior_true:
                        stack[-1] = (True, True)
                    else:
                        cond = _eval_pp_condition_without_automation_tests(m_elif.group(1))
                        stack[-1] = (cond is True, cond is False)
                out_lines.extend(group_lines)
                i += 1
                continue
            if re.match(r"else\b", directive):
                if stack:
                    any_prior_true, _ = stack[-1]
                    stack[-1] = (any_prior_true, any_prior_true)
                out_lines.extend(group_lines)
                i += 1
                continue
            if re.match(r"endif\b", directive):
                if stack:
                    stack.pop()
                out_lines.extend(group_lines)
                i += 1
                continue
            # Non-branch directives (#define, #pragma, etc.) inside a dead block must also be blanked!
            if any(dead for _, dead in stack):
                out_lines.extend("\n" if ln.endswith("\n") else " " for ln in group_lines)
            else:
                out_lines.extend(group_lines)
            i += 1
            continue

        if any(dead for _, dead in stack):
            out_lines.append("\n" if raw_line.endswith("\n") else " ")
        else:
            out_lines.append(raw_line)
        i += 1
    return "".join(out_lines)


def implemented_codes(root: Path) -> set[str]:
    found: set[str] = set()
    for path in (root / "Source").rglob("*"):
        if path.suffix.lower() not in {".cpp", ".inl"}:
            continue
        if "Tests" in path.relative_to(root).parts:
            continue
        text = strip_cpp_comments(path.read_text(encoding="utf-8", errors="ignore"))
        text = strip_dev_automation_test_blocks(text)
        # Capabilities JSON advertises codes via MakeLens(); it does not implement them.
        text = strip_makelens_calls(text)
        found.update(re.findall(r'TEXT\s*\(\s*"([A-Z][A-Z0-9_]+)"\s*\)', text))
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
