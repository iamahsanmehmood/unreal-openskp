"""Unit tests for tools/make_release_zip.py."""
from __future__ import annotations

import contextlib
import io
import json
import subprocess
import sys
import tempfile
import unittest
import zipfile
from pathlib import Path

TOOLS_DIR = Path(__file__).resolve().parent
if str(TOOLS_DIR) not in sys.path:
    sys.path.insert(0, str(TOOLS_DIR))

import make_release_zip as releaser


def _minimal_valid_png_128() -> bytes:
    """Minimal PNG header bytes with 128x128 IHDR dimensions for unit tests."""
    import struct
    return b"\x89PNG\r\n\x1a\n" + struct.pack(">I4sII5B", 13, b"IHDR", 128, 128, 8, 6, 0, 0, 0)


def _minimal_valid_entries() -> dict[str, bytes]:
    uplugin = json.dumps(
        {
            "FileVersion": 3,
            "VersionName": "0.1.0",
            "FabURL": "",
            "SupportURL": "https://github.com/iamahsanmehmood/unreal-openskp/issues",
            "Modules": [
                {"Name": "OpenSKPCore", "Type": "Editor", "PlatformAllowList": ["Win64", "Linux"]},
                {"Name": "OpenSKPImporter", "Type": "Editor", "PlatformAllowList": ["Win64", "Linux"]},
                {"Name": "OpenSKPTests", "Type": "Editor", "PlatformAllowList": ["Win64", "Linux"]},
            ],
        }
    ).encode("utf-8")
    hdr = b"// Copyright (c) 2026 Noor Ali and Ahsan Mehmood (OpenSKP). MIT License.\n\n"
    entries: dict[str, bytes] = {
        "OpenSKP/OpenSKP.uplugin": uplugin,
        "OpenSKP/Config/FilterPlugin.ini": b"[FilterPlugin]\n/Source/ThirdParty/...\n",
        "OpenSKP/Resources/Icon128.png": _minimal_valid_png_128(),
        "OpenSKP/Source/OpenSKPCore/OpenSKPCore.Build.cs": hdr + b"// core\n",
        "OpenSKP/Source/OpenSKPImporter/OpenSKPImporter.Build.cs": hdr + b"// importer\n",
        "OpenSKP/Source/OpenSKPTests/OpenSKPTests.Build.cs": hdr + b"// tests\n",
        "OpenSKP/Source/ThirdParty/openskp/LICENSE": b"MIT\n",
        "OpenSKP/Source/ThirdParty/miniz/LICENSE": b"MIT\n",
        "OpenSKP/Source/ThirdParty/openskp/README.md": b"openskp\n",
        "LICENSE": b"MIT\n",
        "README.md": b"# unreal-openskp\n",
        "CHANGELOG.md": b"# Changelog\n",
        "docs/USER_GUIDE.md": b"# User Guide\n",
    }
    for req in releaser.REQUIRED_EXACT_PATHS:
        entries.setdefault(req, b"clean uasset content /OpenSKP/Materials/Asset\x00")
    return entries


def _init_git_repo_with_files(repo_dir: Path, files: dict[str, bytes]) -> None:
    for rel, content in files.items():
        target = repo_dir / rel
        target.parent.mkdir(parents=True, exist_ok=True)
        target.write_bytes(content)

    def git(*args: str) -> None:
        subprocess.run(
            ["git", *args],
            cwd=repo_dir,
            check=True,
            stdout=subprocess.PIPE,
            stderr=subprocess.PIPE,
        )

    git("init", "-b", "main")
    git("config", "user.email", "test@example.com")
    git("config", "user.name", "Test User")
    git("add", ".")
    git("commit", "-m", "initial")


class MakeReleaseZipUnitTest(unittest.TestCase):
    def test_validate_entries_accepts_clean_allowlisted_set(self) -> None:
        self.assertEqual(releaser.validate_archive_entries(_minimal_valid_entries()), [])

    def test_validate_entries_rejects_build_folders_and_compiled_binaries(self) -> None:
        for folder in ("Binaries", "Intermediate", "Saved", "DerivedDataCache"):
            entries = _minimal_valid_entries()
            entries[f"OpenSKP/{folder}/Win64/UnrealEditor-OpenSKP.dll"] = b"MZ"
            problems = releaser.validate_archive_entries(entries)
            self.assertTrue(
                any("forbidden build folder" in p and folder in p for p in problems),
                f"Expected build folder failure for {folder}, got: {problems}",
            )

        entries_bin = _minimal_valid_entries()
        entries_bin["OpenSKP/Source/OpenSKPCore/stray.obj"] = b"\x00\x01"
        problems_bin = releaser.validate_archive_entries(entries_bin)
        self.assertTrue(any("compiled binary" in p for p in problems_bin))

    def test_validate_entries_rejects_personal_paths_in_assets_or_sources(self) -> None:
        entries_uasset = _minimal_valid_entries()
        entries_uasset["OpenSKP/Content/Materials/T_OpenSKP_White.uasset"] = (
            b"header\x00C:/Users/alice/scratch/white_1x1.png\x00footer"
        )
        problems = releaser.validate_archive_entries(entries_uasset)
        self.assertTrue(
            any("personal/local path" in p for p in problems),
            f"Expected personal path error, got: {problems}",
        )

        entries_unix = _minimal_valid_entries()
        entries_unix["docs/USER_GUIDE.md"] = b"Opened from /home/alice/private/model.skp\n"
        problems_unix = releaser.validate_archive_entries(entries_unix)
        self.assertTrue(any("personal/local path" in p for p in problems_unix))

    def test_validate_entries_rejects_non_allowlisted_files_and_missing_required(self) -> None:
        entries_extra = _minimal_valid_entries()
        entries_extra["tests/models/garden_studio.skp"] = b"skp"
        problems_extra = releaser.validate_archive_entries(entries_extra)
        self.assertTrue(any("allowlist" in p for p in problems_extra))

        entries_missing = _minimal_valid_entries()
        del entries_missing["docs/USER_GUIDE.md"]
        problems_missing = releaser.validate_archive_entries(entries_missing)
        self.assertTrue(any("missing required release file" in p for p in problems_missing))

    def test_build_release_zip_from_git_archive_excludes_untracked_and_extra_repo_files(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            tmp_path = Path(tmp)
            repo_dir = tmp_path / "repo"
            repo_dir.mkdir()
            files = _minimal_valid_entries()
            files["tests/models/garden_studio.skp"] = b"not included"
            files["tools/repo_checks.py"] = b"# not included\n"
            files["core-tests/core_tests.cpp"] = b"// not included\n"
            _init_git_repo_with_files(repo_dir, files)

            # Create untracked build output in the working tree; git archive must ignore it.
            stray_bin = repo_dir / "OpenSKP" / "Binaries" / "Win64" / "UnrealEditor-OpenSKP.dll"
            stray_bin.parent.mkdir(parents=True)
            stray_bin.write_bytes(b"MZ")

            out_zip = tmp_path / "OpenSKP-0.1.0-UE5.8.zip"
            stdout_buf = io.StringIO()
            with contextlib.redirect_stdout(stdout_buf):
                rc = releaser.main(
                    [
                        "--repo-root", str(repo_dir),
                        "--ref", "HEAD",
                        "--output", str(out_zip),
                    ]
                )
            self.assertEqual(rc, 0)
            self.assertTrue(out_zip.is_file())
            self.assertEqual(releaser.verify_release_zip(out_zip), [])

            with zipfile.ZipFile(out_zip, "r") as zf:
                names = set(zf.namelist())
            self.assertEqual(names, set(_minimal_valid_entries().keys()))

    def test_build_release_zip_stops_with_error_and_leaves_no_zip_on_personal_path(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            tmp_path = Path(tmp)
            repo_dir = tmp_path / "repo"
            repo_dir.mkdir()
            files = _minimal_valid_entries()
            files["OpenSKP/Content/Materials/T_OpenSKP_White.uasset"] = (
                b"header\x00C:/Users/alice/Desktop/white.png\x00"
            )
            _init_git_repo_with_files(repo_dir, files)

            out_zip = tmp_path / "should_not_exist.zip"
            stderr_buf = io.StringIO()
            with contextlib.redirect_stderr(stderr_buf):
                rc = releaser.main(
                    [
                        "--repo-root", str(repo_dir),
                        "--ref", "HEAD",
                        "--output", str(out_zip),
                    ]
                )
            self.assertEqual(rc, 1)
            self.assertFalse(out_zip.exists())
            self.assertIn("personal/local path", stderr_buf.getvalue())

    def test_build_release_zip_makes_one_zip_per_supported_engine_version(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            tmp_path = Path(tmp)
            repo_dir = tmp_path / "repo"
            repo_dir.mkdir()
            _init_git_repo_with_files(repo_dir, _minimal_valid_entries())

            stdout_buf = io.StringIO()
            with contextlib.redirect_stdout(stdout_buf):
                rc = releaser.main(["--repo-root", str(repo_dir), "--ref", "HEAD"])
            self.assertEqual(rc, 0)

            for ver in ("5.8", "5.9"):
                zip_path = repo_dir / "build" / f"OpenSKP-0.1.0-UE{ver}.zip"
                self.assertTrue(zip_path.is_file(), f"Missing release zip for UE {ver}")
                self.assertEqual(releaser.verify_release_zip(zip_path), [])

            # Single-version flag builds only that version.
            single_dir = tmp_path / "repo_single"
            single_dir.mkdir()
            _init_git_repo_with_files(single_dir, _minimal_valid_entries())
            with contextlib.redirect_stdout(io.StringIO()):
                rc_single = releaser.main(
                    ["--repo-root", str(single_dir), "--ref", "HEAD", "--engine-version", "5.9"]
                )
            self.assertEqual(rc_single, 0)
            self.assertTrue((single_dir / "build" / "OpenSKP-0.1.0-UE5.9.zip").is_file())
            self.assertFalse((single_dir / "build" / "OpenSKP-0.1.0-UE5.8.zip").exists())

    def test_build_fab_package_sets_engine_version_and_excludes_tests(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            tmp_path = Path(tmp)
            repo_dir = tmp_path / "repo"
            repo_dir.mkdir()
            _init_git_repo_with_files(repo_dir, _minimal_valid_entries())

            stdout_buf = io.StringIO()
            with contextlib.redirect_stdout(stdout_buf):
                rc = releaser.main(
                    [
                        "--repo-root", str(repo_dir),
                        "--ref", "HEAD",
                        "--fab",
                        "--fab-url", "com.epicgames.launcher://ue/Fab/product/example",
                    ]
                )
            self.assertEqual(rc, 0)

            self.assertTrue((repo_dir / "build" / "fab" / ".ubtignore").is_file())
            for ver in ("5.8", "5.9"):
                fab_zip = repo_dir / "build" / f"OpenSKP-0.1.0-UE{ver}-Fab.zip"
                fab_dir = repo_dir / "build" / "fab" / f"UE{ver}" / "OpenSKP"
                self.assertTrue(fab_zip.is_file())
                self.assertTrue((fab_dir.parent / ".ubtignore").is_file())
                self.assertTrue((fab_dir / "OpenSKP.uplugin").is_file())
                self.assertTrue((fab_dir / "Config" / "FilterPlugin.ini").is_file())
                self.assertTrue((fab_dir / "Resources" / "Icon128.png").is_file())
                self.assertFalse((fab_dir / "Source" / "OpenSKPTests").exists())
                self.assertEqual(releaser.verify_fab_zip(fab_zip, expected_engine_version=ver), [])

                with zipfile.ZipFile(fab_zip, "r") as zf:
                    names = set(zf.namelist())
                    uplugin = json.loads(zf.read("OpenSKP/OpenSKP.uplugin").decode("utf-8"))

                self.assertFalse(any("OpenSKPTests" in n for n in names))
                self.assertFalse(any(".ubtignore" in n for n in names))
                self.assertNotIn("README.md", names)
                self.assertEqual(uplugin["EngineVersion"], f"{ver}.0")
                self.assertEqual(uplugin["FabURL"], "com.epicgames.launcher://ue/Fab/product/example")
                mod_names = [m["Name"] for m in uplugin["Modules"]]
                self.assertEqual(mod_names, ["OpenSKPCore", "OpenSKPImporter"])
                for mod in uplugin["Modules"]:
                    self.assertEqual(mod["PlatformAllowList"], ["Win64", "Linux"])

    def test_validate_fab_entries_catches_missing_copyright_engine_version_and_long_paths(self) -> None:
        raw = _minimal_valid_entries()
        fab_entries, _ = releaser.prepare_fab_entries(raw, {}, engine_version="5.9")
        self.assertEqual(releaser.validate_fab_entries(fab_entries, expected_engine_version="5.9"), [])

        # Missing copyright header in plugin-owned file
        bad_hdr = dict(fab_entries)
        bad_hdr["OpenSKP/Source/OpenSKPImporter/OpenSKPImporter.Build.cs"] = b"// no copyright\n"
        self.assertTrue(any("copyright header" in p for p in releaser.validate_fab_entries(bad_hdr)))

        # Path > 170 chars (Fab 4.3.7.3.c)
        long_path_entries = dict(fab_entries)
        long_path = "OpenSKP/Source/ThirdParty/openskp/" + ("a" * 150) + ".txt"
        long_path_entries[long_path] = b"x"
        self.assertTrue(any("170-char limit" in p for p in releaser.validate_fab_entries(long_path_entries)))

        # Wrong icon dimensions
        bad_icon = dict(fab_entries)
        bad_icon["OpenSKP/Resources/Icon128.png"] = b"not a png"
        self.assertTrue(any("128x128 PNG" in p for p in releaser.validate_fab_entries(bad_icon)))

    def test_build_release_zip_succeeds_on_real_repository_head(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            version_name = releaser.read_plugin_version(releaser.REPO_ROOT, "HEAD")
            out_zip = Path(tmp) / releaser.default_zip_name(version_name)
            created, count = releaser.build_release_zip(
                out_zip,
                repo_root=releaser.REPO_ROOT,
                git_ref="HEAD",
            )
            self.assertEqual(created, out_zip)
            self.assertGreater(count, 100)
            self.assertEqual(releaser.verify_release_zip(out_zip), [])

            fab_zip = Path(tmp) / releaser.default_fab_zip_name(version_name, "5.9")
            created_fab, fab_dir, fab_count = releaser.build_fab_package(
                fab_zip,
                engine_version="5.9",
                fab_folder_root=Path(tmp) / "fab59",
                repo_root=releaser.REPO_ROOT,
                git_ref="HEAD",
            )
            self.assertEqual(created_fab, fab_zip)
            self.assertIsNotNone(fab_dir)
            self.assertGreater(fab_count, 90)
            self.assertEqual(releaser.verify_fab_zip(fab_zip, expected_engine_version="5.9"), [])


if __name__ == "__main__":
    unittest.main()
