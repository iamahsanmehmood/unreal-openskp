# Library check

The expected numbers in `tests/expected/` are made with OpenSKP's Python package. The plugin uses OpenSKP's C++ library. This small program proves that the C++ library gives the same numbers, so a failing plugin test points at the plugin and not at the numbers.

The maintainers run it when a test model is added or the pinned library version is raised. It needs CMake and a C++17 compiler, not Unreal.

```
cmake -S tools/library_check -B build/library_check
cmake --build build/library_check --config Release
build/library_check/Release/library_check tests/models/garden_studio.skp > out.txt
python tools/library_check/compare.py out.txt tests/expected/garden_studio.json
```

On Linux and macOS the program is at `build/library_check/library_check`.

The first configure downloads OpenSKP at tag `cpp-v1.10.0`. To use a copy you already have, add `-DOPENSKP_CPP_DIR=<path to openskp/packages/cpp>`.

It is also the shortest example of calling the library: open a file, build the instanced scene, walk the meshes and the placements.
