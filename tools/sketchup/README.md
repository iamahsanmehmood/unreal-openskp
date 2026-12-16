# Building the test models

`build_test_models.rb` makes the SketchUp test models in `tests/models/` and their reference pictures in `tests/reference/`. Everything in them is drawn by the script, so the files are ours to publish.

The maintainers run it with SketchUp 2025 on Windows. Contributors do not need it: the models and pictures are committed.

## Running it

SketchUp runs the script from its command line, one model per start. Start it with a `.skp` file to open: without one, SketchUp shows its Welcome window and does not run the script until somebody closes it. Any small model saved by the same SketchUp version will do; the script empties it before building.

```
set UE_MODEL=nested_levels
set UE_OUT=<folder for the .skp>
set UE_PICS=<folder for the .png pictures>
"C:\Program Files\SketchUp\SketchUp 2025\SketchUp\SketchUp.exe" -RubyStartup tools\sketchup\build_test_models.rb start.skp
```

The script saves `<UE_OUT>/<model>.skp`, writes one 1280 × 720 picture per saved scene, writes `done_<model>.txt` and closes SketchUp. `build_<model>.log` says what it did. If SketchUp shows a message box (an extension asking for something, for example), the script waits until it is closed.

`UE_MODEL` is one of the models below, or `garden_resave`, which opens `UE_GARDEN` (the path of `garden_studio.skp`) and saves two copies in older file versions.

After a run:

1. Copy the `.skp` to `tests/models/`.
2. Make its expected numbers: `python tools/make_expected.py tests/models/<model>.skp tests/expected/<model>.json` (clean `openskp==1.10.0` environment, see [TESTING.md](../../docs/TESTING.md#expected-numbers)).
3. Check that OpenSKP C++ gives the same numbers: [library_check](../library_check/README.md).
4. Convert the pictures to JPEG in `tests/reference/`, named `<model>_<view>.jpg`.

## Camera framing

Each scene's camera is worked out from the model's bounds for a 1280 × 720 picture, not with "Zoom Extents", so the pictures come out the same whatever the shape of SketchUp's window. The scenes keep SketchUp's default vertical angle of view: the script does not fix the camera's aspect ratio, because SketchUp then measures the angle horizontally, and the library does not say which one a scene uses.
