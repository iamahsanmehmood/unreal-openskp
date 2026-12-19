"""Build and validate clean source plugin release zips and Fab packages from git archive.

Usage:
    python tools/make_release_zip.py
    python tools/make_release_zip.py --engine-version 5.9
    python tools/make_release_zip.py --engine-versions 5.8 5.9
    python tools/make_release_zip.py --ref HEAD --output build/OpenSKP-0.1.0-UE5.8.zip
    python tools/make_release_zip.py --verify build/OpenSKP-0.1.0-UE5.8.zip
    python tools/make_release_zip.py --fab
    python tools/make_release_zip.py --fab --engine-version 5.9
    python tools/make_release_zip.py --verify-fab build/OpenSKP-0.1.0-UE5.9-Fab.zip

GitHub source zips include only the files listed in docs/RELEASE.md section 3.
Fab packages (--fab) create both a clean plugin folder under build/fab/UE<ver>/OpenSKP/
and a validated zip build/OpenSKP-<ver>-UE<ver>-Fab.zip following Fab technical
requirements (4.2.2, 4.3.6, 4.3.7.3): EngineVersion set per Unreal version, OpenSKPTests
excluded, Config/FilterPlugin.ini and Resources/Icon128.png included, copyright headers
checked on all plugin-owned code, and all archive paths <= 170 characters.
"""
from __future__ import annotations

import argparse
import io
import json
import shutil
import struct
import subprocess
import sys
import tarfile
import zipfile
from pathlib import Path, PurePosixPath
from typing import Mapping, Sequence

TOOLS_DIR = Path(__file__).resolve().parent
if str(TOOLS_DIR) not in sys.path:
    sys.path.insert(0, str(TOOLS_DIR))

import repo_checks

REPO_ROOT = TOOLS_DIR.parent
SUPPORTED_ENGINE_VERSIONS = ("5.8", "5.9")
DEFAULT_ENGINE_VERSION = SUPPORTED_ENGINE_VERSIONS[0]
FAB_MAX_PATH_LENGTH = 170
PNG_SIGNATURE = b"\x89PNG\r\n\x1a\n"

ARCHIVE_GIT_PATHS = (
    "OpenSKP/OpenSKP.uplugin",
    "OpenSKP/Config/FilterPlugin.ini",
    "OpenSKP/Resources/Icon128.png",
    "OpenSKP/Content/Materials",
    "OpenSKP/Source",
    "LICENSE",
    "README.md",
    "CHANGELOG.md",
    "docs/USER_GUIDE.md",
)

ALLOWED_EXACT_PATHS = frozenset(
    {
        "OpenSKP/OpenSKP.uplugin",
        "OpenSKP/Config/FilterPlugin.ini",
        "OpenSKP/Resources/Icon128.png",
        "LICENSE",
        "README.md",
        "CHANGELOG.md",
        "docs/USER_GUIDE.md",
    }
)

ALLOWED_SOURCE_SUBDIRS = frozenset(
    {
        "OpenSKPCore",
        "OpenSKPImporter",
        "OpenSKPTests",
        "ThirdParty",
    }
)

FAB_ALLOWED_EXACT_PATHS = frozenset(
    {
        "OpenSKP/OpenSKP.uplugin",
        "OpenSKP/Config/FilterPlugin.ini",
        "OpenSKP/Resources/Icon128.png",
    }
)

FAB_ALLOWED_SOURCE_SUBDIRS = frozenset(
    {
        "OpenSKPCore",
        "OpenSKPImporter",
        "ThirdParty",
    }
)

REQUIRED_MATERIAL_PATHS = frozenset(
    {
        "OpenSKP/Content/Materials/M_OpenSKP_Opaque.uasset",
        "OpenSKP/Content/Materials/M_OpenSKP_Opaque_TwoSided.uasset",
        "OpenSKP/Content/Materials/M_OpenSKP_Masked.uasset",
        "OpenSKP/Content/Materials/M_OpenSKP_Masked_TwoSided.uasset",
        "OpenSKP/Content/Materials/M_OpenSKP_Translucent.uasset",
        "OpenSKP/Content/Materials/M_OpenSKP_Translucent_TwoSided.uasset",
        "OpenSKP/Content/Materials/T_OpenSKP_White.uasset",
    }
)

REQUIRED_EXACT_PATHS = frozenset(
    {
        "OpenSKP/OpenSKP.uplugin",
        "OpenSKP/Config/FilterPlugin.ini",
        "OpenSKP/Resources/Icon128.png",
        "LICENSE",
        "README.md",
        "CHANGELOG.md",
        "docs/USER_GUIDE.md",
    }
) | REQUIRED_MATERIAL_PATHS

FAB_REQUIRED_EXACT_PATHS = frozenset(
    {
        "OpenSKP/OpenSKP.uplugin",
        "OpenSKP/Config/FilterPlugin.ini",
        "OpenSKP/Resources/Icon128.png",
        "OpenSKP/Source/ThirdParty/openskp/LICENSE",
        "OpenSKP/Source/ThirdParty/miniz/LICENSE",
    }
) | REQUIRED_MATERIAL_PATHS

FORBIDDEN_FOLDERS = frozenset(repo_checks.BUILD_FOLDERS)
FORBIDDEN_SUFFIXES = frozenset(repo_checks.BINARY_SUFFIXES)


def read_plugin_version(repo_root: Path = REPO_ROOT, git_ref: str = "HEAD") -> str:
    """Read VersionName from OpenSKP/OpenSKP.uplugin at git_ref."""
    res = subprocess.run(
        ["git", "show", f"{git_ref}:OpenSKP/OpenSKP.uplugin"],
        cwd=repo_root,
        capture_output=True,
        check=False,
    )
    if res.returncode != 0:
        err = res.stderr.decode("utf-8", errors="replace").strip()
        raise ValueError(f"Could not read OpenSKP/OpenSKP.uplugin at '{git_ref}': {err}")
    data = json.loads(res.stdout.decode("utf-8-sig"))
    version_name = str(data.get("VersionName", "")).strip()
    if not version_name:
        raise ValueError("OpenSKP/OpenSKP.uplugin has an empty VersionName.")
    return version_name


def default_zip_name(version_name: str, engine_version: str = DEFAULT_ENGINE_VERSION) -> str:
    return f"OpenSKP-{version_name}-UE{engine_version}.zip"


def default_fab_zip_name(version_name: str, engine_version: str = DEFAULT_ENGINE_VERSION) -> str:
    return f"OpenSKP-{version_name}-UE{engine_version}-Fab.zip"


def normalize_fab_engine_version(engine_version: str) -> str:
    """Convert '5.8' or '5.9' to Fab's X.Y.0 EngineVersion format (Fab 4.3.6.a)."""
    cleaned = engine_version.strip()
    parts = cleaned.split(".")
    if len(parts) == 2 and all(p.isdigit() for p in parts):
        return f"{parts[0]}.{parts[1]}.0"
    if len(parts) == 3 and all(p.isdigit() for p in parts):
        return cleaned
    raise ValueError(f"Invalid Unreal Engine version '{engine_version}' (expected e.g. '5.8' or '5.9').")


def _png_dimensions(raw: bytes) -> tuple[int, int] | None:
    if len(raw) < 24 or raw[:8] != PNG_SIGNATURE or raw[12:16] != b"IHDR":
        return None
    width, height = struct.unpack(">II", raw[16:24])
    return int(width), int(height)


def is_allowed_release_path(rel_posix: str) -> bool:
    """Return True iff rel_posix belongs to the docs/RELEASE.md section 3 allowlist."""
    if rel_posix in ALLOWED_EXACT_PATHS:
        return True
    parts = PurePosixPath(rel_posix).parts
    if (
        len(parts) == 4
        and parts[:3] == ("OpenSKP", "Content", "Materials")
        and parts[3].lower().endswith(".uasset")
    ):
        return True
    if (
        len(parts) >= 4
        and parts[:2] == ("OpenSKP", "Source")
        and parts[2] in ALLOWED_SOURCE_SUBDIRS
    ):
        return True
    return False


def is_allowed_fab_path(rel_posix: str) -> bool:
    """Return True iff rel_posix belongs to the Fab plugin package allowlist."""
    if rel_posix in FAB_ALLOWED_EXACT_PATHS:
        return True
    parts = PurePosixPath(rel_posix).parts
    if (
        len(parts) == 4
        and parts[:3] == ("OpenSKP", "Content", "Materials")
        and parts[3].lower().endswith(".uasset")
    ):
        return True
    if (
        len(parts) >= 4
        and parts[:2] == ("OpenSKP", "Source")
        and parts[2] in FAB_ALLOWED_SOURCE_SUBDIRS
    ):
        return True
    return False


def _validate_common_entries(
    entries: Mapping[str, bytes],
    *,
    allow_fn,
    allowlist_desc: str,
    required_paths: frozenset[str],
    required_source_subdirs: frozenset[str],
) -> list[str]:
    problems: list[str] = []
    seen_lower: dict[str, str] = {}
    present_source_subdirs: set[str] = set()

    for raw_path in sorted(entries.keys()):
        if "\\" in raw_path:
            problems.append(f"{raw_path}: archive path contains backslash")
            continue
        posix = PurePosixPath(raw_path)
        parts = posix.parts
        if posix.is_absolute() or ".." in parts or not parts:
            problems.append(f"{raw_path}: unsafe archive path")
            continue

        lower_key = raw_path.lower()
        if lower_key in seen_lower:
            problems.append(f"{raw_path}: case-insensitive duplicate of {seen_lower[lower_key]}")
        else:
            seen_lower[lower_key] = raw_path

        folder_hit = set(parts[:-1]) & FORBIDDEN_FOLDERS
        if folder_hit:
            problems.append(f"{raw_path}: forbidden build folder ({sorted(folder_hit)[0]})")
            continue

        suffix = posix.suffix.lower()
        if suffix in FORBIDDEN_SUFFIXES:
            problems.append(f"{raw_path}: forbidden compiled binary")
            continue

        if not allow_fn(raw_path):
            problems.append(f"{raw_path}: not in {allowlist_desc}")
            continue

        if len(parts) >= 4 and parts[:2] == ("OpenSKP", "Source"):
            present_source_subdirs.add(parts[2])

        leaked = repo_checks.find_embedded_local_paths(entries[raw_path])
        if leaked:
            problems.append(f"{raw_path}: contains personal/local path ({leaked[0][:80]})")

    for required in sorted(required_paths):
        if required not in entries:
            problems.append(f"{required}: missing required release file")

    for subdir in sorted(required_source_subdirs):
        if subdir not in present_source_subdirs:
            problems.append(f"OpenSKP/Source/{subdir}/: missing required source directory")

    return problems


def validate_archive_entries(entries: Mapping[str, bytes]) -> list[str]:
    """Validate normalized archive entries against docs/RELEASE.md section 3 and privacy rules."""
    return _validate_common_entries(
        entries,
        allow_fn=is_allowed_release_path,
        allowlist_desc="docs/RELEASE.md section 3 release allowlist",
        required_paths=REQUIRED_EXACT_PATHS,
        required_source_subdirs=ALLOWED_SOURCE_SUBDIRS,
    )


def validate_fab_entries(
    entries: Mapping[str, bytes],
    *,
    expected_engine_version: str | None = None,
) -> list[str]:
    """Validate Fab package entries against Fab technical requirements (4.2.2, 4.3.6, 4.3.7.3)."""
    problems = _validate_common_entries(
        entries,
        allow_fn=is_allowed_fab_path,
        allowlist_desc="Fab plugin package allowlist",
        required_paths=FAB_REQUIRED_EXACT_PATHS,
        required_source_subdirs=FAB_ALLOWED_SOURCE_SUBDIRS,
    )

    for rel_path, raw in sorted(entries.items()):
        if len(rel_path) > FAB_MAX_PATH_LENGTH:
            problems.append(
                f"{rel_path}: path length {len(rel_path)} exceeds Fab {FAB_MAX_PATH_LENGTH}-char limit (4.3.7.3.c)"
            )
        parts = PurePosixPath(rel_path).parts
        if (
            len(parts) >= 4
            and parts[:2] == ("OpenSKP", "Source")
            and parts[2] in ("OpenSKPCore", "OpenSKPImporter")
            and PurePosixPath(rel_path).suffix.lower() in repo_checks.COPYRIGHT_SUFFIXES
        ):
            lines = raw.decode("utf-8-sig", errors="replace").splitlines()
            first = lines[0].strip() if lines else ""
            if first != repo_checks.COPYRIGHT_HEADER:
                problems.append(
                    f"{rel_path}: missing required Fab copyright header on line 1 (4.3.6.1.b)"
                )

    icon_bytes = entries.get("OpenSKP/Resources/Icon128.png")
    if icon_bytes is not None:
        dims = _png_dimensions(icon_bytes)
        if dims != (128, 128):
            problems.append(
                f"OpenSKP/Resources/Icon128.png: expected 128x128 PNG icon, got {dims}"
            )

    uplugin_bytes = entries.get("OpenSKP/OpenSKP.uplugin")
    if uplugin_bytes is not None:
        try:
            uplugin = json.loads(uplugin_bytes.decode("utf-8-sig"))
        except json.JSONDecodeError as exc:
            problems.append(f"OpenSKP/OpenSKP.uplugin: invalid JSON ({exc})")
        else:
            eng_ver = str(uplugin.get("EngineVersion", "")).strip()
            if not eng_ver:
                problems.append("OpenSKP/OpenSKP.uplugin: missing EngineVersion for Fab (4.3.6.a)")
            elif expected_engine_version is not None:
                want = normalize_fab_engine_version(expected_engine_version)
                if eng_ver != want:
                    problems.append(
                        f"OpenSKP/OpenSKP.uplugin: EngineVersion is '{eng_ver}', expected '{want}'"
                    )
            if "FabURL" not in uplugin:
                problems.append("OpenSKP/OpenSKP.uplugin: missing FabURL key (4.3.6.c)")
            if not str(uplugin.get("SupportURL", "")).strip():
                problems.append("OpenSKP/OpenSKP.uplugin: missing SupportURL")

            modules = uplugin.get("Modules", [])
            if not isinstance(modules, list) or not modules:
                problems.append("OpenSKP/OpenSKP.uplugin: Modules list is empty")
            else:
                mod_names = [m.get("Name") for m in modules if isinstance(m, dict)]
                if "OpenSKPTests" in mod_names:
                    problems.append(
                        "OpenSKP/OpenSKP.uplugin: OpenSKPTests module must be excluded from Fab package"
                    )
                for mod in modules:
                    if not isinstance(mod, dict):
                        continue
                    allow_list = mod.get("PlatformAllowList")
                    if not isinstance(allow_list, list) or not allow_list:
                        problems.append(
                            f"OpenSKP/OpenSKP.uplugin: module '{mod.get('Name', '?')}' "
                            f"missing PlatformAllowList (4.3.6.b)"
                        )

    return problems


def prepare_fab_entries(
    entries: Mapping[str, bytes],
    modes: Mapping[str, int],
    *,
    engine_version: str,
    fab_url: str | None = None,
) -> tuple[dict[str, bytes], dict[str, int]]:
    """Transform clean git-archive entries into a version-pinned Fab plugin entry map."""
    fab_engine_version = normalize_fab_engine_version(engine_version)
    fab_entries: dict[str, bytes] = {}
    fab_modes: dict[str, int] = {}

    for rel_path, content in entries.items():
        if not is_allowed_fab_path(rel_path):
            continue
        fab_entries[rel_path] = content
        fab_modes[rel_path] = modes.get(rel_path, 0o644) or 0o644

    raw_uplugin = fab_entries.get("OpenSKP/OpenSKP.uplugin")
    if raw_uplugin is not None:
        data = json.loads(raw_uplugin.decode("utf-8-sig"))
        updated: dict[str, object] = {}
        inserted_engine_ver = False
        for key, value in data.items():
            if key == "EngineVersion":
                updated[key] = fab_engine_version
                inserted_engine_ver = True
                continue
            updated[key] = value
            if key == "VersionName" and not inserted_engine_ver:
                updated["EngineVersion"] = fab_engine_version
                inserted_engine_ver = True
        if not inserted_engine_ver:
            updated["EngineVersion"] = fab_engine_version

        if fab_url is not None:
            updated["FabURL"] = fab_url
        elif "FabURL" not in updated:
            updated["FabURL"] = ""

        if isinstance(updated.get("Modules"), list):
            updated["Modules"] = [
                m for m in updated["Modules"]
                if not (isinstance(m, dict) and m.get("Name") == "OpenSKPTests")
            ]

        fab_entries["OpenSKP/OpenSKP.uplugin"] = (
            json.dumps(updated, indent="\t", ensure_ascii=False) + "\n"
        ).encode("utf-8")

    return fab_entries, fab_modes


def export_git_archive_entries(
    repo_root: Path = REPO_ROOT,
    git_ref: str = "HEAD",
) -> tuple[dict[str, bytes], dict[str, int]]:
    """Run git archive for the allowlisted paths and return (path -> bytes, path -> mode)."""
    res = subprocess.run(
        ["git", "archive", "--format=tar", git_ref, "--", *ARCHIVE_GIT_PATHS],
        cwd=repo_root,
        capture_output=True,
        check=False,
    )
    if res.returncode != 0:
        err = res.stderr.decode("utf-8", errors="replace").strip()
        raise ValueError(f"git archive failed for '{git_ref}': {err}")

    entries: dict[str, bytes] = {}
    modes: dict[str, int] = {}
    with tarfile.open(fileobj=io.BytesIO(res.stdout), mode="r:") as tf:
        for member in tf.getmembers():
            if not member.isfile():
                continue
            rel_path = member.name.lstrip("./")
            extracted = tf.extractfile(member)
            if extracted is None:
                continue
            entries[rel_path] = extracted.read()
            modes[rel_path] = member.mode & 0o777
    return entries, modes


def _read_zip_entries(zip_path: Path) -> tuple[dict[str, bytes] | None, list[str]]:
    if not zip_path.is_file():
        return None, [f"{zip_path}: archive file does not exist"]
    entries: dict[str, bytes] = {}
    with zipfile.ZipFile(zip_path, mode="r") as zf:
        for info in zf.infolist():
            if info.is_dir():
                continue
            entries[info.filename] = zf.read(info.filename)
    return entries, []


def verify_release_zip(zip_path: Path) -> list[str]:
    """Read an existing GitHub release zip and validate every entry inside it."""
    entries, errs = _read_zip_entries(zip_path)
    if errs or entries is None:
        return errs
    return validate_archive_entries(entries)


def verify_fab_zip(zip_path: Path, *, expected_engine_version: str | None = None) -> list[str]:
    """Read an existing Fab package zip and validate every Fab requirement."""
    entries, errs = _read_zip_entries(zip_path)
    if errs or entries is None:
        return errs
    return validate_fab_entries(entries, expected_engine_version=expected_engine_version)


def _write_deterministic_zip(
    output_path: Path,
    entries: Mapping[str, bytes],
    modes: Mapping[str, int],
    verify_fn,
) -> tuple[Path, int]:
    output_path.parent.mkdir(parents=True, exist_ok=True)
    tmp_path = output_path.with_name(output_path.name + ".tmp")
    if tmp_path.exists():
        tmp_path.unlink()

    try:
        with zipfile.ZipFile(tmp_path, mode="w", compression=zipfile.ZIP_DEFLATED) as zf:
            for rel_path in sorted(entries.keys()):
                info = zipfile.ZipInfo(filename=rel_path, date_time=(2026, 1, 1, 0, 0, 0))
                info.compress_type = zipfile.ZIP_DEFLATED
                mode = modes.get(rel_path, 0o644) or 0o644
                info.external_attr = (mode & 0o777) << 16
                zf.writestr(info, entries[rel_path])

        verify_problems = verify_fn(tmp_path)
        if verify_problems:
            raise ValueError("\n".join(verify_problems))

        tmp_path.replace(output_path)
    except Exception:
        if tmp_path.exists():
            tmp_path.unlink()
        raise

    return output_path, len(entries)


def build_release_zip(
    output_path: Path,
    *,
    repo_root: Path = REPO_ROOT,
    git_ref: str = "HEAD",
) -> tuple[Path, int]:
    """Create a validated GitHub source release zip from git archive."""
    entries, modes = export_git_archive_entries(repo_root=repo_root, git_ref=git_ref)
    problems = validate_archive_entries(entries)
    if problems:
        raise ValueError("\n".join(problems))
    return _write_deterministic_zip(output_path, entries, modes, verify_release_zip)


def build_fab_package(
    output_zip: Path,
    *,
    engine_version: str,
    fab_folder_root: Path | None = None,
    fab_url: str | None = None,
    repo_root: Path = REPO_ROOT,
    git_ref: str = "HEAD",
) -> tuple[Path, Path | None, int]:
    """Create a validated Fab zip and (optionally) unpacked OpenSKP/ folder for RunUAT BuildPlugin."""
    raw_entries, raw_modes = export_git_archive_entries(repo_root=repo_root, git_ref=git_ref)
    fab_entries, fab_modes = prepare_fab_entries(
        raw_entries,
        raw_modes,
        engine_version=engine_version,
        fab_url=fab_url,
    )
    problems = validate_fab_entries(fab_entries, expected_engine_version=engine_version)
    if problems:
        raise ValueError("\n".join(problems))

    created_zip, count = _write_deterministic_zip(
        output_zip,
        fab_entries,
        fab_modes,
        lambda zp: verify_fab_zip(zp, expected_engine_version=engine_version),
    )

    plugin_dir: Path | None = None
    if fab_folder_root is not None:
        plugin_dir = fab_folder_root / "OpenSKP"
        if plugin_dir.exists():
            shutil.rmtree(plugin_dir)
        fab_folder_root.mkdir(parents=True, exist_ok=True)
        # Keep staged Fab plugin copies out of UnrealBuildTool's recursive scan when
        # tools/run_unreal_tests.py mounts the repo root in AdditionalPluginDirectories.
        (fab_folder_root / ".ubtignore").write_text(
            "Staged Fab plugin folder; ignored by UnrealBuildTool.\n",
            encoding="utf-8",
        )
        for rel_path, content in sorted(fab_entries.items()):
            dst = fab_folder_root / PurePosixPath(rel_path)
            dst.parent.mkdir(parents=True, exist_ok=True)
            dst.write_bytes(content)

    return created_zip, plugin_dir, count


def main(argv: Sequence[str] | None = None) -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument(
        "--repo-root",
        default=str(REPO_ROOT),
        help="Git repository root (default: repository containing this script)",
    )
    parser.add_argument(
        "--ref",
        default="HEAD",
        help="Git ref to archive (default: HEAD)",
    )
    parser.add_argument(
        "--engine-version",
        help="Build one release zip labelled for a single Unreal Engine minor version (e.g. 5.8 or 5.9)",
    )
    parser.add_argument(
        "--engine-versions",
        nargs="+",
        help="Build one release zip per listed Unreal Engine minor version (default: 5.8 5.9)",
    )
    parser.add_argument(
        "--output",
        help="Destination zip path for a single zip",
    )
    parser.add_argument(
        "--fab",
        action="store_true",
        help="Build Fab-ready plugin folder(s) and zip(s) (sets EngineVersion, excludes OpenSKPTests)",
    )
    parser.add_argument(
        "--fab-dir",
        help="Parent folder where the unpacked OpenSKP/ Fab plugin folder is written (default: build/fab/UE<ver>)",
    )
    parser.add_argument(
        "--fab-url",
        help="Optional FabURL value to embed in OpenSKP.uplugin when building with --fab",
    )
    parser.add_argument(
        "--verify",
        help="Validate an existing GitHub release zip instead of building one",
    )
    parser.add_argument(
        "--verify-fab",
        help="Validate an existing Fab package zip instead of building one",
    )
    args = parser.parse_args(argv)

    if args.verify:
        problems = verify_release_zip(Path(args.verify))
        for problem in problems:
            print(f"FAIL  {problem}", file=sys.stderr)
        if problems:
            return 1
        print(f"ok    {args.verify}")
        return 0

    if args.verify_fab:
        problems = verify_fab_zip(Path(args.verify_fab), expected_engine_version=args.engine_version)
        for problem in problems:
            print(f"FAIL  {problem}", file=sys.stderr)
        if problems:
            return 1
        print(f"ok    {args.verify_fab}")
        return 0

    if args.engine_version and args.engine_versions:
        print("FAIL  Pass either --engine-version or --engine-versions, not both.", file=sys.stderr)
        return 1

    repo_root = Path(args.repo_root).resolve()
    try:
        if args.engine_versions:
            versions = tuple(args.engine_versions)
        elif args.engine_version:
            versions = (args.engine_version,)
        else:
            versions = SUPPORTED_ENGINE_VERSIONS

        if args.fab:
            if args.output and len(versions) > 1:
                raise ValueError("--output can only be used when building a single Fab zip.")
            if args.fab_dir and len(versions) > 1:
                raise ValueError("--fab-dir can only be used when building a single Fab version.")
            version_name = read_plugin_version(repo_root=repo_root, git_ref=args.ref)
            if not args.fab_dir:
                default_fab_base = repo_root / "build" / "fab"
                default_fab_base.mkdir(parents=True, exist_ok=True)
                (default_fab_base / ".ubtignore").write_text(
                    "Staged Fab plugin folders; ignored by UnrealBuildTool.\n",
                    encoding="utf-8",
                )
            for ver in versions:
                out_zip = (
                    Path(args.output).resolve()
                    if args.output
                    else repo_root / "build" / default_fab_zip_name(version_name, ver)
                )
                fab_root = (
                    Path(args.fab_dir).resolve()
                    if args.fab_dir
                    else repo_root / "build" / "fab" / f"UE{ver}"
                )
                created_zip, plugin_dir, file_count = build_fab_package(
                    out_zip,
                    engine_version=ver,
                    fab_folder_root=fab_root,
                    fab_url=args.fab_url,
                    repo_root=repo_root,
                    git_ref=args.ref,
                )
                size_kb = created_zip.stat().st_size / 1024.0
                print(
                    f"ok    created {created_zip} ({file_count} files, {size_kb:.1f} KB) "
                    f"and {plugin_dir}"
                )
            return 0

        if args.output:
            if len(versions) > 1 and args.engine_versions:
                raise ValueError("--output can only be used when building a single release zip.")
            targets = [Path(args.output).resolve()]
        else:
            version_name = read_plugin_version(repo_root=repo_root, git_ref=args.ref)
            targets = [repo_root / "build" / default_zip_name(version_name, ver) for ver in versions]

        for output_path in targets:
            created_path, file_count = build_release_zip(
                output_path,
                repo_root=repo_root,
                git_ref=args.ref,
            )
            size_kb = created_path.stat().st_size / 1024.0
            print(f"ok    created {created_path} ({file_count} files, {size_kb:.1f} KB)")
    except ValueError as exc:
        for line in str(exc).splitlines():
            print(f"FAIL  {line}", file=sys.stderr)
        return 1

    return 0


if __name__ == "__main__":
    sys.exit(main())
