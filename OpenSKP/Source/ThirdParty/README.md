# Third-Party Libraries

All files in the subdirectories below are unedited upstream copies (`D-05`). Never modify them here; upstream changes go through `iamahsanmehmood/openskp` first.

| Folder | Upstream repository | Version / commit | Licence | Notes |
| --- | --- | --- | --- | --- |
| `openskp/` | [`iamahsanmehmood/openskp`](https://github.com/iamahsanmehmood/openskp) (`packages/cpp/`) | Tag `cpp-v1.8.0` (`fe47a09662e7847621a5752e514fe03f1b692d8a`) | MIT (`openskp/LICENSE`) | Core `.skp` reader and scene builder. `src/glb.cpp`, `src/instanced_glb.cpp`, `src/fragments_export.cpp`, and `src/wasm_api.cpp` are excluded from the build. |
| `miniz/` | [`richgel999/miniz`](https://github.com/richgel999/miniz) | Commit `77d0dce8627735138c51770d1799a1ef48f2117d` | MIT (`miniz/LICENSE`) | Exact commit pinned by `openskp/CMakeLists.txt` for zlib decompression. |
| `stb/` | [`syoyo/tinygltf`](https://github.com/syoyo/tinygltf) (`stb_image.h` v2.28, `stb_image_write.h` v1.16 by Sean Barrett) | Commit `488a70a3df62a4df1a736e9e56fb8836580c4888` | MIT or Public Domain / Unlicense (at the end of each header) | Exact headers fetched by `openskp/CMakeLists.txt` for `src/glb_textures.cpp`, kept here until OpenSKP vendors them directly (`openskp#833`). |
