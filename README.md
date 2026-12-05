# unreal-openskp

Open SketchUp (`.skp`) files directly in Unreal Engine 5.8. No SketchUp needed, and the same on Windows and Linux.

> **Status: planning.** There is no plugin yet. This repository is private until the first release (0.1). Start with [docs/SPEC.md](docs/SPEC.md).

The plugin is built on [OpenSKP](https://github.com/iamahsanmehmood/openskp), the open-source library that reads `.skp` files without SketchUp's SDK. The same library is behind the [Blender](https://github.com/iamahsanmehmood/blender-openskp) and [FreeCAD](https://github.com/iamahsanmehmood/freecad-openskp) add-ons.

## Why

Today the way from SketchUp to Unreal is Epic's Datasmith exporter. It runs inside SketchUp Pro, on Windows and macOS, and only for the SketchUp versions it supports. So you cannot bring a `.skp` file into Unreal if you:

- work on Linux,
- have the file but not SketchUp Pro (SketchUp Free, Make 2017, a file a client sent),
- use a SketchUp version the exporter does not support yet.

This plugin reads the `.skp` file itself, inside the Unreal Editor.

## Goals for 0.1

Import only. Drag a `.skp` file into the Content Browser and get:

- one Static Mesh for each component or group, used again for every copy of it
- materials with their colours, textures and transparency
- faces that look right from the front and from the back
- the model's hierarchy, with the names it has in SketchUp
- SketchUp tags
- the right size and the right way up
- a clear message for a damaged file, never a crash

Not in 0.1: export to `.skp`, import while the game runs, scenes as cameras, loose edges, Fab listing. The full list is in [docs/SPEC.md](docs/SPEC.md).

## How we work

Three rules carry most of it:

1. **The documents come first.** [docs/SPEC.md](docs/SPEC.md) says what to build. [docs/DECISIONS.md](docs/DECISIONS.md) says what is decided and why. If the code needs something different, the document changes first.
2. **Every change proves itself with a test report.** Unreal tests run on the developer's own PC, not on GitHub. See [docs/TESTING.md](docs/TESTING.md).
3. **Nothing here is fixed forever.** If a test or a finding shows a decision is wrong, open a proposal and we change it. See [CONTRIBUTING.md](CONTRIBUTING.md#changing-a-decision).

| Read this | For |
| --- | --- |
| [docs/SPEC.md](docs/SPEC.md) | What the plugin does and how SketchUp things map to Unreal things |
| [docs/TESTING.md](docs/TESTING.md) | The three levels of tests, the expected numbers, the test report |
| [docs/DECISIONS.md](docs/DECISIONS.md) | Every decision, its status and its reason |
| [CONTRIBUTING.md](CONTRIBUTING.md) | From issue to merged PR, and how to disagree |
| [AGENTS.md](AGENTS.md) | Short rules for AI coding agents working in this repository |

## Who does what

- **Developer ([nooraliqureshi](https://github.com/nooraliqureshi)):** writes the plugin and its tests, runs them in Unreal 5.8 on Windows 11, sends PRs with test reports.
- **Maintainers (OpenSKP):** write the spec and the issues, provide test models and expected numbers, review every PR, and change the OpenSKP library when the plugin needs it.

## License

MIT. See [LICENSE](LICENSE).

This project is not affiliated with or endorsed by Epic Games or Trimble. Unreal Engine is a trademark of Epic Games, Inc. SketchUp is a trademark of Trimble Inc.
