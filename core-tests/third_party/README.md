# Test-Only Third-Party Libraries

Files here are used only by `core-tests/` and are not part of the shipped `OpenSKP/` Unreal plugin.

| Folder | Upstream repository | Version / commit | Licence | Notes |
| --- | --- | --- | --- | --- |
| `nlohmann/` | [`nlohmann/json`](https://github.com/nlohmann/json) (`json.hpp` v3.10.4, via `syoyo/tinygltf` at commit `488a70a3df62a4df1a736e9e56fb8836580c4888`) | v3.10.4 (`488a70a3df62a4df1a736e9e56fb8836580c4888`) | MIT (at the top of `nlohmann/json.hpp`) | Single-header JSON reader used by `core-tests/` to parse `tests/expected/*.json`. |
