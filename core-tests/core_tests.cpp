#include <cctype>
#include <cstddef>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <sstream>
#include <string>
#include <string_view>

#include "OpenSKPCore/SceneSummary.h"

namespace {

std::string PathToUtf8String(const std::filesystem::path& p) {
    const auto u8 = p.u8string();
    return std::string(reinterpret_cast<const char*>(u8.data()), u8.size());
}

bool ReadExpectedMeshCount(const std::filesystem::path& json_path, std::size_t& out_meshes) {
    std::ifstream in(json_path);
    if (!in.is_open()) {
        return false;
    }
    std::ostringstream buf;
    buf << in.rdbuf();
    const std::string text = buf.str();

    const std::size_t counts_pos = text.find("\"counts\"");
    if (counts_pos == std::string::npos) {
        return false;
    }
    const std::size_t meshes_pos = text.find("\"meshes\"", counts_pos);
    if (meshes_pos == std::string::npos) {
        return false;
    }
    const std::size_t colon_pos = text.find(':', meshes_pos + 8);
    if (colon_pos == std::string::npos) {
        return false;
    }

    std::size_t pos = colon_pos + 1;
    while (pos < text.size() && std::isspace(static_cast<unsigned char>(text[pos]))) {
        ++pos;
    }
    if (pos >= text.size() || !std::isdigit(static_cast<unsigned char>(text[pos]))) {
        return false;
    }

    out_meshes = static_cast<std::size_t>(std::strtoull(text.c_str() + pos, nullptr, 10));
    return true;
}

} // namespace

int main() {
    const std::filesystem::path repo_root(OPENSKP_REPO_ROOT);
    const std::filesystem::path model_path = repo_root / "tests" / "models" / "garden_studio.skp";
    const std::filesystem::path expected_path = repo_root / "tests" / "expected" / "garden_studio.json";

    std::size_t expected_meshes = 0;
    if (!ReadExpectedMeshCount(expected_path, expected_meshes)) {
        std::cerr << "FAIL  could not read counts.meshes from " << expected_path << "\n";
        return 1;
    }

    const std::string model_utf8 = PathToUtf8String(model_path);
    const openskp_unreal::SceneSummary summary = openskp_unreal::SceneSummary::FromFile(model_utf8);
    if (!summary.ok()) {
        std::cerr << "FAIL  garden_studio.skp failed to open: " << summary.error() << "\n";
        return 1;
    }

    if (summary.mesh_count() != expected_meshes) {
        std::cerr << "FAIL  garden_studio.skp meshes=" << summary.mesh_count()
                  << ", expected " << expected_meshes << "\n";
        return 1;
    }

    std::cout << "ok    garden_studio.skp opened with " << summary.mesh_count() << " meshes\n";
    return 0;
}
