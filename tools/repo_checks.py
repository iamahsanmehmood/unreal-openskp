"""The small checks GitHub runs on every PR. Run them yourself the same way:

    python tools/repo_checks.py files
    python tools/repo_checks.py includes
    python tools/repo_checks.py copyright
    python tools/repo_checks.py expected        (needs: pip install openskp==1.10.0)
    python tools/repo_checks.py report pr_body.md

files      no engine files, build output, large binaries, or local paths in .uasset files
includes   every #include "..." under OpenSKP/Source and core-tests matches exact file letter case
copyright  every plugin-owned source/header/Build.cs file starts with the copyright header
expected   tests/expected/*.json still match what tools/make_expected.py produces
report     the PR description has a filled-in test report (docs/TESTING.md)

Exit code 0 when the check passes, 1 when it fails.
"""
import json
import os
import re
import subprocess
import sys
import tempfile
from pathlib import Path, PurePosixPath

ROOT = Path(__file__).resolve().parent.parent

BUILD_FOLDERS = {"Binaries", "Intermediate", "Saved", "DerivedDataCache"}
BINARY_SUFFIXES = {".dll", ".lib", ".pdb", ".exe", ".so", ".dylib", ".a", ".obj", ".o", ".pch"}
# Unreal assets are allowed only as the plugin's own content (parent materials).
ASSET_SUFFIXES = {".uasset", ".umap"}
ASSET_HOME = ("OpenSKP", "Content")
SOURCE_SUFFIXES = {".h", ".hpp", ".c", ".cpp", ".inl"}
COPYRIGHT_SUFFIXES = SOURCE_SUFFIXES | {".cs"}
COPYRIGHT_HEADER = "// Copyright (c) 2026 Noor Ali and Ahsan Mehmood (OpenSKP). MIT License."
SIZE_LIMIT = 2 * 1024 * 1024
MODEL_SIZE_LIMIT = 5 * 1024 * 1024
SKIP_WHEN_WALKING = {".git", "__pycache__", ".venv", "build"} | BUILD_FOLDERS

# Upstream OpenSKP translation units/headers intentionally excluded from the plugin build
# so TinyGLTF, nlohmann/json, FlatBuffers, and Emscripten are not needed (SPEC section 13).
EXCLUDED_THIRDPARTY_PATHS = {
    ("OpenSKP", "Source", "ThirdParty", "openskp", "src", "glb.cpp"),
    ("OpenSKP", "Source", "ThirdParty", "openskp", "src", "instanced_glb.cpp"),
    ("OpenSKP", "Source", "ThirdParty", "openskp", "src", "fragments_export.cpp"),
    ("OpenSKP", "Source", "ThirdParty", "openskp", "src", "wasm_api.cpp"),
    ("OpenSKP", "Source", "ThirdParty", "openskp", "include", "openskp", "_fragments_fb", "index_generated.h"),
}

QUOTED_INCLUDE_RE = re.compile(r'^\s*#\s*include\s*"([^"]+)"')

LOCAL_PATH_PATTERNS = (
    re.compile(rb"(?<![A-Za-z0-9])[A-Za-z]:[/\\](?![/\\])[A-Za-z0-9._ -]+[/\\][ -~]{2,}"),
    re.compile(rb"/(?:Users|home)/[A-Za-z0-9._-]+/[ -~]{2,}"),
)


def find_embedded_local_paths(raw_bytes: bytes) -> list[str]:
    """Detect Windows drive-letter or /Users/ /home/ paths serialized into Unreal assets."""
    # Also collapse UTF-16LE ASCII runs (byte, 0x00, byte, 0x00, ...) so wide FStrings are caught.
    utf16_ascii = re.sub(rb"([ -~])\x00", rb"\1", raw_bytes)
    hits: list[str] = []
    for buf in (raw_bytes, utf16_ascii):
        for pattern in LOCAL_PATH_PATTERNS:
            for match in pattern.finditer(buf):
                text = match.group(0).decode("ascii", errors="replace")
                if text not in hits:
                    hits.append(text)
    return hits


def repo_files():
    """Files git tracks or would add; every file when this is not a git checkout yet."""
    try:
        out = subprocess.run(
            ["git", "ls-files", "--cached", "--others", "--exclude-standard", "-z"],
            cwd=ROOT, capture_output=True, check=True,
        ).stdout.decode("utf-8")
        return [ROOT / name for name in out.split("\0") if name]
    except (OSError, subprocess.CalledProcessError):
        return [p for p in ROOT.rglob("*")
                if p.is_file() and not (set(p.relative_to(ROOT).parts) & SKIP_WHEN_WALKING)]


def check_files():
    problems = []
    for path in repo_files():
        if not path.is_file():
            continue
        rel = path.relative_to(ROOT)
        parts = rel.parts
        suffix = path.suffix.lower()
        if set(parts[:-1]) & BUILD_FOLDERS:
            problems.append(f"{rel}: build output folder")
        elif suffix in BINARY_SUFFIXES:
            problems.append(f"{rel}: compiled binary")
        elif suffix in ASSET_SUFFIXES and parts[:2] != ASSET_HOME:
            problems.append(f"{rel}: Unreal asset outside OpenSKP/Content")
        elif suffix in ASSET_SUFFIXES:
            leaked_paths = find_embedded_local_paths(path.read_bytes())
            if leaked_paths:
                problems.append(f"{rel}: Unreal asset contains embedded local path ({leaked_paths[0][:80]})")
        limit = MODEL_SIZE_LIMIT if parts[:2] == ("tests", "models") else SIZE_LIMIT
        if path.stat().st_size > limit:
            problems.append(f"{rel}: {path.stat().st_size // 1024} KB, over the {limit // 1024} KB limit")
    return problems


def _repo_include_roots(root: Path) -> list[Path]:
    candidates = [
        root / "OpenSKP" / "Source" / "OpenSKPCore" / "Public",
        root / "OpenSKP" / "Source" / "OpenSKPCore" / "Private",
        root / "OpenSKP" / "Source" / "OpenSKPCore" / "Private" / "ThirdPartyGenerated",
        root / "OpenSKP" / "Source" / "OpenSKPImporter" / "Public",
        root / "OpenSKP" / "Source" / "OpenSKPImporter" / "Private",
        root / "OpenSKP" / "Source" / "OpenSKPTests" / "Public",
        root / "OpenSKP" / "Source" / "OpenSKPTests" / "Private",
        root / "OpenSKP" / "Source" / "ThirdParty" / "openskp" / "include",
        root / "OpenSKP" / "Source" / "ThirdParty" / "openskp" / "src",
        root / "OpenSKP" / "Source" / "ThirdParty" / "miniz",
        root / "OpenSKP" / "Source" / "ThirdParty" / "openskp" / "third_party" / "stb",
        root / "core-tests",
        root / "core-tests" / "third_party",
    ]
    return [d for d in candidates if d.is_dir()]


def _resolve_case_checked(
    base_dir: Path,
    include_path: str,
    dir_cache: dict[Path, list[str]],
) -> tuple[Path | None, tuple[str, str] | None]:
    """Resolve include_path under base_dir checking exact on-disk entry spelling.

    Returns (exact_file, mismatch_pair) where mismatch_pair is (wanted_part, disk_part)
    when the target file exists on disk with different letter case.
    """
    cur = base_dir.resolve()
    first_mismatch: tuple[str, str] | None = None

    for part in PurePosixPath(include_path).parts:
        if part in ("", "."):
            continue
        if part == "..":
            cur = cur.parent
            continue
        if not cur.is_dir():
            return None, None
        entries = dir_cache.get(cur)
        if entries is None:
            try:
                entries = os.listdir(cur)
            except OSError:
                return None, None
            dir_cache[cur] = entries

        if part in entries:
            cur = cur / part
        else:
            ci_matches = [e for e in entries if e.lower() == part.lower()]
            if not ci_matches:
                return None, None
            disk_entry = ci_matches[0]
            if first_mismatch is None:
                first_mismatch = (part, disk_entry)
            cur = cur / disk_entry

    if not cur.is_file():
        return None, None
    if first_mismatch is not None:
        return None, first_mismatch
    return cur, None


def check_includes() -> list[str]:
    """Verify every #include "..." under OpenSKP/Source and core-tests matches exact file letter case."""
    problems: list[str] = []
    inc_roots = _repo_include_roots(ROOT)
    dir_cache: dict[Path, list[str]] = {}

    for path in sorted(repo_files()):
        if not path.is_file() or path.suffix.lower() not in SOURCE_SUFFIXES:
            continue
        rel = path.relative_to(ROOT)
        parts = rel.parts
        in_plugin_source = len(parts) >= 2 and parts[:2] == ("OpenSKP", "Source")
        in_core_tests = len(parts) >= 1 and parts[0] == "core-tests"
        if not (in_plugin_source or in_core_tests):
            continue
        if any(p.startswith("build") for p in parts) or (set(parts[:-1]) & BUILD_FOLDERS):
            continue

        is_unreal_module = len(parts) >= 3 and parts[:2] == ("OpenSKP", "Source") and parts[2] in {
            "OpenSKPImporter",
            "OpenSKPTests",
        }
        is_excluded_thirdparty = parts in EXCLUDED_THIRDPARTY_PATHS

        search_bases = [path.parent]
        for inc_root in inc_roots:
            if inc_root not in search_bases:
                search_bases.append(inc_root)

        lines = path.read_text(encoding="utf-8", errors="replace").splitlines()
        for lineno, line in enumerate(lines, 1):
            match = QUOTED_INCLUDE_RE.match(line)
            if not match:
                continue
            inc = match.group(1)
            if "\\" in inc:
                problems.append(f'{rel}:{lineno}: #include "{inc}" uses a backslash; use "/"')
                continue

            exact_hit: Path | None = None
            case_mismatch: tuple[str, str] | None = None
            for base in search_bases:
                hit, mismatch = _resolve_case_checked(base, inc, dir_cache)
                if hit is not None:
                    exact_hit = hit
                    break
                if mismatch is not None and case_mismatch is None:
                    case_mismatch = mismatch

            if exact_hit is not None:
                continue

            if case_mismatch is not None:
                wanted, on_disk = case_mismatch
                problems.append(
                    f'{rel}:{lineno}: #include "{inc}" has wrong letter case '
                    f'("{wanted}" vs "{on_disk}" on disk)'
                )
                continue

            # In Unreal modules, "<Header>.generated.h" is produced by UnrealHeaderTool from "<Header>.h".
            if is_unreal_module and inc.endswith(".generated.h") and "/" not in inc:
                source_header = inc[: -len(".generated.h")] + ".h"
                module_dir = ROOT / "OpenSKP" / "Source" / parts[2]
                gen_bases = [
                    path.parent,
                    module_dir / "Public",
                    module_dir / "Private",
                ]
                gen_hit: Path | None = None
                gen_mismatch: tuple[str, str] | None = None
                for base in gen_bases:
                    if not base.is_dir():
                        continue
                    hit, mismatch = _resolve_case_checked(base, source_header, dir_cache)
                    if hit is not None:
                        gen_hit = hit
                        break
                    if mismatch is not None and gen_mismatch is None:
                        gen_mismatch = mismatch
                if gen_hit is not None:
                    continue
                if gen_mismatch is not None:
                    wanted, on_disk = gen_mismatch
                    problems.append(
                        f'{rel}:{lineno}: #include "{inc}" has wrong letter case '
                        f'("{wanted}" vs "{on_disk}" on disk)'
                    )
                    continue
                problems.append(
                    f'{rel}:{lineno}: #include "{inc}" has no matching "{source_header}" in {parts[2]}'
                )
                continue

            if is_excluded_thirdparty:
                continue

            # Engine-free modules (OpenSKPCore, core-tests, ThirdParty) must resolve every #include "..."
            # inside the repository. Unreal modules may also include engine headers outside the repo,
            # except for relative includes or OpenSKP* headers which must exist in the repository.
            must_exist_in_repo = (
                not is_unreal_module
                or inc.startswith(".")
                or inc.lower().startswith("openskp")
            )
            if must_exist_in_repo:
                problems.append(f'{rel}:{lineno}: #include "{inc}" does not match any file in the repository')

    return problems


def check_copyright() -> list[str]:
    """Verify every plugin-owned source, header, and Build.cs file starts with the copyright header."""
    problems: list[str] = []
    for path in sorted(repo_files()):
        if not path.is_file() or path.suffix.lower() not in COPYRIGHT_SUFFIXES:
            continue
        rel = path.relative_to(ROOT)
        parts = rel.parts
        in_plugin_source = len(parts) >= 3 and parts[:2] == ("OpenSKP", "Source")
        in_core_tests = len(parts) >= 2 and parts[0] == "core-tests"
        if not (in_plugin_source or in_core_tests):
            continue
        if any(p.startswith("build") for p in parts) or (set(parts[:-1]) & BUILD_FOLDERS):
            continue
        # Never touch upstream ThirdParty or core-tests/third_party files (D-05).
        if in_plugin_source and parts[2] == "ThirdParty":
            continue
        if in_core_tests and parts[1] == "third_party":
            continue

        lines = path.read_text(encoding="utf-8-sig", errors="replace").splitlines()
        first_line = lines[0].strip() if lines else ""
        if first_line != COPYRIGHT_HEADER:
            problems.append(
                f"{rel}: missing required copyright header on line 1 "
                f"(expected '{COPYRIGHT_HEADER}')"
            )
    return problems


def check_expected():
    problems = []
    models = sorted((ROOT / "tests" / "models").glob("*.skp"))
    if not models:
        problems.append("tests/models has no .skp files")
    for model in models:
        expected = ROOT / "tests" / "expected" / (model.stem + ".json")
        if not expected.exists():
            problems.append(f"{expected.relative_to(ROOT)}: missing for {model.name}")
            continue
        with tempfile.TemporaryDirectory() as tmp:
            fresh = Path(tmp) / expected.name
            run = subprocess.run(
                [sys.executable, str(ROOT / "tools" / "make_expected.py"), str(model), str(fresh)],
                capture_output=True, text=True,
            )
            if run.returncode != 0 or not fresh.exists():
                problems.append(f"{model.name}: make_expected.py failed: {run.stderr.strip()[-300:]}")
                continue
            if json.loads(fresh.read_text(encoding="utf-8")) != json.loads(expected.read_text(encoding="utf-8")):
                problems.append(f"{expected.relative_to(ROOT)}: differs from what make_expected.py "
                                f"produces for {model.name}")
    for expected in sorted((ROOT / "tests" / "expected").glob("*.json")):
        if not (ROOT / "tests" / "models" / (expected.stem + ".skp")).exists():
            problems.append(f"{expected.relative_to(ROOT)}: no model with that name")
    return problems


def _section(body, heading):
    """Text under a heading, up to the next heading of the same or a higher level."""
    match = re.search(rf"^(#+)\s*{re.escape(heading)}\s*$", body, re.MULTILINE | re.IGNORECASE)
    if not match:
        return None
    level = len(match.group(1))
    rest = body[match.end():]
    end = re.search(rf"^#{{1,{level}}}\s", rest, re.MULTILINE)
    return rest[:end.start()] if end else rest


def _filled(text, label):
    """The value written after 'label:' on its line, or ''."""
    match = re.search(rf"^[-*\s]*{re.escape(label)}\s*:(.*)$", text, re.MULTILINE | re.IGNORECASE)
    return match.group(1).strip() if match else ""


def check_report(body):
    body = re.sub(r"<!--.*?-->", "", body, flags=re.DOTALL).replace("\r\n", "\n")
    report = _section(body, "Test report")
    if report is None:
        return ['the PR description has no "## Test report" section (docs/TESTING.md)']
    if re.search(r"^\s*documents only\.?\s*$", report, re.MULTILINE | re.IGNORECASE):
        return []
    problems = []
    for label in ("Commit tested", "Unreal version", "OS and compiler"):
        if not _filled(report, label):
            problems.append(f'test report: "{label}" is empty')
    for level in ("Level 1: core tests", "Level 2: Unreal tests"):
        part = _section(report, level)
        result = _filled(part, "Result") if part is not None else ""
        if not result or "__" in result:
            problems.append(f'test report: "{level}" has no result (write the numbers, or "not run" and why)')
    gaps = _section(report, "Not tested, and known problems")
    if gaps is None or not re.sub(r"[-*\s]", "", gaps):
        problems.append('test report: "Not tested, and known problems" is empty (write "nothing" if so)')
    return problems


def main(argv):
    if len(argv) >= 2 and argv[1] == "files":
        problems = check_files()
    elif len(argv) >= 2 and argv[1] == "includes":
        problems = check_includes()
    elif len(argv) >= 2 and argv[1] == "copyright":
        problems = check_copyright()
    elif len(argv) >= 2 and argv[1] == "expected":
        problems = check_expected()
    elif len(argv) == 3 and argv[1] == "report":
        problems = check_report(Path(argv[2]).read_text(encoding="utf-8"))
    else:
        print(__doc__)
        return 1
    for problem in problems:
        print(f"FAIL  {problem}")
    if not problems:
        print(f"ok    {argv[1]}")
    return 1 if problems else 0


if __name__ == "__main__":
    sys.exit(main(sys.argv))
