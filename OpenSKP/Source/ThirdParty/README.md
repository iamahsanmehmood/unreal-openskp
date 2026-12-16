# Third-Party Libraries

All files in the subdirectories below are unedited upstream copies (`D-05`). Never modify them here; upstream changes go through `iamahsanmehmood/openskp` first.

| Folder | Upstream repository | Version / commit | Licence | Notes |
| --- | --- | --- | --- | --- |
| `openskp/` | [`iamahsanmehmood/openskp`](https://github.com/iamahsanmehmood/openskp) (`packages/cpp/`) | Tag `cpp-v1.10.0` (`6eb01daf391614e5bf6263aee551e6eaf6985250`) | MIT (`openskp/LICENSE`) | Core `.skp` reader and scene builder, including its vendored `third_party/stb/` (`stb_image.h`, `stb_image_write.h`). `src/glb.cpp`, `src/instanced_glb.cpp`, `src/fragments_export.cpp`, and `src/wasm_api.cpp` are excluded from the build. |
| `miniz/` | [`richgel999/miniz`](https://github.com/richgel999/miniz) | Commit `77d0dce8627735138c51770d1799a1ef48f2117d` | MIT (`miniz/LICENSE`) | Exact commit pinned by `openskp/CMakeLists.txt` for zlib decompression. |
