# Changelog

What changes for users, newest first.

## 0.1.0 - 2026-12-16

- Upgrade vendored OpenSKP C++ library from `1.8.0` to `1.10.0` (`cpp-v1.10.0`): fixes box-corner normal shading (`openskp#850`), solid material opacity on legacy/writer files (`openskp#837`), pre-2021 file and saved-scene reading (`openskp#836`), preserves vertex precision for parts drawn more than 100 m from their own origin via `mesh_origin`, removes the separate `ThirdParty/stb/` copy now that OpenSKP ships `third_party/stb/` (`openskp#833`), and updates the `README.md` install step order.
- Add the `0.1` user guide (`docs/USER_GUIDE.md`), release checklist (`docs/RELEASE.md`), Linux test report issue template, Linux Clang + `libc++` + hidden-visibility and `#include` letter-case CI checks (`D-11`), and remove embedded local import path metadata from `T_OpenSKP_White.uasset`.
- Validate `.skp` files upfront before creating Interchange nodes, report a single clear Message Log error with the file name and OpenSKP's error message when a file cannot be read, and leave zero assets (including no empty `SceneImport_<model>` asset) or actors behind.
- Update Static Meshes, Material Instances, and Textures in place without creating duplicate assets when importing the same `.skp` file again or reimporting individual assets, using deterministic asset-name translator node IDs.
- Import SketchUp tags as actor Layers and import actors on switched-off tags and hidden instances as not visible (`D-16`).
- Place the SketchUp scene hierarchy under one root actor named after the file on **Import Into Level** (preserving nested, scaled, and mirrored placements, empty container actors, unchanged actor labels, and `OpenSKP.SketchUpName` user-defined attributes across actors and assets; `D-09`, `D-19`).
- Import distinct front and back face materials (including unpainted style front and back colours) as separate single-sided sections without flipping faces or recomputing normals (`D-10`).
- Import embedded SketchUp textures as `UTexture2D` assets (one per unique image, decoded from the file's image bytes) wired to `BaseColorTexture` with `1 − V` texture coordinates.
- Import SketchUp materials as Material Instances of six shipped parent materials (`M_OpenSKP_Opaque`, `Masked`, `Translucent`, and `_TwoSided`) with sRGB-to-linear `BaseColorFactor` colours, opacity, and Two Sided flags (`D-15`, `D-17`).
- Import SketchUp `.skp` component definitions and groups as Static Meshes with preserved vertex normals, UVs, and A-to-Z material slots via Interchange (`UOpenSKPTranslator` and `UOpenSKPPipeline`).
- Project set up: specification, testing rules, decision log, and the first test model with its expected numbers.
