"""The small checks GitHub runs on every PR. Run them yourself the same way:

    python tools/repo_checks.py files
    python tools/repo_checks.py expected        (needs: pip install openskp==1.8.0)
    python tools/repo_checks.py report pr_body.md

files     no engine files, build output or large binaries are in the repository
expected  tests/expected/*.json still match what tools/make_expected.py produces
report    the PR description has a filled-in test report (docs/TESTING.md)

Exit code 0 when the check passes, 1 when it fails.
"""
import json
import re
import subprocess
import sys
import tempfile
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent

BUILD_FOLDERS = {"Binaries", "Intermediate", "Saved", "DerivedDataCache"}
BINARY_SUFFIXES = {".dll", ".lib", ".pdb", ".exe", ".so", ".dylib", ".a", ".obj", ".o", ".pch"}
# Unreal assets are allowed only as the plugin's own content (parent materials).
ASSET_SUFFIXES = {".uasset", ".umap"}
ASSET_HOME = ("OpenSKP", "Content")
SIZE_LIMIT = 2 * 1024 * 1024
MODEL_SIZE_LIMIT = 5 * 1024 * 1024
SKIP_WHEN_WALKING = {".git", "__pycache__", ".venv", "build"} | BUILD_FOLDERS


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
        limit = MODEL_SIZE_LIMIT if parts[:2] == ("tests", "models") else SIZE_LIMIT
        if path.stat().st_size > limit:
            problems.append(f"{rel}: {path.stat().st_size // 1024} KB, over the {limit // 1024} KB limit")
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
