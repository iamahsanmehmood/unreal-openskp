# Changelog

What changes for users, newest first.

## Unreleased

- Import distinct front and back face materials (including unpainted style front and back colours) as separate single-sided sections without flipping faces or recomputing normals (`D-10`).
- Import embedded SketchUp textures as `UTexture2D` assets (one per unique image, decoded from the file's image bytes) wired to `BaseColorTexture` with `1 − V` texture coordinates.
- Import SketchUp materials as Material Instances of six shipped parent materials (`M_OpenSKP_Opaque`, `Masked`, `Translucent`, and `_TwoSided`) with sRGB-to-linear `BaseColorFactor` colours, opacity, and Two Sided flags (`D-15`, `D-17`).
- Import SketchUp `.skp` component definitions and groups as Static Meshes with preserved vertex normals, UVs, and A-to-Z material slots via Interchange (`UOpenSKPTranslator` and `UOpenSKPPipeline`).
- Project set up: specification, testing rules, decision log, and the first test model with its expected numbers.
