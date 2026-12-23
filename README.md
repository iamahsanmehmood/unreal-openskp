# OpenSKP for Unreal Engine

**Open SketchUp (`.skp`) files directly in the Unreal Engine 5.8 and 5.9 Editor. SketchUp isn't needed.**

[![Latest release](https://img.shields.io/github/v/release/iamahsanmehmood/unreal-openskp?label=release)](https://github.com/iamahsanmehmood/unreal-openskp/releases/latest)
[![Downloads](https://img.shields.io/github/downloads/iamahsanmehmood/unreal-openskp/total?label=downloads)](https://github.com/iamahsanmehmood/unreal-openskp/releases)
[![Views](https://img.shields.io/endpoint?url=https%3A%2F%2Fraw.githubusercontent.com%2Fiamahsanmehmood%2Fopenskp%2Fbadges%2Fviews-unreal-openskp.json)](https://github.com/iamahsanmehmood/openskp/blob/badges/views-history.json)
[![Checks](https://github.com/iamahsanmehmood/unreal-openskp/actions/workflows/checks.yml/badge.svg?branch=main)](https://github.com/iamahsanmehmood/unreal-openskp/actions/workflows/checks.yml)
![Unreal Engine 5.8 / 5.9](https://img.shields.io/badge/Unreal%20Engine-5.8%20%7C%205.9-313131?logo=unrealengine)
[![License: MIT](https://img.shields.io/badge/license-MIT-blue)](LICENSE)

![The same model in SketchUp and after import in Unreal Engine 5.8, seen from the same cameras](docs/images/sketchup-to-unreal.gif)

*The same file and the same cameras, in SketchUp and in Unreal Engine 5.8.*

**[Download](https://github.com/iamahsanmehmood/unreal-openskp/releases/latest)** · [User guide](docs/USER_GUIDE.md) · [What changed](CHANGELOG.md) · [Report a problem](https://github.com/iamahsanmehmood/unreal-openskp/issues/new/choose)

> **This is a preview.** It is tested in Unreal Engine 5.8 and 5.9 on Windows 11. The editor part is not yet confirmed on Linux; [one command](docs/USER_GUIDE.md#linux) runs the tests there, and we would love to hear the result.

## What you get

- **Components stay components.** Forty deck boards are one Static Mesh, placed forty times.
- **Materials and textures** arrive as Material Instances you can edit, with colours, cutouts and transparency.
- **Both sides of a face** look as they do in SketchUp.
- **The model's structure**: every group and component is an actor with its SketchUp name, under one root actor.
- **Tags become Layers.** What was hidden in SketchUp comes in hidden, not lost.
- **The right size and the right way up**, in the same place as with Epic's Datasmith.
- **Import again after a change**, and the meshes, materials and textures are updated in place.
- **Files from SketchUp 3 to SketchUp 2027**, the classic format and the new one.

The garden studio above has 100 actors, 13 meshes, 18 materials and 4 textures. It imports in under a second on our test PC.

| One mesh for each component | The Roof tag switched off in Unreal |
| :---: | :---: |
| ![The 13 Static Meshes of the garden studio, side by side in Unreal](docs/images/meshes.jpg) | ![The garden studio in Unreal without its roof, showing the room inside](docs/images/tag-off.jpg) |

## Install

You need Unreal Engine 5.8 or 5.9 and, for the first start, a C++ compiler: the download is source code, and Unreal builds it once. On Windows that is Visual Studio 2022 or later with **Desktop development with C++** (for Unreal 5.9, include MSVC Build Tools v14.50).

1. Download `OpenSKP-…-UE5.8.zip` or `OpenSKP-…-UE5.9.zip` from the [latest release](https://github.com/iamahsanmehmood/unreal-openskp/releases/latest) and copy its `OpenSKP` folder into the `Plugins` folder of your project.
2. Open the project, enable **OpenSKP** under **Edit → Plugins**, and restart.
3. Say **Yes** when Unreal asks to build it. This takes a few minutes, once.

## Import a file

| | What you get |
| --- | --- |
| **File → Import Into Level…** | The whole model, placed in the open level |
| **Drag the `.skp` into the Content Browser** | Only the meshes, materials and textures, to place yourself |

The [user guide](docs/USER_GUIDE.md) has the details of both.

## Not in 0.2

Export to `.skp`, import while the game runs, scenes as cameras, loose edges, texts, dimensions and section planes, attribute data, and macOS. Importing again updates the assets but not the actors already placed in a level; that is planned for 0.3. The full list is under [known limits](docs/USER_GUIDE.md#known-limits-in-02).

## Why another way in?

Epic's Datasmith exporter is the usual way from SketchUp to Unreal, and a good one if you have SketchUp Pro. It runs inside SketchUp, so it can't help when you only have the file, use SketchUp Free or Make, work on Linux, or have a SketchUp version it doesn't support yet. This plugin reads the `.skp` file by itself, inside the Unreal Editor.

It is built on [OpenSKP](https://github.com/iamahsanmehmood/openskp), the open-source library that reads `.skp` files without SketchUp's SDK. There are add-ons for [Blender](https://github.com/iamahsanmehmood/blender-openskp) and [FreeCAD](https://github.com/iamahsanmehmood/freecad-openskp) too.

## The people behind it

- **Noor Ali** ([@nooraliqureshi](https://github.com/nooraliqureshi)), lead developer: wrote the importer, the materials, the tests and the release tools, and runs every change in Unreal Engine.
- **Ahsan Mehmood** ([@iamahsanmehmood](https://github.com/iamahsanmehmood)), author of the OpenSKP library: writes the specification and the test models, and changes the library when the plugin needs it.

## Custom work

Need SketchUp models in your Unreal project done a particular way: your materials, your naming, batch imports, or a viewer for your clients? I take paid work on custom Unreal tools built on OpenSKP. I'm Ahsan Mehmood, the author of the OpenSKP library.

Reach me on [Upwork](https://www.upwork.com/freelancers/~013b870f45cd7e4345) or [Fiverr](https://www.fiverr.com/me_ahsanmehmood) with what you have and what you need, and I'll reply with a fixed price.

## Contributing

Bug reports with a `.skp` file that goes wrong are the most useful thing you can send. If you want to change the code, start with [CONTRIBUTING.md](CONTRIBUTING.md). What the plugin should do is in [docs/SPEC.md](docs/SPEC.md), why is in [docs/DECISIONS.md](docs/DECISIONS.md), and how it is tested is in [docs/TESTING.md](docs/TESTING.md).

## License

[MIT](LICENSE). This project is not affiliated with or endorsed by Epic Games or Trimble. Unreal Engine is a trademark of Epic Games, Inc. SketchUp is a trademark of Trimble Inc.
