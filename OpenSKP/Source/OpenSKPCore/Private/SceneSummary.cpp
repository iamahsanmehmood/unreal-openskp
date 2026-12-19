// Copyright (c) 2026 Noor Ali and Ahsan Mehmood (OpenSKP). MIT License.

#include "OpenSKPCore/SceneSummary.h"

#include <exception>
#include <new>
#include <string>

#include <openskp/instanced_scene.hpp>
#include <openskp/parser.hpp>

#include "PathUtf8.h"

namespace openskp_unreal {

namespace {

void AssignErrorNoexcept(std::string& target, const char* msg) noexcept {
    try {
        target = (msg != nullptr && msg[0] != '\0') ? msg : "Failed to read SketchUp file.";
    } catch (...) {
        target.clear();
    }
}

} // namespace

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
        AssignErrorNoexcept(result.impl_->error, ex.what());
    } catch (...) {
        result.impl_->ok = false;
        AssignErrorNoexcept(result.impl_->error, "Unknown error while reading SketchUp file.");
    }

    return result;
}

bool SceneSummary::ok() const noexcept {
    return impl_ != nullptr && impl_->ok;
}

const char* SceneSummary::error() const noexcept {
    if (impl_ == nullptr) {
        return "Out of memory.";
    }
    if (impl_->ok) {
        return "";
    }
    return impl_->error.empty() ? "Failed to read SketchUp file." : impl_->error.c_str();
}

std::size_t SceneSummary::mesh_count() const noexcept {
    return impl_ != nullptr ? impl_->mesh_count : 0;
}

} // namespace openskp_unreal
