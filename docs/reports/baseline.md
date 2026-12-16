# Baseline report: how `garden_studio.skp` reaches Unreal today

Issue: #1 (old number, see the note)  
Model tested: [`tests/models/garden_studio.skp`](../../tests/models/garden_studio.skp) (`720,002` bytes, SketchUp 17.0.1)  
Expected numbers: [`tests/expected/garden_studio.json`](../../tests/expected/garden_studio.json)  
Reference pictures: [`tests/reference/`](../../tests/reference/)

*Issue and PR numbers in this report are from the time before the repository was public; they are not the numbers used here now. #1 was the baseline report, #2 the spike.*

## Test environment

| Item | Version / details |
| --- | --- |
| Unreal Engine | `5.8.3` (changelist `58210709`, branch `++UE5+Release-5.8`) |
| OS | Windows 11 Pro 26H2 (OS Build `26300.9974`) |
| Compiler | MSVC `19.51.36248` (`x64`), Visual Studio 18 (2026) Community (toolset `14.51.36231`) |
| Route A converter | `openskp 1.8.0` (Python `3.11.3`, `mapbox_earcut 2.1.0`, `trimesh 5.2.2`) |
| Route B exporter | SketchUp Pro 2025 (`25.0.575`) with Epic Games Unreal Datasmith Exporter `5.8.3` (`UnrealDatasmithSketchUpExporter_5_8_300.msi`, SDK `5.8.3-58210709`) |
| Unreal project & level | Empty Blueprint project (`BaselineProject`, DX12 SM6, default settings), default `Template_Default` lighting (template floor removed so `Z = 0` does not z-fight with `Lawn`), no post-processing changes |

Both routes were imported with Unreal's default import settings and photographed at `1280 × 720` from the four saved SketchUp scenes in `tests/expected/garden_studio.json` (`Garden`, `Deck`, `Inside`, `Plan`). For `Inside`, actors on Unreal Layers `Roof` and `Annotations` (`hidden_tags`) were hidden before taking the picture.

---

## Summary across routes

| Metric | Expected (`garden_studio.json`) | Route A: `openskp convert` → `.glb` (Scene Import) | Route B: SketchUp Pro 2025 → `.udatasmith` |
| --- | --- | --- | --- |
| SketchUp required | No | No | Yes (SketchUp Pro + Windows/macOS MSI) |
| Static Meshes | `13` | `114` | `13` |
| Mesh sections (total) | `20` | `114` (`1` per mesh) | `20` |
| Triangles across Static Mesh assets | `616` | `2,632` (duplicated per placement) | `616` |
| Materials (`MaterialInterface`) | `18` | `18` (`MaterialInstanceConstant`) | `20` (`18` instances + `2` master `Material`s) |
| Textures (`Texture2D`) | `4` | `0` | `4` |
| Placed actors | `99` | `115` (`114` `StaticMeshActor` + `1` root `Actor`)\* | `105` (`99` `StaticMeshActor` + `1` `DatasmithSceneActor` + `5` `CineCameraActor`) |
| Geometry bounding box min (cm) | `(-4000.0, -3000.0, 0.0)` | `(-4000000.0, -3000000.0, 0.0)` | `(-4000.0, -3000.0, 0.0)`\*\* |
| Geometry bounding box max (cm) | `(4000.0, 4000.0, 506.072)` | `(4000000.0, 4000000.0, 506072.406)` | `(4000.0, 4000.0, 506.072)`\*\* |
| Geometry bounding box size (cm) | `8000.0 × 7000.0 × 506.072` | `8000000.0 × 7000000.0 × 506072.406` (`1000×`) | `8000.0 × 7000.0 × 506.072` |
| Conversion / export time | — | `10.69 s` (`openskp convert`) | `0.09 s` (SketchUp Datasmith export) |
| Unreal import time | — | `1.54 s` (Scene Import) / `3.86 s` (Content Browser) | `0.78 s` |

\* Dragging `garden_studio.glb` directly into the Content Browser (asset-only import) creates the same `114` Static Meshes, `18` Materials, and `0` Textures, and places `0` actors in the level. *File → Import Into Level…* (`InterchangeManager.import_scene`) creates those assets plus `1` `InterchangeSceneImportAsset` and spawns the `115` actors measured above.  
\*\* Across the `99` `StaticMeshActor`s. Including the `5` `CineCameraActor`s that Datasmith also spawns (`Plan` sits at `Z = 4000 cm` with a camera frustum mesh) expands the all-actor box to `(-4000.0, -3000.0, -835.0)` to `(4000.0, 4000.0, 5010.0)` cm.

---

## Route A: `openskp convert` → `garden_studio.glb` → Unreal 5.8.3

Command used:

```bash
pip install openskp==1.8.0
openskp convert tests/models/garden_studio.skp garden_studio.glb
```

This produced `garden_studio.glb` (`175,840` bytes) and `garden_studio_metadata.json` (`74,088` bytes) in `10.69 s`. Importing `garden_studio.glb` into Unreal 5.8.3 with default Interchange settings took **`1.54 s`** via Scene Import (`1.45 s`–`1.62 s` across runs) and **`3.86 s`** warm (`5.86 s` cold) via Content Browser asset-only import.

### Comparison against `tests/expected/garden_studio.json`

| Item | Expected | Unreal holds (Route A) | Notes |
| --- | --- | --- | --- |
| Static Meshes | `13` | `114` | Every component placement is duplicated, and multi-material components are split into one mesh per material (`1` section each, `2,632` triangles total). |
| Materials | `18` | `18` | `18` `MaterialInstanceConstant`s parented to `/InterchangeAssets/gltf/MaterialInstances/MI_Default_Opaque_DS`. |
| Textures | `4` | `0` | `garden_studio.glb` contains `0` textures and `0` images. |
| Actors | `99` | `115` (`114` mesh + `1` root) | `0` actors if imported via Content Browser drag-and-drop instead of Scene Import. |
| Bounding box (cm) | `(-4000, -3000, 0)` to `(4000, 4000, 506.072)` | `(-4000000, -3000000, 0)` to `(4000000, 4000000, 506072.406)` | `1000×` too large (`80 km × 70 km × 5.06 km`). |

### Four camera views (`1280 × 720`)

Because the imported model is `1000×` too large, the cabin is `5,060 m` tall while the expected cameras sit between `1.75 m` and `40 m` above the ground. Every camera in `views` is therefore trapped deep inside the oversized cabin or just above the `Lawn`/`Deck` seam:

| View | SketchUp reference (`tests/reference/`) | Route A in Unreal (`1280 × 720`) |
| --- | --- | --- |
| **Garden** | ![SketchUp Garden](../../tests/reference/garden_studio_garden.jpg) | ![glTF Garden](baseline/gltf_garden.jpg) |
| **Deck** | ![SketchUp Deck](../../tests/reference/garden_studio_deck.jpg) | ![glTF Deck](baseline/gltf_deck.jpg) |
| **Inside** | ![SketchUp Inside](../../tests/reference/garden_studio_inside.jpg) | ![glTF Inside](baseline/gltf_inside.jpg) |
| **Plan** | ![SketchUp Plan](../../tests/reference/garden_studio_plan.jpg) | ![glTF Plan](baseline/gltf_plan.jpg) |

### Four camera views after scaling the root actor by `0.001` (`1280 × 720`)

Here the root actor (`garden_studio_scene_0`) was scaled by `0.001` by hand so the model fits the expected cameras. These views show the missing textures, the solid opaque glass, and the roof that does not hide in `Inside`:

| View | SketchUp reference (`tests/reference/`) | Route A rescaled by `0.001` (`1280 × 720`) |
| --- | --- | --- |
| **Garden** | ![SketchUp Garden](../../tests/reference/garden_studio_garden.jpg) | ![glTF Garden rescaled](baseline/gltf_garden_rescaled.jpg) |
| **Deck** | ![SketchUp Deck](../../tests/reference/garden_studio_deck.jpg) | ![glTF Deck rescaled](baseline/gltf_deck_rescaled.jpg) |
| **Inside** | ![SketchUp Inside](../../tests/reference/garden_studio_inside.jpg) | ![glTF Inside rescaled](baseline/gltf_inside_rescaled.jpg) |
| **Plan** | ![SketchUp Plan](../../tests/reference/garden_studio_plan.jpg) | ![glTF Plan rescaled](baseline/gltf_plan_rescaled.jpg) |

### What is wrong or missing (Route A)

- **Size:** **1000× too large.** `openskp convert` writes coordinates in millimetres (`-40000` to `40000`) into glTF, whose specification defines `1 unit = 1 metre`. Unreal converts glTF metres to centimetres (`× 100`), inflating the `80 m × 70 m × 5.06 m` scene to `80 km × 70 km × 5.06 km`. Millimetres and no textures are the Python exporter's defaults (`units="mm"`, `textures=False`), and `openskp convert` has no option for either—so the file is not damaged; the defaults are wrong for glTF ([iamahsanmehmood/openskp#817](https://github.com/iamahsanmehmood/openskp/issues/817)).
- **Direction:** **Right (`+Z` is up).** The ground plane sits at `Z = 0.0 cm` and the tallest tree reaches `+Z` (`506072.406 cm`).
- **Mirrored or not:** **Not mirrored.** Rescaling the root actor to `0.001` to inspect the exterior confirms the cabin, deck (`+Y`), stepping stones, planters, furniture, and trees match SketchUp's layout with `0` negative-scale actors.
- **Reversed faces:** **None visible, and all materials are Two Sided.** Exterior walls, roof, furniture, and foliage face outward as expected, and all `18` Material Instances inherit `Two Sided = true` from `MI_Default_Opaque_DS` (`doubleSided: true` in the `.glb`).
- **Materials:** **All 4 textures are missing.** Every material imports as a flat linear colour (`Cedar_cladding`, `Deck_boards`, `Lawn`, and `Stone` have no texture maps, and their expected `MASK` mode becomes `BLEND_OPAQUE`). Millimetres and no textures are the Python exporter's defaults (`units="mm"`, `textures=False`), and `openskp convert` has no option for either, so the file is not damaged; the defaults are wrong for glTF ([iamahsanmehmood/openskp#817](https://github.com/iamahsanmehmood/openskp/issues/817)). Spaces in material names are replaced with underscores.
- **Transparency of the glass:** **Opaque.** In `garden_studio.glb`, `Glass` has `baseColorFactor` `[0.402, 0.6105, 0.7529, 0.3529]` but omits `"alphaMode": "BLEND"`. glTF defaults to `"OPAQUE"`, so Unreal assigns `MI_Default_Opaque_DS` (`BLEND_OPAQUE`) and the windows cannot be seen through.
- **Names:** **Mangled.** Static Meshes and actor labels are named `mesh_0_ROOT__Garden_studio_Cabin_146_90_57_ds`, `mesh_12_ROOT__Deck_board_Deck`, `mesh_56_ROOT__Planter_1_Furniture_180_96_62_ds`, concatenating mesh index, path, tag, RGB values, and `_ds`.
- **Hierarchy:** **Flattened and baked to world origin.** All `114` `StaticMeshActor`s sit under `garden_studio_scene_0` with `Location = (0, 0, 0)`, `Rotation = (0, 0, 0)`, `Scale = (1, 1, 1)` because instance transforms were baked into the mesh vertices. Multi-material components are split into separate actors (`Garden studio` becomes `5` actors; `Roof`, `Planter`, and each `Tree` become `2` actors each).
- **Tags:** **Missing.** `actor.layers` and `actor.tags` are empty (`[]`) on all `115` actors. Hiding `Roof` and `Annotations` for the `Inside` view hides `0` actors, so even at `0.001` scale the roof remains visible and blocks the interior.
- **Repeated components:** **Duplicated for every copy.** None of the repeated components share a Static Mesh (`114` meshes, each placed once: `40` `Deck board` meshes, `29` `Fence post` meshes, `16` `Tree` meshes across `8` trees, `8` `Stepping stone` meshes, `5` `Chair` meshes, and `4` `Planter` meshes across `2` planters).

---

## Route B: SketchUp Pro 2025 + Epic's Datasmith Exporter → Unreal 5.8.3

`tests/models/garden_studio.skp` was opened in SketchUp Pro 2025 (`25.0.575`) and exported with Epic's Unreal Datasmith Exporter `5.8.3` (`0.09 s`), producing `garden_studio.udatasmith` (`98,866` bytes) plus `garden_studio_Assets/` (`13` `.udsmesh` files and `4` `.png` files). Importing `garden_studio.udatasmith` into Unreal 5.8.3 via `DatasmithImporter` with default settings took **`0.78 s`**.

### Comparison against `tests/expected/garden_studio.json`

| Item | Expected | Unreal holds (Route B) | Notes |
| --- | --- | --- | --- |
| Static Meshes | `13` | `13` | Exact match on mesh count (`13`), total sections (`20`), and total triangles (`616`). |
| Materials | `18` | `20` | `18` `MaterialInstanceConstant`s in `Materials/` + `2` generated parent `Material` graphs in `Materials/Master/` (`Chair_white` and `Deck_boards`). |
| Textures | `4` | `4` | `Cedar_cladding` (`1024×1024`), `Deck_boards` (`512×512`), `Lawn` (`512×512`), `Stone` (`512×512`); source PNG byte sizes match expected JSON. |
| Actors | `99` | `105` (`99` `StaticMeshActor` + `1` root + `5` cameras) | Exact `99` `StaticMeshActor`s under `1` `DatasmithSceneActor` (`garden_studio`), plus `5` `CineCameraActor`s (`Garden`, `Deck`, `Inside`, `Plan`, `viewport_camera`). |
| Bounding box (cm) | `(-4000, -3000, 0)` to `(4000, 4000, 506.072)` | `(-4000.0, -3000.0, 0.0)` to `(4000.0, 4000.0, 506.072)` | Exact match across the `99` `StaticMeshActor`s (`(-4000, -3000, -835)` to `(4000, 4000, 5010)` if the `5` `CineCameraActor` frustum meshes are included). |

### Four camera views (`1280 × 720`)

| View | SketchUp reference (`tests/reference/`) | Route B in Unreal (`1280 × 720`) |
| --- | --- | --- |
| **Garden** | ![SketchUp Garden](../../tests/reference/garden_studio_garden.jpg) | ![Datasmith Garden](baseline/datasmith_garden.jpg) |
| **Deck** | ![SketchUp Deck](../../tests/reference/garden_studio_deck.jpg) | ![Datasmith Deck](baseline/datasmith_deck.jpg) |
| **Inside** | ![SketchUp Inside](../../tests/reference/garden_studio_inside.jpg) | ![Datasmith Inside](baseline/datasmith_inside.jpg) |
| **Plan** | ![SketchUp Plan](../../tests/reference/garden_studio_plan.jpg) | ![Datasmith Plan](baseline/datasmith_plan.jpg) |

### What is wrong or missing (Route B)

- **Workflow & platform:** Requires SketchUp Pro on Windows or macOS plus a version-matched external `.msi` installer (`UnrealDatasmithSketchUpExporter_5_8_300.msi`). Cannot run without SketchUp Pro or on Linux.
- **Size:** **Right.** The `99` `StaticMeshActor`s span `(-4000.0, -3000.0, 0.0)` to `(4000.0, 4000.0, 506.072)` cm (`8000.0 × 7000.0 × 506.072` cm).
- **Direction & coordinate alignment with `SPEC.md` (D-09):** **Exact match.** Datasmith places both geometry and exported SketchUp scene cameras using the exact rule in `SPEC.md` section 4 (`Unreal (X, Y, Z) cm = SketchUp (x, −y, z) inches × 2.54`), so models imported by our spec rule and by Datasmith line up with zero offset.
- **Mirrored or not:** **Not mirrored.** `0` negative-scale actors; all parts sit on the same sides as in SketchUp.
- **Reversed faces / Two Sided:** **All 20 materials are single-sided (`Two Sided = false`), breaking single-sheet faces from behind.** In `Inside` (`datasmith_inside.jpg`), the right-hand window is a single face whose normal points outward (`+X`), so from inside the cabin it is **backface-culled and disappears completely** (showing raw lawn outside), while the front window faces `+Y` toward the camera and renders solid.
- **Transparency of the glass:** **Broken (opaque from the front, culled from the back).** Datasmith exported `Glass` in `garden_studio.udatasmith` with `Base_Color = (R=0.401978, G=0.610496, B=0.752942, A=1.000000)` and no opacity/translucency expression, importing it as `BLEND_OPAQUE` under the opaque master material. From outside (`Garden`, `Deck`, and the front window in `Inside`), every window is a solid opaque blue panel.
- **Materials:**
  - Creates `2` extra generated parent `Material` assets in `Materials/Master/` named after whichever material was processed first (`Chair_white` for untextured materials, `Deck_boards` for textured materials), bringing the total to `20`.
  - **Drops SketchUp's colour tint on textured materials:** `Cedar_cladding`, `Deck_boards`, `Lawn`, and `Stone` sample only the texture via `UVEdit` (`UV_Tiling`) without multiplying by SketchUp's base colour factor, leaving `Cedar_cladding` noticeably lighter/more orange than the SketchUp reference.
  - Material slots on multi-section Static Meshes follow SketchUp's internal order (for `Garden_studio`: `Cedar_cladding`, `White_interior`, `Anthracite_frame`, `Glass`, `Oak_floor`) rather than alphabetical order.
- **Names:** Spaces in Static Mesh, Material, Texture, and Actor names are replaced with underscores (`Garden_studio`, `Deck_board`, `Fence_post`), and repeated actor labels receive numeric suffixes (`Deck_board`, `Deck_board_2`, …, `Deck_board_39` / `Fence_post_2`, …) instead of keeping `Deck board` and `Fence post` (original strings with spaces are stored only in `DatasmithUserData` metadata).
- **Hierarchy:** `1` root `DatasmithSceneActor` (`garden_studio`) parenting the `99` `StaticMeshActor`s (matching depth `1`), plus `5` extra `CineCameraActor`s (`Garden`, `Deck`, `Inside`, `Plan`, `viewport_camera`). Note that `Plan` is imported as a perspective `CineCameraActor` (`17.54 mm` focal length) rather than an orthographic camera.
- **Tags:** **Active tags preserved as Unreal `Layers`; unused tags dropped.** The `99` `StaticMeshActor`s carry the exact expected Unreal `Layer` counts (`Cabin: 1`, `Deck: 41`, `Fence: 30`, `Furniture: 9`, `Landscape: 17`, `Roof: 1`), so hiding `Roof` for `Inside` hid the roof actor cleanly. The `3` empty tags (`Annotations`, `Glazing`, `Layer0`) are not imported. Datasmith also adds `114` distinct internal `Actor.Tags` (`SU.DEPTH.*`, `SU.GUID.*`, `SU.PATH.*`).
- **Repeated components:** **Stored once and reused.** Each of the `13` Static Meshes is created once and referenced across all placements (`Deck_board` × `40`, `Fence_post` × `29`, `Stepping_stone` × `8`, `Tree` × `8`, `Chair` × `5`, `Planter` × `2`, and `1` each for the remaining `7` components) with per-actor transforms.
