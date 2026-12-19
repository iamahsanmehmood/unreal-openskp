# Making a release

The steps for a new version, for the maintainers. `X.Y.Z` stands for the version number.

## 1. Test report

- [ ] Both jobs of the `checks` workflow are green on `main`.
- [ ] A full report on Windows 11 from the commit to be released: level 1, level 2, and the pictures compared with `tests/reference/` ([TESTING.md](TESTING.md)).

## 2. Release PR

- [ ] `OpenSKP/OpenSKP.uplugin`: `VersionName` is `X.Y.Z`, and `Version` is one higher than before.
- [ ] `CHANGELOG.md`: the lines under "Unreleased" move under `## X.Y.Z - YYYY-MM-DD`, written for users.
- [ ] `README.md` and [USER_GUIDE.md](USER_GUIDE.md) say what this version does and doesn't do.

## 3. The zip

Build the zips from the merged commit with `python tools/make_release_zip.py` (makes one zip per supported Unreal version, `UE5.8` and `UE5.9`, or pass `--engine-version 5.8` / `5.9` for one). Each zip is made from a clean `git archive` and holds only:

- `OpenSKP/OpenSKP.uplugin`
- `OpenSKP/Config/FilterPlugin.ini`
- `OpenSKP/Resources/Icon128.png`
- `OpenSKP/Content/Materials/*.uasset`
- `OpenSKP/Source/` (`OpenSKPCore`, `OpenSKPImporter`, `OpenSKPTests`, `ThirdParty`)
- `LICENSE`, `README.md`, `CHANGELOG.md` and `docs/USER_GUIDE.md`

The tool stops with an error if anything else, a build folder or a personal path is inside.

- [ ] Try it: a new, empty Unreal project, the `OpenSKP` folder from the zip in `Plugins/`, and `tests/models/garden_studio.skp` imported both ways (**File → Import Into Level…** and the **Content Browser**).

## 4. Publish

- [ ] Tag the merged commit `vX.Y.Z` and make the GitHub release from it, with the changelog of this version and the zip.
- [ ] Download the zip from the release page and check that it is the file that was tested.
- [ ] Update the version on [openskp.com](https://openskp.com) if it is named there.

## 5. Fab package

Fab builds the plugin for users so they do not need a C++ compiler. The package follows Fab's [technical requirements](https://www.fab.com/technical-requirements) (sections 4.2.2, 4.3.6 and 4.3.7.3):

- `EngineVersion` set per Unreal version (`5.8.0`, `5.9.0`), one package per version (4.2.2.d, 4.3.6.a).
- `PlatformAllowList` (`["Win64", "Linux"]`) on every module (4.3.6.b), `FabURL` (4.3.6.c) and `SupportURL` in `OpenSKP.uplugin`.
- Copyright line `// Copyright (c) 2026 Noor Ali and Ahsan Mehmood (OpenSKP). MIT License.` on line 1 of every plugin-owned source, header, and `.Build.cs` file, verified by `python tools/repo_checks.py copyright` (4.3.6.1.b). Files under `Source/ThirdParty/` stay untouched with their own licenses (4.3.7.3.d).
- `Config/FilterPlugin.ini` (4.3.7.3.b) and `Resources/Icon128.png` (`128 × 128` OpenSKP logo).
- All archive paths `<= 170` characters (4.3.7.3.c).
- `OpenSKPTests` excluded from both the Fab folder/zip and `OpenSKP.uplugin` `Modules` (the test models are not shipped in the Fab package).

Build the clean Fab folders (`build/fab/UE5.8/OpenSKP/`, `build/fab/UE5.9/OpenSKP/`) and zips (`build/OpenSKP-X.Y.Z-UE5.8-Fab.zip`, `build/OpenSKP-X.Y.Z-UE5.9-Fab.zip`) from the merged commit:

```powershell
python tools/make_release_zip.py --fab
```

(Pass `--engine-version 5.9` for one version, or `--fab-url "<url>"` once the Fab listing URL is assigned.)

Verify each version with Epic's own packaging command (zero errors or warnings from OpenSKP code):

```powershell
"<UE_ROOT>\Engine\Build\BatchFiles\RunUAT.bat" BuildPlugin -Plugin="<repo>\build\fab\UE<ver>\OpenSKP\OpenSKP.uplugin" -Package="<output folder>" -Rocket
```

- [ ] Install the packaged output folder into `<UE_ROOT>\Engine\Plugins\Marketplace\OpenSKP\` (where Fab installs plugins), open a new empty **Blueprint** project (with no project `Plugins/` folder), enable **OpenSKP**, and import `tests/models/garden_studio.skp` both ways (**File → Import Into Level…** and the **Content Browser**), confirming all six parent materials under `/OpenSKP/Materials/` load cleanly and `counts` + `bounds.unreal_cm` match `tests/expected/garden_studio.json`.

## Linux

The editor part is not yet confirmed on Linux (D-11). When the first full, passing [Linux test report](../.github/ISSUE_TEMPLATE/linux-test-report.md) arrives, link it from `README.md` and the user guide. If none has arrived by about the middle of January 2027, the maintainers install Unreal Engine 5.8 or 5.9 for Linux and run the level 2 tests themselves.
