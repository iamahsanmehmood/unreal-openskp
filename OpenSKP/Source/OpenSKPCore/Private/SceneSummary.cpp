#include "OpenSKPCore/SceneSummary.h"

#include <exception>
#include <new>
#include <string>

#include <openskp/instanced_scene.hpp>
#include <openskp/parser.hpp>

#include "PathUtf8.h"

namespace openskp_unreal {

struct SceneSummary::Impl {
    bool ok = false;
    std::string error;
    std::size_t mesh_count = 0;
};

SceneSummary::SceneSummary(SceneSummary&& other) noexcept
    : impl_(other.impl_) {
    other.impl_ = nullptr;
}

SceneSummary& SceneSummary::operator=(SceneSummary&& other) noexcept {
    if (this != &other) {
        delete impl_;
        impl_ = other.impl_;
        other.impl_ = nullptr;
    }
    return *this;
}

SceneSummary::~SceneSummary() noexcept {
    delete impl_;
}

SceneSummary SceneSummary::FromFile(std::string_view utf8_path) noexcept {
    SceneSummary result;
    result.impl_ = new (std::nothrow) Impl();
    if (result.impl_ == nullptr) {
        return result;
    }

    try {
        const openskp::InstancedScene scene =
            openskp::SkpFile::open(PathFromUtf8(utf8_path)).build_instanced_scene();
        result.impl_->mesh_count = scene.mesh_resources.size();
        result.impl_->ok = true;
    } catch (const std::exception& ex) {
        result.impl_->ok = false;
        result.impl_->error = ex.what();
    } catch (...) {
        result.impl_->ok = false;
        result.impl_->error = "Unknown error while reading SketchUp file.";
    }

    return result;
}

bool SceneSummary::ok() const noexcept {
    return impl_ != nullptr && impl_->ok;
}

const char* SceneSummary::error() const noexcept {
    return impl_ != nullptr ? impl_->error.c_str() : "Out of memory.";
}

std::size_t SceneSummary::mesh_count() const noexcept {
    return impl_ != nullptr ? impl_->mesh_count : 0;
}

} // namespace openskp_unreal
