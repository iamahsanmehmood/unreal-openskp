# Changelog

What changes for users, newest first.

## Unreleased

- **SketchUp attribute data on actors:** Dynamic Component properties (`dynamic_attributes.<key>`) and attribute dictionaries (`<dictionary>.<key>`) now import onto each placed actor's root component (`UInterchangeAssetUserData::MetaData`), visible by searching `Metadata` in the Details panel and readable from Blueprint, Python, and C++ across saves and reimports. Reserved `OpenSKP.*` and `Interchange*` prefixes are protected with a Message Log warning.
- **SketchUp scenes as cameras:** saved SketchUp scene tabs now import via **File → Import Into Level…** as Unreal `ACameraActor` instances grouped under a `Scenes` actor (perspective vertical FOV converted to 16:9 horizontal FOV, parallel views as true Orthographic cameras with matching visible height, scenes without a saved camera skipped, and an **Import Cameras** toggle on by default in the import dialog). Content Browser imports continue to create assets only, and reimporting updates cameras in place without duplicates.
- **Skewed parts land in the exact SketchUp shape:** components or groups rotated inside an unevenly stretched parent (even nested multiple levels deep or mirrored) now match SketchUp's exact skewed shape and normals in Unreal via shared `<Name>_skewed` Static Mesh variants, leaving normal scaled and mirrored parts untouched.
- **Level reimport in place:** importing an updated `.skp` file again — either via **File → Import Into Level…** into the same folder or by right-clicking `SceneImport_<model>` and choosing **Reimport** — updates the actors already placed in the level instead of creating a second copy. Works for both SketchUp 2021+ and pre-2021 files, survives saving and reopening the level, keeps your Unreal-side actors, added components, and material overrides, and reverts cleanly in one **Undo** (`Ctrl+Z`).

## 0.2.0 - 2026-12-21

- **Unreal Engine 5.9:** the plugin now works in Unreal Engine 5.9 as well as 5.8, from the same source. Each release has one zip per Unreal version.
- **Ready for Fab:** the plugin has its own icon and the files Epic's Fab store needs. The Fab listing comes later; until it is live, the zips on this page are the way to get the plugin.
- What the plugin imports has not changed since 0.1.0. Still built on OpenSKP 1.10.0.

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
