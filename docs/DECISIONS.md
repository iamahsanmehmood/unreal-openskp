# Decisions

Every decision that shapes the plugin, with its status and its reason. When you wonder "why is it done this way", the answer should be here. If it is not, ask in an issue and we add it.

| Status | Meaning |
| --- | --- |
| **Fixed** | A legal or project rule. Not open to change. |
| **Decided** | Our choice. Build it this way. It changes through a [proposal](../CONTRIBUTING.md#changing-a-decision) when a test or a finding shows it is wrong. |
| **Proposed** | Written without Unreal in front of us. The spike confirms it or replaces it. |
| **Open** | Not decided. The issue that needs it settles it first. |

Only D-01 to D-03 are Fixed. Everything else can change when there is a reason.

| ID | Decision | Status |
| --- | --- | --- |
| D-01 | MIT license | Fixed |
| D-02 | No code or content from Epic or Trimble in this repository | Fixed |
| D-03 | Read `.skp` files only through OpenSKP | Fixed |
| D-04 | 0.1 is import only | Decided |
| D-05 | OpenSKP C++ pinned to 1.8.0, never edited here | Decided |
| D-06 | Two layers: `OpenSKPCore` without Unreal, `OpenSKPImporter` with it | Proposed |
| D-07 | One Unreal version for 0.1: Unreal Engine 5.8 | Decided |
| D-08 | Interchange as the import system | Open |
| D-09 | Unreal (X, Y, Z) cm = SketchUp (x, −y, z) inches × 2.54 | Decided |
| D-10 | Import front and back triangles as given; never flip or recompute | Decided |
| D-11 | Windows 11 first, Linux second | Decided |
| D-12 | Unreal tests run on the developer's PC, not on GitHub | Decided |
| D-13 | Expected numbers come from OpenSKP, not from Unreal | Decided |
| D-14 | Private until 0.1, then public | Decided |
| D-15 | Material Instances of parent materials shipped with the plugin | Proposed |
| D-16 | Tags become Unreal Layers; hidden things are imported but not visible | Proposed |

## Reasons

**D-01 MIT license.** The same license as OpenSKP itself and the FreeCAD add-on, so code and fixes can move between them. It also lets studios use the plugin in commercial projects without legal questions. (The Blender add-on is GPL only because Blender requires it.)

**D-02 No code or content from Epic or Trimble.** Unreal Engine's source is under Epic's license and may not be published. That covers engine source files, parts copied out of them, and Epic's Datasmith SketchUp exporter. Calling the engine's API from our own code is what a plugin does and is fine; pasting engine code into this repository is not. SketchUp's SDK is not used either: the whole point of OpenSKP is that it needs no SDK. Engine content (starter assets, sample materials) is not committed.

**D-03 Only through OpenSKP.** One reader, tested on its own with a large set of real files, and shared with the other add-ons. A second way of reading files inside the plugin would not have those tests.

**D-04 Import only.** Import is what users cannot do today. A small first release that works well is worth more than a large one that half works.

**D-05 Pinned to 1.8.0, never edited here.** The expected numbers are produced by that version. A local edit would make the plugin behave differently from the library everyone else tests. When the library needs to change, the maintainers change it in OpenSKP, release it, and the version here is raised in its own PR together with new expected numbers.

**D-06 Two layers.** Starting the Unreal Editor to run a test takes minutes. Code that does not need Unreal can be tested in seconds, by the developer, by an AI agent, by the reviewers who have no Unreal, and by GitHub for almost no cost. Units, axes, triangle order and naming are exactly the things that go wrong, and none of them needs Unreal. It is Proposed because we have not yet built one module that Unreal's build tool and CMake both compile; the spike tries it.

**D-07 Unreal Engine 5.8.** Each engine version supported means the tests run again on it. For 0.1, one version: 5.8, the one the developer works with. Epic describes 5.8 as the last planned major release of Unreal Engine 5, so it should stay current for a long time. Older 5.x versions can follow after 0.1 if users ask.

**D-08 Interchange.** It is the engine's current import system, the glTF importer is built on it and is a close model for ours, and it has reimport. Datasmith is the other candidate and has scene import built in. Open until the spike compares them on the garden model.

**D-09 Axes and units.** Z stays up, as in SketchUp. Unreal is left-handed and SketchUp is right-handed, so one axis has to flip; flipping Y is the usual choice and keeps X as it is. The [baseline report](reports/baseline.md) (#1) confirmed that Epic's Datasmith route uses the same rule for both geometry and cameras, with zero offset, so a model imported by this plugin lines up with one imported through Datasmith.

**D-10 Front and back as given.** Forum threads about the current tools are full of reversed faces and wrong back materials. OpenSKP already resolves which side shows which material and tests it. Changing that inside the plugin brings the old problems back.

**D-11 Windows 11 first, Linux second.** Windows 11 is what the developer works on, so every test report comes from there first. Linux is second and is part of 0.1, because Epic's route does not serve it at all. macOS is not promised for 0.1, because nobody on the project can test it.

**D-12 Unreal tests on the developer's PC.** The engine is too large for GitHub's machines, and a private repository has a limited number of minutes. So the proof is the test report, and [TESTING.md](TESTING.md) is strict about it. A second machine with Unreal on the maintainers' side is planned, so that results do not depend on one PC.

**D-13 Expected numbers from OpenSKP.** If the numbers were taken from what Unreal imported, the tests would only prove that the plugin agrees with itself. Taken from the library, they prove the plugin lost nothing on the way.

**D-14 Private until 0.1.** The first weeks are experiments, and a half-working plugin under the OpenSKP name would hurt the add-ons that already have users. It also gives time to check D-02 before anyone else can see the repository.

**D-15 Material Instances.** A few parent materials are easier to review, test and later improve than one generated material graph per SketchUp material. Proposed, because the developer knows Unreal's materials better than we do.

**D-16 Tags and hidden things.** Layers are the closest thing Unreal has to SketchUp's tags. Importing hidden things as not visible, instead of leaving them out, loses nothing. Proposed for the same reason as D-15.

## Changes

When a decision changes, add a line here: date, ID, what changed, and the proposal issue.

| Date | ID | Change | Proposal |
| --- | --- | --- | --- |
| | | | |
