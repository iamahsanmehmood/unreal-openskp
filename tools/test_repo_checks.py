"""Unit tests for tools/repo_checks.py."""
from __future__ import annotations

import sys
import tempfile
import unittest
from pathlib import Path
from unittest import mock

TOOLS_DIR = Path(__file__).resolve().parent
if str(TOOLS_DIR) not in sys.path:
    sys.path.insert(0, str(TOOLS_DIR))

import repo_checks


class RepoChecksUnitTest(unittest.TestCase):
    def test_asset_local_path_detector_catches_windows_and_unix_user_paths(self) -> None:
        self.assertTrue(
            repo_checks.find_embedded_local_paths(
                b'\x00RelativeFilename\x00"C:/Users/alice/Desktop/white_1x1.png"\x00'
            )
        )
        self.assertTrue(
            repo_checks.find_embedded_local_paths(
                b"\x00Factory_D:\\Devs\\Project\\white.png\x00"
            )
        )
        self.assertTrue(
            repo_checks.find_embedded_local_paths(
                b"\x00/home/alice/scratch/white_1x1.png\x00"
            )
        )
        self.assertTrue(
            repo_checks.find_embedded_local_paths(
                b"\x00/Users/alice/Downloads/white_1x1.png\x00"
            )
        )
        self.assertTrue(
            repo_checks.find_embedded_local_paths(
                "C:/Users/alice/scratch/white.png".encode("utf-16-le")
            )
        )

    def test_asset_local_path_detector_allows_unreal_package_paths(self) -> None:
        clean_uasset = (
            b"\xc1\x83\x2a\x9e"
            b"/OpenSKP/Materials/T_OpenSKP_White\x00"
            b"/OpenSKP/Materials/M_OpenSKP_Opaque\x00"
            b"/Script/Engine\x00"
            b"/Engine/EngineMaterials/DefaultDiffuse\x00"
        )
        self.assertEqual(repo_checks.find_embedded_local_paths(clean_uasset), [])

    def test_check_files_flags_uasset_with_embedded_local_path(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            fake_root = Path(tmp)
            mat_dir = fake_root / "OpenSKP" / "Content" / "Materials"
            mat_dir.mkdir(parents=True)
            bad_asset = mat_dir / "T_Bad.uasset"
            bad_asset.write_bytes(
                b"header\x00C:/Users/example/scratch/white_1x1.png\x00footer"
            )
            good_asset = mat_dir / "M_Good.uasset"
            good_asset.write_bytes(b"header\x00/OpenSKP/Materials/M_Good\x00footer")

            with mock.patch.object(repo_checks, "ROOT", fake_root), mock.patch.object(
                repo_checks, "repo_files", return_value=[bad_asset, good_asset]
            ):
                problems = repo_checks.check_files()

            self.assertEqual(len(problems), 1)
            self.assertIn("T_Bad.uasset", problems[0])
            self.assertIn("local path", problems[0])

    def test_check_includes_passes_exact_case_and_engine_headers(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            fake_root = Path(tmp)
            core_pub = fake_root / "OpenSKP" / "Source" / "OpenSKPCore" / "Public" / "OpenSKPCore"
            core_priv = fake_root / "OpenSKP" / "Source" / "OpenSKPCore" / "Private"
            imp_pub = fake_root / "OpenSKP" / "Source" / "OpenSKPImporter" / "Public"
            imp_priv = fake_root / "OpenSKP" / "Source" / "OpenSKPImporter" / "Private"
            ct_dir = fake_root / "core-tests"
            for d in (core_pub, core_priv, imp_pub, imp_priv, ct_dir):
                d.mkdir(parents=True)

            hdr = core_pub / "ImportPlan.h"
            hdr.write_text("#pragma once\n", encoding="utf-8")
            priv_hdr = core_priv / "PathUtf8.h"
            priv_hdr.write_text("#pragma once\n", encoding="utf-8")
            core_cpp = core_priv / "ImportPlan.cpp"
            core_cpp.write_text(
                '#include "OpenSKPCore/ImportPlan.h"\n#include "PathUtf8.h"\n',
                encoding="utf-8",
            )
            tr_hdr = imp_pub / "OpenSKPTranslator.h"
            tr_hdr.write_text(
                '#pragma once\n#include "CoreMinimal.h"\n#include "OpenSKPTranslator.generated.h"\n',
                encoding="utf-8",
            )
            tr_cpp = imp_priv / "OpenSKPTranslator.cpp"
            tr_cpp.write_text(
                '#include "OpenSKPTranslator.h"\n#include "Engine/StaticMesh.h"\n#include "OpenSKPCore/ImportPlan.h"\n',
                encoding="utf-8",
            )
            ct_cpp = ct_dir / "core_tests.cpp"
            ct_cpp.write_text('#include "OpenSKPCore/ImportPlan.h"\n', encoding="utf-8")

            tracked = [hdr, priv_hdr, core_cpp, tr_hdr, tr_cpp, ct_cpp]
            with mock.patch.object(repo_checks, "ROOT", fake_root), mock.patch.object(
                repo_checks, "repo_files", return_value=tracked
            ):
                self.assertEqual(repo_checks.check_includes(), [])

    def test_check_includes_catches_wrong_letter_case_backslash_and_missing_files(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            fake_root = Path(tmp)
            core_pub = fake_root / "OpenSKP" / "Source" / "OpenSKPCore" / "Public" / "OpenSKPCore"
            imp_pub = fake_root / "OpenSKP" / "Source" / "OpenSKPImporter" / "Public"
            ct_dir = fake_root / "core-tests"
            for d in (core_pub, imp_pub, ct_dir):
                d.mkdir(parents=True)

            hdr = core_pub / "ImportPlan.h"
            hdr.write_text("#pragma once\n", encoding="utf-8")

            # 1. Wrong filename case and wrong directory case in core-tests, plus a missing file
            bad_ct = ct_dir / "bad_tests.cpp"
            bad_ct.write_text(
                '#include "OpenSKPCore/importplan.h"\n'
                '#include "openskpcore/ImportPlan.h"\n'
                '#include "OpenSKPCore\\ImportPlan.h"\n'
                '#include "DoesNotExist.h"\n',
                encoding="utf-8",
            )

            # 2. Wrong .generated.h case in an Unreal module header
            tr_hdr = imp_pub / "OpenSKPTranslator.h"
            tr_hdr.write_text(
                '#pragma once\n#include "openskptranslator.generated.h"\n',
                encoding="utf-8",
            )

            tracked = [hdr, bad_ct, tr_hdr]
            with mock.patch.object(repo_checks, "ROOT", fake_root), mock.patch.object(
                repo_checks, "repo_files", return_value=tracked
            ):
                problems = repo_checks.check_includes()

            self.assertEqual(len(problems), 5, f"Unexpected problems: {problems}")
            self.assertTrue(any('"importplan.h" vs "ImportPlan.h"' in p for p in problems))
            self.assertTrue(any('"openskpcore" vs "OpenSKPCore"' in p for p in problems))
            self.assertTrue(any("uses a backslash" in p for p in problems))
            self.assertTrue(any('"DoesNotExist.h" does not match any file' in p for p in problems))
            self.assertTrue(any('"openskptranslator.h" vs "OpenSKPTranslator.h"' in p for p in problems))

    def test_check_includes_passes_on_real_repository(self) -> None:
        self.assertEqual(repo_checks.check_includes(), [])

    def test_check_copyright_enforces_header_and_skips_third_party(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            fake_root = Path(tmp)
            own_cpp = fake_root / "OpenSKP" / "Source" / "OpenSKPImporter" / "Private" / "Ok.cpp"
            missing_cs = fake_root / "OpenSKP" / "Source" / "OpenSKPImporter" / "Bad.Build.cs"
            third_party = fake_root / "OpenSKP" / "Source" / "ThirdParty" / "openskp" / "src" / "parser.cpp"
            ct_cpp = fake_root / "core-tests" / "core_tests.cpp"
            for p in (own_cpp, missing_cs, third_party, ct_cpp):
                p.parent.mkdir(parents=True, exist_ok=True)

            own_cpp.write_text(f"{repo_checks.COPYRIGHT_HEADER}\n\nint ok = 1;\n", encoding="utf-8")
            missing_cs.write_text("using UnrealBuildTool;\n", encoding="utf-8")
            third_party.write_text("// upstream file without our copyright\n", encoding="utf-8")
            ct_cpp.write_text("// wrong header\n", encoding="utf-8")

            tracked = [own_cpp, missing_cs, third_party, ct_cpp]
            with mock.patch.object(repo_checks, "ROOT", fake_root), mock.patch.object(
                repo_checks, "repo_files", return_value=tracked
            ):
                problems = repo_checks.check_copyright()

            self.assertEqual(len(problems), 2, f"Unexpected problems: {problems}")
            self.assertTrue(any("Bad.Build.cs" in p for p in problems))
            self.assertTrue(any("core_tests.cpp" in p for p in problems))
            self.assertFalse(any("ThirdParty" in p for p in problems))

    def test_check_copyright_passes_on_real_repository(self) -> None:
        self.assertEqual(repo_checks.check_copyright(), [])

    def test_check_report_accepts_valid_report_and_documents_only(self) -> None:
        docs_only = "## Test report\n\nDocuments only\n"
        self.assertEqual(repo_checks.check_report(docs_only), [])

        full_report = """## Test report

- Commit tested: abc1234
- Unreal version: Unreal Engine 5.8.4
- OS and compiler: Windows 11 + MSVC

### Level 1: core tests
- Result: 10 passed, 0 failed, 0 not run

### Level 2: Unreal tests
- Result: 25 passed, 0 failed, 0 not run

### Not tested, and known problems
- nothing
"""
        self.assertEqual(repo_checks.check_report(full_report), [])


if __name__ == "__main__":
    unittest.main()
