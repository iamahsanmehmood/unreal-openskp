# Spike report: minimal `garden_studio.skp` importer for Unreal 5.8

Issue: #2 (old number, see the note)  
Spike branch (not merged, not in this repository): `spike/garden-import`  
Model tested: [`tests/models/garden_studio.skp`](../../tests/models/garden_studio.skp) (`720,002` bytes, SketchUp 17.0.1)  
Expected numbers: [`tests/expected/garden_studio.json`](../../tests/expected/garden_studio.json)  
Baseline report: [`docs/reports/baseline.md`](baseline.md) (#1)  
Reference pictures: [`tests/reference/`](../../tests/reference/)

*Issue and PR numbers in this report are from the time before the repository was public; they are not the numbers used here now. #1 was the baseline report, #2 the spike.*

## Test environment

| Item | Version / details |
| --- | --- |
| Unreal Engine | `5.8.3` (changelist `58210709`, branch `++UE5+Release-5.8`) |
| OS & hardware | Windows 11 Pro 26H2 (OS Build `26300.9974`), AMD Ryzen 5 3600, Radeon RX 5500 XT, 24 GB RAM |
| Compiler & CMake | MSVC `19.51.36248` (`x64`), Visual Studio 18 (2026) Community (toolset `14.51.36231`), CMake `4.5.1` |
| OpenSKP C++ library | `1.8.0` (tag `cpp-v1.8.0`, commit `fe47a09662e7847621a5752e514fe03f1b692d8a`, unmodified) |
| Bundled C dependencies | `miniz` (`77d0dce8627735138c51770d1799a1ef48f2117d`) + `stb_image.h` / `stb_image_write.h` (`488a70a3df62a4df1a736e9e56fb8836580c4888`), unmodified |
| Standalone C++ check | `tools/library_check` + `compare.py`: `ok    the C++ library matches tests/expected/garden_studio.json` |
| Level 1 (`core-tests`) | CMake + CTest (`Release`): `3/3` test suites passed (`garden_studio`, `damaged_file`, `sanitizer`) in `0.06 s` |
| Level 2 (`OpenSKPTests`) | Headless `UnrealEditor-Cmd` (`-nullrhi`): `3/3` automation tests passed in `0.49 s` (`0.341 s` import time) |
| Level 3 (pictures) | `UnrealEditor` (DX12 SM6), `Template_Default` lighting (template floor removed), `1280 × 720`, no post-processing changes |

---

## Measured numbers vs `tests/expected/garden_studio.json` and baseline routes

Textures, tags, and reimport were out of scope for `#2`. Everything in scope matches `tests/expected/garden_studio.json` cleanly:

| Metric | Expected (`garden_studio.json`) | Spike plugin (`spike/garden-import`) | Route A (`openskp convert` → `.glb`, #1) | Route B (SketchUp Pro → `.udatasmith`, #1) |
| --- | --- | --- | --- | --- |
| SketchUp required | No | **No** | No | Yes (SketchUp Pro + `.msi`) |
| Static Meshes | `13` | **`13`** | `114` | `13` |
| Mesh sections (total, A–Z) | `20` | **`20`** (ordered A–Z per mesh) | `114` (`1` per mesh) | `20` (SketchUp internal order) |
| Triangles across Static Mesh assets | `616` | **`616`** (`0` removed by Unreal) | `2,632` (duplicated per placement) | `616` |
| Materials (`MaterialInterface`) | `18` | **`18`** (`Glass` translucent; all Two Sided) | `18` (`Glass` opaque) | `20` (`Glass` opaque, single-sided) |
| Textures (`Texture2D`) | `4` | `0` *(out of scope for `#2`)* | `0` | `4` |
| Placed `StaticMeshActor`s | `99` | **`99`** (`+ 1` root `Actor` `garden_studio`) | `114` (`+ 1` root `Actor`) | `99` (`+ 1` root + `5` cameras) |
| Geometry bounding box min (cm) | `(-4000.0, -3000.0, 0.0)` | **`(-4000.000, -3000.000, 0.000)`** | `(-4000000.0, -3000000.0, 0.0)` | `(-4000.0, -3000.0, 0.0)` |
| Geometry bounding box max (cm) | `(4000.0, 4000.0, 506.072)` | **`(4000.000, 4000.000, 506.072)`** | `(4000000.0, 4000000.0, 506072.406)` | `(4000.0, 4000.0, 506.072)` |
| Geometry bounding box size (cm) | `8000.0 × 7000.0 × 506.072` | **`8000.000 × 7000.000 × 506.072`** | `8000000.0 × 7000000.0 × 506072.406` | `8000.0 × 7000.0 × 506.072` |
| Unreal import time | — | **`0.34 s`** (`-nullrhi`) / **`0.45 s`** (DX12 Editor) | `10.69 s` convert + `1.54 s` import | `0.09 s` export + `0.78 s` import |

Per-mesh verification across all `13` Static Meshes in Unreal (`LOD0`):

| Static Mesh | Expected sections / triangles | Unreal `LOD0` sections / triangles | Material slots (A–Z) | Placed actors |
| --- | --- | --- | --- | --- |
| `Chair` | `1` / `72` | `1` / `72` (`140` verts) | `Chair_white` | `5` |
| `Deck_board` | `1` / `12` | `1` / `12` (`21` verts) | `Deck_boards` | `40` |
| `Deck_frame` | `1` / `12` | `1` / `12` (`22` verts) | `Fence_timber` | `1` |
| `Desk` | `1` / `36` | `1` / `36` (`72` verts) | `Desk_birch` | `1` |
| `Fence_post` | `1` / `24` | `1` / `24` (`48` verts) | `Fence_timber` | `29` |
| `Fence_rails` | `1` / `72` | `1` / `72` (`128` verts) | `Fence_timber` | `1` |
| `Garden_studio` | `5` / `138` | `5` / `138` (`204` verts) | `Anthracite_frame`, `Cedar_cladding`, `Glass`, `Oak_floor`, `White_interior` | `1` |
| `Lawn` | `1` / `2` | `1` / `2` (`4` verts) | `Lawn` | `1` |
| `Planter` | `2` / `56` | `2` / `56` (`120` verts) | `Foliage_2`, `Terracotta` | `2` |
| `Roof` | `2` / `12` | `2` / `12` (`24` verts) | `Fascia`, `Roof_metal` | `1` |
| `Stepping_stone` | `1` / `32` | `1` / `32` (`54` verts) | `Stone` | `8` |
| `Table` | `1` / `104` | `1` / `104` (`168` verts) | `Table_teak` | `1` |
| `Tree` | `2` / `44` | `2` / `44` (`102` verts) | `Bark`, `Foliage_1` | `8` |
| **Total** | **`20` / `616`** | **`20` / `616`** | **`18` distinct materials** | **`99`** |

---

## Four camera views (`1280 × 720`)

Captured at the exact camera coordinates, up vectors, and horizontal FOV / orthographic width in `tests/expected/garden_studio.json`:

| View | SketchUp reference (`tests/reference/`) | Spike plugin in Unreal 5.8.3 (`1280 × 720`) |
| --- | --- | --- |
| **Garden** | ![SketchUp Garden](../../tests/reference/garden_studio_garden.jpg) | ![Spike Garden](spike/garden.jpg) |
| **Deck** | ![SketchUp Deck](../../tests/reference/garden_studio_deck.jpg) | ![Spike Deck](spike/deck.jpg) |
| **Inside** | ![SketchUp Inside](../../tests/reference/garden_studio_inside.jpg) | ![Spike Inside](spike/inside.jpg) |
| **Plan** | ![SketchUp Plan](../../tests/reference/garden_studio_plan.jpg) | ![Spike Plan](spike/plan.jpg) |

**What matches and what intentionally differs in `#2`:**
- **Size, placement, and camera alignment:** Exact match in all four views (`Garden`, `Deck`, `Inside`, and orthographic `Plan`) with zero rescaling or offset.
- **Translucent glass:** Unlike both baseline routes (#1), `Glass` imports with `BLEND_Translucent` (`Opacity = 0.3529`), so the cabin's white interior walls, oak floor, and birch desk are visible through the windows in `Garden`, `Deck`, and `Inside`.
- **Expected `#2` omissions:** Textures are not imported yet (`Cedar_cladding`, `Deck_boards`, `Lawn`, and `Stone` show their flat base colours), and tags (`D-16`) are not imported yet, so the `Roof` actor is not hidden on a `Roof` Layer in `Inside`. Lighting and shadows come from Unreal's default `Template_Default` sky/sun without SketchUp's black edge outlines.

### Single-sided winding check (`TwoSided = false`)

To prove visually that face winding is not masked by `TwoSided = true`, the model was re-imported into a clean level with `TwoSided = false` forced on all `18` materials:

| SketchUp reference (`Garden`) | Spike with `TwoSided = false` on all 18 materials (`1280 × 720`) |
| --- | --- |
| ![SketchUp Garden](../../tests/reference/garden_studio_garden.jpg) | ![Spike One-Sided Garden](spike/one_sided_garden.jpg) |

Every exterior wall, roof fascia, deck board, stepping stone, planter, table, chair, fence rail/post, and tree canopy remains solid and outward-facing with backface culling active.

---

## Answers to the eight spike questions

### 1. Import system (`D-08`): Interchange or Datasmith?

**Recommendation:** **Interchange** (`UInterchangeTranslatorBase` + `IInterchangeMeshPayloadInterface` + `IInterchangeTexturePayloadInterface`, paired with a dedicated `UOpenSKPPipeline : UInterchangePipelineBase`). Change `D-08` from **Open** to **Decided: Interchange**.

**What we tried and compared:**
- **Interchange (implemented and verified end-to-end in the spike):**
  - Registering a `.skp` translator (`GetTranslatorType() == Scenes`, `GetSupportedAssetTypes() == Materials | Meshes | Textures`) took one call in `FOpenSKPImporterModule::StartupModule()`.
  - `Translate(UInterchangeBaseNodeContainer&)` emits `UInterchangeSceneNode`s (placements), `UInterchangeMeshNode`s (one per `mesh_resource` with `SetSlotMaterialDependencyUid`), and material/texture nodes directly from `OpenSKPCore`'s `ImportPlan` in memory—no temporary files on disk.
  - `GetMeshPayloadData` fills `FMeshDescription` directly with positions, OpenSKP vertex normals, UVs, polygon groups, and hard/soft edges (`DetermineEdgeHardnessesFromVertexInstanceNormals`), preserving all `13` meshes, `20` sections, and `616` triangles in `0.34 s`.
  - Standard engine modules (`InterchangeCore`, `InterchangeNodes`, `InterchangeEngine`, `InterchangeImport`, `InterchangePipelines`) are built into Unreal 5.8 on both Windows and Linux with no optional plugin dependencies.
- **Datasmith (`IDatasmithScene` / `UDatasmithCustomAction` / `DatasmithImporter`, inspected against `#1`):**
  - Epic has shifted active scene/CAD/glTF importer development in UE 5.5–5.8 to Interchange (even Datasmith itself now has an Interchange translator bridge).
  - Datasmith requires enabling multiple `DatasmithImporter` / `DatasmithContent` plugins in user projects, attaches `UDatasmithAssetUserData` / `ADatasmithSceneActor` runtime classes, writes `.udsmesh`-style payloads, and adds numeric suffixes (`Deck_board_39`) to repeated actor labels (#1).
  - Nothing in `0.1` (`StaticMesh`, `MaterialInstanceConstant`, `Texture2D`, `AActor::Layers`, visibility, asset reimport) needs Datasmith-only machinery: `UInterchangeSceneNode` natively exposes `AddLayerName` and `SetCustomActorVisibility`.

---

### 2. The library inside Unreal's build

**Does OpenSKP C++ `1.8.0` compile with UnrealBuildTool on Windows?**  
**Yes.** All required OpenSKP C++ `1.8.0` translation units compiled cleanly into `OpenSKPCore` under Unreal 5.8.3's UBT (`MSVC 19.51.36248`, C++20) with **zero edits to any file under `ThirdParty/`** (`D-05`).

**What was needed in `OpenSKPCore.Build.cs`:**
1. **Exceptions (`bEnableExceptions = true`):** Required. OpenSKP reports parse failures via `openskp::SkpParseError` (`std::runtime_error`), and `OpenSKPCore` catches every C++ exception at the `LoadedImportPlan::FromFile` boundary before returning plain status/data to `OpenSKPImporter`.
2. **RTTI (`bUseRTTI = false`):** **Not needed.** OpenSKP `1.8.0` uses no `dynamic_cast` or `typeid` across the scene/reader code, so `OpenSKPCore` matches Unreal's default `bUseRTTI = false` without ABI friction.
3. **Precompiled headers & Unity builds (`PCHUsage = PCHUsageMode.NoPCHs`, `bUseUnity = false`):** Required. `NoPCHs` keeps Unreal's shared engine PCH (`CoreMinimal.h` / Windows macros) out of pure C/C++ third-party units; `bUseUnity = false` prevents anonymous-namespace symbol collisions across OpenSKP `.cpp` files (listed below) and isolates C files (`miniz`).
4. **Module boilerplate (`bRequiresImplementModule = false`):** Required because `OpenSKPCore` intentionally links zero Unreal modules (`PublicDependencyModuleNames` and `PrivateDependencyModuleNames` are empty) and therefore has no `IMPLEMENT_MODULE` macro.
5. **Preprocessor definitions & generated headers:**
   - `OPENSKP_STATIC_DEFINE` (for `<openskp/export.hpp>`, which OpenSKP's CMake normally generates via `generate_export_header`) and `_CRT_SECURE_NO_WARNINGS`.
   - Two tiny CMake-equivalent export headers (`openskp/export.hpp` and `miniz_export.h`) placed in `OpenSKPCore/Private/ThirdPartyGenerated/` so `ThirdParty/openskp/` and `ThirdParty/miniz/` stay completely untouched.
6. **MSVC warnings under UBT:** UBT promotes variable shadowing (`C4456`–`C4459`) to errors by default. Setting `CppCompileWarningSettings.ShadowVariableWarningLevel = WarningLevel.Off;` in `OpenSKPCore.Build.cs` (plus `#pragma warning(disable : 4018 4456 4457 4458 4505)` in thin wrapper translation units outside `ThirdParty/`) compiled cleanly without touching upstream code.

**Can the glTF and Fragments parts (TinyGLTF and FlatBuffers) simply be left out?**  
**Almost completely—3 `.cpp` files drop 100% of TinyGLTF, `nlohmann/json`, and FlatBuffers, with one `stb` header subtlety:**
- Out of the 31 `.cpp` files in `packages/cpp/src/`, excluding just **`src/glb.cpp`**, **`src/instanced_glb.cpp`**, **`src/fragments_export.cpp`** (and Emscripten-only **`src/wasm_api.cpp`**) removes every reference to `tiny_gltf.h`, `json.hpp`, and `flatbuffers/flatbuffers.h`, linking cleanly with zero missing symbols.
- **The subtlety:** `src/instanced_scene.cpp` calls image dimension/re-encoding helpers in `src/glb_textures.cpp`, and `src/glb_textures.cpp` includes `<stb_image.h>` and `<stb_image_write.h>` (with `STB_IMAGE_IMPLEMENTATION` / `STB_IMAGE_WRITE_IMPLEMENTATION` defined in `src/stb_impl.cpp`). Upstream OpenSKP's `CMakeLists.txt` currently obtains those two `stb` headers from `${tinygltf_SOURCE_DIR}` rather than vendoring them directly. Staging `stb_image.h` and `stb_image_write.h` alongside `miniz` satisfied `glb_textures.cpp` and `stb_impl.cpp` with no TinyGLTF or FlatBuffers code at all.

**Changes recommended upstream in `iamahsanmehmood/openskp` (`packages/cpp`):**  
We made **zero local edits** to `ThirdParty/openskp` in the spike, working around each item in `OpenSKPCore`'s build configuration. Making these six small upstream adjustments in a future OpenSKP release will let both UBT (with default warning levels and unity builds) and `core-tests` CMake `add_subdirectory` work with no shims:

| # | Upstream location (`packages/cpp/`) | Issue seen in UBT / CMake | Suggested upstream fix |
| --- | --- | --- | --- |
| 1 | `src/legacy.cpp:1649` | `const auto depth = ...` shadows member `Archive::depth` (`src/legacy.cpp:409`) → UBT `error C4458` | Rename local variable (e.g. `bit_depth` or `color_depth`). |
| 2 | `src/legacy.cpp:1222` | `int n = 0;` shadows parameter `int n` (`src/legacy.cpp:858`) → `warning C4457` | Rename inner loop counter. |
| 3 | `src/legacy.cpp:2899` | `id >= ar.burns[0].first` compares signed vs unsigned → `warning C4018` | Cast or match integer signedness. |
| 4 | `src/geometry.cpp:62` | `static std::string hex(...)` is unreferenced when compiled standalone → `warning C4505` | Move into anonymous namespace or mark `[[maybe_unused]]`. |
| 5 | `src/scene.cpp` & `src/instanced_scene.cpp` | Both define `is_generic_definition_name` and `omitted_from_scene` in anonymous namespaces, which collide when UBT concatenates `.cpp` files in a Unity build | Give distinct internal names or share in `detail.hpp`. |
| 6 | `CMakeLists.txt` | Unconditionally `FetchContent`s `tinygltf` and `flatbuffers`, and pulls `stb_image*.h` from `${tinygltf_SOURCE_DIR}` | Add `OPENSKP_ENABLE_GLTF` and `OPENSKP_ENABLE_FRAGMENTS` options (default `ON`) and vendor `stb_image.h` + `stb_image_write.h` directly so `OPENSKP_ENABLE_GLTF=OFF` fetches only `miniz` (or uses bundled `miniz`). |

---

### 3. Two layers (`D-06`): one `OpenSKPCore` compiled by both UBT and CMake

**Confirmed.** Change `D-06` from **Proposed** to **Decided**.

In `spike/garden-import`, the exact same `OpenSKP/Source/OpenSKPCore/` directory was compiled unmodified by:
1. **CMake (`core-tests/CMakeLists.txt`):** Built `OpenSKPCore` as a static C++17 library with zero Unreal headers and zero network downloads, linked `core_tests.exe`, and ran `ctest` in **`0.06 s`**.
2. **UnrealBuildTool (`OpenSKPCore.Build.cs`):** Built `OpenSKPCore` as an Unreal module DLL (`UnrealEditor-OpenSKPCore.dll`, C++20) consumed by `OpenSKPImporter` and `OpenSKPTests`.

**Three cross-toolchain rules that `0.1` must keep in `OpenSKPCore`:**
1. **Fallback `DLLEXPORT` / `DLLIMPORT` macros in `ImportPlan.h`:** When UBT builds a DLL module, it passes `-DOPENSKPCORE_API=DLLEXPORT` on the compiler command line expecting Unreal's `HAL/Platform.h` to have defined `DLLEXPORT`. Because `OpenSKPCore` includes no Unreal headers, its public header must define `#ifndef DLLEXPORT` (`__declspec(dllexport)` on `_MSC_VER`, `__attribute__((visibility("default")))` on GCC/Clang) before `#ifndef OPENSKPCORE_API`.
2. **Keep heap ownership inside `OpenSKPCore` across DLL boundaries:** On Windows, `OpenSKPCore.dll` uses the standard CRT allocator (`new`/`delete`), whereas `OpenSKPImporter.dll` overrides global `operator new`/`operator delete` via Unreal's `FMemory`/`GMalloc`. `std::vector` and `std::string` inside `ImportPlan` must be constructed and destroyed inside `OpenSKPCore.dll` (via an exported wrapper struct/class with an out-of-line destructor in `ImportPlan.cpp`), never freed inline in `OpenSKPImporter`.
3. **C++17 vs C++20 `std::filesystem::path` UTF-8 handling:** CMake builds with C++17 while UE 5.8 UBT compiles with C++20, where `std::filesystem::u8path` is deprecated and `path::u8string()` changes return type from `std::string` to `std::u8string` (`char8_t`). Converting UTF-8 strings via `std::u8string` / `reinterpret_cast<const char*>(u8.data())` inside `ImportPlan.cpp` compiles warning-free in both standards.

---

### 4. Size, direction, and triangle corner order (`D-09`, `SPEC` section 4)

1. **Does the rule in `SPEC` section 4 put the model where the expected numbers say?**  
   **Yes, to `0.000 cm`.** Converting `InstancedScene` positions from metres `(x, y, z)` to Unreal centimetres `(x * 100, z * 100, y * 100)` and applying the matching basis conjugation $M_{\text{UE}} = C \, M_{\text{glTF}} \, C^{-1}$ (swapping axes `1` and `2` and multiplying translation by `100`, transposed from column-major glTF into row-major `FMatrix`) placed the `99` `StaticMeshActor`s at **`(-4000.000, -3000.000, 0.000)` to `(4000.000, 4000.000, 506.072)` cm**—an exact match on both component AABBs and world-transformed mesh vertices.
2. **Is it the same place as the routes in the baseline report (#1)?**  
   **Yes.** It aligns with Epic's Datasmith route (`Route B` in `baseline.md`) with **`0.000 cm`** offset, and matches `Route A` once `Route A`'s `1000×` mm-vs-m unit bug (`0.001` scale) is accounted for. The model is not mirrored: the deck (`+Y`), stepping stones, cabin windows, planters, and trees all sit on the exact sides shown in SketchUp.
3. **Must the order of each triangle's corners be reversed to keep fronts as fronts?**  
   **No — keep `(i0, i1, i2)` as OpenSKP gives them (`SPEC` section 4's Proposed rule must change).**
   - **Why:** Two handedness flips cancel each other out:
     1. OpenSKP's `InstancedScene` is right-handed (`Y` up) with glTF counter-clockwise (`CCW`) front-face winding.
     2. Swapping `Y` and `Z` has determinant `-1`, turning right-handed `CCW` triangles into left-handed clockwise (`CW`) triangles when viewed from the outside.
     3. Unreal's left-handed `FMeshDescription` (`FStaticMeshOperations::ComputeTriangleTangentsAndNormals`) computes the geometric front normal as `(P2 - P0) ^ (P1 - P0)`, which expects left-handed **`CW`** winding from the front!
   - **Automated proof (`OpenSKP.Spike.TriangleWinding`):** Comparing Unreal's computed geometric triangle normal against OpenSKP's transformed front vertex normals across all `616` triangles in `garden_studio.skp`:
     - **`reverse_triangle_winding = false` (`(i0, i1, i2)` unchanged):** **`616 / 616`** triangles aligned (`dot > 0.5`).
     - **`reverse_triangle_winding = true` (`(i0, i2, i1)` swapped):** **`0 / 616`** triangles aligned (every face inside out).
   - **Visual proof:** `spike/one_sided_garden.jpg` above (`TwoSided = false` on all `18` materials, `reverse_triangle_winding = false`) renders every wall, roof, post, and leaf outward-facing with zero culled front faces.
   - **Mirrored placements (`SPEC` section 8):** Unreal's `UStaticMeshComponent` automatically sets rasterizer reverse-culling (`bReverseCulling`) when `ComponentToWorld` has a negative determinant, so keeping local mesh winding unchanged and passing `M_UE` through `FTransform` handles negatively scaled / mirrored component instances natively.

---

### 5. Tests from one command (`TESTING.md`)

On Unreal Engine `5.8.3`, the exact headless command that runs all `OpenSKP.*` automation tests without opening any editor window or requiring a GPU (`-nullrhi`) and writes a structured JSON report is:

```powershell
"D:\unrealsoftware\UE_5.8\Engine\Binaries\Win64\UnrealEditor-Cmd.exe" `
  "D:\path\to\OpenSKPHost.uproject" `
  -ExecCmds="Automation RunTests OpenSKP; Quit" `
  -unattended -nopause -nullrhi -nosplash -nosound `
  -ReportExportPath="D:\Devs\Latest Projects\unreal-openskp\build\unreal_report" `
  -abslog="D:\Devs\Latest Projects\unreal-openskp\build\unreal_report\UnrealAutomation.log"
```

**Details verified on `5.8.3` (wrapped in `tools/run_unreal_tests.py` on `spike/garden-import`):**
- **Host `.uproject`:** `UnrealEditor-Cmd` needs a `.uproject` enabling the `OpenSKP` plugin. Generating a minimal C++ `.uproject` inside gitignored `build/unreal_host/` with `"AdditionalPluginDirectories": ["../../"]` lets UBT compile `OpenSKP` in place and keeps zero host-project clutter in git.
- **Output file:** `-ReportExportPath="<dir>"` writes `<dir>/index.json` containing per-test status, duration, warnings/errors, and `AddInfo(...)` lines (`succeeded`, `failed`, `notRun`, `totalDuration`).
- **UTF-8 BOM caveat:** Unreal 5.8 writes `index.json` with a **UTF-8 BOM** (`\xef\xbb\xbf`), so Python scripts parsing `index.json` must open it with `encoding="utf-8-sig"`.
- **Exit code:** Even if an automation test fails, `UnrealEditor-Cmd` can exit `0` after `Quit`; the wrapper script must parse `index.json` and fail if `failed > 0` or `succeeded == 0`.

---

### 6. Proposed rules in `DECISIONS.md` and `SPEC.md`

Review of every item marked **Proposed** across `DECISIONS.md` and `SPEC.md`:

| Rule | Current status | Spike verdict | Notes / exact proposal for `0.1` |
| --- | --- | --- | --- |
| **Two layers & folder layout (`D-06`, `SPEC` §3, §13)** | Proposed | **Confirm** | Works cleanly under both CMake (`0.06 s`) and UBT (`0.34 s` import). Keep `ThirdParty/miniz/` alongside `ThirdParty/openskp/` (plus `ThirdParty/stb/` until upstream OpenSKP vendors `stb_image*.h`). |
| **Triangle corner order (`SPEC` §4)** | Proposed *(reverse order)* | **Change** | **Do not reverse** corner indices. Keep `(i0, i1, i2)` as OpenSKP emits them (`616/616` aligned unreversed vs `0/616` reversed). |
| **Collision, lightmap UVs, and Nanite (`SPEC` §5)** | Proposed | **Confirm (with CDO note)** | Keep Unreal's standard StaticMesh defaults (simple/complex collision, generated lightmap UVs, Nanite off). Note that `UInterchangeGenericMeshPipeline`'s C++ CDO sets `bBuildNanite = true` (overridden to `false` only in Editor INI), so our pipeline must explicitly set `bBuildNanite = false`. |
| **Materials & opacity (`D-15`, `SPEC` §6)** | Proposed | **Confirm** | **Strongly confirmed by a spike finding:** when emitting `UInterchangeShaderGraphNode` with `ImportAsMaterialInstances` and no custom parent, Interchange auto-selected `/InterchangeAssets/Materials/PBRSurfaceMaterial_MR`, which ignored `SetCustomBlendMode(BLEND_Translucent)` and made `Glass` opaque. Shipping our own parent `UMaterial` assets in `OpenSKP/Content/Materials/` and emitting `UInterchangeMaterialInstanceNode`s gives instant `MaterialInstanceConstant` creation (`0.33 s`), exact `TwoSided` and `Translucent`/`Masked` blend modes, and clean reviewability (`repo_checks.py files` already whitelists `OpenSKP/Content/*.uasset`).<br><br>**Proposed parent material set (6 assets, 0 static switches):**<br>1. `M_OpenSKP_Opaque` (`BLEND_Opaque`, `TwoSided = false`)<br>2. `M_OpenSKP_Opaque_TwoSided` (`BLEND_Opaque`, `TwoSided = true`)<br>3. `M_OpenSKP_Masked` (`BLEND_Masked`, `OpacityMaskClipValue = 0.5`, `TwoSided = false`)<br>4. `M_OpenSKP_Masked_TwoSided` (`BLEND_Masked`, `OpacityMaskClipValue = 0.5`, `TwoSided = true`)<br>5. `M_OpenSKP_Translucent` (`BLEND_Translucent`, surface translucency volume / forward shading lighting mode, `TwoSided = false`)<br>6. `M_OpenSKP_Translucent_TwoSided` (`BLEND_Translucent`, `TwoSided = true`)<br><br>Each parent multiplies `TextureParameter("BaseColorTexture")` (defaulting to a `1×1` white texture in `OpenSKP/Content/`) by `VectorParameter("BaseColorFactor")` (with `Roughness = 0.8`, `Metallic = 0.0`, and `Opacity` = `BaseColorTexture.A * BaseColorFactor.A`), so textured and untextured materials use the exact same parent without static-switch shader permutations. |
| **Root actor, asset names, and subfolders (`SPEC` §8)** | Proposed | **Confirm (with folder-name choice)** | - **Root actor:** One root `Actor` named after the file (`garden_studio`) parenting the `99` `StaticMeshActor`s works cleanly via `SetCustomIsSceneRoot(true)`.<br>- **Names:** Replace disallowed characters/spaces with `_` for Unreal asset names (`Deck_board`, `Garden_studio`, deterministic `_2`, `_3` suffixes on collisions), while preserving original SketchUp strings **with spaces** on `AActor::GetActorLabel()` (verified in the spike: all `40` `Deck board` actors keep the clean label `Deck board` without Datasmith's `_39` suffixes) and storing original SketchUp names in `UInterchangeUserDefinedAttributesAPI` metadata.<br>- **Subfolder names:** Interchange's built-in `bAssetTypeSubFolders = true` creates `StaticMeshes/`, `Materials/`, and `Textures/`. We should either update `SPEC` §8 from `Meshes` to `StaticMeshes` (zero custom path plumbing) or set `SetCustomSubPath("Meshes")` on factory nodes in `UOpenSKPPipeline`. |
| **Tags & hidden things (`D-16`, `SPEC` §9)** | Proposed | **Confirm** | `UInterchangeSceneNode::AddLayerName(FName)` populates `AActor::Layers`, and `SetCustomActorVisibility(false)` imports hidden instances (`node.hidden`) and hidden-tag actors (`layer_hidden`) as hidden in the level without discarding them. For empty tags (`Annotations`, `Glazing`, `Layer0` with `0` nodes in `garden_studio.skp`), `AActor::Layers` counts remain `0` (matching `expected.json`), and calling `ULayersSubsystem::CreateLayer` during scene import can also list empty tags in Unreal's **Layers** panel if desired. |
| **Reimport (`SPEC` §10)** | Proposed | **Confirm (and note scene reimport)** | Asset reimport in place (`StaticMesh`, `MaterialInstanceConstant`, `Texture2D`) works via `UInterchangeAssetImportData` as long as translator node UIDs are deterministic. In addition, `ImportScene` creates a `UInterchangeSceneImportAsset` (`SceneImport_<model>`) that already hooks into Unreal 5.8's scene/actor reimport. Keep level actor reimport in `0.2` as planned, because pre-2021 `.skp` files (`garden_studio.skp` is SketchUp 17) have empty `InstancedNode::guid` and need a stable tree-path fallback UID (`parent + definition + ordinal`) before actor updates are tested across edits. |

*(Post-`0.1` note on saved scenes as cameras, carried over from `#1`: `UInterchangeStandardCameraNode` natively supports both `Perspective` and `Orthographic` projection modes, so when camera import is added after `0.1`, `Plan` can import as a true orthographic camera rather than Datasmith's perspective approximation.)*

---

### 7. Linux (`D-11`)

Six concrete items to watch when bringing up Linux as the second `0.1` platform:

1. **Clang 20 + `libc++` ABI inside Unreal vs system `libstdc++`:** Unreal 5.8 on Linux compiles plugins with Epic's bundled Clang toolchain (`clang-20`, `-stdlib=libc++`), whereas Ubuntu's default `g++`/`cmake` uses `libstdc++`. Because `OpenSKPCore` compiles from source directly inside UBT for Unreal and separately inside CMake for `core-tests` (rather than linking a prebuilt `.a`), there is no `std::string` / `std::vector` standard-library ABI clash.
2. **ELF default symbol visibility (`-fvisibility=hidden`):** UBT builds Linux `.so` modules with `-fvisibility=hidden`. Public `OpenSKPCore` functions and `LoadedImportPlan` methods must carry `OPENSKPCORE_API` expanding to `__attribute__((visibility("default")))` when `DLLEXPORT` is not defined by Unreal headers (already verified in the spike's `ImportPlan.h`).
3. **Case-sensitive filesystem and header paths:** Linux filesystems are case-sensitive. All `#include` directives in `OpenSKPCore`, `OpenSKPImporter`, and `OpenSKPTests` must match exact file casing (`openskp/instanced_scene.hpp`, `miniz.h`, `stb_image.h`). OpenSKP C++ `1.8.0` already uses lowercase header names throughout.
4. **UTF-8 file paths (`std::filesystem::path`):** On Windows, UTF-8 strings from `FTCHARToUTF8` must construct `std::filesystem::path` via `char8_t` / UTF-8 conversion rather than narrow ANSI `std::string` so non-ASCII filenames work; on Linux, `std::filesystem::path` natively uses UTF-8 byte strings, and the C++20 `std::u8string` path conversion works identically on both platforms.
5. **Headless Level 2 vs GPU Level 3 on Linux:** Level 2 tests (`UnrealEditor-Cmd -nullrhi`) require no X11/Wayland display or Vulkan GPU on Linux, whereas Level 3 `1280 × 720` screenshots require a working Vulkan RHI device.
6. **GitHub Actions `checks.yml` for Level 1 (`core-tests`):** Once `core-tests/` lands on `main`, running it on `ubuntu-latest` in `.github/workflows/checks.yml` takes `< 5 s` at runtime because `OpenSKP/Source/ThirdParty/` is vendored in-repo (`0` `FetchContent` downloads).

---

### 8. Surprises: anything that will cost more than the spec assumes

Five surprises surfaced during the spike that directly affect `0.1` implementation and `SPEC.md`:

1. **Content Browser drag-and-drop vs Scene Import (`SPEC` section 1):**  
   `SPEC` section 1 says *"A user drags a `.skp` file into the Content Browser, or uses Import. The plugin reads the file and creates meshes, materials and textures, and a scene with every part in its place."*  
   In Unreal's Interchange architecture, **Content Browser import (`ImportAssetTasks` / drag-and-drop into Content Browser) runs only asset pipelines and spawns `0` level actors**, whereas ***File → Import Into Level…* (`UInterchangeManager::ImportScene`) creates both the assets and the placed level actor hierarchy** (plus a reusable `InterchangeSceneImportAsset` / Blueprint option).  
   Even worse, when we tested default Content Browser drag-and-drop on `garden_studio.skp` without a custom pipeline registered in `PerTranslatorPipelines`, Interchange's default `GenericAssetsPipeline` ran with `bBakeMeshes = true`, baking every scene placement into its own asset and turning `13` meshes (`616` triangles) into **`99` Static Meshes (`114` sections, `2,632` triangles) in `2.66 s`**!  
   **Fix for `0.1`:**
   - Register a dedicated `UOpenSKPPipeline` in `Interchange.Project.DefaultTranslatorPipelines` (`PerTranslatorPipelines` for `OpenSKPTranslator`) so Content Browser imports also enforce `bBakeMeshes = false` (`13` Static Meshes, not `99`).
   - Clarify `SPEC` section 1: *File → Import Into Level…* (or a custom pipeline toggle *"Spawn Actors in Active Level"* if desired on Content Browser import) places the actor tree in the level, while asset-only Content Browser import creates the shared assets.

2. **Four Interchange mesh-pipeline defaults silently alter SketchUp geometry unless overridden:**  
   Out of the box, `UInterchangeGenericAssetsPipeline` defaults to:
   - `bBakeMeshes = true` (duplicates/transforms meshes per scene node instead of `1` asset per `mesh_resource`),
   - `bRecomputeNormals = true` (violates `D-10` / `SPEC` §5 & §7 by overwriting OpenSKP's normals),
   - `bKeepSectionsSeparate = false` (can merge distinct polygon groups that temporarily share a material),
   - `MeshPipeline->bBuildNanite = true` in the C++ CDO.  
   `UOpenSKPPipeline` must explicitly lock `bBakeMeshes = false`, `bRecomputeNormals = false`, `bKeepSectionsSeparate = true`, `bRemoveDegenerates = false`, and `bBuildNanite = false`.

3. **Damaged `.skp` files leave an empty `InterchangeSceneImportAsset` unless caught before `LevelPipeline`:**  
   When `UOpenSKPTranslator::Translate()` logged an error and returned `false` on a corrupt `.skp` file during `ImportScene`, Unreal 5.8's `UInterchangeGenericLevelPipeline` still created `1` empty `SceneImport_<name>` (`UInterchangeSceneImportAsset`) in the target folder and `ImportScene` returned `true`, failing our strict `SPEC` §11 check (*"creates no assets"*).  
   **Fix for `0.1`:** Validate/load `LoadedImportPlan` upfront (or abort scene factory node creation in `UOpenSKPPipeline::ExecutePipeline` when `BaseNodeContainer` has `0` scene nodes), emit one error to `FMessageLog("LoadErrors")` / `UInterchangeResultError_Generic`, and create `0` assets.

4. **`GltfMaterial::base_color_factor` in OpenSKP `1.8.0` holds sRGB values (`0–255 / 255.0`), not linear RGB:**  
   Although glTF 2.0 defines `baseColorFactor` in linear RGB, OpenSKP `1.8.0` populates `GltfMaterial::base_color_factor` directly from SketchUp's 8-bit sRGB `Color` bytes divided by `255.0` (verified in `garden_studio.json`: `Cedar cladding` RGB `(146, 90, 57)` → `[0.5725, 0.3529, 0.2235]`). Unreal's `FLinearColor` material parameters are **linear** RGB: passing `[0.5725, 0.3529, 0.2235]` without sRGB-to-linear conversion makes every material washed out and chalky under Unreal's ACES tonemapper.  
   **Fix for `0.1`:** Convert RGB channels from sRGB to linear (`FLinearColor::FromSRGBColor` or exact IEC 61966-2-1 formula in `OpenSKPCore`) when setting Unreal material parameters, while keeping raw sRGB `[0..1]` (or converting back) when asserting `1/255` colour accuracy against `tests/expected/*.json`.

5. **UV vertical axis (`v` vs `1 - v`) must be checked first in the `0.1` textures task:**  
   Because `#2` used flat colours only, `OpenSKP`'s UV convention in `InstancedScene` vs Unreal's top-left texture sampling (`(0, 0)` at top-left vs bottom-left) was not visually exercised yet. Checking `Cedar_cladding` and `Deck_boards` orientation on the first textured import in `0.1` will immediately show whether `OpenSKPCore` should pass `(u, v)` or `(u, 1 - v)`.
