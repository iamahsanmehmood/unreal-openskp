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

They run from one command, without clicking through the editor, and write a report file. On Unreal 5.8 (checked in the [spike](reports/spike.md)):

```
UnrealEditor-Cmd.exe <project>.uproject -ExecCmds="Automation RunTests OpenSKP; Quit" -unattended -nopause -nullrhi -nosplash -nosound -ReportExportPath="<report folder>" -abslog="<report folder>/UnrealAutomation.log"
```

`tools/run_unreal_tests.py` builds the plugin and runs that command. Pass the Unreal Engine (5.8 or 5.9) folder with `--ue-root` or the `UE_ROOT` environment variable:

```
python tools/run_unreal_tests.py --ue-root "<UE_ROOT>"
```

or, once `UE_ROOT` is set in your shell:

```
python tools/run_unreal_tests.py
```

By default it writes the report and log to `build/unreal_report/` (`--report-dir` changes that; `--test-filter` runs a subset; `--skip-build` re-runs without compiling again). What the script handles:

- **A host project.** `UnrealEditor-Cmd` needs a `.uproject` that enables the plugin. The script makes a minimal one in the git-ignored `build/unreal_host/`, pointing at this repository with `"AdditionalPluginDirectories"`, so nothing of it is committed.
- **The report file** is `<report folder>/index.json`. Unreal writes it with a UTF-8 byte-order mark, so the script reads it as `utf-8-sig`.
- **The exit code is not the result.** `UnrealEditor-Cmd` can exit with 0 after a failed test. The script reads `index.json`, prints the passed, failed and not-run counts, and exits non-zero when `failed` is above 0 or `succeeded` is 0.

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
pip install openskp==1.10.0
python tools/make_expected.py tests/models/garden_studio.skp tests/expected/garden_studio.json
```

Use a clean Python environment for this. The script stops if the library version is not 1.10.0 or if its triangulation package is missing, because the numbers would then be wrong without any error.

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

Material names are not always unique. A model with unpainted faces has two materials with no name: the style's front colour and its back colour. A SketchUp material used both one-sided and two-sided appears twice under the same name. Compare such materials by name, colour and Two Sided together. The names the plugin gives their assets (`Default`, `Default_2`, `Pink_2`) follow a fixed order: section 8 of the spec (D-20).

**The Python package made the numbers; the plugin uses the C++ library.** `tools/library_check` proves that both give the same numbers. The maintainers run it whenever a model is added or the library version is raised. With OpenSKP C++ 1.10.0 it passes for every model below.

## The test models

All of them are ours: drawn by a script (`garden_studio.skp` by OpenSKP's writer, `far_origin.skp` by [tools/make_far_origin_model.py](../tools/make_far_origin_model.py), `skewed.skp`, `attributes.skp` and the four `reimport_*.skp` by [tools/make_skew_attribute_reimport_models.py](../tools/make_skew_attribute_reimport_models.py), the others by SketchUp 2025 running [tools/sketchup/build_test_models.rb](../tools/sketchup/README.md)).

| Model | What it tests | Meshes | Sections | Triangles | Materials | Placed parts | Scenes |
| --- | --- | --- | --- | --- | --- | --- | --- |
| `garden_studio.skp` | A whole small project: textures, glass, tags, 40 placements of one part | 13 | 20 | 616 | 18 | 99 | 4 |
| `nested_levels.skp` | Components three levels deep (Floor > Room > Desk), a group inside a component, loose faces in the model itself | 6 | 12 | 140 | 6 | 22 | 2 |
| `mirrored_scaled.skp` | One lopsided part placed mirrored on each axis, scaled unevenly, upside down, and inside a mirrored parent. The red end shows which way round each one is | 2 | 6 | 64 | 3 | 13 | 2 |
| `two_sided.skp` | Single faces painted front only, back only, both the same, each side different, and not at all | 5 | 9 | 18 | 7 | 5 | 2 |
| `unpainted.skp` | Faces with no paint: loose, in a component, in placements painted as a whole, in a group with one painted face, and an open sheet. The style's face colours are cream (front) and blue (back) | 6 | 11 | 90 | 7 | 5 | 2 |
| `hidden_tags.skp` | Hidden parts, a hidden group, a tag that is off, a tag hidden in one scene only, a hidden face | 3 | 6 | 68 | 4 | 10 | 2 |
| `garden_studio_su2017.skp` | The garden saved by SketchUp 2025 as a SketchUp 2017 file | 13 | 20 | 616 | 18 | 99 | 4 |
| `garden_studio_su2025.skp` | The garden saved by SketchUp 2025 in its own format (SketchUp 2021 and later) | 13 | 20 | 616 | 18 | 99 | 4 |
| `far_origin.skp` | A component drawn >100 m from its own origin (`mesh_origin`) with a nested child inside, plus an origin marker | 3 | 3 | 36 | 3 | 3 | 1 |
| `skewed.skp` | Issue #12. One lopsided block: unchanged, in a group stretched along X, turned 30° inside a stretched group (skewed), the same one level deeper, and turned inside a mirrored and stretched group | 1 | 3 | 12 | 3 | 10 | 2 |
| `attributes.skp` | Issue #14. Dynamic Component values, two more dictionaries that share a key, empty values, text in German, Japanese, Arabic, French and Russian, a nested group with its own data, and a part with none. Its expected numbers list them under `attributes` | 3 | 3 | 36 | 3 | 4 | 2 |
| `reimport_before_classic.skp`, `reimport_after_classic.skp` | Issue #11, SketchUp 2017 format. Five parts; in "after" one moved and turned, one changed shape, one was renamed, one removed and one added. These files keep no GUIDs, so parts are matched by their place in the tree | 5 | 6 / 7 | 60 / 68 | 6 | 5 | 2 |
| `reimport_before_2021.skp`, `reimport_after_2021.skp` | Issue #11, the same in the 2021+ format, where every part that survives keeps its GUID | 5 | 6 / 7 | 60 / 68 | 6 | 5 | 2 |

Notes:

- The `reimport_*` before and after files share their saved views, so their pictures line up.
- The two garden copies have no pictures of their own. They are the same model, so compare them with the `garden_studio_*.jpg` pictures.

## Damaged files

`tests/damaged/` holds three files that are not valid models (zero bytes, text, a model cut in half). Section 11 of the spec says what the plugin does with them; [tests/damaged/README.md](../tests/damaged/README.md) gives the library's message for each.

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

- no engine files, build output, large binary files, or `.uasset` files carrying local machine paths were committed (`tools/repo_checks.py files`)
- every `#include "..."` under `OpenSKP/Source` and `core-tests` names a file that exists with that exact letter case (`tools/repo_checks.py includes`)
- the unit tests in `tools/` pass
- the expected numbers still match what `tools/make_expected.py` produces (`tools/repo_checks.py expected`)
- the PR description has a test report with the first three lines filled in (`tools/repo_checks.py report`)
- the level 1 tests (`core-tests`) pass with GCC, and in a second job pass when `OpenSKPCore` is built as a shared library with Clang, `-stdlib=libc++`, and `-fvisibility=hidden` (the way Unreal builds the core on Linux)

A green check on GitHub does not mean the plugin works. The test report does.

## A failing test

- Do not delete it, skip it, or widen its tolerance to make it pass.
- If the code is wrong, fix the code.
- If the expected number is wrong, open a bug; the maintainers fix the number or the library.
- If the spec is wrong, open a proposal ([how](../CONTRIBUTING.md#changing-a-decision)).
- If you cannot fix it now, leave it failing, say so in the report, and link an issue.
