# Testing

The reviewers do not have your Unreal setup, so they cannot run the plugin themselves. The test report in your PR is what they review. That is why this file is strict about what a report contains.

Two rules sit above everything else:

1. **Run the tests on your own PC before you open a PR.** GitHub runs only small, cheap checks.
2. **Report what happened, not what should have happened.** A test that failed is written as failed. A test you did not run is written as not run. A wrong report is worse than a failing test.

## The three levels

| Level | What it tests | Needs Unreal | Where it runs | Time |
| --- | --- | --- | --- | --- |
| 1. Core tests | `OpenSKPCore`: units, axes, triangle order, names, the import plan | No | Your PC and GitHub | Seconds |
| 2. Unreal tests | The real import inside the Unreal Editor, checked against the expected numbers | Yes | Your PC only | Minutes |
| 3. Pictures | What the import looks like, from fixed cameras | Yes | Your PC only | Minutes |

Put a test at the lowest level that can catch the problem. A unit conversion bug belongs in level 1, where it is found in seconds and where the reviewers can run it too. Level 2 is for what only Unreal can answer: did the assets get created, with the right sections, materials and actors.

### Level 1: core tests

Plain C++ tests for `OpenSKPCore`, built with CMake in `core-tests/`. No Unreal headers, no editor. They read the test models through the library, build the import plan and compare it with the expected numbers.

They run on your PC, on the reviewers' PCs, and on GitHub (Linux only).

### Level 2: Unreal tests

Unreal automation tests in the `OpenSKPTests` module. Each one imports a test model into an empty project and compares what Unreal holds with the expected numbers.

They run from one command, without clicking through the editor, and write a report file. On Unreal 5.8 (checked in the spike, #2):

```
UnrealEditor-Cmd.exe <project>.uproject -ExecCmds="Automation RunTests OpenSKP; Quit" -unattended -nopause -nullrhi -nosplash -nosound -ReportExportPath="<report folder>" -abslog="<report folder>/UnrealAutomation.log"
```

`tools/run_unreal_tests.py` wraps it. Things the script must handle:

- **A host project.** `UnrealEditor-Cmd` needs a `.uproject` that enables the plugin. The script makes a minimal one in the git-ignored `build/unreal_host/`, pointing at this repository with `"AdditionalPluginDirectories"`, so nothing of it is committed.
- **The report file** is `<report folder>/index.json`. Unreal writes it with a UTF-8 byte-order mark, so read it as `utf-8-sig`.
- **The exit code is not the result.** `UnrealEditor-Cmd` can exit with 0 after a failed test. The script reads `index.json` and fails when `failed` is above 0 or `succeeded` is 0.

They never run on GitHub. The engine is too large for GitHub's machines, and running it there would use up the minutes this repository has.

### Level 3: pictures

Numbers do not show a face that is inside out or a texture that is stretched. Pictures do.

For each test model, take one picture from each view listed under `views` in its expected numbers. These are the model's own saved SketchUp scenes, already converted to Unreal centimetres: camera position, target, up direction and angle of view. SketchUp's angle is the vertical one and Unreal's is horizontal, so the file gives both. A view can also list tags that are switched off in it (`hidden_tags`); hide those actors for that picture.

Use the same picture size every time (1280 × 720), the `Template_Default` level with its floor removed, default lighting, and no post-processing changes.

Unreal's default sky light and automatic exposure make colours look lighter than in SketchUp, so a lit picture cannot show whether a colour is right. When a PR changes colours or materials, add one picture of the first view in the **Unlit** view mode: it shows the base colours as they are.

`tests/reference/` holds a SketchUp picture of every view, named `<model>_<view>.jpg`. The reviewer compares yours with it by eye. Lighting and edge lines will differ, and SketchUp's text labels are not imported in 0.1. Shape, position, materials and which side of each face you see must match.

## Expected numbers

For every test model in `tests/models/` there is one file in `tests/expected/`. It is produced from the model by OpenSKP itself:

```
pip install openskp==1.8.0
python tools/make_expected.py tests/models/garden_studio.skp tests/expected/garden_studio.json
```

Use a clean Python environment for this. The script stops if the library version is not 1.8.0 or if its triangulation package is missing, because the numbers would then be wrong without any error.

Nobody edits these files by hand. The maintainers add test models and their expected numbers. If you think a number is wrong, that is a finding: open a bug and say which number and why.

What the file holds:

| Part | Compared with |
| --- | --- |
| `counts` | Totals: meshes, sections, triangles, materials, textures, nodes, tags |
| `bounds.unreal_cm` | The box around all imported actors, within 0.1 cm |
| `meshes` | Each Static Mesh: sections, triangles, the material on each section, how many times it is placed |
| `materials` | Name, colour (within 1/255), texture or not, Two Sided |
| `textures` | Count, image type, size in bytes of the source image |
| `tags` | The number of actors on each tag |
| `hierarchy` | The actor tree: names and parents |
| `views` | Cameras for the pictures (not a check) |

`vertices` is there for information only. Unreal splits vertices by its own rules.

Lists are in name order, A to Z, not in the order the library returns them. Compare by name.

**The Python package made the numbers; the plugin uses the C++ library.** `tools/library_check` proves that both give the same numbers. The maintainers run it whenever a model is added or the library version is raised. For `garden_studio.skp` it passes with OpenSKP C++ 1.8.0.

The first model is `garden_studio.skp`: 13 meshes, 20 sections, 616 triangles, 18 materials, 4 textures, 99 placed parts, 9 tags.

## The test report

Every PR that changes code has this in its description. The PR template has the same block.

```
## Test report

- Commit tested:
- Unreal version:
- OS and compiler:

### Level 1: core tests
- Result: __ passed, __ failed, __ not run

### Level 2: Unreal tests
- Result: __ passed, __ failed, __ not run
- Report file: (attach it)
- Import time, garden_studio.skp: __ s

### Level 3: pictures
- Views attached:
- What you see that differs from the reference pictures:

### Not tested, and known problems
-
```

- **Commit tested** is the commit the numbers come from. If you push again after testing, test again or say what changed since.
- **Not tested, and known problems** is never left empty. Write "nothing" if that is the truth.
- A PR that changes only documents writes "Documents only" under the heading and skips the rest.

## What GitHub checks

Small things only, on Linux, in about a minute:

- no engine files, build output or large binary files were committed
- the expected numbers still match what `tools/make_expected.py` produces
- the PR description has a test report with the first three lines filled in
- the level 1 tests pass (once `core-tests/` exists)

A green check on GitHub does not mean the plugin works. The test report does.

## A failing test

- Do not delete it, skip it, or widen its tolerance to make it pass.
- If the code is wrong, fix the code.
- If the expected number is wrong, open a bug; the maintainers fix the number or the library.
- If the spec is wrong, open a proposal ([how](../CONTRIBUTING.md#changing-a-decision)).
- If you cannot fix it now, leave it failing, say so in the report, and link an issue.
