# Changelog

What changes for users, newest first.

## Unreleased

- Add Fab packaging support (`python tools/make_release_zip.py --fab`): copyright headers across all plugin-owned source files (`repo_checks.py copyright`), `PlatformAllowList` / `FabURL` / `SupportURL` / per-version `EngineVersion` metadata, `Config/FilterPlugin.ini`, `Resources/Icon128.png`, and `RunUAT BuildPlugin -Rocket` packaging for Unreal Engine 5.8 and 5.9.
- Add Unreal Engine 5.9 support alongside Unreal Engine 5.8 from the same source tree (`ENGINE_MINOR_VERSION` compatibility guards, automatic `EngineAssociation` detection in `tools/run_unreal_tests.py`, and per-version release zips in `tools/make_release_zip.py`).

## 0.1.0 - 2026-12-16

The first release, a preview for Unreal Engine 5.8.

- **Two ways to import a `.skp` file**, without SketchUp: **File → Import Into Level…** places the whole model, and the **Content Browser** takes only its meshes, materials and textures. Files from SketchUp 3 to SketchUp 2027 open.
- **Meshes:** one Static Mesh for each component or group, shared by all its copies, with SketchUp's own smooth and hard edges.
- **Materials:** Material Instances with colours, textures, cutouts and transparency. Faces painted differently on the back look right from both sides.
- **Structure:** every group and component is an actor with its SketchUp name, under one root actor named after the file. Nested, mirrored and scaled copies are placed as in SketchUp.
- **Tags** are actor Layers. Hidden tags and objects come in hidden, and stay hidden when the level is saved.
- **Importing again** updates the meshes, materials and textures in place, without duplicates.
- **Damaged files** give one clear message and leave nothing behind.
- **Linux:** the part without Unreal is built and tested on Linux for every change. The editor part is not yet confirmed there; the [user guide](docs/USER_GUIDE.md#linux) has the command that runs the tests.
- Built on OpenSKP 1.10.0.
