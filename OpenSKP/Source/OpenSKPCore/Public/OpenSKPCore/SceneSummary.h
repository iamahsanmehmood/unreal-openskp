// Copyright (c) 2026 Noor Ali and Ahsan Mehmood (OpenSKP). MIT License.

#pragma once

#include <cstddef>
#include <string_view>

#include "OpenSKPCore/Export.h"

namespace openskp_unreal {

// Minimal reader result owned and freed inside OpenSKPCore so CRT allocations
// never cross into Unreal's overridden operator delete (SPEC section 3, rule 2).
class OPENSKPCORE_API SceneSummary {
public:
    static SceneSummary FromFile(std::string_view utf8_path) noexcept;

    SceneSummary() noexcept = default;
    SceneSummary(SceneSummary&& other) noexcept;
    SceneSummary& operator=(SceneSummary&& other) noexcept;
    ~SceneSummary() noexcept;

    SceneSummary(const SceneSummary&) = delete;
    SceneSummary& operator=(const SceneSummary&) = delete;

    bool ok() const noexcept;
    const char* error() const noexcept;
    std::size_t mesh_count() const noexcept;

private:
    struct Impl;
    Impl* impl_ = nullptr;
};

} // namespace openskp_unreal
