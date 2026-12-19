# Decisions

Every decision that shapes the plugin, with its status and its reason. When you wonder "why is it done this way", the answer should be here. If it is not, ask in an issue and we add it.

| Status | Meaning |
| --- | --- |
| **Fixed** | A legal or project rule. Not open to change. |
| **Decided** | Our choice. Build it this way. It changes through a [proposal](../CONTRIBUTING.md#changing-a-decision) when a test or a finding shows it is wrong. |
| **Proposed** | Not yet tried in Unreal. The issue that builds it confirms it or replaces it. |
| **Open** | Not decided. The issue that needs it settles it first. |

Only D-01 to D-03 are Fixed. Everything else can change when there is a reason.

| ID | Decision | Status |
| --- | --- | --- |
| D-01 | MIT license | Fixed |
| D-02 | No code or content from Epic or Trimble in this repository | Fixed |
| D-03 | Read `.skp` files only through OpenSKP | Fixed |
| D-04 | 0.1 is import only | Decided |
| D-05 | OpenSKP C++ pinned to 1.10.0, never edited here | Decided |
| D-06 | Two layers: `OpenSKPCore` without Unreal, `OpenSKPImporter` with it | Decided |
| D-07 | Unreal Engine 5.8 and 5.9 from one source tree | Decided |
| D-08 | Interchange as the import system | Decided |
| D-09 | Unreal (X, Y, Z) cm = SketchUp (x, −y, z) inches × 2.54 | Decided |
| D-10 | Import front and back triangles as given; never flip or recompute | Decided |
| D-11 | Windows 11 first; Linux in 0.1, tested by its users until a report confirms it | Decided |
| D-12 | Unreal tests run on the developer's PC, not on GitHub | Decided |
| D-13 | Expected numbers come from OpenSKP, not from Unreal | Decided |
| D-14 | Private until 0.1, then public | Decided |
| D-15 | Material Instances of six parent materials shipped with the plugin | Decided |
| D-16 | Tags become Unreal Layers; hidden things are imported but not visible | Decided |
| D-17 | Colours are converted from sRGB to linear for Unreal; tests compare sRGB | Decided |
| D-18 | Our own Interchange pipeline, with the settings that change geometry fixed | Decided |
| D-19 | Import Into Level places the scene; Content Browser import makes assets only | Decided |
| D-20 | A material with no name is `Default`; equal material names are numbered in a fixed order | Decided |

## Reasons

**D-01 MIT license.** The same license as OpenSKP itself and the FreeCAD add-on, so code and fixes can move between them. It also lets studios use the plugin in commercial projects without legal questions. (The Blender add-on is GPL only because Blender requires it.)

**D-02 No code or content from Epic or Trimble.** Unreal Engine's source is under Epic's license and may not be published. That covers engine source files, parts copied out of them, and Epic's Datasmith SketchUp exporter. Calling the engine's API from our own code is what a plugin does and is fine; pasting engine code into this repository is not. SketchUp's SDK is not used either: the whole point of OpenSKP is that it needs no SDK. Engine content (starter assets, sample materials) is not committed.

**D-03 Only through OpenSKP.** One reader, tested on its own with a large set of real files, and shared with the other add-ons. A second way of reading files inside the plugin would not have those tests.

**D-04 Import only.** Import is what users cannot do today. A small first release that works well is worth more than a large one that half works.

**D-05 Pinned to 1.10.0, never edited here.** The expected numbers are produced by that version. A local edit would make the plugin behave differently from the library everyone else tests. When the library needs to change, the maintainers change it in OpenSKP, release it, and the version here is raised in its own PR together with new expected numbers.

**D-06 Two layers.** Starting the Unreal Editor to run a test takes minutes. Code that does not need Unreal can be tested in seconds, by the developer, by an AI agent, by the reviewers who have no Unreal, and by GitHub for almost no cost. Units, axes, triangle order and naming are exactly the things that go wrong, and none of them needs Unreal. The spike ([report](reports/spike.md)) built the same `OpenSKPCore` folder with Unreal's build tool and with CMake, unchanged; the three rules that keep that working are in SPEC section 3.

**D-07 Unreal Engine 5.8 and 5.9.** Each engine version supported means the tests run again on it. For 0.1, one version was supported: 5.8. For 0.2 and Fab (which requires the newest Unreal release), both 5.8 and 5.9 are built and tested from one source tree, using `ENGINE_MINOR_VERSION` where engine APIs differ (and keeping the six parent materials in `OpenSKP/Content/Materials/` saved in 5.8 so both versions open them). Unreal 5.7 and older are not supported. *Changed 2026-12-19: added 5.9 alongside 5.8 (#8).*

**D-08 Interchange.** It is the engine's current import system, the glTF importer is built on it and is a close model for ours, and it has reimport. The spike ([report](reports/spike.md)) built a working Interchange translator that imports the garden model exactly, in 0.34 s, with no temporary files. Everything 0.1 needs (meshes, Material Instances, textures, actor layers, visibility, reimport of assets) is in Interchange's own nodes. Datasmith would need extra plugins enabled in every user's project, adds its own runtime classes to the actors, and adds numbers to repeated actor labels; Epic's own recent importer work is on Interchange.

**D-09 Axes and units.** Z stays up, as in SketchUp. Unreal is left-handed and SketchUp is right-handed, so one axis has to flip; flipping Y is the usual choice and keeps X as it is. The [baseline report](reports/baseline.md) confirmed that Epic's Datasmith route uses the same rule for both geometry and cameras, with zero offset, so a model imported by this plugin lines up with one imported through Datasmith.

**D-10 Front and back as given.** Forum threads about the current tools are full of reversed faces and wrong back materials. OpenSKP already resolves which side shows which material and tests it. Changing that inside the plugin brings the old problems back.

**D-11 Windows 11 first; Linux in 0.1, tested by its users until a report confirms it.** Windows 11 is what the developer works on, so every test report comes from there. Linux stays in 0.1, because Epic's route does not serve it at all, but nobody on the project has Unreal on Linux, and installing it only for this (well over 100 GB) is kept as a fallback. So for Linux, 0.1 promises what we can prove and says plainly what we cannot:

- On every PR, GitHub builds and tests the engine-free core on Linux, also the way Unreal builds it there (clang, libc++, hidden symbols), and checks that every `#include` matches its file's exact letter case. These are the usual reasons a plugin that works on Windows does not build on Linux.
- The level 2 tests need no display and no GPU, and `tools/run_unreal_tests.py` runs them on Linux with one command. The user guide asks Linux users to run it and send the report through the "Linux test report" issue form.
- Until the first full passing report arrives, the README and the user guide say that the editor part is not yet confirmed on Linux. After it, they name the report.
- Pictures (level 3) come from Windows only: the code that decides what is drawn is the same on both systems.

If no Linux report arrives within about a month of the repository going public, the maintainers install Unreal for Linux and run level 2 themselves. macOS is not promised for 0.1, because nobody on the project can test it. *Changed 2026-12-14: before, a full Linux test report was a condition for 0.1.*

**D-12 Unreal tests on the developer's PC.** The engine is too large for GitHub's machines, and a private repository has a limited number of minutes. So the proof is the test report, and [TESTING.md](TESTING.md) is strict about it. For 0.1 the proof is the developer's full report plus the maintainers' review of code and report; 0.1 is released as a preview, and reports from its first users are the check that results do not depend on one PC. *Changed 2026-12-14: before, a second machine with Unreal on the maintainers' side was planned before 0.1.*

**D-13 Expected numbers from OpenSKP.** If the numbers were taken from what Unreal imported, the tests would only prove that the plugin agrees with itself. Taken from the library, they prove the plugin lost nothing on the way.

**D-14 Private until 0.1.** The first weeks are experiments, and a half-working plugin under the OpenSKP name would hurt the add-ons that already have users. It also gives time to check D-02 before anyone else can see the repository.

**D-15 Material Instances.** A few parent materials are easier to review, test and later improve than one generated material graph per SketchUp material. The spike showed that we must ship the parents ourselves: Interchange's default parent ignored the translucent blend mode, so glass came out opaque. Six parents (opaque, masked, translucent, each one- or two-sided) cover every SketchUp material without static switches; the list is in SPEC section 6.

**D-16 Tags and hidden things.** Layers are the closest thing Unreal has to SketchUp's tags. Importing hidden things as not visible, instead of leaving them out, loses nothing. Interchange scene nodes carry both (`AddLayerName`, `SetCustomActorVisibility`), which the spike checked.

**D-17 Colours.** OpenSKP's scene gives colours as the SketchUp value divided by 255, which is sRGB (iamahsanmehmood/openskp#832). Unreal's material parameters are linear. Without the conversion every colour comes out too light. For a textured material that is not colorized (`colorized` false), SketchUp stores the texture's average colour in `base_color_factor`, so `OpenSKPCore` sets the linear `BaseColorFactor` sent to Unreal to `(1, 1, 1, alpha)` (as OpenSKP's own glTF writer does); when `colorized` is true, the plugin uses the stored image bytes unbaked and keeps the converted linear colour as the factor. In all cases the plan retains the library's sRGB value, and the tests compare that sRGB value against the expected numbers.

**D-18 Our own pipeline.** With Interchange's generic pipeline, a `.skp` dropped in the Content Browser came in as 99 meshes and 2,632 triangles instead of 13 and 616, because it bakes every placement into its own mesh. It also recomputes normals and can merge sections. A pipeline of our own, registered for our translator, fixes those settings for every way in (SPEC section 3).

**D-19 Two ways in.** Interchange places actors in a level only through **Import Into Level**; a Content Browser import makes assets. Unreal's own glTF and FBX imports work the same way, so users already expect it. A Content Browser import still makes one mesh per component (D-18), so the assets can be placed by hand or reused.

**D-20 Material names.** A model with unpainted faces has up to two materials with no name (the style's front and back colours), and a SketchUp material used both one-sided and two-sided appears twice under one name. Unreal needs a name for every asset, and a different one for each. `Default` is what SketchUp calls an unpainted face, so users know it. `Default front` and `Default back` would say more, but the library does not tell the two apart, and a guess from the colour would be wrong for some files. The numbering uses a fixed order (section 8 of the spec) and not the library's, because the C++ and Python versions list materials in different orders: with a fixed order the same file gives the same asset names everywhere, reimport finds its assets, and a test knows which material is `Pink_2`.

## Changes

When a decision changes, add a line here: date, ID, what changed, and where it was settled: the proposal issue, a report or the work that did it. The first lines are from before the repository was public and name the work instead of an issue number.

| Date | ID | Change | Settled in |
| --- | --- | --- | --- |
| 2026-12-06 | D-06 | Proposed → Decided: one `OpenSKPCore` folder builds with Unreal's build tool and CMake | [spike report](reports/spike.md) |
| 2026-12-06 | D-08 | Open → Decided: Interchange | [spike report](reports/spike.md) |
| 2026-12-06 | D-15 | Proposed → Decided, with the six parents | [spike report](reports/spike.md) |
| 2026-12-06 | D-16 | Proposed → Decided | [spike report](reports/spike.md) |
| 2026-12-06 | D-17, D-18, D-19 | Added from the spike's findings | [spike report](reports/spike.md) |
| 2026-12-06 | D-20 | Added: `Default` for a material with no name, a fixed order for equal names | Proposal on material names |
| 2026-12-06 | SPEC 4 | Triangle corner order: "reverse" (Proposed) → "keep as given" (Decided); 616 of 616 triangles face the right way unchanged | [spike report](reports/spike.md) |
| 2026-12-07 | SPEC 6 | Texture V coordinate: Open → Decided (`1 − V`), checked on `Cedar cladding` and `Deck boards` against the reference pictures | Textures |
| 2026-12-07 | D-17, SPEC 6 | Colour factor on textured materials: `(1, 1, 1, alpha)` when not colorized, converted linear colour when `colorized` is true (`base_color_srgb` keeps the library value) | Textures |
| 2026-12-08 | D-16, SPEC 9 | Persistent visibility across level save/reload (`bHiddenEd`, `bHidden`, and `ULayer` visibility saved on `ULevel` asset user data) with editor and game unhide rules | Tags and hidden things |
| 2026-12-16 | D-05 | OpenSKP C++ raised from 1.8.0 to 1.10.0 (tag `cpp-v1.10.0`); separate `ThirdParty/stb/` removed now that OpenSKP ships `third_party/stb/` (`openskp#833`) | OpenSKP 1.10.0 upgrade |
| 2026-12-19 | D-07 | Added Unreal Engine 5.9 alongside 5.8 from one source tree (`ENGINE_MINOR_VERSION` guards; parent materials kept saved in 5.8) | #8 |
