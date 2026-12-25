#!/usr/bin/env python3
"""Unit tests for Epic Fab Technical Review compliance checks and packaging.

Verifies both positive (compliant) and negative (every rejection reason from Fab review
plus security/bypass edge cases) cases against check_fab_compliance.py,
check_filterplugin_packaging.py, and package_fab_zip.py.
"""

from __future__ import annotations

import json
import stat
import sys
import tempfile
import unittest
import zipfile
from pathlib import Path

_CHECKS_DIR = Path(__file__).resolve().parent
_TOOLS_DIR = _CHECKS_DIR.parent
_REPO_ROOT = _TOOLS_DIR.parent
for _p in (str(_CHECKS_DIR), str(_TOOLS_DIR)):
    if _p not in sys.path:
        sys.path.insert(0, _p)

import check_fab_compliance as fab_check  # noqa: E402
import check_filterplugin_packaging as filter_check  # noqa: E402
import package_fab_zip  # noqa: E402


def _make_clean_plugin_tree(root: Path, *, plugin_name: str = "SamplePlugin") -> Path:
    (root / "Config").mkdir(parents=True)
    (root / "Resources").mkdir(parents=True)
    (root / "Skills").mkdir(parents=True)
    (root / "AgentSkills" / "sample").mkdir(parents=True)
    (root / "docs").mkdir(parents=True)
    (root / "Source" / f"{plugin_name}Editor" / "Public").mkdir(parents=True)
    (root / "Source" / f"{plugin_name}Editor" / "Private").mkdir(parents=True)

    uplugin = {
        "FileVersion": 3,
        "Version": 1,
        "VersionName": "1.0.0",
        "FriendlyName": plugin_name,
        "EngineVersion": "5.9.0",
        "CanContainContent": False,
        "Modules": [
            {
                "Name": f"{plugin_name}Editor",
                "Type": "Editor",
                "LoadingPhase": "Default",
                "PlatformAllowList": ["Win64", "Mac", "Linux"],
            }
        ],
    }
    (root / f"{plugin_name}.uplugin").write_text(json.dumps(uplugin, indent=2), encoding="utf-8")
    (root / "Config" / "FilterPlugin.ini").write_text(
        "[FilterPlugin]\n"
        "/README.md\n"
        "/Skills/...\n"
        "/AgentSkills/...\n"
        "/docs/...\n"
        "-.../.DS_Store\n"
        "-.../Thumbs.db\n"
        "-.../desktop.ini\n"
        "-.../__pycache__/...\n"
        "-.../*.pyc\n"
        "-.../*.pyo\n",
        encoding="utf-8",
    )
    (root / "Resources" / "Icon128.png").write_bytes(b"\x89PNG\r\n\x1a\n")
    (root / "README.md").write_text(
        "# SamplePlugin\n\nCopyright 2026 Solarian Industries LLC. All Rights Reserved.\n",
        encoding="utf-8",
    )
    (root / "Skills" / "SKILL.md").write_text("# Sample Skill\n", encoding="utf-8")
    (root / "AgentSkills" / "sample" / "SKILL.md").write_text("# Sample Skill\n", encoding="utf-8")
    (root / "docs" / "vendoring-guide.md").write_text("# Vendoring\n", encoding="utf-8")
    (root / "Source" / f"{plugin_name}Editor" / f"{plugin_name}Editor.Build.cs").write_text(
        "// Copyright 2026 Solarian Industries LLC. All Rights Reserved.\n\nusing UnrealBuildTool;\n",
        encoding="utf-8",
    )
    (root / "Source" / f"{plugin_name}Editor" / "Public" / "Sample.h").write_text(
        "// Copyright 2026 Solarian Industries LLC. All Rights Reserved.\n\n#pragma once\n",
        encoding="utf-8",
    )
    (root / "Source" / f"{plugin_name}Editor" / "Private" / "Sample.cpp").write_text(
        "// Copyright 2026 Solarian Industries LLC. All Rights Reserved.\n\n#include \"Sample.h\"\n",
        encoding="utf-8",
    )
    # Dev-only repo files excluded by FilterPlugin.ini (must NOT trigger failures when excluded)
    (root / "LICENSE").write_text("MIT License\n", encoding="utf-8")
    (root / "tools").mkdir()
    (root / "tools" / "dev_helper.py").write_text("print('dev only')\n", encoding="utf-8")
    return root


class FabComplianceTests(unittest.TestCase):
    def test_clean_tree_and_packaged_zip_pass(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            root = _make_clean_plugin_tree(Path(tmp) / "SamplePlugin")
            errors, stats = fab_check.check_repo(root)
            self.assertEqual(errors, [])
            self.assertEqual(stats["source_files"], 3)
            self.assertEqual(stats["py_files_in_content_python"], 0)

            out_zip = Path(tmp) / "SamplePlugin_Fab.zip"
            count, zip_errors = package_fab_zip.build_fab_zip(root, out_zip)
            self.assertEqual(zip_errors, [])
            self.assertGreater(count, 0)
            self.assertTrue(out_zip.is_file())

    def test_rejects_python_script_outside_content_python_including_tagged_rules(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            root = _make_clean_plugin_tree(Path(tmp) / "SamplePlugin")
            ini = root / "Config" / "FilterPlugin.ini"
            # Even platform-tagged rules like {Win64} /tools/... must be caught!
            ini.write_text(ini.read_text(encoding="utf-8") + "{Win64} /tools/...\n", encoding="utf-8")
            errors, _ = fab_check.check_repo(root)
            self.assertTrue(
                any("Python script outside Content/Python/" in e and "tools/dev_helper.py" in e for e in errors),
                f"Expected Python location error on tagged rule, got: {errors}",
            )

    def test_rejects_explicit_local_folder_include_in_filterplugin(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            root = _make_clean_plugin_tree(Path(tmp) / "SamplePlugin")
            (root / "FabMedia").mkdir()
            (root / "FabMedia" / "hero.png").write_bytes(b"\x89PNG\r\n\x1a\n")
            ini = root / "Config" / "FilterPlugin.ini"
            ini.write_text(ini.read_text(encoding="utf-8") + "/FabMedia/...\n", encoding="utf-8")

            errors, _ = fab_check.check_repo(root)
            self.assertTrue(
                any("forbidden local/dev folder 'fabmedia/'" in e for e in errors),
                f"Expected FabMedia FilterPlugin rejection, got: {errors}",
            )
            _, zip_errors = package_fab_zip.build_fab_zip(root, Path(tmp) / "Out.zip")
            self.assertTrue(
                any("forbidden local/dev folder 'fabmedia/'" in e for e in zip_errors),
                f"Expected packager to reject FabMedia include, got: {zip_errors}",
            )

            # Single-file explicit include inside a local folder (e.g. /FabMedia/hero.png) must also fail.
            ini.write_text(
                "[FilterPlugin]\n/README.md\n/Skills/...\n/AgentSkills/...\n/docs/...\n/FabMedia/hero.png\n",
                encoding="utf-8",
            )
            single_errors, _ = fab_check.check_repo(root)
            self.assertTrue(
                any("FabMedia/hero.png" in e for e in single_errors),
                f"Expected single-file FabMedia include rejection, got: {single_errors}",
            )

    def test_allows_python_script_inside_content_python(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            root = _make_clean_plugin_tree(Path(tmp) / "SamplePlugin")
            (root / "Content" / "Python").mkdir(parents=True)
            (root / "Content" / "Python" / "editor_tool.py").write_text("print('ok')\n", encoding="utf-8")
            errors, stats = fab_check.check_repo(root)
            self.assertEqual(errors, [])
            self.assertEqual(stats["py_files_in_content_python"], 1)

    def test_rejects_license_file_in_filterplugin_or_zip(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            root = _make_clean_plugin_tree(Path(tmp) / "SamplePlugin")
            ini = root / "Config" / "FilterPlugin.ini"
            ini.write_text(ini.read_text(encoding="utf-8") + "/LICENSE\n", encoding="utf-8")
            errors, _ = fab_check.check_repo(root)
            self.assertTrue(
                any("Forbidden external license/EULA/conduct file" in e and "LICENSE" in e for e in errors),
                f"Expected LICENSE file rejection, got: {errors}",
            )

    def test_rejects_mit_spdx_and_extensionless_license_text(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            root = _make_clean_plugin_tree(Path(tmp) / "SamplePlugin")
            (root / "README.md").write_text(
                "# SamplePlugin\n\n## License\n\nMIT License — Copyright Solarian Industries LLC.\n",
                encoding="utf-8",
            )
            (root / "docs" / "NOTES").write_text("SPDX-License-Identifier: Apache-2.0\n", encoding="utf-8")
            errors, _ = fab_check.check_repo(root)
            self.assertTrue(
                any("README.md:5:" in e and "MIT license reference" in e for e in errors),
                f"Expected README line 5 MIT license rejection, got: {errors}",
            )
            self.assertTrue(
                any("README.md:3:" in e and "Markdown License heading" in e for e in errors),
                f"Expected exact line 3 License heading rejection, got: {errors}",
            )
            self.assertTrue(
                any("docs/NOTES:1:" in e and "SPDX license identifier" in e for e in errors),
                f"Expected extensionless SPDX rejection, got: {errors}",
            )
            self.assertTrue(
                any("docs/NOTES:1:" in e and "Apache license reference" in e for e in errors),
                f"Expected extensionless Apache-2.0 rejection, got: {errors}",
            )

    def test_rejects_source_and_shader_header_missing_year_or_external_license(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            root = _make_clean_plugin_tree(Path(tmp) / "SamplePlugin")
            hdr = root / "Source" / "SamplePluginEditor" / "Public" / "Sample.h"
            hdr.write_text(
                "// Copyright Solarian Industries LLC. All Rights Reserved.\n\n#pragma once\n",
                encoding="utf-8",
            )
            cs = root / "Source" / "SamplePluginEditor" / "SamplePluginEditor.Build.cs"
            cs.write_text(
                "// Copyright 2026 Solarian Industries LLC. MIT License.\n\nusing UnrealBuildTool;\n",
                encoding="utf-8",
            )
            (root / "Shaders" / "Private").mkdir(parents=True)
            (root / "Shaders" / "Private" / "Test.usf").write_text("void Main() {}\n", encoding="utf-8")

            errors, _ = fab_check.check_repo(root)
            self.assertTrue(any("Sample.h" in e and "dated copyright" in e for e in errors), errors)
            self.assertTrue(any("Build.cs" in e and "MIT license" in e for e in errors), errors)
            self.assertTrue(any("Shaders/Private/Test.usf" in e and "dated copyright" in e for e in errors), errors)

    def test_rejects_zip_slip_mixed_case_dirs_empty_dirs_and_symlinks(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            bad_zip = Path(tmp) / "Bypass_Fab.zip"
            with zipfile.ZipFile(bad_zip, "w") as zf:
                zf.writestr(
                    "SamplePlugin/SamplePlugin.uplugin",
                    json.dumps({"FileVersion": 3, "Modules": [{"Name": "Mod", "Type": "Editor"}]}),
                )
                zf.writestr("SamplePlugin/LICENSE", "MIT License\n")
                zf.writestr("SamplePlugin/Content/Python/../../evil.py", "print('escape')\n")
                zf.writestr("SamplePlugin/back/win.py", "print('backslash')\n")
                zf.writestr("SamplePlugin/tools/outside.py", "print('outside')\n")
                zf.writestr("SamplePlugin/binaries/Win64/leak.dll", b"MZ")
                zf.writestr("SamplePlugin/INTERMEDIATE/", b"")
                zf.writestr(
                    "SamplePlugin/Source/Mod/Public/A.h",
                    "// Copyright Solarian Industries LLC. MIT License.\n#pragma once\n",
                )
                zf.writestr("SamplePlugin/docs/" + ("a" * 165) + ".txt", "too long\n")
                sym = zipfile.ZipInfo("SamplePlugin/docs/link.md")
                sym.external_attr = (stat.S_IFLNK | 0o777) << 16
                zf.writestr(sym, "../README.md")

            # Patch a real literal backslash member name into the finished zip bytes (same byte length).
            raw_zip = bad_zip.read_bytes().replace(
                b"SamplePlugin/back/win.py",
                b"SamplePlugin\\back\\win.py",
            )
            bad_zip.write_bytes(raw_zip)

            errors, _ = fab_check.check_zip(bad_zip)
            joined = "\n".join(errors)
            self.assertIn("EngineVersion", joined)
            self.assertIn("PlatformAllowList", joined)
            self.assertIn("LICENSE", joined)
            self.assertIn("Unsafe or malformed path segment", joined)
            self.assertIn("Non-POSIX backslash", joined)
            self.assertIn("binaries/Win64/leak.dll", joined)
            self.assertIn("INTERMEDIATE/", joined)
            self.assertIn("Symlink entry", joined)
            self.assertIn("missing compliant dated copyright notice", joined)
            self.assertIn("170-character", joined)

    def test_staged_dir_catches_leaked_dev_dirs_while_allowing_uat_binaries(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            staged = _make_clean_plugin_tree(Path(tmp) / "Staged")
            # Remove dev files not in staged output and add UAT-compiled Binaries/Intermediate
            (staged / "LICENSE").unlink()
            (staged / "tools" / "dev_helper.py").unlink()
            (staged / "tools").rmdir()
            (staged / "Binaries" / "Win64").mkdir(parents=True)
            (staged / "Binaries" / "Win64" / "Sample.dll").write_bytes(b"MZ")
            errors, _ = fab_check.check_staged_dir(staged)
            self.assertEqual(errors, [])

            # Leaking Saved/ or .git/ into StagedPlugin must fail
            (staged / "Saved").mkdir()
            (staged / "Saved" / "leak.log").write_text("oops\n", encoding="utf-8")
            errors2, _ = fab_check.check_staged_dir(staged)
            self.assertTrue(any("Saved" in e for e in errors2), f"Expected Saved leak error, got: {errors2}")

    def test_packager_preserves_existing_zip_on_failure_and_blocks_in_tree_output(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            root = _make_clean_plugin_tree(Path(tmp) / "SamplePlugin")

            # Refuses to write inside a packaged plugin directory
            _, in_tree_errors = package_fab_zip.build_fab_zip(root, root / "docs" / "self.zip")
            self.assertTrue(any("Refusing to write" in e for e in in_tree_errors), in_tree_errors)

            # Build a valid archive first
            out_zip = Path(tmp) / "Release.zip"
            _, ok_errors = package_fab_zip.build_fab_zip(root, out_zip)
            self.assertEqual(ok_errors, [])
            orig_bytes = out_zip.read_bytes()

            # Break compliance and re-run packager: must fail WITHOUT deleting or corrupting existing archive
            (root / "README.md").write_text("# Broken\n\nMIT License\n", encoding="utf-8")
            _, fail_errors = package_fab_zip.build_fab_zip(root, out_zip)
            self.assertTrue(fail_errors)
            self.assertEqual(out_zip.read_bytes(), orig_bytes)

    def test_real_agentdataoptics_repo_and_temp_fab_zip_pass(self) -> None:
        errors, stats = fab_check.check_repo(_REPO_ROOT)
        self.assertEqual(errors, [], f"Real repo failed Fab compliance: {errors}")
        self.assertGreaterEqual(stats["source_files"], 50)
        self.assertEqual(stats["py_files_in_content_python"], 0)

        ini_text = (_REPO_ROOT / "Config" / "FilterPlugin.ini").read_text(encoding="utf-8-sig")
        found, rules = filter_check.parse_filterplugin_rules(ini_text)
        self.assertTrue(found)
        for p in filter_check.REQUIRED_INCLUDED_PROBES:
            self.assertTrue(filter_check.evaluate_path(rules, p), f"Expected included: {p}")
        for p in filter_check.REQUIRED_EXCLUDED_PROBES:
            self.assertFalse(filter_check.evaluate_path(rules, p), f"Expected excluded: {p}")

        with tempfile.TemporaryDirectory() as tmp:
            out_zip = Path(tmp) / "AgentDataOptics_Test_Fab.zip"
            count, zip_errors = package_fab_zip.build_fab_zip(_REPO_ROOT, out_zip)
            self.assertEqual(zip_errors, [], f"Packaged real Fab zip failed: {zip_errors}")
            self.assertGreaterEqual(count, 60)

    def test_tagged_disallowed_rules_unclosed_tags_and_file_dir_collisions_fail(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            root = _make_clean_plugin_tree(Path(tmp) / "SamplePlugin")
            ini = root / "Config" / "FilterPlugin.ini"

            # 1. Tagged disallowed rule ({Win64} /tools/...) must fail packager AND check_zip
            orig_ini = ini.read_text(encoding="utf-8")
            ini.write_text(orig_ini + "{Win64} /tools/...\n", encoding="utf-8")
            _, pkg_errors = package_fab_zip.build_fab_zip(root, Path(tmp) / "TaggedBad.zip")
            self.assertTrue(any("tools/" in e or "disallowed" in e.lower() for e in pkg_errors), pkg_errors)

            # Craft a zip directly containing that tagged FilterPlugin.ini and verify check_zip catches it
            bad_zip = Path(tmp) / "CraftedTagged.zip"
            with zipfile.ZipFile(bad_zip, "w") as zf:
                zf.write(root / "SamplePlugin.uplugin", "SamplePlugin/SamplePlugin.uplugin")
                zf.write(ini, "SamplePlugin/Config/FilterPlugin.ini")
                zf.write(root / "README.md", "SamplePlugin/README.md")
                zf.write(root / "Source/SamplePluginEditor/Public/Sample.h", "SamplePlugin/Source/SamplePluginEditor/Public/Sample.h")
                # Also inject an IMPLICIT file-vs-dir collision (docs file vs docs/guide.md without explicit docs/ entry)
                zf.writestr("SamplePlugin/docs", "collision\n")
                zf.writestr("SamplePlugin/docs/guide.md", "# guide\n")
            zip_errors, _ = fab_check.check_zip(bad_zip)
            joined = "\n".join(zip_errors)
            self.assertIn("disallowed", joined.lower(), joined)
            self.assertIn("collision", joined.lower(), joined)

            # check_staged_dir must also catch tagged disallowed rules in staged Config/FilterPlugin.ini
            staged_errs, _ = fab_check.check_staged_dir(root)
            self.assertTrue(any("disallowed" in e.lower() or "tools/" in e for e in staged_errs), staged_errs)

            # 2. Malformed unclosed {Tag rule must fail parse_filterplugin_rules & check_repo
            ini.write_text(orig_ini + "{Win64 /README.md\n", encoding="utf-8")
            parse_errs: list[str] = []
            filter_check.parse_filterplugin_rules(ini.read_text(encoding="utf-8"), parse_errors=parse_errs)
            self.assertTrue(any("unclosed" in e.lower() for e in parse_errs), parse_errs)
            repo_errs, _ = fab_check.check_repo(root)
            self.assertTrue(any("unclosed" in e.lower() for e in repo_errs), repo_errs)

    def test_windows_ntfs_junction_rejected(self) -> None:
        import os
        import subprocess

        if os.name != "nt":
            return
        with tempfile.TemporaryDirectory() as tmp:
            root = _make_clean_plugin_tree(Path(tmp) / "SamplePlugin")
            ext_target = Path(tmp) / "ExternalTarget"
            ext_target.mkdir()
            (ext_target / "secret.txt").write_text("hi\n", encoding="utf-8")
            junc_path = root / "docs" / "linked_dir"
            res = subprocess.run(
                ["cmd", "/c", "mklink", "/J", str(junc_path), str(ext_target)],
                capture_output=True,
                text=True,
            )
            if res.returncode != 0:
                self.skipTest(f"mklink /J unavailable: {res.stderr}")
            try:
                repo_errs, _ = fab_check.check_repo(root)
                self.assertTrue(
                    any("junction" in e.lower() or "symlink" in e.lower() for e in repo_errs),
                    f"Expected junction rejection, got: {repo_errs}",
                )
            finally:
                if junc_path.exists():
                    subprocess.run(["cmd", "/c", "rmdir", str(junc_path)], capture_output=True)

    def test_filterplugin_ue59_trailing_dot_and_literal_brackets(self) -> None:
        # UE 5.9 FileFilterNode.IsMatch: trailing '.' matches extensionless tokens only
        self.assertTrue(filter_check.match_ue_segment("LICENSE", "LICENSE."))
        self.assertFalse(filter_check.match_ue_segment("LICENSE.txt", "LICENSE."))
        self.assertTrue(filter_check.match_segments(["...", "LICENSE."], 0, ["LICENSE"], 0))
        self.assertFalse(filter_check.match_segments(["...", "LICENSE."], 0, ["LICENSE.md"], 0))
        # '[' and ']' are literal characters in UE FileFilterNode (unlike Python fnmatch character classes)
        self.assertTrue(filter_check.match_ue_segment("Doc[1].md", "Doc[1].md"))
        self.assertFalse(filter_check.match_ue_segment("Doc1.md", "Doc[1].md"))
        self.assertTrue(filter_check.match_ue_segment("Doc[1].md", "Doc[?].*"))
        # UE 5.9 FileFilter.ReadRulesFromFile: section switch triggers on StartsWith('[') even with trailing comments
        found, rules = filter_check.parse_filterplugin_rules(
            "[FilterPlugin]\n/README.md\n[OtherSection] ; trailing comment\n/LICENSE\n"
        )
        self.assertTrue(found)
        self.assertTrue(filter_check.evaluate_path(rules, "README.md"))
        self.assertFalse(filter_check.evaluate_path(rules, "LICENSE"))
        # UE 5.9 FileFilter.cs:584-618: trailing '...' NEVER matches zero trailing segments,
        # while non-trailing '...' can match zero intermediate segments.
        self.assertFalse(filter_check.match_segments(["docs", "..."], 0, ["docs"], 0))
        self.assertTrue(filter_check.match_segments(["docs", "..."], 0, ["docs", "a.md"], 0))
        self.assertTrue(filter_check.match_segments(["docs", "..."], 0, ["docs", "sub", "a.md"], 0))
        self.assertTrue(filter_check.match_segments(["docs", "...", "a.md"], 0, ["docs", "a.md"], 0))
        self.assertFalse(filter_check.match_segments(["docs", "...", "sub", "..."], 0, ["docs", "sub"], 0))

    def test_rejects_platform_filterplugin_overlays_os_junk_nested_dev_dirs_and_single_file_includes(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            root = _make_clean_plugin_tree(Path(tmp) / "SamplePlugin")

            # 1. Platform-specific Config/FilterPluginWin64.ini overlay leaking /tools/new.py (even absent on disk!)
            win_ini = root / "Config" / "FilterPluginWin64.ini"
            win_ini.write_text("[FilterPlugin]\n/tools/new.py\n", encoding="utf-8")
            errs, _ = fab_check.check_repo(root)
            self.assertTrue(
                any("FilterPluginWin64.ini" in e and "tools/new.py" in e for e in errs),
                f"Expected FilterPluginWin64.ini single-file leak rejection, got: {errs}",
            )
            win_ini.unlink()

            # 2. Nested OS junk (.DS_Store, Thumbs.db) and nested dev dirs (.vscode/, .git/) at any depth
            #    (verify both FilterPlugin.ini omission catching OS junk AND direct file-level check when included)
            (root / "Config" / "FilterPlugin.ini").write_text(
                "[FilterPlugin]\n/README.md\n/Skills/...\n/AgentSkills/...\n/docs/...\n",
                encoding="utf-8",
            )
            (root / "docs" / ".DS_Store").write_bytes(b"junk")
            (root / "docs" / ".vscode").mkdir()
            (root / "docs" / ".vscode" / "settings.json").write_text("{}\n", encoding="utf-8")
            errs_junk, _ = fab_check.check_repo(root)
            self.assertTrue(any("Forbidden OS metadata file" in e and ".DS_Store" in e for e in errs_junk), errs_junk)
            self.assertTrue(any("Forbidden nested dev/cache directory" in e and ".vscode" in e for e in errs_junk), errs_junk)

            # 3. Zip containing empty nested .vscode/ dir and nested Thumbs.db must fail check_zip
            bad_zip = Path(tmp) / "NestedJunk.zip"
            with zipfile.ZipFile(bad_zip, "w") as zf:
                zf.write(root / "SamplePlugin.uplugin", "SamplePlugin/SamplePlugin.uplugin")
                zf.write(root / "Config/FilterPlugin.ini", "SamplePlugin/Config/FilterPlugin.ini")
                zf.write(root / "README.md", "SamplePlugin/README.md")
                zf.write(root / "Source/SamplePluginEditor/Public/Sample.h", "SamplePlugin/Source/SamplePluginEditor/Public/Sample.h")
                zf.writestr("SamplePlugin/docs/.vscode/", b"")
                zf.writestr("SamplePlugin/docs/Thumbs.db", b"junk")
            zip_errs, _ = fab_check.check_zip(bad_zip)
            self.assertTrue(any(".vscode" in e for e in zip_errs), zip_errs)
            self.assertTrue(any("Thumbs.db" in e for e in zip_errs), zip_errs)

    def test_rejects_module_missing_public_private_or_build_cs(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            root = _make_clean_plugin_tree(Path(tmp) / "SamplePlugin")
            # Add a second module with Private/ and .Build.cs, but missing Public/ (exact Fab TRC failure).
            uplugin_path = root / "SamplePlugin.uplugin"
            uplugin = json.loads(uplugin_path.read_text(encoding="utf-8"))
            uplugin["Modules"].append(
                {
                    "Name": "SamplePluginOptional",
                    "Type": "Editor",
                    "LoadingPhase": "None",
                    "PlatformAllowList": ["Win64", "Mac", "Linux"],
                }
            )
            uplugin_path.write_text(json.dumps(uplugin, indent=2), encoding="utf-8")

            opt_dir = root / "Source" / "SamplePluginOptional"
            (opt_dir / "Private").mkdir(parents=True)
            (opt_dir / "SamplePluginOptional.Build.cs").write_text(
                "// Copyright 2026 Solarian Industries LLC. All Rights Reserved.\n\nusing UnrealBuildTool;\n",
                encoding="utf-8",
            )
            (opt_dir / "Private" / "SamplePluginOptionalModule.cpp").write_text(
                "// Copyright 2026 Solarian Industries LLC. All Rights Reserved.\n\nint GOpt = 0;\n",
                encoding="utf-8",
            )

            # Empty Public/ dir on disk must STILL fail (git and zip strip empty folders!).
            (opt_dir / "Public").mkdir()
            repo_errs, _ = fab_check.check_repo(root)
            self.assertTrue(
                any("SamplePluginOptional" in e and "Public/" in e for e in repo_errs),
                f"Expected missing Public/ failure in check_repo, got: {repo_errs}",
            )
            staged_errs, _ = fab_check.check_staged_dir(root)
            self.assertTrue(
                any("SamplePluginOptional" in e and "Public/" in e for e in staged_errs),
                f"Expected missing Public/ failure in check_staged_dir, got: {staged_errs}",
            )
            _, pkg_errs = package_fab_zip.build_fab_zip(root, Path(tmp) / "Out.zip")
            self.assertTrue(
                any("SamplePluginOptional" in e and "Public/" in e for e in pkg_errs),
                f"Expected packager to reject missing Public/, got: {pkg_errs}",
            )

            # Also verify check_zip rejects empty Public/ dir entry, missing Private/, wrong-case .build.cs/public/
            bad_zip = Path(tmp) / "MissingPublic.zip"
            with zipfile.ZipFile(bad_zip, "w") as zf:
                zf.write(uplugin_path, "SamplePlugin/SamplePlugin.uplugin")
                zf.write(root / "Config/FilterPlugin.ini", "SamplePlugin/Config/FilterPlugin.ini")
                zf.write(root / "README.md", "SamplePlugin/README.md")
                zf.write(root / "Skills/SKILL.md", "SamplePlugin/Skills/SKILL.md")
                zf.write(root / "AgentSkills/sample/SKILL.md", "SamplePlugin/AgentSkills/sample/SKILL.md")
                zf.write(root / "docs/vendoring-guide.md", "SamplePlugin/docs/vendoring-guide.md")
                zf.write(root / "Source/SamplePluginEditor/SamplePluginEditor.Build.cs", "SamplePlugin/Source/SamplePluginEditor/SamplePluginEditor.build.cs")
                zf.write(root / "Source/SamplePluginEditor/Public/Sample.h", "SamplePlugin/Source/SamplePluginEditor/public/Sample.h")
                zf.writestr("SamplePlugin/Source/SamplePluginOptional/Public/", b"")
                zf.write(opt_dir / "Private/SamplePluginOptionalModule.cpp", "SamplePlugin/Source/SamplePluginOptional/Private/SamplePluginOptionalModule.cpp")
            zip_errs, _ = fab_check.check_zip(bad_zip)
            self.assertTrue(any("SamplePluginEditor" in e and "Build.cs" in e for e in zip_errs), zip_errs)
            self.assertTrue(any("SamplePluginEditor" in e and "Public/" in e for e in zip_errs), zip_errs)
            self.assertTrue(any("SamplePluginEditor" in e and "Private/" in e for e in zip_errs), zip_errs)
            self.assertTrue(any("SamplePluginOptional" in e and "Public/" in e for e in zip_errs), zip_errs)
            self.assertTrue(any("SamplePluginOptional" in e and "Build.cs" in e for e in zip_errs), zip_errs)

            # Adding a compliant Public header fixes check_repo, build_fab_zip, and check_zip
            (opt_dir / "Public" / "SamplePluginOptionalModule.h").write_text(
                "// Copyright 2026 Solarian Industries LLC. All Rights Reserved.\n\n#pragma once\n",
                encoding="utf-8",
            )
            self.assertEqual(fab_check.check_repo(root)[0], [])
            ok_zip = Path(tmp) / "Fixed.zip"
            ok_count, ok_errs = package_fab_zip.build_fab_zip(root, ok_zip)
            self.assertEqual(ok_errs, [])
            self.assertGreater(ok_count, 0)
            self.assertEqual(fab_check.check_zip(ok_zip)[0], [])

            # Missing Private/ must fail check_repo and check_staged_dir
            (opt_dir / "Private" / "SamplePluginOptionalModule.cpp").unlink()
            priv_repo_errs, _ = fab_check.check_repo(root)
            self.assertTrue(any("SamplePluginOptional" in e and "Private/" in e for e in priv_repo_errs), priv_repo_errs)
            priv_staged_errs, _ = fab_check.check_staged_dir(root)
            self.assertTrue(any("SamplePluginOptional" in e and "Private/" in e for e in priv_staged_errs), priv_staged_errs)

            # Duplicate module entries emit only one folder error per module name, and whitespace module Name is rejected
            uplugin["Modules"].append(
                {
                    "Name": "SamplePluginOptional",
                    "Type": "RuntimeNoCommandlet",
                    "LoadingPhase": "None",
                    "PlatformAllowList": ["Win64", "Mac", "Linux"],
                }
            )
            uplugin["Modules"].append(
                {
                    "Name": " SamplePluginEditor ",
                    "Type": "Editor",
                    "LoadingPhase": "Default",
                    "PlatformAllowList": ["Win64", "Mac", "Linux"],
                }
            )
            uplugin_path.write_text(json.dumps(uplugin, indent=2), encoding="utf-8")
            dup_errs, _ = fab_check.check_repo(root)
            opt_priv_errs = [e for e in dup_errs if "SamplePluginOptional" in e and "Private/" in e]
            self.assertEqual(len(opt_priv_errs), 1, f"Expected deduplicated error, got: {dup_errs}")
            self.assertTrue(
                any("invalid or empty \"Name\"" in e and " SamplePluginEditor " in e for e in dup_errs),
                f"Expected whitespace module Name rejection, got: {dup_errs}",
            )


if __name__ == "__main__":
    unittest.main(verbosity=2)
