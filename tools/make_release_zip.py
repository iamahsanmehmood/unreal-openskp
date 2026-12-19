"""Build and validate the clean source plugin release zip from git archive.

Usage:
    python tools/make_release_zip.py
    python tools/make_release_zip.py --engine-version 5.9
    python tools/make_release_zip.py --engine-versions 5.8 5.9
    python tools/make_release_zip.py --ref HEAD --output build/OpenSKP-0.1.0-UE5.8.zip
    python tools/make_release_zip.py --verify build/OpenSKP-0.1.0-UE5.8.zip

Includes only the files listed in docs/RELEASE.md section 3 and fails if any
build output directory (Binaries/, Intermediate/, Saved/, DerivedDataCache/),
compiled binary, unexpected file, or embedded personal/local path is present.
"""
from __future__ import annotations

import argparse
import io
import json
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

ARCHIVE_GIT_PATHS = (
    "OpenSKP/OpenSKP.uplugin",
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

REQUIRED_EXACT_PATHS = frozenset(
    {
        "OpenSKP/OpenSKP.uplugin",
        "OpenSKP/Content/Materials/M_OpenSKP_Opaque.uasset",
        "OpenSKP/Content/Materials/M_OpenSKP_Opaque_TwoSided.uasset",
        "OpenSKP/Content/Materials/M_OpenSKP_Masked.uasset",
        "OpenSKP/Content/Materials/M_OpenSKP_Masked_TwoSided.uasset",
        "OpenSKP/Content/Materials/M_OpenSKP_Translucent.uasset",
        "OpenSKP/Content/Materials/M_OpenSKP_Translucent_TwoSided.uasset",
        "OpenSKP/Content/Materials/T_OpenSKP_White.uasset",
        "LICENSE",
        "README.md",
        "CHANGELOG.md",
        "docs/USER_GUIDE.md",
    }
)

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


def validate_archive_entries(entries: Mapping[str, bytes]) -> list[str]:
    """Validate normalized archive entries against docs/RELEASE.md section 3 and privacy rules."""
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

        if not is_allowed_release_path(raw_path):
            problems.append(f"{raw_path}: not in docs/RELEASE.md section 3 release allowlist")
            continue

        if len(parts) >= 4 and parts[:2] == ("OpenSKP", "Source"):
            present_source_subdirs.add(parts[2])

        leaked = repo_checks.find_embedded_local_paths(entries[raw_path])
        if leaked:
            problems.append(f"{raw_path}: contains personal/local path ({leaked[0][:80]})")

    for required in sorted(REQUIRED_EXACT_PATHS):
        if required not in entries:
            problems.append(f"{required}: missing required release file")

    for subdir in sorted(ALLOWED_SOURCE_SUBDIRS):
        if subdir not in present_source_subdirs:
            problems.append(f"OpenSKP/Source/{subdir}/: missing required source directory")

    return problems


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


def verify_release_zip(zip_path: Path) -> list[str]:
    """Read an existing release zip and validate every entry inside it."""
    if not zip_path.is_file():
        return [f"{zip_path}: archive file does not exist"]
    entries: dict[str, bytes] = {}
    with zipfile.ZipFile(zip_path, mode="r") as zf:
        for info in zf.infolist():
            if info.is_dir():
                continue
            entries[info.filename] = zf.read(info.filename)
    return validate_archive_entries(entries)


def build_release_zip(
    output_path: Path,
    *,
    repo_root: Path = REPO_ROOT,
    git_ref: str = "HEAD",
) -> tuple[Path, int]:
    """Create a validated release zip from git archive; raise ValueError on any check failure."""
    entries, modes = export_git_archive_entries(repo_root=repo_root, git_ref=git_ref)
    problems = validate_archive_entries(entries)
    if problems:
        raise ValueError("\n".join(problems))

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

        verify_problems = verify_release_zip(tmp_path)
        if verify_problems:
            raise ValueError("\n".join(verify_problems))

        tmp_path.replace(output_path)
    except Exception:
        if tmp_path.exists():
            tmp_path.unlink()
        raise

    return output_path, len(entries)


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
        help="Destination zip path for a single zip (default: build/OpenSKP-<VersionName>-UE<engine>.zip)",
    )
    parser.add_argument(
        "--verify",
        help="Validate an existing release zip instead of building one",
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

    if args.engine_version and args.engine_versions:
        print("FAIL  Pass either --engine-version or --engine-versions, not both.", file=sys.stderr)
        return 1

    repo_root = Path(args.repo_root).resolve()
    try:
        if args.output:
            if args.engine_versions and len(args.engine_versions) > 1:
                raise ValueError("--output can only be used when building a single release zip.")
            targets = [Path(args.output).resolve()]
        else:
            version_name = read_plugin_version(repo_root=repo_root, git_ref=args.ref)
            if args.engine_versions:
                versions = tuple(args.engine_versions)
            elif args.engine_version:
                versions = (args.engine_version,)
            else:
                versions = SUPPORTED_ENGINE_VERSIONS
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
