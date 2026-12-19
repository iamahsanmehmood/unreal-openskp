// Copyright (c) 2026 Noor Ali and Ahsan Mehmood (OpenSKP). MIT License.

#pragma once

#include <filesystem>
#include <string_view>

namespace openskp_unreal {

// CMake builds OpenSKPCore as C++17, while Unreal 5.8 builds it as C++20 where
// std::filesystem::u8path is deprecated in favour of char8_t (SPEC section 3, rule 3).
inline std::filesystem::path PathFromUtf8(std::string_view utf8) {
#if defined(__cpp_char8_t) && __cpp_char8_t >= 201811L
    return std::filesystem::path(
        std::u8string_view(reinterpret_cast<const char8_t*>(utf8.data()), utf8.size()));
#else
    return std::filesystem::u8path(utf8.begin(), utf8.end());
#endif
}

} // namespace openskp_unreal
