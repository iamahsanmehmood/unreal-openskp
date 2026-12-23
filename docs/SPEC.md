# Specification for 0.1

What the plugin does, and how each SketchUp thing becomes an Unreal thing.

Each rule has a status:

- **Decided**: build it this way. It can still change through a [proposal](../CONTRIBUTING.md#changing-a-decision).
- **Proposed**: our best guess, not yet tried in Unreal. The issue that builds it confirms it or replaces it.
- **Open**: not decided yet. The issue that needs it must settle it first.

The reasons are in [DECISIONS.md](DECISIONS.md). The numbers in brackets, like (D-04), point there. The spike ([report](reports/spike.md)) tried the rules on the garden model in Unreal 5.8.3; most rules below were settled by it.

## 1. What the user gets

The plugin reads a `.skp` file and creates meshes, materials and textures, and a scene with every part in its place. It works without SketchUp installed, for files from SketchUp 3 up to SketchUp 2027.

There are two ways in, as for Unreal's own glTF import (**Decided, D-19**):

| The user | Gets |
| --- | --- |
| Uses **File → Import Into Level** | The assets, and the placed scene in the open level under one root actor |
| Drags the file into the Content Browser, or uses **Import** there | The assets only: one mesh per component, never one per placement |

The plugin targets Unreal Engine 5.8 and 5.9 from one source tree (D-07). Windows 11 is tested by the project. Linux is included too: the core is tested on Linux on every PR, and the editor part is tested by Linux users until a report confirms it (D-11).

## 2. Scope

**In 0.1**

| Feature | Section |
| --- | --- |
| Meshes with normals and texture coordinates | 5 |
| One mesh per component, used again for every copy | 5 |
| Materials: colour, texture, transparency | 6 |
| Front and back of faces | 7 |
| Hierarchy and names | 8 |
| Tags | 9 |
| Hidden things | 9 |
| Size and direction | 4 |
| Import again (reimport) | 10 |
| Damaged files | 11 |

**Not in 0.1** (some come later, see the end of this file)

Export to `.skp`. Import while the game runs. Scenes as cameras. Loose edges and curves. Attribute data as metadata. Text, dimensions and section planes. Collision, lightmaps and Nanite settings beyond the engine defaults. A Fab listing. macOS.

## 3. How the import works

```
.skp file
   |  OpenSKP C++ library 1.10.0  (openskp::build_instanced_scene)
   v
InstancedScene        metres, Y up; meshes stored once, placements as a tree
   |  OpenSKPCore     no Unreal code: converts to Unreal units and axes, picks names
   v
Import plan           plain C++ data: meshes, materials, textures, nodes
   |  OpenSKPImporter editor module: an Interchange translator and pipeline
   v
Static Meshes, Material Instances, Textures, and the placed scene
```

**The library (Decided, D-05).** The plugin reads files only through OpenSKP's C++ library, pinned to release 1.10.0 (tag `cpp-v1.10.0`). The copy inside the plugin is never edited. If the library has a bug or is missing something, open an issue in this repository; the maintainers fix it in OpenSKP and release it. The changes the spike asked for are tracked in iamahsanmehmood/openskp#833.

**Two layers (Decided, D-06).** The work is split in two so that most of it can be tested in seconds without starting Unreal:

- `OpenSKPCore` has no Unreal headers. It takes the library's scene and makes the import plan: positions in Unreal units, names, material list, colours. The same folder is built by Unreal's build tool (as a module) and by plain CMake (`core-tests/`).
- `OpenSKPImporter` is the editor module. It turns the import plan into Interchange nodes and should hold as little logic as possible.

Rules that keep `OpenSKPCore` building in both:

1. Its public header defines `DLLEXPORT`/`DLLIMPORT` itself when Unreal has not (`__declspec` on MSVC, `visibility("default")` on GCC and Clang), because it includes no Unreal header.
2. Memory it allocates is freed inside it. Unreal's modules replace `operator new`/`delete`, so the import plan is handed over through a class with an out-of-line destructor in `OpenSKPCore`, never freed inline in `OpenSKPImporter`.
3. File paths: CMake builds it as C++17, Unreal as C++20, where `u8path` is deprecated and `u8string()` returns `std::u8string`. Convert UTF-8 paths in one helper that compiles in both.

**Import system (Decided, D-08): Interchange.** A translator (`UOpenSKPTranslator`, with mesh and texture payloads) registered for `.skp`, and our own pipeline (`UOpenSKPPipeline`), registered for that translator so that every way in uses it.

**The pipeline's settings (Decided, D-18).** Interchange's generic pipeline changes geometry by default. Ours fixes these values, whatever the project's defaults are:

| Setting | Value | Why |
| --- | --- | --- |
| `bBakeMeshes` | false | One mesh per component, not one per placement (the default turned 13 meshes into 99) |
| `bRecomputeNormals` | false | Normals come from the library (section 5) |
| `bKeepSectionsSeparate` | true | One section per material (section 5) |
| `bRemoveDegenerates` | false | Every triangle the library gives is kept |
| `bBuildNanite` | false | Engine default for 0.1; the class default is true, so it must be set |

### What the library gives you

One call does the reading. These are the parts of `openskp::InstancedScene` the plugin uses (`include/openskp/instanced_scene.hpp`, `scene.hpp`):

| Field | What it is |
| --- | --- |
| `mesh_resources` | Each distinct geometry, stored once. A resource has `primitives`: one per material, with `positions`, `normals`, `uvs`, `indices`. |
| `scene_hierarchy` | The tree of placements. A node has `name`, `definition_name`, `layer` (the tag), `hidden`, `matrix` (relative to its parent), `mesh_resource_id` and `children`. |
| `gltf_materials` | Name, base colour (sRGB, see section 6), texture index, `double_sided`. |
| `textures` | The image bytes as stored in the file, with their type and file name. No duplicates. |
| `layer_hidden` | For each tag, whether it is switched off in the file. |
| `bounds` | The box around the whole placed model. |
| `pages` | Saved scenes with their cameras. Not used in 0.1. |

`ParseOptions` stays at its defaults in 0.1.

**Errors (Decided).** The library throws C++ exceptions (`openskp::SkpParseError` and standard ones). Every call into it goes through one place that catches them all. No exception may reach Unreal code.

## 4. Size and direction

**Decided, D-09**, and the first thing the tests check.

SketchUp works in inches, Z up, right-handed. Unreal works in centimetres, Z up, left-handed. The library's scene is in metres, Y up.

| From | To Unreal (X, Y, Z) in cm |
| --- | --- |
| Library scene point (x, y, z) in metres | (x, z, y) × 100 |
| The same thing as a SketchUp point (x, y, z) in inches | (x, −y, z) × 2.54 |

So SketchUp's blue axis stays up, and Y is flipped because Unreal is left-handed. Normals go through the same axis change as positions.

**Triangle corner order: keep it as the library gives it (Decided).** The axis swap mirrors the geometry, and Unreal's rule for which side of a triangle is the front is mirrored too, because Unreal is left-handed. The two cancel. The spike measured it on all 616 triangles of the garden model: 616 face the right way with the order kept, 0 with it reversed. A picture with every material one-sided showed no inside-out face.

A node's `matrix` goes through the same change (M_Unreal = C · M · C⁻¹, where C swaps the second and third axes, and the translation × 100), so that a nested, rotated, scaled or mirrored placement lands exactly where SketchUp shows it. For a mirrored placement Unreal reverses the culling itself when the transform's determinant is negative; do not change the mesh for it.

**Skewed placements (Decided, #12).** SketchUp allows a component or group to be rotated inside a parent that is stretched along one axis, producing shear that Unreal's `FTransform` (location, rotation, scale) cannot represent. `OpenSKPCore` simulates Unreal's `FTransform` hierarchy for every placement with a mesh and compares its vertices against SketchUp's exact world positions:

- When every vertex lands within `0.01 cm`, nothing changes (all non-skewed placements and models without skewed parts keep the exact same meshes, names, and transforms).
- When any vertex differs by more than `0.01 cm`, `OpenSKPCore` keeps the placement's decomposed local rotation and scale (adjusting only its local pivot translation if an ancestor's shear moved the pivot) so the actor still shows its real turn in Unreal, and bakes only the residual linear transform `B = L_exact · W_ue⁻¹` (always `det(B) > 0`, so triangle winding stays intact) into a Static Mesh variant, transforming vertex normals by `(B⁻¹)ᵀ`. Placements sharing the same source mesh and quantized `B` reuse one Static Mesh asset.

**Check.** The garden model's box in Unreal is from (−4000, −3000, 0) to (4000, 4000, 506.072) cm, within 0.1 cm. It is in [tests/expected/garden_studio.json](../tests/expected/garden_studio.json) under `bounds.unreal_cm`. The model is not mirrored: the deck is on the side SketchUp shows it. No face is inside out: with a one-sided test material, every wall is visible from outside. A level 1 test compares the triangle normals computed from the corners with the library's normals.

The [baseline report](reports/baseline.md) found that Epic's Datasmith route puts the model in exactly the same place.

## 5. Meshes

| SketchUp | Unreal | Status |
| --- | --- | --- |
| A component definition or group (one `mesh_resource`) | One Static Mesh asset | Decided |
| Each material used in it (one `primitive`) | One section with its own material slot. Slots are ordered by the material's asset name (section 8), A to Z. | Decided |
| Geometry that is not in any component | One Static Mesh named after the file | Decided |
| Every copy of a component (a node with `mesh_resource_id`) | A Static Mesh actor that uses the same asset | Decided |
| The same component painted differently in two places | Two assets. The library already gives two resources (see `variant_key`). | Decided |
| A placement skewed by rotation inside a non-uniformly stretched parent | A shared skewed Static Mesh variant (`<Name>_skewed`, `<Name>_skewed_2`, …) with the shear and corrected normals baked in (section 4). Placements with the same skew share one asset; unskewed placements keep the original asset. | Decided |

- Normals and texture coordinates come from the library as they are. Do not recompute normals (D-18). Hard and soft edges follow from the library's vertex normals.
- Do not rely on the order in which the library lists primitives or materials. It is not the same in every language version of OpenSKP (iamahsanmehmood/openskp#285), and the expected numbers were made with the Python one. Find things by name; that is why the slots are ordered A to Z. Where a material name repeats, find the material by name, colour and Two Sided together (section 8).
- A component placed 40 times creates one mesh asset, not 40. The garden model has 99 placed parts and 13 meshes.
- Instanced Static Mesh components for many copies of one mesh are a later improvement, not 0.1.
- Collision, lightmap UVs and Nanite: the engine defaults in 0.1, with Nanite set off explicitly (D-18) (**Decided**).

**Check.** For each mesh in the expected numbers: the number of sections, the material on each section, and the triangle count match. The vertex count is not compared, because Unreal splits vertices by its own rules. If Unreal's mesh build removes triangles, say so in the report; do not loosen the test.

## 6. Materials and textures

| SketchUp | Unreal | Status |
| --- | --- | --- |
| A material | A Material Instance of a parent material that ships with the plugin (D-15) | Decided |
| Colour (`base_color_factor`) | The `BaseColorFactor` parameter, converted to linear (D-17) | Decided |
| Texture | Texture asset made from the image bytes in the file; `BaseColorFactor` is `(1, 1, 1, alpha)` unless `colorized` is set | Decided |
| Texture with opacity 1 | A masked parent material (clip 0.5), as OpenSKP's glTF writer does | Decided |
| Opacity below 1 (alpha in the colour) | A translucent parent material | Decided |
| `double_sided` | A Two Sided parent material | Decided |
| One image used by several materials | One texture asset | Decided |

**Colours (Decided, D-17).** The library's scene gives each colour as the SketchUp value divided by 255. That is sRGB, even though the field has glTF's name (iamahsanmehmood/openskp#832). Unreal's material parameters are linear, so `OpenSKPCore` converts red, green and blue with the sRGB formula (IEC 61966-2-1). Alpha is not converted. When a material has a texture and is not colorized (`colorized` false on the scene material), `OpenSKPCore` sets `BaseColorFactor` to `(1, 1, 1, alpha)` with alpha unchanged, following OpenSKP's glTF writer (`packages/cpp/src/glb.cpp`); when a textured material is colorized (`colorized` true), the plugin uses the stored image bytes without the colour baked in, so `BaseColorFactor` keeps the colour converted to linear like an untextured material. The import plan keeps both values: `base_color_linear` is the factor sent to Unreal, and `base_color_srgb` keeps the library's sRGB value for the test comparison with the expected numbers (within 1/255).

**Parent materials (Decided, D-15).** Six assets in `OpenSKP/Content/Materials/`, with no static switches:

| Parent | Blend mode | Two Sided |
| --- | --- | --- |
| `M_OpenSKP_Opaque` | Opaque | no |
| `M_OpenSKP_Opaque_TwoSided` | Opaque | yes |
| `M_OpenSKP_Masked` | Masked (clip 0.5) | no |
| `M_OpenSKP_Masked_TwoSided` | Masked (clip 0.5) | yes |
| `M_OpenSKP_Translucent` | Translucent | no |
| `M_OpenSKP_Translucent_TwoSided` | Translucent | yes |

Each one multiplies the texture parameter `BaseColorTexture` (a 1 × 1 white texture by default, also in `OpenSKP/Content/`) by the vector parameter `BaseColorFactor`. Opacity is the texture's alpha times the factor's alpha. Roughness 0.8, metallic 0. The translator creates Material Instance nodes of these parents. It does not let Interchange pick a parent: its default parent ignored the translucent blend mode in the spike, so the glass came out opaque.

- Names are the SketchUp names. Section 8 has the rule for characters Unreal does not allow, for materials with no name, and for a name that appears twice.
- Texture size in SketchUp (how big one tile is on the face) is already inside the texture coordinates. Do not scale them again.
- The texture's V coordinate becomes `1 − V` (**Decided**). OpenSKP emits SketchUp's texture coordinates with `(0, 0)` at the bottom-left of the image (`+V` up), whereas Unreal samples `UTexture2D` from the top-left (`+V` down); checked on `Cedar cladding` and `Deck boards` against the reference pictures.

**Check.** 18 materials and 4 textures for the garden model. Names, colours (sRGB, within 1/255), which have a texture, and Two Sided all match the expected numbers. `Glass` uses a translucent parent.

## 7. Front and back of faces

This is where the current tools go wrong most often, so it has its own section. **Decided, D-10.**

In SketchUp a face has two sides, and each can have its own material. Unreal draws one side of a triangle unless the material is Two Sided.

The library has already worked this out:

- When both sides look the same, the material has `double_sided` set. Use a Two Sided parent.
- When the back differs from the front, the back comes as extra triangles facing the other way, listed in `back_triangles`, with their own material.
- `unpainted_back` marks the back copies of faces that have no paint on either side. Import them like any other triangles.

Rules:

1. Import every triangle the library gives, front and back.
2. Never "fix" a face by flipping it or by recomputing normals.
3. The result looks like SketchUp from both sides.

**Check.** A test model with a different material on each side (the maintainers provide it) shows the right material from each side. Pictures from both sides go in the report.

## 8. Hierarchy and names

| SketchUp | Unreal | Status |
| --- | --- | --- |
| The model | One root actor named after the file | Decided |
| A component instance or group (a node) | An actor under its parent, at the node's transform | Decided |
| A node with no geometry of its own | An empty actor that keeps its children together | Decided |
| Node `name` | The actor's label, unchanged (spaces kept, no number added) | Decided |
| Definition name | The mesh asset's name | Decided |

- Asset names: replace characters Unreal does not allow with `_`. If two names end up the same, add `_2`, `_3`: for meshes and textures in the order the library gives them, for materials in the fixed order below. Names are compared without regard to case. The same file always gives the same names, so reimport finds its assets.
- Material names (**Decided**, D-20). A material with no name is called `Default`, the name SketchUp itself shows for unpainted faces. The library gives such materials for the style's front and back face colours, and does not say which is which. When several materials end up with the same asset name, the first in this order keeps the name and the next ones get `_2`, `_3`:
  1. a material that has a SketchUp name, before one that has none;
  2. by SketchUp name, in character code order;
  3. one-sided before Two Sided;
  4. by colour: red, then green, blue and alpha, each as a whole number from 0 to 255 (the sRGB value × 255, rounded), lowest first;
  5. no texture before a texture, then by the texture's file name;
  6. opaque, then masked, then translucent.

  A number that would give a name already in use is skipped. Materials that are still equal look the same in every way and keep the library's order. The library's own order is not used before that, because it differs between the language versions (section 5).
- Actor labels keep the SketchUp name as it is. Forty `Deck board` actors are all labelled `Deck board`; Unreal's own names for them may differ, the labels do not.
- The original SketchUp names are also stored on the assets and actors as Interchange user-defined attributes. For a material with no name the stored name is empty.
- All assets from one file go in one folder named after the file, with `StaticMeshes`, `Materials` and `Textures` inside: Interchange's own subfolders (**Decided**).
- When `name_is_generated` is true, the name was made up by the library because the file has none. Use it anyway.
- A mirrored placement (negative scale) must show its faces the right way out (section 4).

**Check.** The actor tree matches `hierarchy` in the expected numbers: same names and same parents.

**Check (materials).** `unpainted.skp` gives `Default` (110, 130, 180, the style's back colour), `Default_2` (235, 215, 170, its front colour), `Pink` (one-sided) and `Pink_2` (Two Sided), next to `Orange`, `Slate` and `Teal`. `two_sided.skp` gives `Default` (164, 178, 187) and `Default_2` (255, 255, 255). A level 1 test checks both.

## 9. Tags and hidden things

**Decided, D-16.**

| SketchUp | Unreal |
| --- | --- |
| A tag (layer) on a node | The actor's Layer with the same name (`AddLayerName` on the scene node) |
| A tag switched off in the file (`layer_hidden`) | Its actors are imported but not visible |
| A hidden instance (`hidden`) | The actor is imported but not visible |
| A hidden face | Left out. This is the library's default. |

Nothing is thrown away because it is hidden. Visibility uses saved flags so hidden things stay hidden when the level is saved and opened again, and the user can show them again in Unreal:

| Hidden in SketchUp | Saved Unreal flags | Show again in the editor | Show again in game |
| --- | --- | --- | --- |
| Hidden instance (`hidden`) | `bHiddenEd` (with session visibility initialized hidden) and `bHidden` (**Actor Hidden In Game**) on the actor | Click the eye icon in the Outliner (and clear `bHiddenEd` in Details so it stays visible after reopening the level) | Clear **Actor Hidden In Game** in the Details panel |
| Child of a hidden group (or of a group on a switched-off tag) | `bHiddenEd` and `bHidden` (**Actor Hidden In Game**) on the child actor, because Unreal does not pass a parent actor's visibility down to attached child actors | Click the eye icon in the Outliner (and clear `bHiddenEd` in Details so it stays visible after reopening the level) | Clear **Actor Hidden In Game** in the Details panel |
| Actor on a switched-off tag (`layer_hidden`) | Layer visibility (`ULayer`, saved in `ULevel` asset user data for imported layers because `UWorld::Layers` is transient in Unreal 5.8/5.9) and `bHidden` (**Actor Hidden In Game**) on the actor | Switch the Layer on in the Layers panel | Clear **Actor Hidden In Game** in the Details panel |

Tags with no actors on them do not appear in the Layers panel in 0.1.

**Check.** The number of actors on each tag matches `tags` in the expected numbers.

## 10. Import again

**Decided.** Importing the same `.skp` file again updates both the imported assets **and** the actors already placed in the level in place, without creating duplicates.

### Assets (meshes, materials, textures)

- Importing again into the same Content Browser folder — or right-clicking an imported Static Mesh, Material Instance, Texture, or `SceneImport_<model>` asset and choosing **Reimport** — updates existing assets in place. Node IDs are built deterministically from the asset names of section 8, never from memory addresses or timing-dependent counters.
- Two different `.skp` files with the same file name imported into the same Content Browser folder share `<file>/` and update any assets whose names match, the same as Unreal's FBX import.
- When a definition, material or texture is removed from the model between imports, its old asset stays in the folder (Unreal does not delete assets on reimport).

### Placed actors in a level

Both **File → Import Into Level…** (choosing the same Content Browser folder into the same open level) and right-clicking **`SceneImport_<model>` → Reimport** update existing level actors in place.

**When it updates vs. when it makes a new copy.** Matching is keyed on the `SceneImport_<model>` package path (`OpenSKP.SceneImportKey`) within the target level:

- Importing into the **same Content Browser folder** and **same level** updates the existing actors in place.
- Importing into a **different Content Browser folder** creates a separate copy in the same level (use this if you want to place the same model twice on purpose).
- Importing into a **different level** places a new copy in that level and leaves the first level untouched.

**Stable placement IDs.** Each placed node carries a deterministic hierarchical placement ID rooted at `root`, stored on the actor's root component (`UInterchangeAssetUserData`) as `OpenSKP.PlacementUid` alongside `OpenSKP.SceneImportKey`:

- **SketchUp 2021 and newer (VFF):** Each placement carries an instance GUID from the `.skp` file (`g_<UPPER_HEX_GUID>`), combined along the parent chain (`root/g_.../g_...`) so repeated instances of nested components always receive distinct, stable IDs even if an instance is renamed or reordered. If two direct siblings under the same parent ever share a GUID, a `_<ordinal>` suffix disambiguates them.
- **Older SketchUp files (before 2021) and loose root geometry:** Files without per-instance GUIDs build each step from the parent path, the component definition name (falling back to the instance name), and its 0-based ordinal among siblings sharing that definition (`root/p_<Definition>_<ordinal>/...`).

Because both `OpenSKP.SceneImportKey` and `OpenSKP.PlacementUid` are serialized on the actors in the level, reimporting still matches every actor after saving the level, closing it, and opening it again.

**What changed in SketchUp:**

| What changed in SketchUp | What happens in Unreal |
| --- | --- |
| A component or group moved, turned or scaled | The same actor gets the new transform. |
| A component or group changed shape | Its mesh updates in place and actors keep using it. |
| A component or group was renamed | The same actor gets the new label (and updated `OpenSKP.SketchUpName` metadata). |
| A component or group moved to another tag, or was hidden or shown | The actor follows (section 9). Only its previous SketchUp tag Layer is replaced; unrelated user-added Unreal Layers stay. |
| A new component or group was added | A new actor appears under the right parent. |
| A component or group was deleted | Its actor is removed from the level, and only that actor. |

**What you changed in Unreal:**

| What you changed in Unreal | What happens on reimport |
| --- | --- |
| You added actors to the level (also under imported actors, including under one that gets deleted) | They stay. User actors attached to a deleted imported actor are detached in world space onto the nearest surviving ancestor (or the level root) before the imported actor is removed. |
| You added components to an imported actor (lights, triggers, scripts) | They stay. |
| You changed materials on an imported actor (component material overrides) | They stay. OpenSKP only sets materials on the Static Mesh assets, never on actor `OverrideMaterials`, so any material override on an actor always comes from the user and is left untouched on reimport. |
| You moved, turned or scaled an imported actor in Unreal | It goes back to its place in the file. |

**Undo:** All level actor changes performed by a reimport happen in **one** Unreal Editor Undo step (`Ctrl+Z`). Asset (`.uasset`) updates remain outside Unreal's level undo buffer, matching Unreal's standard asset reimport behaviour.

**Out of scope:** Deleting assets of removed materials or components; watching the `.skp` file on disk for automatic reimport; exporting changes back to SketchUp.

**Check.**
1. Core placement IDs: same file produces identical IDs, and no two placements in any test model share an ID (including `nested_levels.skp` and the `reimport_*` pairs).
2. Import `garden_studio.skp` (and its 2017 and 2025 variants) twice into the same level: `99` placed parts (`100` actors including root), not `198`, and the same asset count.
3. Every row of both tables passes on both `reimport_before_2021.skp → reimport_after_2021.skp` and `reimport_before_classic.skp → reimport_after_classic.skp`, via both **Import Into Level…** and **`SceneImport_<model>` → Reimport**, after saving and reloading the level, and **one** Undo restores the level.

## 11. Damaged files

**Decided.** A file that cannot be read gives one clear message in Unreal's Message Log with the library's own error text. It creates no assets and never crashes the editor.

The file must be read and checked before any Interchange node is made. In the spike, a translator that failed during **Import Into Level** still left an empty `SceneImport_<name>` asset behind, and the import reported success.

**Check.** Three files: zero bytes, a text file renamed to `.skp`, and a real model cut in half. Each gives a message and no assets.

## 12. Speed

No limit is set yet. Every test report gives the import time for each test model, so that we see changes. The spike imported the garden model in 0.34 s (headless) and 0.45 s (editor) on a Ryzen 5 3600; reports are compared with that.

## 13. Folder layout

**Decided, D-06.**

```
OpenSKP/                     the plugin; this folder goes into a project's Plugins folder
  OpenSKP.uplugin
  Config/FilterPlugin.ini    packaging filter for RunUAT BuildPlugin (Fab 4.3.7.3.b)
  Resources/Icon128.png      128 x 128 plugin icon from the OpenSKP logo
  Content/Materials/         the six parent materials and the white texture (section 6)
  Source/
    ThirdParty/openskp/      OpenSKP C++ 1.10.0, not edited (includes its vendored third_party/stb/)
    ThirdParty/miniz/        miniz, not edited
    OpenSKPCore/             no Unreal headers: scene to import plan
    OpenSKPImporter/         editor module: the Interchange translator and pipeline
    OpenSKPTests/            Unreal automation tests
core-tests/                  CMake project: builds OpenSKPCore without Unreal and tests it
tests/models/                test .skp files
tests/expected/              expected numbers, one JSON file per model
tools/                       scripts
docs/
```

What building the library inside Unreal needs, all in `OpenSKPCore.Build.cs` or in files outside `ThirdParty/`:

- exceptions on; RTTI stays off (the library does not use it);
- no precompiled headers and no unity build, until openskp#833 removes the name clashes;
- shadowing warnings off for the library's sources, until openskp#833 renames those variables;
- `OPENSKP_STATIC_DEFINE`, and the two export headers that the library's CMake would generate (`openskp/export.hpp`, `miniz_export.h`), kept under `OpenSKPCore/Private/ThirdPartyGenerated/`;
- the library's glTF and Fragments exporters (`glb.cpp`, `instanced_glb.cpp`, `fragments_export.cpp`) and `wasm_api.cpp` left out, which removes TinyGLTF, nlohmann/json and FlatBuffers.

## 14. Scenes as cameras

**Decided (#13).** Saved SketchUp scenes (`InstancedScene::pages`, the tabs above the model) arrive on **File → Import Into Level…** as Unreal `ACameraActor`s so users can look through prepared SketchUp views straight away.

| In SketchUp | In Unreal |
| --- | --- |
| A scene that saves its camera (`use_camera` not false, with `eye`, `target`, `up`) | A standard `ACameraActor` labelled with the scene's SketchUp name |
| Camera `eye`, `target` and `up` (stored in SketchUp inches, Z up) | Converted as in section 4: `(x, −y, z) × 2.54` cm, orthonormal left-handed camera frame (`+X` forward, `+Y` right = `up × forward`, `+Z` up = `forward × right`) |
| Field of view (perspective) | SketchUp stores the vertical angle; `OpenSKPCore` converts it to Unreal's 16:9 horizontal angle: `2 · atan(tan(vfov / 2) · 16 / 9)` |
| Parallel projection (`parallel` true, e.g. `Plan`) | An orthographic `ACameraActor` with `OrthoWidth = ortho_height_cm × 16 / 9` (same visible height in 16:9) |
| A scene that does not save its camera (`use_camera == false` or missing camera vectors) | No camera |
| All cameras of a file | Grouped under one empty actor labelled `Scenes` attached under the model root actor, with no SketchUp tag Layers |

- **Import Into Level only (D-19):** Content Browser imports create no cameras and no `Scenes` actor.
- **Import dialog toggle:** `UOpenSKPLevelPipeline` exposes **Import Cameras** (`bImportCameras`, on by default) so users can leave cameras out when desired.
- **Reimport:** `Scenes` and every camera carry deterministic placement UIDs (`root/scenes` and `root/scenes/c_<SanitizedName>_<ord>`) so reimporting updates cameras in place without duplicates.
- **Model bounds:** Model bounding-box checks measure placed mesh vertices only and never include camera positions.
- **Out of scope for #13:** Scene-level hidden tags (e.g. `Inside` hiding `Roof` and `Annotations`), styles, shadows, fog, section planes, and camera sequences.

**Check.**
1. Level 1 (`scenes_as_cameras`): every model's `cameras` matches `views` in `tests/expected/*.json` (positions within `0.1 cm`, forward/up angles within `0.1°`, perspective/orthographic mode, 16:9 horizontal FOV and ortho height), plus synthetic checks that scenes without `use_camera` emit no camera.
2. Level 2 (`OpenSKP.Cameras.*`): verifies `garden_studio.skp` creates `Scenes` + 4 cameras (`Garden`, `Deck`, `Inside`, `Plan`) on Import Into Level, `0` actors on Content Browser import, exact transforms/projections/FOV/OrthoWidth, model bounds excluding cameras, in-place reimport without duplicates, and `bImportCameras = false` skipping `Scenes` and all cameras.
3. Level 3: pictures rendered through all 4 imported cameras of `garden_studio.skp` compared next to `tests/reference/`.

## 15. Attribute data on the actors

**Decided (#14).** SketchUp attribute dictionaries (`InstancedNode::attribute_dictionaries`) and Dynamic Component properties (`InstancedNode::properties`) arrive on each placed actor's root component (`UInterchangeAssetUserData::MetaData`, runtime module) on **File → Import Into Level…**, so BIM, facility, and custom metadata can be inspected in the Details panel and read from Blueprint, Python, or C++ in both Editor and packaged builds.

| In SketchUp | Key in `UInterchangeAssetUserData::MetaData` |
| --- | --- |
| Dynamic Component property (`InstancedNode::properties`) | `dynamic_attributes.<key>` |
| Attribute dictionary entry (`InstancedNode::attribute_dictionaries`) | `<dictionary>.<key>` |
| Empty string value (`""`) | Stored as an empty string (`""`), never dropped |
| Non-English UTF-8 text | Preserved verbatim |
| Node with no SketchUp attributes | No extra keys (only the plugin's own `OpenSKP.*` keys) |

- **Reserved-prefix guard:** SketchUp dictionaries named `OpenSKP` (any letter case) or starting with `Interchange` (any letter case) are never allowed to overwrite plugin or engine metadata (`OpenSKP.*`, `Interchange*`). Colliding keys are skipped, each skipped key emits a warning in Unreal's Message Log (`UInterchangeResultWarning_Generic`) and `LogOpenSKP`, and plugin `OpenSKP.*` keys are always written last.
- **Reimport syncing:** Reimporting updates modified SketchUp attribute values, adds newly added keys, and removes SketchUp keys that were deleted from the `.skp` file, while leaving plugin `OpenSKP.*` and engine `Interchange*` keys intact.
- **Persistence:** Because `UInterchangeAssetUserData::MetaData` is serialized on the actor's root component, all SketchUp attributes survive saving the level (`.umap`), unloading it, and reopening it.

**Check.**
1. Level 1 (`actor_attributes`): every node's collected attributes on `tests/models/attributes.skp` match `tests/expected/attributes.json`, every other test model emits zero SketchUp attributes, and synthetic dictionaries with reserved prefixes (`OpenSKP`, `openskp`, `Interchange`, `InterchangeCustom`) are skipped and reported in `skipped_reserved_attribute_keys`.
2. Level 2 (`OpenSKP.Attributes.ImportReadbackAndReimportSync` and `OpenSKP.Attributes.SaveUnloadAndReloadPersistence`): verifies all keys and values (including empty strings, duplicate key names across dictionaries, and UTF-8 strings) on `Fire door`, `Wall assembly`, `Acoustic panel`, and `Plain block`, verifies reimport adds/updates/removes SketchUp keys without touching `OpenSKP.*`, and verifies full persistence across saving, unloading, and reloading a `.umap`.

## 16. After 0.1

In rough order: instanced components for many copies, loose edges, export to `.skp`, import while the game runs, macOS, Fab.
