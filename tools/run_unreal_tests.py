"""Build the OpenSKP plugin in a minimal host project and run Level 2 Unreal tests.

Usage:
    python tools/run_unreal_tests.py --ue-root <UE_ROOT>
    UE_ROOT=<UE_ROOT> python tools/run_unreal_tests.py
"""
from __future__ import annotations

import argparse
import json
import os
import re
import shlex
import shutil
import subprocess
import sys
from dataclasses import dataclass
from pathlib import Path
from typing import Callable, Mapping, Sequence

REPO_ROOT = Path(__file__).resolve().parent.parent
PLUGIN_DIR = REPO_ROOT / "OpenSKP"
UPLUGIN_PATH = PLUGIN_DIR / "OpenSKP.uplugin"
DEFAULT_HOST_DIR = REPO_ROOT / "build" / "unreal_host"
DEFAULT_REPORT_DIR = REPO_ROOT / "build" / "unreal_report"
HOST_UPROJECT_NAME = "OpenSKPHost.uproject"
REPORT_MARKER_NAME = ".openskp-unreal-report"
WINDOWS_DRIVE_PATH_RE = re.compile(r"^[A-Za-z]:[/\\]")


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


def _default_system_name() -> str:
    return "Windows" if os.name == "nt" else "Linux"


def _default_geteuid() -> int | None:
    geteuid = getattr(os, "geteuid", None)
    return int(geteuid()) if callable(geteuid) else None


def resolve_ue_root(explicit: str | None, env: Mapping[str, str] | None = None) -> Path:
    """Resolve the Unreal Engine (5.8 or 5.9) root from --ue-root or UE_ROOT."""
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


def read_engine_association(ue_root: Path) -> str:
    """Read MajorVersion.MinorVersion (e.g. '5.8' or '5.9') from Engine/Build/Build.version."""
    version_file = ue_root / "Engine" / "Build" / "Build.version"
    try:
        data = json.loads(version_file.read_text(encoding="utf-8-sig"))
    except (OSError, json.JSONDecodeError) as exc:
        raise ValueError(f"Could not read Unreal Engine version from '{version_file}': {exc}") from exc

    major = data.get("MajorVersion")
    minor = data.get("MinorVersion")
    if not isinstance(major, int) or isinstance(major, bool) or not isinstance(minor, int) or isinstance(minor, bool):
        raise ValueError(
            f"Invalid MajorVersion/MinorVersion in '{version_file}'."
        )
    return f"{major}.{minor}"


def build_script_path(ue_root: Path, system_name: str | None = None) -> Path:
    sys_name = _default_system_name() if system_name is None else system_name
    if sys_name == "Windows":
        return ue_root / "Engine" / "Build" / "BatchFiles" / "Build.bat"
    return ue_root / "Engine" / "Build" / "BatchFiles" / "Linux" / "Build.sh"


def editor_cmd_path(ue_root: Path, system_name: str | None = None) -> Path:
    sys_name = _default_system_name() if system_name is None else system_name
    if sys_name == "Windows":
        return ue_root / "Engine" / "Binaries" / "Win64" / "UnrealEditor-Cmd.exe"
    return ue_root / "Engine" / "Binaries" / "Linux" / "UnrealEditor-Cmd"


def validate_ue_environment(
    ue_root: Path,
    *,
    skip_build: bool = False,
    build_only: bool = False,
    engine_association: str | None = None,
    system_name: str | None = None,
    geteuid_fn: Callable[[], int | None] = _default_geteuid,
    is_executable_fn: Callable[[Path], bool] | None = None,
) -> None:
    """Check platform binaries, executable bits, and non-root user on Linux."""
    sys_name = _default_system_name() if system_name is None else system_name
    check_exec = (lambda p: os.access(p, os.X_OK)) if is_executable_fn is None else is_executable_fn
    engine_label = f"Unreal Engine {engine_association}" if engine_association else "Unreal Engine"

    if sys_name == "Linux" and not build_only and geteuid_fn() == 0:
        raise ValueError(
            "UnrealEditor-Cmd refuses to run as root on Linux. "
            "Run tools/run_unreal_tests.py as a normal non-root user."
        )

    if not skip_build:
        bscript = build_script_path(ue_root, sys_name)
        if not bscript.is_file():
            raise ValueError(f"Unreal build script not found at '{bscript}'.")
        if sys_name == "Linux" and not check_exec(bscript):
            raise ValueError(
                f"Unreal build script is not executable: '{bscript}' (run: chmod +x '{bscript}')."
            )

    if not build_only:
        ecmd = editor_cmd_path(ue_root, sys_name)
        if not ecmd.is_file():
            raise ValueError(
                f"UnrealEditor-Cmd binary not found at '{ecmd}' "
                f"(make sure {engine_label} for {sys_name} is installed)."
            )
        if sys_name == "Linux" and not check_exec(ecmd):
            raise ValueError(
                f"UnrealEditor-Cmd is not executable: '{ecmd}' (run: chmod +x '{ecmd}')."
            )


def clean_stale_cross_platform_build_rules(
    plugin_dir: Path = PLUGIN_DIR,
    system_name: str | None = None,
) -> bool:
    """Remove Intermediate/Build/BuildRules if its manifest paths came from another OS."""
    sys_name = _default_system_name() if system_name is None else system_name
    rules_dir = plugin_dir / "Intermediate" / "Build" / "BuildRules"
    manifest = rules_dir / "OpenSKPModuleRulesManifest.json"
    if not manifest.is_file():
        return False

    try:
        data = json.loads(manifest.read_text(encoding="utf-8-sig"))
    except (OSError, json.JSONDecodeError):
        return False

    source_files = data.get("SourceFiles", [])
    if not isinstance(source_files, list) or not source_files:
        return False

    first_path = str(source_files[0])
    is_windows_manifest = bool(WINDOWS_DRIVE_PATH_RE.match(first_path))
    is_posix_manifest = first_path.startswith("/")
    mismatch = (sys_name == "Linux" and is_windows_manifest) or (
        sys_name == "Windows" and is_posix_manifest
    )
    if mismatch:
        shutil.rmtree(rules_dir)
        return True
    return False


def ensure_host_project(
    host_dir: Path,
    repo_root: Path = REPO_ROOT,
    *,
    engine_association: str = "5.8",
) -> Path:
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
        "EngineAssociation": engine_association,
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


def build_plugin_command(
    ue_root: Path,
    uproject: Path,
    uplugin: Path = UPLUGIN_PATH,
    system_name: str | None = None,
) -> list[str]:
    """Construct the UnrealBuildTool command to compile the OpenSKP plugin."""
    sys_name = _default_system_name() if system_name is None else system_name
    build_script = build_script_path(ue_root, sys_name)
    target_platform = "Win64" if sys_name == "Windows" else "Linux"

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
    editor_cmd = editor_cmd_path(ue_root, sys_name)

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


def format_command_for_display(cmd: Sequence[str], system_name: str | None = None) -> str:
    """Format a command list so copy-pasting the printed line works in POSIX shells."""
    sys_name = _default_system_name() if system_name is None else system_name
    if sys_name == "Windows":
        return " ".join(cmd)
    return shlex.join(cmd)


def evaluate_report(report_json: Path) -> tuple[ReportSummary, list[str]]:
    """Read Unreal's index.json report (with or without UTF-8 BOM) and determine pass/fail."""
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
        help="Path to the Unreal Engine (5.8 or 5.9) installation (or set UE_ROOT)",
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

    sys_name = _default_system_name()

    try:
        ue_root = resolve_ue_root(args.ue_root)
        engine_association = read_engine_association(ue_root)
        if run_cmd_fn is subprocess.run:
            validate_ue_environment(
                ue_root,
                skip_build=args.skip_build,
                build_only=args.build_only,
                engine_association=engine_association,
                system_name=sys_name,
            )
        host_dir = Path(args.host_dir).resolve()
        uproject = ensure_host_project(host_dir, engine_association=engine_association)
        report_dir = Path(args.report_dir).resolve()
        if not args.build_only:
            prepare_report_dir(report_dir)
    except ValueError as exc:
        print(f"FAIL  {exc}", file=sys.stderr)
        return 2

    if not args.skip_build:
        clean_stale_cross_platform_build_rules(PLUGIN_DIR, system_name=sys_name)
        build_cmd = build_plugin_command(ue_root, uproject, system_name=sys_name)
        print("Building plugin:", format_command_for_display(build_cmd, sys_name), flush=True)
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

    run_cmd = automation_run_command(
        ue_root, uproject, report_dir, args.test_filter, system_name=sys_name
    )
    print("Running automation tests:", format_command_for_display(run_cmd, sys_name), flush=True)
    try:
        run_res = run_cmd_fn(run_cmd)
    except OSError as exc:
        print(f"FAIL  Could not start UnrealEditor-Cmd: {exc}", file=sys.stderr)
        return 1

    report_json = report_dir / "index.json"
    log_path = report_dir / "UnrealAutomation.log"
    try:
        summary, detail_lines = evaluate_report(report_json)
    except (FileNotFoundError, json.JSONDecodeError, OSError) as exc:
        print(
            f"FAIL  {exc} (UnrealEditor-Cmd exit code {run_res.returncode}; log: {log_path})",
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
