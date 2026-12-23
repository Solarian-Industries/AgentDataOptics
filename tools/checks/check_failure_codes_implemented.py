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
            out.append("\n" * text[i : end + 2].count("\n"))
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


def implemented_codes(root: Path) -> set[str]:
    found: set[str] = set()
    for path in (root / "Source").rglob("*"):
        if path.suffix not in {".cpp", ".inl"}:
            continue
        if "Tests" in path.parts:
            continue
        text = strip_cpp_comments(path.read_text(encoding="utf-8", errors="ignore"))
        # Capabilities JSON advertises codes via MakeLens(); it does not implement them.
        text = strip_makelens_calls(text)
        found.update(re.findall(r'TEXT\(\s*"([A-Z][A-Z0-9_]+)"\s*\)', text))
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
