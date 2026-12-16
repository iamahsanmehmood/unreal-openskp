# unreal-openskp

Open SketchUp (`.skp`) files directly in the Unreal Engine 5.8 Editor. No SketchUp needed, on Windows 11 and Linux.

> **Status: 0.1 preview.** Tested in Unreal Engine 5.8 on Windows 11. On Linux, the engine-free core is built and tested on every PR, and **the editor part is not yet confirmed on Linux** — Linux users can run the test suite with one command and send a report (see [docs/USER_GUIDE.md](docs/USER_GUIDE.md#linux)).

Written and maintained by [Noor Ali](https://github.com/nooraliqureshi) and [Ahsan Mehmood](https://github.com/iamahsanmehmood).

The plugin is built on [OpenSKP](https://github.com/iamahsanmehmood/openskp), the open-source library that reads `.skp` files without SketchUp's SDK. The same library is behind the [Blender](https://github.com/iamahsanmehmood/blender-openskp) and [FreeCAD](https://github.com/iamahsanmehmood/freecad-openskp) add-ons.

## Why

Today the way from SketchUp to Unreal is Epic's Datasmith exporter. It runs inside SketchUp Pro, on Windows and macOS, and only for the SketchUp versions it supports. So you cannot bring a `.skp` file into Unreal if you:

- work on Linux,
- have the file but not SketchUp Pro (SketchUp Free, Make 2017, a file a client sent),
- use a SketchUp version the exporter does not support yet.

This plugin reads the `.skp` file itself, inside the Unreal Editor.

## Install and import

1. Download the zip from the [latest release](https://github.com/iamahsanmehmood/unreal-openskp/releases) (or clone this repository) and copy its `OpenSKP` folder into your Unreal Engine 5.8 project's `Plugins/` folder (`<YourProject>/Plugins/OpenSKP/OpenSKP.uplugin`).
2. Open your project in Unreal Engine 5.8, enable **OpenSKP** in **Edit → Plugins → Importers**, click **Restart Now**, and accept the prompt to build `OpenSKP` when Unreal restarts.
3. Import a `.skp` file (SketchUp 3 through SketchUp 2027) in either of two ways:
   - **File → Import Into Level…** creates the meshes, materials, and textures under `<ChosenFolder>/<FileName>/` and places the full SketchUp actor hierarchy in the open level under one root actor named after the file.
   - **Drag a `.skp` file into the Content Browser** (or click **Add / Import** there) to create the shared Static Meshes, Material Instances, and Textures only, without placing actors in the open level.

On Linux, the editor part is not yet confirmed; if you have Unreal Engine 5.8 on Linux, run `python3 tools/run_unreal_tests.py --ue-root "<UE_5.8>"` and send the result through the [Linux test report](.github/ISSUE_TEMPLATE/linux-test-report.md) issue form. Full instructions and known limits are in [docs/USER_GUIDE.md](docs/USER_GUIDE.md).

## What 0.1 supports (and what it does not)

Import only, in the Unreal Engine 5.8 Editor:

- one Static Mesh for each component or group, used again for every copy of it (plus separate variants when copies are painted differently, and one mesh for loose root faces)
- materials as Material Instances with sRGB-to-linear colours, embedded textures (`1 − V` UVs), alpha cutouts, and transparency
- faces that look right from the front and from the back
- the model's hierarchy under one root actor, with the names it has in SketchUp
- SketchUp tags as actor Layers, with switched-off tags and hidden instances imported hidden (never discarded)
- the right size and the right way up, aligned with Epic's Datasmith route
- importing again (or right-click **Reimport**) updating meshes, materials, and textures in place without duplicates
- a clear Message Log error for a damaged file, zero leftover assets, and never a crash

Not in 0.1: export to `.skp`, import while the game runs, scenes as cameras, loose edges, text/dimensions/section planes, attribute data as metadata, updating already-placed level actors on reimport (`0.2`), macOS, and a Fab listing. The full list is in [docs/SPEC.md](docs/SPEC.md).

## How we work

Three rules carry most of it:

1. **The documents come first.** [docs/SPEC.md](docs/SPEC.md) says what to build. [docs/DECISIONS.md](docs/DECISIONS.md) says what is decided and why. If the code needs something different, the document changes first.
2. **Every change proves itself with a test report.** Unreal tests run on the developer's own PC, not on GitHub. See [docs/TESTING.md](docs/TESTING.md).
3. **Nothing here is fixed forever.** If a test or a finding shows a decision is wrong, open a proposal and we change it. See [CONTRIBUTING.md](CONTRIBUTING.md#changing-a-decision).

| Read this | For |
| --- | --- |
| [docs/USER_GUIDE.md](docs/USER_GUIDE.md) | Installing the plugin, both ways in, Linux test command, and known limits |
| [docs/SPEC.md](docs/SPEC.md) | What the plugin does and how SketchUp things map to Unreal things |
| [docs/TESTING.md](docs/TESTING.md) | The three levels of tests, the expected numbers, the test report |
| [docs/DECISIONS.md](docs/DECISIONS.md) | Every decision, its status and its reason |
| [docs/RELEASE.md](docs/RELEASE.md) | The 0.1 release and going-public checklist |
| [CONTRIBUTING.md](CONTRIBUTING.md) | From issue to merged PR, and how to disagree |
| [AGENTS.md](AGENTS.md) | Short rules for AI coding agents working in this repository |

## Maintainers

| Maintainer | Role |
| --- | --- |
| **Noor Ali** ([@nooraliqureshi](https://github.com/nooraliqureshi)) | Lead developer of the plugin. Wrote the importer, the import plan in `OpenSKPCore`, the materials, the tests and the release tools, and runs every change in Unreal Engine 5.8 on Windows 11. |
| **Ahsan Mehmood** ([@iamahsanmehmood](https://github.com/iamahsanmehmood)) | Author of the OpenSKP library. Writes the spec, provides the test models and their expected numbers, and changes the library when the plugin needs it. |

Both maintainers decide on the project, answer issues, and review and merge pull requests. Contributions are welcome: start with [CONTRIBUTING.md](CONTRIBUTING.md).

## License

MIT. See [LICENSE](LICENSE).

This project is not affiliated with or endorsed by Epic Games or Trimble. Unreal Engine is a trademark of Epic Games, Inc. SketchUp is a trademark of Trimble Inc.
