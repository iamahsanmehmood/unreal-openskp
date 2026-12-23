# User Guide

OpenSKP lets you import SketchUp (`.skp`) files directly into the Unreal Engine 5.8 and 5.9 Editor. SketchUp does not need to be installed on your computer.

## Requirements

- **Unreal Engine:** 5.8 (`5.8.x`) or 5.9 (`5.9.x`)
- **Operating system:**
  - **Windows 11 (`x64`):** tested in Unreal Engine 5.8 and 5.9 by the project.
  - **Linux (`x86_64`):** included since `0.1`; the engine-free core is built and tested on Linux on every PR, while **the Unreal Editor part is not yet confirmed on Linux** (see [Linux](#linux) below).
- **SketchUp file versions:** SketchUp 3 through SketchUp 2027 (read directly through OpenSKP 1.10.0)
- **Built-in Unreal plugins:** `Interchange` and `InterchangeEditor` (enabled automatically when `OpenSKP` is enabled)

## Install

The release archives (`OpenSKP-<version>-UE5.8.zip` and `OpenSKP-<version>-UE5.9.zip`) ship as plugin source without precompiled binaries, so Unreal Engine compiles it once the first time you enable it. On Windows this requires Visual Studio 2022 or newer with the **Desktop development with C++** (or **Game development with C++**) workload — on Unreal 5.9, make sure a supported MSVC toolchain such as **MSVC Build Tools v14.50 for x64/x86** is installed (UE 5.9's UnrealBuildTool bans MSVC 14.51). On Linux Unreal uses its bundled Clang toolchain.

1. Close the Unreal Editor if your project is open.
2. Download and extract the release zip matching your Unreal version (or clone this repository) and place the `OpenSKP` folder inside your Unreal project's `Plugins` folder so that this file exists:
   ```text
   <YourProject>/Plugins/OpenSKP/OpenSKP.uplugin
   ```
   If your project does not have a `Plugins` folder next to its `.uproject` file yet, create one. You can either extract the zip directly into `<YourProject>/Plugins/` or extract it elsewhere and copy only the `OpenSKP` folder in.
3. Open `<YourProject>.uproject` in Unreal Engine 5.8 or 5.9, go to **Edit → Plugins**, look under **Importers**, enable **OpenSKP**, and click **Restart Now**.
4. When Unreal restarts, accept the prompt to build the `OpenSKP` modules (**Yes**). The first compile takes a few minutes; afterwards the plugin opens normally without rebuilding unless you upgrade Unreal.
   - If you prefer to compile from a terminal before opening the editor (make sure `OpenSKP` is enabled in `<YourProject>.uproject` or pass `-Plugin=` as below):
     - **Windows:**
       ```powershell
       "<UE_ROOT>\Engine\Build\BatchFiles\Build.bat" UnrealEditor Win64 Development -Project="<YourProject>.uproject" -Plugin="<YourProject>\Plugins\OpenSKP\OpenSKP.uplugin" -WaitMutex -NoHotReload
       ```
     - **Linux:**
       ```bash
       "<UE_ROOT>/Engine/Build/BatchFiles/Linux/Build.sh" UnrealEditor Linux Development -Project="<YourProject>.uproject" -Plugin="<YourProject>/Plugins/OpenSKP/OpenSKP.uplugin" -WaitMutex -NoHotReload
       ```
5. After the editor opens, check **Edit → Plugins → Importers** to confirm **OpenSKP** is enabled (this also enables Unreal's built-in `Interchange` and `InterchangeEditor` plugins automatically).

## Both ways in

OpenSKP uses Unreal's Interchange import system. Like Unreal's own glTF importer, there are two ways to import a `.skp` file depending on whether you want the whole model placed in your open level or only the reusable assets:

| How you import | What Unreal creates |
| --- | --- |
| **File → Import Into Level…** | All Static Meshes, Material Instances, and Textures under `<ChosenFolder>/<FileName>/` (plus `SceneImport_<FileName>`), **and** the complete placed actor hierarchy in the open level under one root actor named after the file. |
| **Content Browser** (drag a `.skp` file into a folder, or click **Add / Import**) | The Static Meshes, Material Instances, and Textures under `<ChosenFolder>/<FileName>/` **only** — one Static Mesh per component or group, never one per placement — without spawning actors in the open level. |

In the Interchange import dialog, **OpenSKP Pipeline** locks the geometry settings (`Bake Meshes` off, `Recompute Normals` off, `Keep Sections Separate` on, `Remove Degenerates` off, `Build Nanite` off) so project defaults cannot accidentally duplicate meshes or flip faces. Click **Import** to finish.

### Asset folder layout

Importing `garden_studio.skp` into `/Game/Imports` organises its assets under one folder named after the file:

```text
/Game/Imports/garden_studio/
  StaticMeshes/      one Static Mesh per component definition or group (plus loose root faces, if any)
  Materials/         Material Instances of OpenSKP's six shipped parent materials
  Textures/          one Texture2D per unique embedded image
  SceneImport_garden_studio   created by Import Into Level
```

## What is imported

### Size and direction

- SketchUp models are converted from inches (`Z` up, right-handed) to Unreal centimetres (`Z` up, left-handed), flipping the `Y` axis so the model is the right size, the right way up, not mirrored, and aligned to `0.0 cm` with Epic's Datasmith SketchUp route.

### Components, groups, and meshes

- **Shared Static Meshes:** Each distinct component definition or group becomes one Static Mesh asset and is reused for every placement of that component (for example, 40 deck boards share 1 `Deck_board` Static Mesh).
- **Skewed placements:** When a component or group is rotated inside a parent that was stretched unevenly in SketchUp, Unreal's actor transform cannot represent the resulting shear on its own. OpenSKP detects these skewed placements automatically, bakes the exact shape and normals into a `<Name>_skewed` Static Mesh variant (shared across copies with the same skew), and leaves all normal scaled or mirrored parts untouched.
- **Painted instances:** If two placements of the same component inherit different materials in SketchUp, OpenSKP creates separate mesh variants so each placement shows its own material.
- **Loose geometry:** Faces drawn directly in the root of the model (outside any component or group) become one Static Mesh named after the `.skp` file.
- **Normals, edges, and UVs:** Vertex normals, hard and soft edges, and texture coordinates come directly from the `.skp` file without recomputation. Material slots on each mesh are ordered A to Z by material asset name.
- **Collision, lightmap UVs, and Nanite:** Unreal's standard Static Mesh defaults are used for collision and lightmap UVs, and Nanite is turned off by default (you can enable Nanite afterwards on any imported Static Mesh in Unreal).

### Materials and textures

- **Material Instances:** Every SketchUp material imports as a Material Instance of one of six parent materials shipped with the plugin in `/OpenSKP/Materials/` (`M_OpenSKP_Opaque`, `M_OpenSKP_Masked`, `M_OpenSKP_Translucent`, and their `_TwoSided` counterparts).
- **Colours and transparency:** SketchUp's sRGB colours are converted to linear RGB for Unreal's `BaseColorFactor` parameter. Materials with opacity below `1.0` use a translucent parent material; opaque textured materials use a masked parent material (alpha clip `0.5`) so PNG cutouts work automatically.
- **Embedded textures:** Images stored inside the `.skp` file are decoded once per unique image into `Textures/`. SketchUp's tile dimensions are already baked into the UV coordinates, and the vertical coordinate is converted (`1 − V`) to match Unreal's top-left texture sampling. Colorized SketchUp textures apply their tint through `BaseColorFactor`.
- **Unpainted faces:** Faces with no material assigned use SketchUp's style front and back face colours under the asset name `Default` (and `Default_2` when both unpainted front and back materials are needed).

### Front and back of faces

- When a face looks the same on both sides, its Material Instance uses a **Two Sided** parent material.
- When a face has a different material painted on its back side, the back side is imported as real triangles facing the opposite direction in its own material section, so the model looks like SketchUp from both sides without flipping faces.

### Hierarchy and names

- **Outliner hierarchy:** **File → Import Into Level…** places one root actor named after the `.skp` file, with every component instance and group parented under it at its local transform (including nested levels, non-uniform scale, mirrored/negative-scale placements, and empty container groups).
- **Clean actor labels:** Outliner actor labels keep the exact SketchUp instance or group name, including spaces, without adding numeric suffixes (40 `Deck board` placements are all labelled `Deck board`).
- **Asset names and metadata:** Unreal asset names replace characters that Unreal packages do not allow (such as spaces or `/`) with `_`, adding `_2`, `_3` in a deterministic order when two distinct items share a sanitized name. The original unmodified SketchUp name is stored on imported assets and actors as the Interchange user-defined attribute `OpenSKP.SketchUpName`.

### Tags and hidden things

- **Tags become actor Layers:** A SketchUp tag on a component instance or group adds the placed actor to an Unreal **Layer** with the same name (visible in **Window → Layers**).
- **Nothing hidden is discarded:** Hidden instances, children of hidden groups, and actors on switched-off tags are all imported as hidden in both the editor and game, and stay hidden when the level is saved and reopened:
  - **Switched-off SketchUp tag:** Toggle the Layer back on in **Window → Layers** to show its actors in the editor, and clear **Actor Hidden In Game** in the **Details** panel to show them in game.
  - **Hidden component or group instance:** Click the eye icon in the **Outliner** (and clear `Hidden in Editor` / `bHiddenEd` in **Details** if saving the level) to show it in the editor, and clear **Actor Hidden In Game** in **Details** to show it in game.
- Hidden individual faces inside a mesh are omitted (OpenSKP's default). Tags with zero placed actors on them are not added to the Layers panel in `0.2`.

### Scenes as cameras

- **Saved SketchUp scenes become Unreal cameras:** When using **File → Import Into Level…**, every SketchUp scene tab that saves a camera arrives as a standard Unreal **Camera Actor** (`ACameraActor`) labelled with the scene's name, grouped under a `Scenes` actor attached to the model root so cameras stay separate from your geometry.
- **Perspective and parallel views:** Perspective scenes convert SketchUp's vertical field of view to Unreal's 16:9 horizontal field of view; parallel scenes (such as top-down plans) import as true **Orthographic** cameras with the matching visible height.
- **Import toggle:** The **Import Cameras** option in the Interchange import dialog (`OpenSKP Level Pipeline`, on by default) lets you skip importing cameras whenever you only want the model.
- **Content Browser imports:** Importing in the Content Browser creates mesh, material, and texture assets only — no cameras are created (matching D-19).
- **Reimport:** Reimporting the `.skp` file into the same level updates the imported cameras in place without creating duplicates.
- **Current limit:** Tags that an individual SketchUp scene hides (such as `Inside` hiding `Roof` in `garden_studio.skp`) are not toggled automatically by Unreal camera actors; toggle the corresponding Layer in **Window → Layers** if you want to match that view.

### Attribute data

- **SketchUp dictionaries and Dynamic Component properties arrive on actors:** When using **File → Import Into Level…**, every SketchUp attribute dictionary entry and Dynamic Component property on a group or component instance is stored on the placed actor's root component (`UInterchangeAssetUserData`, which is part of Unreal's runtime Interchange module so it works in both the Editor and packaged builds):
  - Dynamic Component properties are keyed as `dynamic_attributes.<key>` (for example `dynamic_attributes.fire_rating`).
  - Attribute dictionary entries are keyed as `<dictionary>.<key>` (for example `BIM.manufacturer` or `Facility.room`).
  - Empty strings and non-English UTF-8 text are kept as written. Parts with no SketchUp attributes get no extra keys beyond the plugin's own `OpenSKP.*` metadata.
- **Finding attributes in the Details panel:** Select the imported actor in the Outliner and type **`Metadata`** in the **Details** search box. (`Metadata` sits inside an **Advanced** section under **Asset User Data → Interchange User Data → Metadata**, so searching for `Metadata` is the quickest way to see every key and value.)

  ![SketchUp attributes in the Unreal Details panel](images/attributes_details_metadata.png)

- **Reading a value in Blueprint:**
  1. From the imported actor reference, call **Get Root Component**.
  2. Call **Get Asset User Data of Class** and set **In User Data Class** to **Interchange User Data**.
  3. From the return pin, call **Get Metadata** (returns a `Map<String, String>`).
  4. Call **Find** on the map with the SketchUp key (for example `"BIM.manufacturer"`).
- **Reading a value in Editor Python:**
  ```python
  import unreal

  ud = actor.root_component.get_asset_user_data_of_class(unreal.InterchangeUserData)
  manufacturer = ud.metadata.get("BIM.manufacturer") if ud else None
  ```
- **Reimport and reserved prefixes:** Reimporting updates changed attribute values, adds new keys, and removes keys deleted in SketchUp, and all attributes survive saving and reopening the level. SketchUp dictionaries named `OpenSKP` (any letter case) or starting with `Interchange` (any letter case) are skipped with a warning in the Message Log so they can never overwrite plugin or engine metadata.

### Importing again (reimport)

- **Assets:** Importing the same `.skp` file again into the same Content Browser folder — or right-clicking an imported Static Mesh, Material Instance, or Texture and choosing **Reimport** — updates existing meshes, materials, and textures in place without creating duplicate copies.
- **Actors in a level:** Running **File → Import Into Level…** again into the same Content Browser folder, or right-clicking **`SceneImport_<FileName>` → Reimport**, updates the actors already placed in the level in place instead of spawning a second copy of the model:
  - **Updating vs. placing a second copy:** Matching uses the `SceneImport_<FileName>` asset's folder path inside the open level. Importing into the **same Content Browser folder** and **same level** updates the existing actors; importing into a **different Content Browser folder** places a separate copy in the same level (useful when you want two copies on purpose); importing into a **different level** places a new copy in that level and leaves the first level alone.
  - Moved, rotated, scaled, renamed, re-tagged, hidden/shown, added, and deleted components and groups follow the updated `.skp` file (works for both SketchUp 2021+ files and older pre-2021 files, and continues working after saving, closing, and reopening the level).
  - Actors you added in Unreal (even under imported actors or under an imported actor that gets deleted), components you added to imported actors (lights, triggers, scripts), material overrides you set on imported actors, and unrelated Unreal Layers you added all stay intact.
  - Imported actors you moved, rotated, or scaled in Unreal go back to their place in the `.skp` file.
  - One **Undo** (`Ctrl+Z`) reverts all level actor changes from the reimport.

### Damaged files

- If a `.skp` file is empty, truncated, or not a valid SketchUp model, OpenSKP reports one clear error in **Window → Developer Tools → Message Log → Interchange** with the file name and OpenSKP's error message, leaves no assets (and no `SceneImport_` asset) or actors behind, and keeps the editor running.

## Linux

Linux is part of `0.1` (`D-11`). On every pull request, GitHub builds and tests the engine-free `OpenSKPCore` module on Linux — both with GCC and with Clang, `-stdlib=libc++`, and `-fvisibility=hidden` (matching how Unreal Engine builds plugins on Linux) — and verifies that every `#include "..."` matches its file's exact letter case.

**The Unreal Editor part is not yet confirmed on Linux.** Nobody on the project currently has Unreal Engine 5.8 or 5.9 installed on Linux, so we ask Linux users with Unreal Engine 5.8 or 5.9 to run the automated test suite and send in the report.

From a clone of this repository (run as a normal non-root user; no display or GPU is needed because the tests run with `-nullrhi`), **one command** compiles the plugin and runs all Level 2 Unreal automation tests:

```bash
python3 tools/run_unreal_tests.py --ue-root "<UE_ROOT>"
```

(Optional) To also run the standalone Level 1 C++ core tests first:

```bash
cmake -S core-tests -B core-tests/build -DCMAKE_BUILD_TYPE=Release
cmake --build core-tests/build --parallel
ctest --test-dir core-tests/build --output-on-failure
```

**Where to send the report:** Open a new issue using the **[Linux test report](../.github/ISSUE_TEMPLATE/linux-test-report.md)** template (`Issues → New issue → Linux test report`) and attach `build/unreal_report/index.json` (plus `build/unreal_report/UnrealAutomation.log` if anything failed). Once the first full passing report arrives, this section and `README.md` will link to it.

## Known limits in 0.2

- **Editor import only:** `0.2` imports `.skp` files in the Unreal Editor. Exporting from Unreal to `.skp` and loading `.skp` files at game runtime are not part of `0.2`.
- **Platforms and engine version:** Targets **Unreal Engine 5.8 and 5.9** on **Windows 11** and **Linux** (with the Unreal Editor part on Linux awaiting user confirmation as noted above). macOS and Unreal 5.7 and older are not supported.
- **Removed items and same-named files:** If you delete a component, material, or texture in SketchUp and reimport, Unreal keeps the previously created asset in the folder rather than deleting it. Importing two different `.skp` files that have the same file name into the same Content Browser folder shares `<FileName>/` and updates any assets whose names match (matching Unreal's FBX import behaviour).
- **Level reimport limits:**
  - In older SketchUp files (saved before SketchUp 2021), deleting one of several copies of the same component can shift the copies after it.
  - Renaming a component definition in an older SketchUp file makes its parts count as removed plus new.
  - Moving a part into another group or component counts as removed plus new.
  - **Undo** (`Ctrl+Z`) reverts the level actor changes, not the updated `.uasset` assets in the Content Browser.
- **Scenes as cameras:** Renaming a scene in SketchUp creates a new camera on the next import (a camera's reimport ID comes from its scene name), and perspective / parallel camera sizing assumes a 16:9 viewport.
- **SketchUp features not imported yet:**
  - Standalone loose edges, construction lines, and curves that do not bound a face
  - Text labels, dimensions, and section planes
  - Automatic Instanced Static Mesh (`ISM` / `HISM`) batching for repeated copies
- **Parts far from their own origin (>100 m):** When a component's geometry is drawn more than 100 m from its own local origin in SketchUp, OpenSKP 1.10.0 stores the mesh vertices relative to a local `mesh_origin` and folds that offset into the placed actor's transform (and removes it for child actors). World positions and overall model bounds stay exact, while that part's pivot sits near its geometry rather than at the far origin.
