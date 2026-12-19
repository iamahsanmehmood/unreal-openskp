"""Unit tests for tools/run_unreal_tests.py (run without Unreal installed)."""
from __future__ import annotations

import contextlib
import io
import json
import sys
import tempfile
import unittest
from pathlib import Path
from unittest import mock

TOOLS_DIR = Path(__file__).resolve().parent
if str(TOOLS_DIR) not in sys.path:
    sys.path.insert(0, str(TOOLS_DIR))

import run_unreal_tests as runner


class RunUnrealTestsUnitTest(unittest.TestCase):
    def _make_fake_ue_root(self, base: Path, minor: int = 8) -> Path:
        ue_root = base / f"FakeUE_5.{minor}"
        version_file = ue_root / "Engine" / "Build" / "Build.version"
        version_file.parent.mkdir(parents=True, exist_ok=True)
        version_file.write_text(f'{{"MajorVersion": 5, "MinorVersion": {minor}}}\n', encoding="utf-8")
        return ue_root

    def test_resolve_ue_root_requires_arg_or_env(self) -> None:
        with self.assertRaises(ValueError):
            runner.resolve_ue_root(None, env={})

    def test_resolve_ue_root_from_env_and_cli_override(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            base = Path(tmp)
            env_ue = self._make_fake_ue_root(base / "env")
            cli_ue = self._make_fake_ue_root(base / "cli")

            self.assertEqual(
                runner.resolve_ue_root(None, env={"UE_ROOT": str(env_ue)}),
                env_ue.resolve(),
            )
            self.assertEqual(
                runner.resolve_ue_root(str(cli_ue), env={"UE_ROOT": str(env_ue)}),
                cli_ue.resolve(),
            )

    def test_resolve_ue_root_rejects_missing_build_version(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            with self.assertRaises(ValueError):
                runner.resolve_ue_root(tmp, env={})

    def test_ensure_host_project_writes_uproject_pointing_to_repo(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            base = Path(tmp)
            host_dir = base / "build" / "unreal_host"
            repo_dir = base / "repo"
            repo_dir.mkdir()

            uproject = runner.ensure_host_project(host_dir, repo_root=repo_dir)
            self.assertTrue(uproject.is_file())

            data = json.loads(uproject.read_text(encoding="utf-8"))
            self.assertEqual(data["EngineAssociation"], "5.8")
            self.assertEqual(data["AdditionalPluginDirectories"], [repo_dir.resolve().as_posix()])
            self.assertIn({"Name": "OpenSKP", "Enabled": True}, data["Plugins"])

    def test_read_engine_association_and_main_write_59_into_host_uproject(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            base = Path(tmp)
            ue_58 = self._make_fake_ue_root(base, minor=8)
            ue_59 = self._make_fake_ue_root(base, minor=9)

            self.assertEqual(runner.read_engine_association(ue_58), "5.8")
            self.assertEqual(runner.read_engine_association(ue_59), "5.9")

            host_dir = base / "host"
            report_dir = base / "report"

            def passing_run(cmd: list[str]) -> mock.Mock:
                (report_dir / "index.json").write_text(
                    json.dumps({"succeeded": 1, "failed": 0, "notRun": 0}),
                    encoding="utf-8",
                )
                return mock.Mock(returncode=0)

            with contextlib.redirect_stdout(io.StringIO()):
                rc = runner.main(
                    [
                        "--ue-root", str(ue_59),
                        "--host-dir", str(host_dir),
                        "--report-dir", str(report_dir),
                        "--skip-build",
                    ],
                    run_cmd_fn=passing_run,
                )
            self.assertEqual(rc, 0)
            uproject_data = json.loads((host_dir / runner.HOST_UPROJECT_NAME).read_text(encoding="utf-8"))
            self.assertEqual(uproject_data["EngineAssociation"], "5.9")

            # Switching back to 5.8 updates EngineAssociation in place.
            with contextlib.redirect_stdout(io.StringIO()):
                rc2 = runner.main(
                    [
                        "--ue-root", str(ue_58),
                        "--host-dir", str(host_dir),
                        "--report-dir", str(report_dir),
                        "--skip-build",
                    ],
                    run_cmd_fn=passing_run,
                )
            self.assertEqual(rc2, 0)
            uproject_data2 = json.loads((host_dir / runner.HOST_UPROJECT_NAME).read_text(encoding="utf-8"))
            self.assertEqual(uproject_data2["EngineAssociation"], "5.8")

    def test_refuses_nonempty_report_dir_without_marker(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            base = Path(tmp)
            ue_root = self._make_fake_ue_root(base)
            host_dir = base / "host"
            user_dir = base / "user_documents"
            user_dir.mkdir()
            important_file = user_dir / "notes.txt"
            important_file.write_text("do not delete", encoding="utf-8")

            called = False

            def unexpected_run(cmd: list[str]) -> mock.Mock:
                nonlocal called
                called = True
                return mock.Mock(returncode=0)

            stderr_buf = io.StringIO()
            with contextlib.redirect_stderr(stderr_buf):
                rc = runner.main(
                    [
                        "--ue-root", str(ue_root),
                        "--host-dir", str(host_dir),
                        "--report-dir", str(user_dir),
                        "--skip-build",
                    ],
                    run_cmd_fn=unexpected_run,
                )

            self.assertNotEqual(rc, 0)
            self.assertFalse(called)
            self.assertTrue(important_file.is_file())
            self.assertEqual(important_file.read_text(encoding="utf-8"), "do not delete")

    def test_refuses_nonempty_host_dir_without_uproject_marker(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            base = Path(tmp)
            ue_root = self._make_fake_ue_root(base)
            wrong_host = base / "existing_project"
            (wrong_host / "Source").mkdir(parents=True)
            (wrong_host / "Binaries").mkdir(parents=True)
            user_src = wrong_host / "Source" / "Main.cpp"
            user_bin = wrong_host / "Binaries" / "App.dll"
            user_src.write_text("int main() {}", encoding="utf-8")
            user_bin.write_bytes(b"binary")

            stderr_buf = io.StringIO()
            with contextlib.redirect_stderr(stderr_buf):
                rc = runner.main(
                    [
                        "--ue-root", str(ue_root),
                        "--host-dir", str(wrong_host),
                        "--report-dir", str(base / "report"),
                        "--skip-build",
                    ],
                    run_cmd_fn=lambda cmd: mock.Mock(returncode=0),
                )

            self.assertNotEqual(rc, 0)
            self.assertTrue(user_src.is_file())
            self.assertTrue(user_bin.is_file())

    def test_clears_stale_report_files_when_marker_is_present(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            base = Path(tmp)
            ue_root = self._make_fake_ue_root(base)
            host_dir = base / "host"
            report_dir = base / "report"

            # First run creates marker and a passing index.json.
            def passing_run(cmd: list[str]) -> mock.Mock:
                (report_dir / "index.json").write_bytes(
                    b"\xef\xbb\xbf"
                    + json.dumps({"succeeded": 1, "failed": 0, "notRun": 0}).encode("utf-8")
                )
                return mock.Mock(returncode=0)

            with contextlib.redirect_stdout(io.StringIO()):
                rc1 = runner.main(
                    [
                        "--ue-root", str(ue_root),
                        "--host-dir", str(host_dir),
                        "--report-dir", str(report_dir),
                        "--skip-build",
                    ],
                    run_cmd_fn=passing_run,
                )
            self.assertEqual(rc1, 0)
            self.assertTrue((report_dir / runner.REPORT_MARKER_NAME).is_file())

            # Second run writes no index.json; stale index.json from run 1 must not survive.
            stderr_buf = io.StringIO()
            with contextlib.redirect_stdout(io.StringIO()), contextlib.redirect_stderr(stderr_buf):
                rc2 = runner.main(
                    [
                        "--ue-root", str(ue_root),
                        "--host-dir", str(host_dir),
                        "--report-dir", str(report_dir),
                        "--skip-build",
                    ],
                    run_cmd_fn=lambda cmd: mock.Mock(returncode=0),
                )
            self.assertEqual(rc2, 1)
            self.assertFalse((report_dir / "index.json").exists())

    def test_automation_run_command_has_required_testing_md_flags(self) -> None:
        ue_root = Path("/opt/UE_5.8")
        uproject = Path("/work/build/unreal_host/OpenSKPHost.uproject")
        report_dir = Path("/work/build/unreal_report")

        cmd = runner.automation_run_command(
            ue_root, uproject, report_dir, test_filter="OpenSKP", system_name="Linux"
        )
        self.assertEqual(cmd[0], str(ue_root / "Engine" / "Binaries" / "Linux" / "UnrealEditor-Cmd"))
        self.assertEqual(cmd[1], str(uproject))
        self.assertIn("-ExecCmds=Automation RunTests OpenSKP; Quit", cmd)
        for flag in ("-unattended", "-nopause", "-nullrhi", "-nosplash", "-nosound"):
            self.assertIn(flag, cmd)
        self.assertIn(f"-ReportExportPath={report_dir}", cmd)
        self.assertIn(f"-abslog={report_dir / 'UnrealAutomation.log'}", cmd)

    def test_build_plugin_command_linux_uses_build_sh_and_linux_target(self) -> None:
        ue_root = Path("/opt/UnrealEngine-5.8")
        uproject = Path("/home/tester/my work/unreal-openskp/build/unreal_host/OpenSKPHost.uproject")
        uplugin = Path("/home/tester/my work/unreal-openskp/OpenSKP/OpenSKP.uplugin")

        cmd = runner.build_plugin_command(
            ue_root, uproject, uplugin=uplugin, system_name="Linux"
        )
        self.assertEqual(
            cmd[0],
            str(ue_root / "Engine" / "Build" / "BatchFiles" / "Linux" / "Build.sh"),
        )
        self.assertEqual(cmd[1:4], ["UnrealEditor", "Linux", "Development"])
        self.assertIn(f"-Project={uproject}", cmd)
        self.assertIn(f"-Plugin={uplugin}", cmd)
        self.assertIn("-WaitMutex", cmd)
        self.assertIn("-NoHotReload", cmd)

    def test_format_command_for_display_quotes_semicolons_and_spaces_on_linux(self) -> None:
        ue_root = Path("/opt/UE 5.8")
        uproject = Path("/home/tester/work dir/OpenSKPHost.uproject")
        report_dir = Path("/home/tester/work dir/unreal_report")
        cmd = runner.automation_run_command(
            ue_root, uproject, report_dir, test_filter="OpenSKP", system_name="Linux"
        )
        rendered = runner.format_command_for_display(cmd, system_name="Linux")
        # shlex.split must recover the exact argv list without splitting on ';' or spaces.
        import shlex
        self.assertEqual(shlex.split(rendered), cmd)

    def test_validate_ue_environment_linux_checks_root_existence_and_exec_bit(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            ue_root = self._make_fake_ue_root(Path(tmp))
            build_sh = ue_root / "Engine" / "Build" / "BatchFiles" / "Linux" / "Build.sh"
            editor_cmd = ue_root / "Engine" / "Binaries" / "Linux" / "UnrealEditor-Cmd"

            # 1. Running as root on Linux is rejected before launching UnrealEditor-Cmd
            with self.assertRaisesRegex(ValueError, "refuses to run as root"):
                runner.validate_ue_environment(
                    ue_root,
                    system_name="Linux",
                    geteuid_fn=lambda: 0,
                    is_executable_fn=lambda p: True,
                )

            # 2. Missing Build.sh / UnrealEditor-Cmd is caught upfront
            with self.assertRaisesRegex(ValueError, "build script not found"):
                runner.validate_ue_environment(
                    ue_root,
                    system_name="Linux",
                    geteuid_fn=lambda: 1000,
                    is_executable_fn=lambda p: True,
                )

            build_sh.parent.mkdir(parents=True, exist_ok=True)
            build_sh.write_text("#!/bin/sh\n", encoding="utf-8")
            with self.assertRaisesRegex(ValueError, "UnrealEditor-Cmd binary not found"):
                runner.validate_ue_environment(
                    ue_root,
                    system_name="Linux",
                    geteuid_fn=lambda: 1000,
                    is_executable_fn=lambda p: True,
                )

            # 3. Missing executable permission suggests chmod +x
            editor_cmd.parent.mkdir(parents=True, exist_ok=True)
            editor_cmd.write_bytes(b"\x7fELF")
            with self.assertRaisesRegex(ValueError, "chmod \\+x"):
                runner.validate_ue_environment(
                    ue_root,
                    system_name="Linux",
                    geteuid_fn=lambda: 1000,
                    is_executable_fn=lambda p: False,
                )

            # 4. Valid non-root executable Linux setup passes cleanly
            runner.validate_ue_environment(
                ue_root,
                system_name="Linux",
                geteuid_fn=lambda: 1000,
                is_executable_fn=lambda p: True,
            )

    def test_clean_stale_cross_platform_build_rules_removes_windows_manifest_on_linux(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            plugin_dir = Path(tmp) / "OpenSKP"
            rules_dir = plugin_dir / "Intermediate" / "Build" / "BuildRules"
            rules_dir.mkdir(parents=True)
            manifest = rules_dir / "OpenSKPModuleRulesManifest.json"
            manifest.write_text(
                json.dumps(
                    {
                        "SourceFiles": [
                            r"D:\Devs\unreal-openskp\OpenSKP\Source\OpenSKPCore\OpenSKPCore.Build.cs"
                        ],
                        "EngineVersion": "5.8.4",
                    }
                ),
                encoding="utf-8",
            )

            # Same OS keeps BuildRules intact
            self.assertFalse(
                runner.clean_stale_cross_platform_build_rules(plugin_dir, system_name="Windows")
            )
            self.assertTrue(manifest.is_file())

            # Linux removes stale Windows BuildRules so Build.sh compiles fresh module rules
            self.assertTrue(
                runner.clean_stale_cross_platform_build_rules(plugin_dir, system_name="Linux")
            )
            self.assertFalse(rules_dir.exists())

    def test_evaluate_report_accepts_plain_utf8_without_bom(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            report_json = Path(tmp) / "index.json"
            report_json.write_text(
                json.dumps({"succeeded": 25, "failed": 0, "notRun": 0, "totalDuration": 8.5}),
                encoding="utf-8",
            )
            summary, _ = runner.evaluate_report(report_json)
            self.assertTrue(summary.ok)
            self.assertEqual(summary.passed, 25)

    def test_evaluate_report_reads_utf8_bom_and_passes(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            report_json = Path(tmp) / "index.json"
            payload = {
                "succeeded": 1,
                "succeededWithWarnings": 0,
                "failed": 0,
                "notRun": 0,
                "totalDuration": 0.042,
                "tests": [
                    {
                        "testDisplayName": "Smoke",
                        "fullTestPath": "OpenSKP.Smoke",
                        "state": "Success",
                        "duration": 0.012,
                        "entries": [],
                    }
                ],
            }
            report_json.write_bytes(b"\xef\xbb\xbf" + json.dumps(payload).encode("utf-8"))

            summary, lines = runner.evaluate_report(report_json)
            self.assertTrue(summary.ok)
            self.assertEqual(summary.passed, 1)
            self.assertEqual(summary.failed, 0)
            self.assertEqual(summary.not_run, 0)
            self.assertTrue(any("OpenSKP.Smoke" in line for line in lines))

    def test_evaluate_report_fails_when_failed_gt_zero_or_succeeded_is_zero(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            report_json = Path(tmp) / "index.json"

            report_json.write_bytes(
                b"\xef\xbb\xbf"
                + json.dumps({"succeeded": 2, "failed": 1, "notRun": 0}).encode("utf-8")
            )
            summary_failed, _ = runner.evaluate_report(report_json)
            self.assertFalse(summary_failed.ok)

            report_json.write_bytes(
                b"\xef\xbb\xbf"
                + json.dumps({"succeeded": 0, "failed": 0, "notRun": 0}).encode("utf-8")
            )
            summary_zero, _ = runner.evaluate_report(report_json)
            self.assertFalse(summary_zero.ok)

    def test_main_returns_nonzero_when_editor_exits_zero_after_failed_test(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            base = Path(tmp)
            ue_root = self._make_fake_ue_root(base)
            host_dir = base / "host"
            report_dir = base / "report"

            def fake_run(cmd: list[str]) -> mock.Mock:
                (report_dir / "index.json").write_bytes(
                    b"\xef\xbb\xbf"
                    + json.dumps({"succeeded": 0, "failed": 1, "notRun": 0}).encode("utf-8")
                )
                return mock.Mock(returncode=0)

            with contextlib.redirect_stdout(io.StringIO()):
                rc = runner.main(
                    [
                        "--ue-root", str(ue_root),
                        "--host-dir", str(host_dir),
                        "--report-dir", str(report_dir),
                        "--skip-build",
                    ],
                    run_cmd_fn=fake_run,
                )
            self.assertEqual(rc, 1)

    def test_prints_warning_when_not_run_gt_zero(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            base = Path(tmp)
            ue_root = self._make_fake_ue_root(base)
            host_dir = base / "host"
            report_dir = base / "report"

            def fake_run(cmd: list[str]) -> mock.Mock:
                (report_dir / "index.json").write_bytes(
                    b"\xef\xbb\xbf"
                    + json.dumps({"succeeded": 1, "failed": 0, "notRun": 2}).encode("utf-8")
                )
                return mock.Mock(returncode=0)

            stdout_buf = io.StringIO()
            with contextlib.redirect_stdout(stdout_buf):
                rc = runner.main(
                    [
                        "--ue-root", str(ue_root),
                        "--host-dir", str(host_dir),
                        "--report-dir", str(report_dir),
                        "--skip-build",
                    ],
                    run_cmd_fn=fake_run,
                )
            self.assertEqual(rc, 0)
            self.assertIn("WARNING: 2 test(s) were not run.", stdout_buf.getvalue())


if __name__ == "__main__":
    unittest.main()
