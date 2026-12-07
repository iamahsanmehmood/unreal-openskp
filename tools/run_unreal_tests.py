"""Build the OpenSKP plugin in a minimal host project and run Level 2 Unreal tests.

Usage:
    python tools/run_unreal_tests.py --ue-root <UE_ROOT>
    UE_ROOT=<UE_ROOT> python tools/run_unreal_tests.py
"""
from __future__ import annotations

import argparse
import json
import os
import shutil
import subprocess
import sys
from dataclasses import dataclass
from pathlib import Path
from typing import Callable, Mapping, Sequence

REPO_ROOT = Path(__file__).resolve().parent.parent
UPLUGIN_PATH = REPO_ROOT / "OpenSKP" / "OpenSKP.uplugin"
DEFAULT_HOST_DIR = REPO_ROOT / "build" / "unreal_host"
DEFAULT_REPORT_DIR = REPO_ROOT / "build" / "unreal_report"
HOST_UPROJECT_NAME = "OpenSKPHost.uproject"
REPORT_MARKER_NAME = ".openskp-unreal-report"


@dataclass(frozen=True)
class ReportSummary:
    passed: int
    failed: int
    not_run: int
    duration_seconds: float
    ok: bool


def _write_if_changed(path: Path, content: str) -> None:
    if path.exists() and path.read_text(encoding="utf-8") == content:
        return
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_text(content, encoding="utf-8")


def resolve_ue_root(explicit: str | None, env: Mapping[str, str] | None = None) -> Path:
    """Resolve the Unreal Engine 5.8 root from --ue-root or UE_ROOT."""
    environ = os.environ if env is None else env
    raw = (explicit or "").strip() or environ.get("UE_ROOT", "").strip()
    if not raw:
        raise ValueError(
            "Unreal Engine path is not set. Pass --ue-root <path> or set the UE_ROOT environment variable."
        )

    ue_root = Path(raw).expanduser().resolve()
    version_file = ue_root / "Engine" / "Build" / "Build.version"
    if not version_file.is_file():
        raise ValueError(
            f"Unreal Engine installation not found at '{ue_root}' (missing Engine/Build/Build.version)."
        )
    return ue_root


def ensure_host_project(host_dir: Path, repo_root: Path = REPO_ROOT) -> Path:
    """Create or update a minimal host .uproject in build/unreal_host/.

    Refuses to modify an existing non-empty directory unless it already holds
    OpenSKPHost.uproject, so a mistyped --host-dir never touches user files.
    """
    uproject = host_dir / HOST_UPROJECT_NAME
    if host_dir.exists():
        if not host_dir.is_dir():
            raise ValueError(f"Host path '{host_dir}' exists and is not a directory.")
        if any(host_dir.iterdir()) and not uproject.is_file():
            raise ValueError(
                f"Refusing to use non-empty host directory '{host_dir}' "
                f"(missing '{HOST_UPROJECT_NAME}')."
            )
    else:
        host_dir.mkdir(parents=True, exist_ok=True)

    uproject_data = {
        "FileVersion": 3,
        "EngineAssociation": "5.8",
        "Category": "",
        "Description": "Minimal host project for OpenSKP automation tests.",
        "AdditionalPluginDirectories": [
            repo_root.resolve().as_posix(),
        ],
        "Plugins": [
            {
                "Name": "OpenSKP",
                "Enabled": True,
            },
        ],
    }
    _write_if_changed(uproject, json.dumps(uproject_data, indent=2) + "\n")

    default_engine = host_dir / "Config" / "DefaultEngine.ini"
    if not default_engine.exists():
        _write_if_changed(
            default_engine,
            "[/Script/Engine.RendererSettings]\n"
            "r.AllowStaticLighting=False\n",
        )

    return uproject


def prepare_report_dir(report_dir: Path) -> Path:
    """Prepare the report folder and remove stale Unreal report files.

    Refuses to clear an existing non-empty directory unless it carries the
    .openskp-unreal-report marker written by this script.
    """
    marker = report_dir / REPORT_MARKER_NAME
    if report_dir.exists():
        if not report_dir.is_dir():
            raise ValueError(f"Report path '{report_dir}' exists and is not a directory.")
        entries = list(report_dir.iterdir())
        if entries and not marker.is_file():
            raise ValueError(
                f"Refusing to clear non-empty report directory '{report_dir}' "
                f"(missing '{REPORT_MARKER_NAME}')."
            )
        for entry in entries:
            if entry.name == REPORT_MARKER_NAME:
                continue
            if entry.is_dir() and not entry.is_symlink():
                shutil.rmtree(entry)
            else:
                entry.unlink()
    else:
        report_dir.mkdir(parents=True, exist_ok=True)

    _write_if_changed(marker, "OpenSKP Unreal automation report folder.\n")
    return report_dir


def _default_system_name() -> str:
    return "Windows" if os.name == "nt" else "Linux"


def build_plugin_command(
    ue_root: Path,
    uproject: Path,
    uplugin: Path = UPLUGIN_PATH,
    system_name: str | None = None,
) -> list[str]:
    """Construct the UnrealBuildTool command to compile the OpenSKP plugin."""
    sys_name = _default_system_name() if system_name is None else system_name
    if sys_name == "Windows":
        build_script = ue_root / "Engine" / "Build" / "BatchFiles" / "Build.bat"
        target_platform = "Win64"
    else:
        build_script = ue_root / "Engine" / "Build" / "BatchFiles" / "Linux" / "Build.sh"
        target_platform = "Linux"

    return [
        str(build_script),
        "UnrealEditor",
        target_platform,
        "Development",
        f"-Project={uproject}",
        f"-Plugin={uplugin}",
        "-WaitMutex",
        "-NoHotReload",
    ]


def automation_run_command(
    ue_root: Path,
    uproject: Path,
    report_dir: Path,
    test_filter: str = "OpenSKP",
    system_name: str | None = None,
) -> list[str]:
    """Construct the headless UnrealEditor-Cmd command specified in docs/TESTING.md."""
    sys_name = _default_system_name() if system_name is None else system_name
    if sys_name == "Windows":
        editor_cmd = ue_root / "Engine" / "Binaries" / "Win64" / "UnrealEditor-Cmd.exe"
    else:
        editor_cmd = ue_root / "Engine" / "Binaries" / "Linux" / "UnrealEditor-Cmd"

    log_path = report_dir / "UnrealAutomation.log"
    return [
        str(editor_cmd),
        str(uproject),
        f"-ExecCmds=Automation RunTests {test_filter}; Quit",
        "-unattended",
        "-nopause",
        "-nullrhi",
        "-nosplash",
        "-nosound",
        f"-ReportExportPath={report_dir}",
        f"-abslog={log_path}",
    ]


def evaluate_report(report_json: Path) -> tuple[ReportSummary, list[str]]:
    """Read Unreal's UTF-8-BOM index.json report and determine pass/fail status."""
    if not report_json.is_file():
        raise FileNotFoundError(f"Automation report file was not created: {report_json}")

    data = json.loads(report_json.read_text(encoding="utf-8-sig"))
    succeeded = int(data.get("succeeded", 0)) + int(data.get("succeededWithWarnings", 0))
    failed = int(data.get("failed", 0))
    not_run = int(data.get("notRun", 0))
    duration = float(data.get("totalDuration", 0.0))

    lines: list[str] = []
    for test in data.get("tests", []):
        state = test.get("state", "Unknown")
        full_path = test.get("fullTestPath", test.get("testDisplayName", ""))
        test_dur = float(test.get("duration", 0.0))
        lines.append(f"  [{state}] {full_path} ({test_dur:.3f}s)")
        for entry in test.get("entries", []):
            event = entry.get("event", {})
            etype = event.get("type", "")
            msg = event.get("message", "")
            if etype in ("Info", "Warning", "Error") and msg:
                lines.append(f"      {etype}: {msg}")

    ok = (failed == 0) and (succeeded > 0)
    summary = ReportSummary(
        passed=succeeded,
        failed=failed,
        not_run=not_run,
        duration_seconds=duration,
        ok=ok,
    )
    return summary, lines


def main(
    argv: Sequence[str] | None = None,
    run_cmd_fn: Callable[[list[str]], subprocess.CompletedProcess[bytes]] = subprocess.run,
) -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument(
        "--ue-root",
        help="Path to the Unreal Engine 5.8 installation (or set UE_ROOT)",
    )
    parser.add_argument(
        "--host-dir",
        default=str(DEFAULT_HOST_DIR),
        help="Directory for the generated host .uproject (default: build/unreal_host)",
    )
    parser.add_argument(
        "--report-dir",
        default=str(DEFAULT_REPORT_DIR),
        help="Directory where Unreal writes index.json and UnrealAutomation.log (default: build/unreal_report)",
    )
    parser.add_argument(
        "--test-filter",
        default="OpenSKP",
        help="Automation test filter prefix (default: OpenSKP)",
    )
    parser.add_argument(
        "--skip-build",
        action="store_true",
        help="Skip compiling the plugin before running UnrealEditor-Cmd",
    )
    parser.add_argument(
        "--build-only",
        action="store_true",
        help="Compile the plugin and exit without running tests",
    )
    args = parser.parse_args(argv)

    try:
        ue_root = resolve_ue_root(args.ue_root)
        host_dir = Path(args.host_dir).resolve()
        uproject = ensure_host_project(host_dir)
        report_dir = Path(args.report_dir).resolve()
        if not args.build_only:
            prepare_report_dir(report_dir)
    except ValueError as exc:
        print(f"FAIL  {exc}", file=sys.stderr)
        return 2

    if not args.skip_build:
        build_cmd = build_plugin_command(ue_root, uproject)
        print("Building plugin:", " ".join(build_cmd), flush=True)
        try:
            build_res = run_cmd_fn(build_cmd)
        except OSError as exc:
            print(f"FAIL  Could not start UnrealBuildTool: {exc}", file=sys.stderr)
            return 1
        if build_res.returncode != 0:
            print(f"FAIL  UnrealBuildTool exited with code {build_res.returncode}", file=sys.stderr)
            return build_res.returncode

    if args.build_only:
        return 0

    run_cmd = automation_run_command(ue_root, uproject, report_dir, args.test_filter)
    print("Running automation tests:", " ".join(run_cmd), flush=True)
    try:
        run_res = run_cmd_fn(run_cmd)
    except OSError as exc:
        print(f"FAIL  Could not start UnrealEditor-Cmd: {exc}", file=sys.stderr)
        return 1

    report_json = report_dir / "index.json"
    try:
        summary, detail_lines = evaluate_report(report_json)
    except (FileNotFoundError, json.JSONDecodeError, OSError) as exc:
        print(
            f"FAIL  {exc} (UnrealEditor-Cmd exit code {run_res.returncode})",
            file=sys.stderr,
        )
        return 1

    for line in detail_lines:
        print(line)

    if summary.not_run > 0:
        print(f"WARNING: {summary.not_run} test(s) were not run.")

    print(
        f"Result: {summary.passed} passed, {summary.failed} failed, {summary.not_run} not run "
        f"({summary.duration_seconds:.2f}s)"
    )
    print(f"Report: {report_json}")

    return 0 if summary.ok else 1


if __name__ == "__main__":
    sys.exit(main())
