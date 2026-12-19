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
- `OpenSKP/Content/Materials/*.uasset`
- `OpenSKP/Source/` (`OpenSKPCore`, `OpenSKPImporter`, `OpenSKPTests`, `ThirdParty`)
- `LICENSE`, `README.md`, `CHANGELOG.md` and `docs/USER_GUIDE.md`

The tool stops with an error if anything else, a build folder or a personal path is inside.

- [ ] Try it: a new, empty Unreal project, the `OpenSKP` folder from the zip in `Plugins/`, and `tests/models/garden_studio.skp` imported both ways (**File → Import Into Level…** and the **Content Browser**).

## 4. Publish

- [ ] Tag the merged commit `vX.Y.Z` and make the GitHub release from it, with the changelog of this version and the zip.
- [ ] Download the zip from the release page and check that it is the file that was tested.
- [ ] Update the version on [openskp.com](https://openskp.com) if it is named there.

## Linux

The editor part is not yet confirmed on Linux (D-11). When the first full, passing [Linux test report](../.github/ISSUE_TEMPLATE/linux-test-report.md) arrives, link it from `README.md` and the user guide. If none has arrived by about the middle of January 2027, the maintainers install Unreal Engine 5.8 or 5.9 for Linux and run the level 2 tests themselves.
