# Specification for 0.1

What the plugin does, and how each SketchUp thing becomes an Unreal thing.

Each rule has a status:

- **Decided**: build it this way. It can still change through a [proposal](../CONTRIBUTING.md#changing-a-decision).
- **Proposed**: our best guess, written without Unreal in front of us. The spike (issue #2) confirms it or replaces it.
- **Open**: not decided yet. The issue that needs it must settle it first.

The reasons are in [DECISIONS.md](DECISIONS.md). The numbers in brackets, like (D-04), point there.

## 1. What the user gets

A user drags a `.skp` file into the Content Browser, or uses **Import**. The plugin reads the file and creates meshes, materials and textures, and a scene with every part in its place. It works without SketchUp installed, for files from SketchUp 3 up to SketchUp 2027.

0.1 targets Unreal Engine 5.8, on Windows 11 first and Linux second (D-07, D-11).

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
   |  OpenSKP C++ library 1.8.0  (openskp::build_instanced_scene)
   v
InstancedScene        metres, Y up; meshes stored once, placements as a tree
   |  OpenSKPCore     no Unreal code: converts to Unreal units and axes, picks names
   v
Import plan           plain C++ data: meshes, materials, textures, nodes
   |  OpenSKPImporter editor module: creates the Unreal assets
   v
Static Meshes, Materials, Textures, and the placed scene
```

**The library (Decided, D-05).** The plugin reads files only through OpenSKP's C++ library, pinned to release 1.8.0 (tag `cpp-v1.8.0`). The copy inside the plugin is never edited. If the library has a bug or is missing something, open an issue in this repository; the maintainers fix it in OpenSKP and release it.

**Two layers (Proposed, D-06).** The work is split in two so that most of it can be tested in seconds without starting Unreal:

- `OpenSKPCore` has no Unreal headers. It takes the library's scene and makes the import plan: positions in Unreal units, triangle order for Unreal, names, material list. It builds with plain CMake on any machine.
- `OpenSKPImporter` is the editor module. It turns the import plan into assets and should hold as little logic as possible.

**Which Unreal import system (Open, D-08).** Interchange is the expected choice, with a translator for `.skp` in the style of the engine's glTF translator. The other candidate is a Datasmith translator. The spike decides, with reasons.

### What the library gives you

One call does the reading. These are the parts of `openskp::InstancedScene` the plugin uses (`include/openskp/instanced_scene.hpp`, `scene.hpp`):

| Field | What it is |
| --- | --- |
| `mesh_resources` | Each distinct geometry, stored once. A resource has `primitives`: one per material, with `positions`, `normals`, `uvs`, `indices`. |
| `scene_hierarchy` | The tree of placements. A node has `name`, `definition_name`, `layer` (the tag), `hidden`, `matrix` (relative to its parent), `mesh_resource_id` and `children`. |
| `gltf_materials` | Name, base colour, texture index, `double_sided`. |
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

So SketchUp's blue axis stays up, and Y is flipped because Unreal is left-handed.

Flipping one axis mirrors the geometry, and that changes which side of a triangle counts as its front. The plugin must correct for it, so that every face that is a front in SketchUp is a front in Unreal. Whether that means reversing the order of each triangle's corners depends on Unreal's own rule for front faces; the spike confirms it on the garden model (**Proposed**: reverse the order). Normals go through the same axis change as positions.

A node's `matrix` goes through the same change, so that a nested, rotated, scaled or mirrored placement lands exactly where SketchUp shows it.

**Check.** The garden model's box in Unreal is from (−4000, −3000, 0) to (4000, 4000, 506.072) cm, within 0.1 cm. It is in [tests/expected/garden_studio.json](../tests/expected/garden_studio.json) under `bounds.unreal_cm`. The model is not mirrored: the deck is on the side SketchUp shows it. No face is inside out: with a one-sided test material, every wall is visible from outside.

The baseline report (issue #1) also notes where Epic's Datasmith route puts the same model. If it differs from this rule, we discuss which to follow.

## 5. Meshes

| SketchUp | Unreal | Status |
| --- | --- | --- |
| A component definition or group (one `mesh_resource`) | One Static Mesh asset | Decided |
| Each material used in it (one `primitive`) | One section with its own material slot. Slots are ordered by material name, A to Z. | Decided |
| Geometry that is not in any component | One Static Mesh named after the file | Decided |
| Every copy of a component (a node with `mesh_resource_id`) | A Static Mesh actor that uses the same asset | Decided |
| The same component painted differently in two places | Two assets. The library already gives two resources (see `variant_key`). | Decided |

- Normals and texture coordinates come from the library as they are. Do not recompute normals.
- Do not rely on the order in which the library lists primitives or materials. It is not the same in every language version of OpenSKP, and the expected numbers were made with the Python one. Find things by name; that is why the slots are ordered A to Z.
- A component placed 40 times creates one mesh asset, not 40. The garden model has 99 placed parts and 13 meshes.
- Instanced Static Mesh components for many copies of one mesh are a later improvement, not 0.1.
- Collision, lightmap UVs and Nanite stay at the engine defaults in 0.1 (**Proposed**).

**Check.** For each mesh in the expected numbers: the number of sections, the material on each section, and the triangle count match. The vertex count is not compared, because Unreal splits vertices by its own rules. If Unreal's mesh build removes triangles, say so in the report; do not loosen the test.

## 6. Materials and textures

| SketchUp | Unreal | Status |
| --- | --- | --- |
| A material | A Material Instance of a parent material that ships with the plugin | Proposed |
| Colour (`base_color_factor`) | Base colour | Decided |
| Texture | Texture asset made from the image bytes in the file, multiplied by the colour as glTF does | Decided |
| Opacity below 1 (alpha in the colour) | A translucent parent material | Proposed |
| `double_sided` | Two Sided | Decided |
| One image used by several materials | One texture asset | Decided |

- Names are the SketchUp names. Section 8 has the rule for characters Unreal does not allow.
- The plugin ships a small number of parent materials (for example opaque, masked, translucent). The spike proposes the exact set.
- Texture size in SketchUp (how big one tile is on the face) is already inside the texture coordinates. Do not scale them again.

**Check.** 18 materials and 4 textures for the garden model. Names, colours (within 1/255), which have a texture, and Two Sided all match the expected numbers.

## 7. Front and back of faces

This is where the current tools go wrong most often, so it has its own section. **Decided, D-10.**

In SketchUp a face has two sides, and each can have its own material. Unreal draws one side of a triangle unless the material is Two Sided.

The library has already worked this out:

- When both sides look the same, the material has `double_sided` set. Make it Two Sided.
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
| The model | One root actor named after the file | Proposed |
| A component instance or group (a node) | An actor under its parent, at the node's transform | Decided |
| A node with no geometry of its own | An empty actor that keeps its children together | Decided |
| Node `name` | The actor's label | Decided |
| Definition name | The mesh asset's name | Decided |

- Asset names: replace characters Unreal does not allow with `_`. If two names end up the same, add `_2`, `_3` in the order the library gives them. The same file always gives the same names, so reimport finds its assets.
- All assets from one file go in one folder named after the file, with `Meshes`, `Materials` and `Textures` inside (**Proposed**).
- When `name_is_generated` is true, the name was made up by the library because the file has none. Use it anyway.
- A mirrored placement (negative scale) must show its faces the right way out.

**Check.** The actor tree matches `hierarchy` in the expected numbers: same names and same parents.

## 9. Tags and hidden things

| SketchUp | Unreal | Status |
| --- | --- | --- |
| A tag (layer) on a node | The actor's Layer with the same name | Proposed |
| A tag switched off in the file (`layer_hidden`) | Its actors are imported but not visible | Proposed |
| A hidden instance (`hidden`) | The actor is imported but not visible | Proposed |
| A hidden face | Left out. This is the library's default. | Decided |

Nothing is thrown away because it is hidden. The user can show it again in Unreal.

**Check.** The number of actors on each tag matches `tags` in the expected numbers.

## 10. Import again

**Proposed.** In 0.1, importing the same file again updates the meshes, materials and textures in place. It creates no second copies. Updating actors already placed in a level is 0.2, unless the spike finds that the chosen import system gives it for free.

**Check.** Import the garden model twice. The asset count is the same after the second import.

## 11. Damaged files

**Decided.** A file that cannot be read gives one clear message in Unreal's Message Log with the library's own error text. It creates no assets and never crashes the editor.

**Check.** Three files: zero bytes, a text file renamed to `.skp`, and a real model cut in half. Each gives a message and no assets.

## 12. Speed

No limit is set yet. Every test report gives the import time for each test model, so that we see changes. A limit is set after the spike.

## 13. Folder layout

**Proposed, D-06.**

```
OpenSKP/                     the plugin; this folder goes into a project's Plugins folder
  OpenSKP.uplugin
  Source/
    ThirdParty/openskp/      OpenSKP C++ 1.8.0 and miniz, not edited
    OpenSKPCore/             no Unreal headers: scene to import plan
    OpenSKPImporter/         editor module: import plan to assets
    OpenSKPTests/            Unreal automation tests
core-tests/                  CMake project: builds OpenSKPCore without Unreal and tests it
tests/models/                test .skp files
tests/expected/              expected numbers, one JSON file per model
tools/                       scripts
docs/
```

The library needs miniz. Its glTF and Fragments exporters need TinyGLTF and FlatBuffers, which the plugin does not use. The spike finds out whether those parts can simply be left out of the build. If the library must change for that, the maintainers change it.

## 14. After 0.1

In rough order: placed actors updated on reimport, scenes as cameras, attribute data as metadata, instanced components for many copies, loose edges, export to `.skp`, import while the game runs, macOS, Fab.
