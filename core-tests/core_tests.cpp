// Copyright (c) 2026 Noor Ali and Ahsan Mehmood (OpenSKP). MIT License.

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <map>
#include <set>
#include <sstream>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

#include <nlohmann/json.hpp>
#include <openskp/instanced_scene.hpp>

#include "OpenSKPCore/ImportPlan.h"
#include "OpenSKPCore/SceneSummary.h"

namespace {

using json = nlohmann::json;
using namespace openskp_unreal;

struct TestContext {
    int failures = 0;

    void Fail(const std::string& msg) {
        std::cerr << "FAIL  " << msg << "\n";
        ++failures;
    }

    void Check(bool condition, const std::string& msg) {
        if (!condition) {
            Fail(msg);
        }
    }

    template <typename A, typename B>
    void CheckEq(const A& actual, const B& expected, const std::string& label) {
        if (!(actual == expected)) {
            std::ostringstream oss;
            oss << label << ": got '" << actual << "', expected '" << expected << "'";
            Fail(oss.str());
        }
    }

    void CheckNear(double actual, double expected, double tol, const std::string& label) {
        if (!std::isfinite(actual) || std::abs(actual - expected) > tol) {
            std::ostringstream oss;
            oss << label << ": got " << actual << ", expected " << expected << " (tol " << tol << ")";
            Fail(oss.str());
        }
    }
};

std::string PathToUtf8String(const std::filesystem::path& p) {
    const auto u8 = p.u8string();
    return std::string(reinterpret_cast<const char*>(u8.data()), u8.size());
}

std::string AsciiLower(std::string_view s) {
    std::string out;
    out.reserve(s.size());
    for (char ch : s) {
        const unsigned char uc = static_cast<unsigned char>(ch);
        out.push_back((uc >= 'A' && uc <= 'Z') ? static_cast<char>(uc - 'A' + 'a') : ch);
    }
    return out;
}

std::array<int, 4> RoundRgba255(const std::array<float, 4>& rgba) {
    return {
        static_cast<int>(std::lround(static_cast<double>(rgba[0]) * 255.0)),
        static_cast<int>(std::lround(static_cast<double>(rgba[1]) * 255.0)),
        static_cast<int>(std::lround(static_cast<double>(rgba[2]) * 255.0)),
        static_cast<int>(std::lround(static_cast<double>(rgba[3]) * 255.0)),
    };
}

std::array<int, 4> RoundJsonRgba255(const json& arr) {
    return {
        static_cast<int>(std::lround(arr.at(0).get<double>() * 255.0)),
        static_cast<int>(std::lround(arr.at(1).get<double>() * 255.0)),
        static_cast<int>(std::lround(arr.at(2).get<double>() * 255.0)),
        static_cast<int>(std::lround(arr.at(3).get<double>() * 255.0)),
    };
}

bool LoadExpectedJson(const std::filesystem::path& path, json& out_doc, TestContext& ctx) {
    std::ifstream in(path);
    if (!in.is_open()) {
        ctx.Fail("could not open expected JSON: " + PathToUtf8String(path));
        return false;
    }
    try {
        in >> out_doc;
        return true;
    } catch (const std::exception& ex) {
        ctx.Fail(std::string("failed to parse expected JSON: ") + ex.what());
        return false;
    }
}

void VerifyHierarchyNode(
    const ImportPlan& plan,
    const PlannedNode& actual,
    const json& expected_node,
    const std::unordered_map<std::string, const json*>& expected_meshes_by_id,
    bool is_root,
    const std::string& path_label,
    TestContext& ctx) {
    ctx.CheckEq(actual.source_name, expected_node.at("name").get<std::string>(), path_label + ".source_name");
    if (is_root) {
        ctx.CheckEq(actual.actor_label, plan.model_name, path_label + ".actor_label (root)");
    } else {
        ctx.CheckEq(actual.actor_label, expected_node.at("name").get<std::string>(), path_label + ".actor_label");
    }
    ctx.CheckEq(
        actual.definition_name,
        expected_node.at("definition").get<std::string>(),
        path_label + ".definition_name");
    ctx.CheckEq(actual.tag, expected_node.at("tag").get<std::string>(), path_label + ".tag");

    const bool expected_hidden = expected_node.contains("hidden") && expected_node.at("hidden").get<bool>();
    ctx.CheckEq(actual.hidden, expected_hidden, path_label + ".hidden");

    const bool expected_has_mesh = expected_node.contains("mesh") && !expected_node.at("mesh").is_null();
    ctx.CheckEq(actual.mesh_index.has_value(), expected_has_mesh, path_label + ".has_mesh");
    if (actual.mesh_index.has_value() && expected_has_mesh) {
        ctx.Check(*actual.mesh_index < plan.meshes.size(), path_label + ".mesh_index in range");
        if (*actual.mesh_index < plan.meshes.size()) {
            const PlannedMesh& ref_mesh = plan.meshes[*actual.mesh_index];
            const std::string exp_mesh_id = expected_node.at("mesh").get<std::string>();
            const auto it = expected_meshes_by_id.find(exp_mesh_id);
            ctx.Check(it != expected_meshes_by_id.end(), path_label + " expected mesh id exists");
            if (it != expected_meshes_by_id.end()) {
                const json& exp_mesh = *it->second;
                ctx.CheckEq(
                    ref_mesh.definition_name,
                    exp_mesh.at("definition").get<std::string>(),
                    path_label + ".mesh.definition");
                ctx.CheckEq(
                    ref_mesh.triangle_count,
                    exp_mesh.at("triangles").get<std::size_t>(),
                    path_label + ".mesh.triangles");
            }
        }
    }

    const json empty_children = json::array();
    const json& exp_children = expected_node.contains("children") ? expected_node.at("children") : empty_children;
    ctx.CheckEq(actual.children.size(), exp_children.size(), path_label + ".children.size");

    const std::size_t common = std::min(actual.children.size(), exp_children.size());
    for (std::size_t i = 0; i < common; ++i) {
        VerifyHierarchyNode(
            plan,
            actual.children[i],
            exp_children.at(i),
            expected_meshes_by_id,
            false,
            path_label + "/[" + std::to_string(i) + ":" + actual.children[i].source_name + "]",
            ctx);
    }
}

void VerifyPlanAgainstExpectedJson(
    const std::string& model_stem,
    const ImportPlan& plan,
    const json& expected,
    TestContext& ctx) {
    const std::string prefix = "[" + model_stem + "] ";
    ctx.CheckEq(plan.model_name, model_stem, prefix + "model_name");

    // 1. Counts
    const json& counts = expected.at("counts");
    ctx.CheckEq(plan.meshes.size(), counts.at("meshes").get<std::size_t>(), prefix + "counts.meshes");
    ctx.CheckEq(plan.total_sections, counts.at("mesh_sections").get<std::size_t>(), prefix + "counts.mesh_sections");
    ctx.CheckEq(plan.total_triangles, counts.at("triangles").get<std::size_t>(), prefix + "counts.triangles");
    ctx.CheckEq(
        plan.total_back_triangles,
        counts.at("back_triangles").get<std::size_t>(),
        prefix + "counts.back_triangles");
    ctx.CheckEq(plan.total_vertices, counts.at("vertices").get<std::size_t>(), prefix + "counts.vertices");
    ctx.CheckEq(plan.materials.size(), counts.at("materials").get<std::size_t>(), prefix + "counts.materials");
    ctx.CheckEq(plan.textures.size(), counts.at("textures").get<std::size_t>(), prefix + "counts.textures");
    ctx.CheckEq(plan.total_nodes, counts.at("nodes").get<std::size_t>(), prefix + "counts.nodes");
    ctx.CheckEq(
        plan.nodes_with_mesh,
        counts.at("nodes_with_mesh").get<std::size_t>(),
        prefix + "counts.nodes_with_mesh");
    ctx.CheckEq(plan.hidden_nodes, counts.at("hidden_nodes").get<std::size_t>(), prefix + "counts.hidden_nodes");
    ctx.CheckEq(plan.max_depth, counts.at("max_depth").get<std::size_t>(), prefix + "counts.max_depth");
    ctx.CheckEq(plan.tags.size(), counts.at("tags").get<std::size_t>(), prefix + "counts.tags");
    ctx.CheckEq(plan.scene_count, counts.at("scenes").get<std::size_t>(), prefix + "counts.scenes");

    // 2. Bounds (both scene bounds and placed world vertex bounds through node matrices)
    if (!expected.at("bounds").is_null()) {
        const json& ue_bounds = expected.at("bounds").at("unreal_cm");
        const json& exp_min = ue_bounds.at("min");
        const json& exp_max = ue_bounds.at("max");

        ctx.Check(plan.has_bounds, prefix + "has_bounds");
        ctx.CheckNear(plan.bounds_min_cm.x, exp_min.at(0).get<double>(), 0.1, prefix + "bounds.min.x");
        ctx.CheckNear(plan.bounds_min_cm.y, exp_min.at(1).get<double>(), 0.1, prefix + "bounds.min.y");
        ctx.CheckNear(plan.bounds_min_cm.z, exp_min.at(2).get<double>(), 0.1, prefix + "bounds.min.z");
        ctx.CheckNear(plan.bounds_max_cm.x, exp_max.at(0).get<double>(), 0.1, prefix + "bounds.max.x");
        ctx.CheckNear(plan.bounds_max_cm.y, exp_max.at(1).get<double>(), 0.1, prefix + "bounds.max.y");
        ctx.CheckNear(plan.bounds_max_cm.z, exp_max.at(2).get<double>(), 0.1, prefix + "bounds.max.z");

        Vec3d world_min{};
        Vec3d world_max{};
        ctx.Check(ComputePlacedWorldBoundsCm(plan, world_min, world_max), prefix + "ComputePlacedWorldBoundsCm");
        ctx.CheckNear(world_min.x, exp_min.at(0).get<double>(), 0.1, prefix + "placed_world_bounds.min.x");
        ctx.CheckNear(world_min.y, exp_min.at(1).get<double>(), 0.1, prefix + "placed_world_bounds.min.y");
        ctx.CheckNear(world_min.z, exp_min.at(2).get<double>(), 0.1, prefix + "placed_world_bounds.min.z");
        ctx.CheckNear(world_max.x, exp_max.at(0).get<double>(), 0.1, prefix + "placed_world_bounds.max.x");
        ctx.CheckNear(world_max.y, exp_max.at(1).get<double>(), 0.1, prefix + "placed_world_bounds.max.y");
        ctx.CheckNear(world_max.z, exp_max.at(2).get<double>(), 0.1, prefix + "placed_world_bounds.max.z");
    }

    // 3. Tags (name, hidden flag, and node count)
    const json& exp_tags = expected.at("tags");
    ctx.CheckEq(plan.tags.size(), exp_tags.size(), prefix + "tags.size");
    for (std::size_t i = 0; i < std::min(plan.tags.size(), exp_tags.size()); ++i) {
        const PlannedTag& pt = plan.tags[i];
        const json& et = exp_tags.at(i);
        ctx.CheckEq(pt.name, et.at("name").get<std::string>(), prefix + "tag[" + std::to_string(i) + "].name");
        ctx.CheckEq(pt.hidden, et.at("hidden").get<bool>(), prefix + "tag[" + pt.name + "].hidden");
        ctx.CheckEq(pt.node_count, et.at("nodes").get<std::size_t>(), prefix + "tag[" + pt.name + "].nodes");
    }

    // 4. Case-insensitively unique asset names across meshes, materials, and textures
    {
        std::set<std::string> seen_meshes_ci;
        for (const PlannedMesh& m : plan.meshes) {
            ctx.Check(!m.asset_name.empty(), prefix + "mesh asset_name non-empty");
            ctx.Check(
                seen_meshes_ci.insert(AsciiLower(m.asset_name)).second,
                prefix + "case-insensitively unique mesh asset_name " + m.asset_name);
        }
        std::set<std::string> seen_mats_ci;
        for (std::size_t i = 0; i < plan.materials.size(); ++i) {
            const PlannedMaterial& m = plan.materials[i];
            ctx.Check(!m.asset_name.empty(), prefix + "material asset_name non-empty");
            ctx.Check(
                seen_mats_ci.insert(AsciiLower(m.asset_name)).second,
                prefix + "case-insensitively unique material asset_name " + m.asset_name);
            if (i > 0) {
                ctx.Check(
                    AsciiCaseInsensitiveLess(plan.materials[i - 1].asset_name, m.asset_name),
                    prefix + "materials ordered A-Z by asset_name");
            }
        }
        std::set<std::string> seen_textures_ci;
        for (const PlannedTexture& t : plan.textures) {
            ctx.Check(!t.asset_name.empty(), prefix + "texture asset_name non-empty");
            ctx.Check(
                seen_textures_ci.insert(AsciiLower(t.asset_name)).second,
                prefix + "case-insensitively unique texture asset_name " + t.asset_name);
        }
    }

    // 5. Every entry of materials (matched order-independently by (name, rounded RGBA, double_sided))
    const json& exp_materials = expected.at("materials");
    std::vector<bool> matched_exp_mat(exp_materials.size(), false);
    constexpr double kColorTol = 1.0 / 255.0 + 1e-4;

    for (const PlannedMaterial& mat : plan.materials) {
        if (mat.texture_index.has_value() && !mat.colorized) {
            for (std::size_t c = 0; c < 3; ++c) {
                ctx.CheckNear(
                    mat.base_color_linear[c],
                    1.0f,
                    1e-6,
                    prefix + "non-colorized textured BaseColorFactor==1 on " + mat.asset_name);
            }
        } else {
            for (std::size_t c = 0; c < 3; ++c) {
                ctx.CheckNear(
                    mat.base_color_linear[c],
                    SrgbToLinearChannel(mat.base_color_srgb[c]),
                    1e-6,
                    prefix + "linear colour conversion on " + mat.asset_name);
            }
        }
        ctx.CheckNear(
            mat.base_color_linear[3],
            mat.base_color_srgb[3],
            1e-6,
            prefix + "alpha unconverted on " + mat.asset_name);

        const auto actual_u8 = RoundRgba255(mat.base_color_srgb);
        std::size_t found = exp_materials.size();
        for (std::size_t j = 0; j < exp_materials.size(); ++j) {
            if (matched_exp_mat[j]) {
                continue;
            }
            const json& em = exp_materials.at(j);
            if (em.at("name").get<std::string>() == mat.source_name &&
                em.at("double_sided").get<bool>() == mat.double_sided &&
                RoundJsonRgba255(em.at("base_color")) == actual_u8) {
                found = j;
                break;
            }
        }

        ctx.Check(found < exp_materials.size(), prefix + "matched expected material for " + mat.asset_name);
        if (found < exp_materials.size()) {
            matched_exp_mat[found] = true;
            const json& em = exp_materials.at(found);
            const json& bc = em.at("base_color");
            for (std::size_t c = 0; c < 4; ++c) {
                ctx.CheckNear(
                    mat.base_color_srgb[c],
                    bc.at(c).get<double>(),
                    kColorTol,
                    prefix + mat.asset_name + ".base_color[" + std::to_string(c) + "]");
            }
            ctx.CheckEq(
                std::string(MaterialAlphaModeToGltfString(mat.alpha_mode)),
                em.at("alpha_mode").get<std::string>(),
                prefix + mat.asset_name + ".alpha_mode");

            const bool exp_has_tex = !em.at("texture").is_null();
            ctx.CheckEq(mat.texture_index.has_value(), exp_has_tex, prefix + mat.asset_name + ".has_texture");
            if (mat.texture_index.has_value() && exp_has_tex) {
                const std::size_t exp_tex_idx = em.at("texture").get<std::size_t>();
                ctx.Check(*mat.texture_index < plan.textures.size(), prefix + mat.asset_name + ".texture_index valid");
                if (*mat.texture_index < plan.textures.size() && exp_tex_idx < expected.at("textures").size()) {
                    const PlannedTexture& pt = plan.textures[*mat.texture_index];
                    const json& et = expected.at("textures").at(exp_tex_idx);
                    ctx.CheckEq(pt.filename, et.at("filename").get<std::string>(), prefix + pt.asset_name + ".filename");
                    ctx.CheckEq(pt.mime_type, et.at("mime_type").get<std::string>(), prefix + pt.asset_name + ".mime");
                    ctx.CheckEq(pt.bytes.size(), et.at("bytes").get<std::size_t>(), prefix + pt.asset_name + ".bytes");
                }
            }
        }
    }

    // 6. Every entry of meshes (matched order-independently against expected["meshes"])
    const json& exp_meshes = expected.at("meshes");
    std::unordered_map<std::string, const json*> exp_meshes_by_id;
    for (const json& em : exp_meshes) {
        exp_meshes_by_id[em.at("id").get<std::string>()] = &em;
    }

    std::vector<bool> matched_exp_mesh(exp_meshes.size(), false);
    for (const PlannedMesh& mesh : plan.meshes) {
        for (std::size_t s = 1; s < mesh.sections.size(); ++s) {
            ctx.Check(
                !AsciiCaseInsensitiveLess(mesh.sections[s].slot_name, mesh.sections[s - 1].slot_name),
                prefix + mesh.asset_name + " sections ordered A-Z by slot_name");
        }

        std::vector<std::string> sec_source_mats;
        sec_source_mats.reserve(mesh.sections.size());
        for (const PlannedSection& sec : mesh.sections) {
            sec_source_mats.push_back(sec.material_source_name);
        }
        std::sort(sec_source_mats.begin(), sec_source_mats.end());

        std::size_t found = exp_meshes.size();
        for (std::size_t j = 0; j < exp_meshes.size(); ++j) {
            if (matched_exp_mesh[j]) {
                continue;
            }
            const json& em = exp_meshes.at(j);
            const std::vector<std::string> exp_mats = em.at("materials").get<std::vector<std::string>>();
            if (em.at("definition").get<std::string>() == mesh.definition_name &&
                em.at("placed").get<std::size_t>() == mesh.placed_count &&
                em.at("sections").get<std::size_t>() == mesh.sections.size() &&
                em.at("triangles").get<std::size_t>() == mesh.triangle_count &&
                em.at("back_triangles").get<std::size_t>() == mesh.back_triangle_count &&
                exp_mats == sec_source_mats) {
                found = j;
                break;
            }
        }

        ctx.Check(found < exp_meshes.size(), prefix + "matched expected mesh for " + mesh.asset_name);
        if (found < exp_meshes.size()) {
            matched_exp_mesh[found] = true;
            if (mesh.is_root_loose_geometry) {
                ctx.Check(
                    mesh.asset_name.rfind(SanitizeUnrealAssetName(plan.model_name), 0) == 0,
                    prefix + "root loose geometry named after file: " + mesh.asset_name);
            }
        }
    }

    // 7. Hierarchy
    VerifyHierarchyNode(
        plan,
        plan.root_node,
        expected.at("hierarchy"),
        exp_meshes_by_id,
        true,
        prefix + "hierarchy/ROOT",
        ctx);
}

void CollectNodeUids(const PlannedNode& node, std::vector<std::string>& out) {
    out.push_back(node.uid);
    for (const PlannedNode& child : node.children) {
        CollectNodeUids(child, out);
    }
}

void TestGardenStudioPlan(const std::filesystem::path& repo_root, TestContext& ctx) {
    const std::filesystem::path skp_path = repo_root / "tests" / "models" / "garden_studio.skp";
    const std::filesystem::path json_path = repo_root / "tests" / "expected" / "garden_studio.json";

    json expected;
    if (!LoadExpectedJson(json_path, expected, ctx)) {
        return;
    }

    const std::string skp_utf8 = PathToUtf8String(skp_path);
    const LoadedImportPlan loaded1 = LoadedImportPlan::FromFile(skp_utf8);
    ctx.Check(loaded1.ok() && loaded1.plan() != nullptr, std::string("garden_studio FromFile: ") + loaded1.error());
    if (!loaded1.ok() || loaded1.plan() == nullptr) {
        return;
    }

    VerifyPlanAgainstExpectedJson("garden_studio", *loaded1.plan(), expected, ctx);

    // Determinism across repeated runs (SPEC sections 8 and 10).
    const LoadedImportPlan loaded2 = LoadedImportPlan::FromFile(skp_utf8);
    ctx.Check(loaded2.ok() && loaded2.plan() != nullptr, "garden_studio second load succeeded");
    if (loaded2.ok() && loaded2.plan() != nullptr) {
        const ImportPlan& p1 = *loaded1.plan();
        const ImportPlan& p2 = *loaded2.plan();
        ctx.CheckEq(p1.meshes.size(), p2.meshes.size(), "deterministic mesh count");
        for (std::size_t i = 0; i < std::min(p1.meshes.size(), p2.meshes.size()); ++i) {
            ctx.CheckEq(p1.meshes[i].asset_name, p2.meshes[i].asset_name, "deterministic mesh name");
        }
        ctx.CheckEq(p1.materials.size(), p2.materials.size(), "deterministic material count");
        for (std::size_t i = 0; i < std::min(p1.materials.size(), p2.materials.size()); ++i) {
            ctx.CheckEq(p1.materials[i].asset_name, p2.materials[i].asset_name, "deterministic material name");
        }
        std::vector<std::string> uids1;
        std::vector<std::string> uids2;
        CollectNodeUids(p1.root_node, uids1);
        CollectNodeUids(p2.root_node, uids2);
        ctx.Check(uids1 == uids2, "deterministic scene node UIDs");
        std::set<std::string> unique_uids(uids1.begin(), uids1.end());
        ctx.CheckEq(unique_uids.size(), uids1.size(), "all scene node UIDs are unique");
    }

    // Keep #11's SceneSummary verified as well.
    const SceneSummary summary = SceneSummary::FromFile(skp_utf8);
    ctx.Check(summary.ok(), "SceneSummary::FromFile succeeded");
    ctx.CheckEq(summary.mesh_count(), expected.at("counts").at("meshes").get<std::size_t>(), "SceneSummary mesh_count");
}

void TestGardenStudioTriangleWinding(const std::filesystem::path& repo_root, TestContext& ctx) {
    const std::filesystem::path skp_path = repo_root / "tests" / "models" / "garden_studio.skp";
    const std::filesystem::path json_path = repo_root / "tests" / "expected" / "garden_studio.json";

    json expected;
    if (!LoadExpectedJson(json_path, expected, ctx)) {
        return;
    }

    const LoadedImportPlan loaded = LoadedImportPlan::FromFile(PathToUtf8String(skp_path));
    ctx.Check(loaded.ok() && loaded.plan() != nullptr, "garden_studio loaded for triangle winding check");
    if (!loaded.ok() || loaded.plan() == nullptr) {
        return;
    }

    const std::size_t expected_triangles = expected.at("counts").at("triangles").get<std::size_t>();
    std::size_t inspected = 0;
    std::size_t aligned = 0;

    for (const PlannedMesh& mesh : loaded.plan()->meshes) {
        for (const PlannedSection& sec : mesh.sections) {
            const std::size_t tri_count = sec.indices.size() / 3;
            for (std::size_t t = 0; t < tri_count; ++t) {
                const std::uint32_t i0 = sec.indices[t * 3 + 0];
                const std::uint32_t i1 = sec.indices[t * 3 + 1];
                const std::uint32_t i2 = sec.indices[t * 3 + 2];
                ctx.Check(
                    i0 < sec.positions_cm.size() &&
                    i1 < sec.positions_cm.size() &&
                    i2 < sec.positions_cm.size(),
                    mesh.asset_name + " triangle indices in range");

                const Vec3f geo = ComputeUnrealTriangleNormal(
                    sec.positions_cm[i0],
                    sec.positions_cm[i1],
                    sec.positions_cm[i2]);

                const float sx = sec.normals[i0].x + sec.normals[i1].x + sec.normals[i2].x;
                const float sy = sec.normals[i0].y + sec.normals[i1].y + sec.normals[i2].y;
                const float sz = sec.normals[i0].z + sec.normals[i1].z + sec.normals[i2].z;
                const float slen = std::sqrt(sx * sx + sy * sy + sz * sz);
                ctx.Check(slen > 1e-6f, mesh.asset_name + " library vertex normal average non-zero");

                const float dot = (geo.x * sx + geo.y * sy + geo.z * sz) / slen;
                ++inspected;
                if (dot > 0.5f) {
                    ++aligned;
                }
            }
        }
    }

    ctx.CheckEq(inspected, expected_triangles, "total triangles inspected for winding");
    ctx.CheckEq(aligned, expected_triangles, "every triangle normal agrees with the library's normals");
}

void TestMaterialNamingD20(const std::filesystem::path& repo_root, TestContext& ctx) {
    // SPEC section 8 (D-20) check 1: unpainted.skp
    {
        const std::filesystem::path skp_path = repo_root / "tests" / "models" / "unpainted.skp";
        const std::filesystem::path json_path = repo_root / "tests" / "expected" / "unpainted.json";
        json expected;
        if (!LoadExpectedJson(json_path, expected, ctx)) {
            return;
        }
        const LoadedImportPlan loaded = LoadedImportPlan::FromFile(PathToUtf8String(skp_path));
        ctx.Check(loaded.ok() && loaded.plan() != nullptr, "unpainted.skp loaded");
        if (loaded.ok() && loaded.plan() != nullptr) {
            const ImportPlan& plan = *loaded.plan();
            VerifyPlanAgainstExpectedJson("unpainted", plan, expected, ctx);

            std::map<std::string, const PlannedMaterial*> by_asset;
            for (const PlannedMaterial& m : plan.materials) {
                by_asset[m.asset_name] = &m;
            }

            const std::vector<std::string> expected_names = {
                "Default", "Default_2", "Orange", "Pink", "Pink_2", "Slate", "Teal"
            };
            ctx.CheckEq(plan.materials.size(), expected_names.size(), "unpainted.skp material count");
            for (std::size_t i = 0; i < std::min(plan.materials.size(), expected_names.size()); ++i) {
                ctx.CheckEq(plan.materials[i].asset_name, expected_names[i], "unpainted.skp material order");
            }

            if (by_asset.count("Default") && by_asset.count("Default_2")) {
                const auto def1_rgb = RoundRgba255(by_asset["Default"]->base_color_srgb);
                const auto def2_rgb = RoundRgba255(by_asset["Default_2"]->base_color_srgb);
                ctx.Check(
                    def1_rgb == std::array<int, 4>{110, 130, 180, 255},
                    "unpainted.skp Default is (110, 130, 180)");
                ctx.Check(
                    def2_rgb == std::array<int, 4>{235, 215, 170, 255},
                    "unpainted.skp Default_2 is (235, 215, 170)");
            }

            if (by_asset.count("Pink") && by_asset.count("Pink_2")) {
                ctx.Check(!by_asset["Pink"]->double_sided, "unpainted.skp Pink is one-sided");
                ctx.Check(by_asset["Pink_2"]->double_sided, "unpainted.skp Pink_2 is Two Sided");
            }
        }
    }

    // SPEC section 8 (D-20) check 2: two_sided.skp
    {
        const std::filesystem::path skp_path = repo_root / "tests" / "models" / "two_sided.skp";
        const std::filesystem::path json_path = repo_root / "tests" / "expected" / "two_sided.json";
        json expected;
        if (!LoadExpectedJson(json_path, expected, ctx)) {
            return;
        }
        const LoadedImportPlan loaded = LoadedImportPlan::FromFile(PathToUtf8String(skp_path));
        ctx.Check(loaded.ok() && loaded.plan() != nullptr, "two_sided.skp loaded");
        if (loaded.ok() && loaded.plan() != nullptr) {
            const ImportPlan& plan = *loaded.plan();
            VerifyPlanAgainstExpectedJson("two_sided", plan, expected, ctx);

            std::map<std::string, const PlannedMaterial*> by_asset;
            for (const PlannedMaterial& m : plan.materials) {
                by_asset[m.asset_name] = &m;
            }
            ctx.Check(by_asset.count("Default") == 1, "two_sided.skp has Default");
            ctx.Check(by_asset.count("Default_2") == 1, "two_sided.skp has Default_2");
            if (by_asset.count("Default") && by_asset.count("Default_2")) {
                const auto def1_rgb = RoundRgba255(by_asset["Default"]->base_color_srgb);
                const auto def2_rgb = RoundRgba255(by_asset["Default_2"]->base_color_srgb);
                ctx.Check(
                    def1_rgb == std::array<int, 4>{164, 178, 187, 255},
                    "two_sided.skp Default is (164, 178, 187)");
                ctx.Check(
                    def2_rgb == std::array<int, 4>{255, 255, 255, 255},
                    "two_sided.skp Default_2 is (255, 255, 255)");
            }
        }
    }
}

void TestFrontAndBackFaces(const std::filesystem::path& repo_root, TestContext& ctx) {
    // 1. two_sided.skp (SPEC section 7, D-10): five single-face panels painted every way.
    // In SketchUp, each panel lies on Y = 0 with its front looking towards -Y_skp; under
    // D-09 (Y_ue = -Y_skp), the front faces +Y_ue (0, +1, 0) towards the "Front side" camera
    // and the back faces -Y_ue (0, -1, 0) towards the "Back side" camera.
    {
        const std::filesystem::path skp_path = repo_root / "tests" / "models" / "two_sided.skp";
        const std::filesystem::path json_path = repo_root / "tests" / "expected" / "two_sided.json";
        json expected;
        if (!LoadExpectedJson(json_path, expected, ctx)) {
            return;
        }

        const LoadedImportPlan loaded = LoadedImportPlan::FromFile(PathToUtf8String(skp_path));
        ctx.Check(loaded.ok() && loaded.plan() != nullptr, "two_sided.skp loaded for front/back test");
        if (loaded.ok() && loaded.plan() != nullptr) {
            const ImportPlan& plan = *loaded.plan();
            VerifyPlanAgainstExpectedJson("two_sided", plan, expected, ctx);

            std::map<std::string, const PlannedMesh*> meshes_by_asset;
            for (const PlannedMesh& m : plan.meshes) {
                meshes_by_asset[m.asset_name] = &m;
            }

            std::size_t total_tris_checked = 0;
            std::size_t total_back_tris_checked = 0;

            for (const PlannedMesh& mesh : plan.meshes) {
                for (const PlannedSection& sec : mesh.sections) {
                    const std::size_t tri_count = sec.indices.size() / 3;
                    total_back_tris_checked += sec.back_triangle_count;
                    for (std::size_t v = 0; v < sec.positions_cm.size(); ++v) {
                        ctx.CheckNear(
                            sec.positions_cm[v].y,
                            0.0,
                            1e-3,
                            mesh.asset_name + "/" + sec.slot_name + " lies on Y = 0 plane");
                    }
                    for (std::size_t t = 0; t < tri_count; ++t) {
                        const std::uint32_t i0 = sec.indices[t * 3 + 0];
                        const std::uint32_t i1 = sec.indices[t * 3 + 1];
                        const std::uint32_t i2 = sec.indices[t * 3 + 2];
                        ctx.Check(
                            i0 < sec.positions_cm.size() &&
                            i1 < sec.positions_cm.size() &&
                            i2 < sec.positions_cm.size(),
                            mesh.asset_name + "/" + sec.slot_name + " indices in range");
                        const Vec3f geo = ComputeUnrealTriangleNormal(
                            sec.positions_cm[i0],
                            sec.positions_cm[i1],
                            sec.positions_cm[i2]);
                        for (std::uint32_t idx : {i0, i1, i2}) {
                            const Vec3f& vn = sec.normals[idx];
                            const float dot = geo.x * vn.x + geo.y * vn.y + geo.z * vn.z;
                            ctx.Check(
                                dot > 0.999f,
                                mesh.asset_name + "/" + sec.slot_name + " vertex normal matches geometric normal");
                        }
                        ++total_tris_checked;
                    }
                }
            }

            ctx.CheckEq(
                total_tris_checked,
                expected.at("counts").at("triangles").get<std::size_t>(),
                "two_sided.skp all 18 triangles checked for winding and normal preservation");
            ctx.CheckEq(
                total_back_tris_checked,
                expected.at("counts").at("back_triangles").get<std::size_t>(),
                "two_sided.skp all 8 back_triangles accounted for");

            struct ExpectedSectionSpec {
                const char* slot_name;
                const char* parent_material;
                bool double_sided;
                std::size_t triangles;
                std::size_t back_triangles;
                bool unpainted_back;
                float expected_normal_y;
            };

            auto check_panel = [&](const char* mesh_asset,
                                   const std::vector<ExpectedSectionSpec>& specs) {
                const auto it = meshes_by_asset.find(mesh_asset);
                ctx.Check(it != meshes_by_asset.end(), std::string("two_sided has mesh ") + mesh_asset);
                if (it == meshes_by_asset.end()) {
                    return;
                }
                const PlannedMesh& mesh = *it->second;
                ctx.CheckEq(mesh.sections.size(), specs.size(), std::string(mesh_asset) + " section count");
                for (std::size_t s = 0; s < std::min(mesh.sections.size(), specs.size()); ++s) {
                    const PlannedSection& sec = mesh.sections[s];
                    const ExpectedSectionSpec& spec = specs[s];
                    const std::string label = std::string(mesh_asset) + "/" + spec.slot_name;

                    ctx.CheckEq(sec.slot_name, std::string(spec.slot_name), label + " slot_name");
                    ctx.Check(sec.material_index < plan.materials.size(), label + " material_index in range");
                    if (sec.material_index < plan.materials.size()) {
                        const PlannedMaterial& mat = plan.materials[sec.material_index];
                        ctx.CheckEq(mat.asset_name, std::string(spec.slot_name), label + " material asset_name");
                        ctx.CheckEq(mat.double_sided, spec.double_sided, label + " double_sided");
                        ctx.CheckEq(
                            std::string(SelectParentMaterialAssetName(mat.alpha_mode, mat.double_sided)),
                            std::string(spec.parent_material),
                            label + " parent material");
                    }

                    ctx.CheckEq(sec.indices.size() / 3, spec.triangles, label + " triangle count");
                    ctx.CheckEq(sec.back_triangle_count, spec.back_triangles, label + " back_triangle_count");
                    ctx.CheckEq(sec.unpainted_back, spec.unpainted_back, label + " unpainted_back");

                    for (std::size_t t = 0; t < sec.indices.size() / 3; ++t) {
                        const Vec3f geo = ComputeUnrealTriangleNormal(
                            sec.positions_cm[sec.indices[t * 3 + 0]],
                            sec.positions_cm[sec.indices[t * 3 + 1]],
                            sec.positions_cm[sec.indices[t * 3 + 2]]);
                        ctx.CheckNear(geo.x, 0.0, 1e-4, label + " geo.x");
                        ctx.CheckNear(geo.y, spec.expected_normal_y, 1e-4, label + " geo.y");
                        ctx.CheckNear(geo.z, 0.0, 1e-4, label + " geo.z");
                    }
                    for (const Vec3f& vn : sec.normals) {
                        ctx.CheckNear(vn.x, 0.0, 1e-4, label + " vertex normal.x");
                        ctx.CheckNear(vn.y, spec.expected_normal_y, 1e-4, label + " vertex normal.y");
                        ctx.CheckNear(vn.z, 0.0, 1e-4, label + " vertex normal.z");
                    }
                }
            };

            // Group0_1 ("Front red back blue"): coplanar front (+Y) and back (-Y) sections, both one-sided.
            check_panel("Group0_1", {
                {"Back_blue", "M_OpenSKP_Opaque", false, 2, 2, false, -1.0f},
                {"Front_red", "M_OpenSKP_Opaque", false, 2, 0, false, +1.0f},
            });
            // Group1_1 ("Same on both sides"): single Two Sided section, no extra back triangles.
            check_panel("Group1_1", {
                {"Both_green", "M_OpenSKP_Opaque_TwoSided", true, 2, 0, false, +1.0f},
            });
            // Group2_1 ("Front only"): front Front_yellow (+Y), unpainted back Default (-Y).
            check_panel("Group2_1", {
                {"Default", "M_OpenSKP_Opaque", false, 2, 2, false, -1.0f},
                {"Front_yellow", "M_OpenSKP_Opaque", false, 2, 0, false, +1.0f},
            });
            // Group3_1 ("Back only"): unpainted front Default_2 (+Y), painted back Back_purple (-Y).
            check_panel("Group3_1", {
                {"Back_purple", "M_OpenSKP_Opaque", false, 2, 2, false, -1.0f},
                {"Default_2", "M_OpenSKP_Opaque", false, 2, 0, false, +1.0f},
            });
            // Group4_1 ("Unpainted"): style front Default_2 (+Y), style back Default (-Y, unpainted_back == true).
            check_panel("Group4_1", {
                {"Default", "M_OpenSKP_Opaque", false, 2, 2, true, -1.0f},
                {"Default_2", "M_OpenSKP_Opaque", false, 2, 0, false, +1.0f},
            });
        }
    }

    // 2. unpainted.skp: verify all 90 triangles (including 28 back_triangles and 26 unpainted_back
    // triangles across root loose geometry, Crate, Group1_1, and Group2_1 open sheet) preserve winding.
    {
        const std::filesystem::path skp_path = repo_root / "tests" / "models" / "unpainted.skp";
        const std::filesystem::path json_path = repo_root / "tests" / "expected" / "unpainted.json";
        json expected;
        if (!LoadExpectedJson(json_path, expected, ctx)) {
            return;
        }

        const LoadedImportPlan loaded = LoadedImportPlan::FromFile(PathToUtf8String(skp_path));
        ctx.Check(loaded.ok() && loaded.plan() != nullptr, "unpainted.skp loaded for front/back test");
        if (loaded.ok() && loaded.plan() != nullptr) {
            const ImportPlan& plan = *loaded.plan();
            std::size_t inspected = 0;
            std::size_t aligned = 0;
            std::size_t unpainted_back_tris = 0;

            for (const PlannedMesh& mesh : plan.meshes) {
                for (const PlannedSection& sec : mesh.sections) {
                    if (sec.unpainted_back) {
                        unpainted_back_tris += sec.back_triangle_count;
                    }
                    const std::size_t tri_count = sec.indices.size() / 3;
                    for (std::size_t t = 0; t < tri_count; ++t) {
                        const std::uint32_t i0 = sec.indices[t * 3 + 0];
                        const std::uint32_t i1 = sec.indices[t * 3 + 1];
                        const std::uint32_t i2 = sec.indices[t * 3 + 2];
                        const Vec3f geo = ComputeUnrealTriangleNormal(
                            sec.positions_cm[i0],
                            sec.positions_cm[i1],
                            sec.positions_cm[i2]);
                        const float sx = sec.normals[i0].x + sec.normals[i1].x + sec.normals[i2].x;
                        const float sy = sec.normals[i0].y + sec.normals[i1].y + sec.normals[i2].y;
                        const float sz = sec.normals[i0].z + sec.normals[i1].z + sec.normals[i2].z;
                        const float slen = std::sqrt(sx * sx + sy * sy + sz * sz);
                        ctx.Check(slen > 1e-6f, mesh.asset_name + " non-zero average vertex normal");
                        if (slen > 1e-6f && (geo.x * sx + geo.y * sy + geo.z * sz) / slen > 0.5f) {
                            ++aligned;
                        }
                        ++inspected;
                    }
                }
            }

            ctx.CheckEq(
                inspected,
                expected.at("counts").at("triangles").get<std::size_t>(),
                "unpainted.skp all 90 triangles inspected");
            ctx.CheckEq(
                aligned,
                expected.at("counts").at("triangles").get<std::size_t>(),
                "unpainted.skp all 90 front and back triangles agree with library normals");
            ctx.CheckEq(
                unpainted_back_tris,
                std::size_t{26},
                "unpainted.skp imports all 26 unpainted_back triangles (12 root + 12 Crate + 2 Open sheet)");
        }
    }

    // 3. Synthetic mesh where OpenSKP emits both an unpainted_back == false primitive (back of a
    // front-painted face) and an unpainted_back == true primitive (back of a completely unpainted
    // face) referencing the same Default material alongside Default_2: all sections keep distinct
    // A-to-Z slot_names while binding to the right PlannedMaterial index.
    {
        openskp::InstancedScene mixed_scene;

        openskp::GltfMaterial mat_back_default;
        mat_back_default.name = "";
        mat_back_default.pbr_metallic_roughness.base_color_factor = {0.64, 0.70, 0.73, 1.0};
        mat_back_default.double_sided = false;

        openskp::GltfMaterial mat_front_default;
        mat_front_default.name = "";
        mat_front_default.pbr_metallic_roughness.base_color_factor = {1.0, 1.0, 1.0, 1.0};
        mat_front_default.double_sided = false;

        openskp::GltfMaterial mat_front_red;
        mat_front_red.name = "Front red";
        mat_front_red.pbr_metallic_roughness.base_color_factor = {0.8, 0.2, 0.2, 1.0};
        mat_front_red.double_sided = false;

        mixed_scene.gltf_materials = {mat_back_default, mat_front_default, mat_front_red};

        auto make_prim = [](std::size_t mat_idx, bool is_back, bool is_unpainted_back) {
            openskp::LocalPrimitive p;
            p.positions = {0.0f, 0.0f, 0.0f, 1.0f, 0.0f, 0.0f, 1.0f, 1.0f, 0.0f};
            const float nz = is_back ? 1.0f : -1.0f;
            p.normals = {0.0f, 0.0f, nz, 0.0f, 0.0f, nz, 0.0f, 0.0f, nz};
            p.uvs = {0.0f, 0.0f, 1.0f, 0.0f, 1.0f, 1.0f};
            p.indices = is_back ? std::vector<std::uint32_t>{0, 2, 1}
                                : std::vector<std::uint32_t>{0, 1, 2};
            p.material_index = mat_idx;
            p.unpainted_back = is_unpainted_back;
            if (is_back) {
                p.back_triangles = {0};
            }
            return p;
        };

        openskp::InstancedMeshResource res;
        res.id = "mesh_mixed";
        res.definition_id = openskp::EntityId{1};
        res.definition_name = "MixedWall";
        // Put unpainted_back == true before unpainted_back == false to verify deterministic ordering.
        res.primitives = {
            make_prim(0, /*is_back=*/true, /*is_unpainted_back=*/true),
            make_prim(2, /*is_back=*/false, /*is_unpainted_back=*/false),
            make_prim(0, /*is_back=*/true, /*is_unpainted_back=*/false),
            make_prim(1, /*is_back=*/false, /*is_unpainted_back=*/false),
        };
        mixed_scene.mesh_resources.push_back(std::move(res));

        const LoadedImportPlan loaded = LoadedImportPlan::FromScene(mixed_scene, "mixed_back");
        ctx.Check(loaded.ok() && loaded.plan() != nullptr, "mixed_back FromScene succeeded");
        if (loaded.ok() && loaded.plan() != nullptr) {
            const ImportPlan& plan = *loaded.plan();
            ctx.CheckEq(plan.meshes.size(), std::size_t{1}, "mixed_back mesh count");
            const PlannedMesh& mesh = plan.meshes[0];
            ctx.CheckEq(mesh.sections.size(), std::size_t{3}, "mixed_back merges matching material_index into 3 sections");
            ctx.CheckEq(mesh.triangle_count, std::size_t{4}, "mixed_back keeps all 4 triangles");
            ctx.CheckEq(mesh.back_triangle_count, std::size_t{2}, "mixed_back keeps both back_triangles");

            const std::vector<std::string> expected_slots = {
                "Default", "Default_2", "Front_red"
            };
            for (std::size_t s = 0; s < std::min(mesh.sections.size(), expected_slots.size()); ++s) {
                ctx.CheckEq(mesh.sections[s].slot_name, expected_slots[s], "mixed_back slot " + std::to_string(s));
            }
            if (mesh.sections.size() == 3) {
                ctx.CheckEq(
                    plan.materials[mesh.sections[0].material_index].asset_name,
                    std::string("Default"),
                    "slot Default binds to Default material");
                ctx.CheckEq(mesh.sections[0].positions_cm.size(), std::size_t{6}, "slot Default merges 6 vertices");
                ctx.CheckEq(mesh.sections[0].indices.size(), std::size_t{6}, "slot Default merges 2 triangles");
                const std::vector<std::uint32_t> expected_default_indices = {0, 2, 1, 3, 5, 4};
                ctx.Check(
                    mesh.sections[0].indices == expected_default_indices,
                    "slot Default offsets appended primitive indices");
                ctx.CheckEq(mesh.sections[0].back_triangle_count, std::size_t{2}, "slot Default sums back_triangle_count");
                ctx.Check(mesh.sections[0].unpainted_back, "slot Default records unpainted_back");

                ctx.CheckEq(
                    plan.materials[mesh.sections[1].material_index].asset_name,
                    std::string("Default_2"),
                    "slot Default_2 binds to Default_2 material");
                ctx.CheckEq(mesh.sections[1].indices.size(), std::size_t{3}, "slot Default_2 has 1 triangle");

                ctx.CheckEq(
                    plan.materials[mesh.sections[2].material_index].asset_name,
                    std::string("Front_red"),
                    "slot Front_red binds to Front_red material");
                ctx.CheckEq(mesh.sections[2].indices.size(), std::size_t{3}, "slot Front_red has 1 triangle");
            }
        }
    }
}

std::array<double, 16> MultiplyRowMatrices4x4(
    const std::array<double, 16>& local_m,
    const std::array<double, 16>& parent_m) {
    std::array<double, 16> out{};
    for (std::size_t r = 0; r < 4; ++r) {
        for (std::size_t c = 0; c < 4; ++c) {
            double sum = 0.0;
            for (std::size_t k = 0; k < 4; ++k) {
                sum += local_m[r * 4 + k] * parent_m[k * 4 + c];
            }
            out[r * 4 + c] = sum;
        }
    }
    return out;
}

double Determinant3x3(const std::array<double, 16>& m) {
    const double a00 = m[0], a01 = m[1], a02 = m[2];
    const double a10 = m[4], a11 = m[5], a12 = m[6];
    const double a20 = m[8], a21 = m[9], a22 = m[10];
    return a00 * (a11 * a22 - a12 * a21)
         - a01 * (a10 * a22 - a12 * a20)
         + a02 * (a10 * a21 - a11 * a20);
}

const PlannedNode* FindDirectChildByLabel(const PlannedNode& parent, std::string_view label) {
    for (const PlannedNode& child : parent.children) {
        if (child.actor_label == label) {
            return &child;
        }
    }
    return nullptr;
}

void TestNestedAndMirroredPlans(const std::filesystem::path& repo_root, TestContext& ctx) {
    for (const std::string stem : {"nested_levels", "mirrored_scaled", "hidden_tags"}) {
        const std::filesystem::path skp_path = repo_root / "tests" / "models" / (stem + ".skp");
        const std::filesystem::path json_path = repo_root / "tests" / "expected" / (stem + ".json");
        json expected;
        if (!LoadExpectedJson(json_path, expected, ctx)) {
            continue;
        }
        const LoadedImportPlan loaded = LoadedImportPlan::FromFile(PathToUtf8String(skp_path));
        ctx.Check(loaded.ok() && loaded.plan() != nullptr, stem + ".skp loaded");
        if (loaded.ok() && loaded.plan() != nullptr) {
            const ImportPlan& plan = *loaded.plan();
            VerifyPlanAgainstExpectedJson(stem, plan, expected, ctx);

            if (stem == "nested_levels") {
                // Root node has loose geometry (mesh_5 -> "nested_levels") and two 3-level deep Floor branches.
                ctx.CheckEq(plan.root_node.actor_label, std::string("nested_levels"), "nested_levels root actor_label");
                ctx.Check(plan.root_node.mesh_index.has_value(), "nested_levels root node carries loose geometry mesh");
                if (plan.root_node.mesh_index.has_value() && *plan.root_node.mesh_index < plan.meshes.size()) {
                    const PlannedMesh& root_mesh = plan.meshes[*plan.root_node.mesh_index];
                    ctx.Check(root_mesh.is_root_loose_geometry, "nested_levels root mesh marked is_root_loose_geometry");
                    ctx.CheckEq(root_mesh.asset_name, std::string("nested_levels"), "nested_levels root mesh named after file");
                }

                const PlannedNode* ground = FindDirectChildByLabel(plan.root_node, "Ground floor");
                const PlannedNode* upper = FindDirectChildByLabel(plan.root_node, "Upper floor");
                ctx.Check(ground != nullptr && upper != nullptr, "nested_levels has Ground floor and Upper floor");
                if (ground && upper) {
                    ctx.CheckNear(ground->local_matrix_ue[14], 0.0, 1e-4, "Ground floor Tz == 0 cm");
                    ctx.CheckNear(upper->local_matrix_ue[14], 130.0 * 2.54, 1e-3, "Upper floor Tz == 330.2 cm");

                    const PlannedNode* room_east = FindDirectChildByLabel(*upper, "Room east");
                    ctx.Check(room_east != nullptr, "Upper floor has Room east");
                    if (room_east) {
                        const auto world_room_east = MultiplyRowMatrices4x4(
                            room_east->local_matrix_ue,
                            MultiplyRowMatrices4x4(upper->local_matrix_ue, plan.root_node.local_matrix_ue));
                        ctx.CheckNear(Determinant3x3(world_room_east), 1.0, 1e-5, "Room east (rot_z 180) det == +1");
                        ctx.CheckNear(world_room_east[0], -1.0, 1e-5, "Room east Row0.X == -1");
                        ctx.CheckNear(world_room_east[5], -1.0, 1e-5, "Room east Row1.Y == -1");
                        ctx.CheckNear(world_room_east[14], 130.0 * 2.54, 1e-3, "Room east world Tz == 330.2 cm");
                    }
                }
            } else if (stem == "mirrored_scaled") {
                // Root has no geometry; Pair and Pair mirrored are empty container nodes; 10 L_block placements
                // share mesh_0 while Mirrored group uses mesh_1 (SPEC sections 4, 5, 8).
                ctx.CheckEq(plan.root_node.actor_label, std::string("mirrored_scaled"), "mirrored_scaled root actor_label");
                ctx.Check(!plan.root_node.mesh_index.has_value(), "mirrored_scaled root node is empty");

                auto check_top_det = [&](const char* label, bool expect_has_mesh, double expected_det) {
                    const PlannedNode* node = FindDirectChildByLabel(plan.root_node, label);
                    ctx.Check(node != nullptr, std::string("mirrored_scaled has child ") + label);
                    if (!node) {
                        return;
                    }
                    ctx.CheckEq(node->mesh_index.has_value(), expect_has_mesh, std::string(label) + " has_mesh");
                    const auto world_m = MultiplyRowMatrices4x4(node->local_matrix_ue, plan.root_node.local_matrix_ue);
                    ctx.CheckNear(Determinant3x3(world_m), expected_det, 1e-4, std::string(label) + " world 3x3 determinant");
                };

                check_top_det("Original", true, +1.0);
                check_top_det("Mirrored X", true, -1.0);
                check_top_det("Mirrored Y", true, -1.0);
                check_top_det("Scaled 2 1 0.5", true, +1.0); // 2 * 1 * 0.5 = +1.0
                check_top_det("Mirrored and turned", true, -1.0);
                check_top_det("Upside down", true, -1.0);
                check_top_det("Mirrored group", true, -1.0);
                check_top_det("Pair", false, +1.0);
                check_top_det("Pair mirrored", false, -1.0);

                if (const PlannedNode* scaled = FindDirectChildByLabel(plan.root_node, "Scaled 2 1 0.5")) {
                    const double sx = std::sqrt(
                        scaled->local_matrix_ue[0] * scaled->local_matrix_ue[0] +
                        scaled->local_matrix_ue[1] * scaled->local_matrix_ue[1] +
                        scaled->local_matrix_ue[2] * scaled->local_matrix_ue[2]);
                    const double sy = std::sqrt(
                        scaled->local_matrix_ue[4] * scaled->local_matrix_ue[4] +
                        scaled->local_matrix_ue[5] * scaled->local_matrix_ue[5] +
                        scaled->local_matrix_ue[6] * scaled->local_matrix_ue[6]);
                    const double sz = std::sqrt(
                        scaled->local_matrix_ue[8] * scaled->local_matrix_ue[8] +
                        scaled->local_matrix_ue[9] * scaled->local_matrix_ue[9] +
                        scaled->local_matrix_ue[10] * scaled->local_matrix_ue[10]);
                    ctx.CheckNear(sx, 2.0, 1e-5, "Scaled 2 1 0.5 axis X scale == 2.0");
                    ctx.CheckNear(sy, 1.0, 1e-5, "Scaled 2 1 0.5 axis Y scale == 1.0");
                    ctx.CheckNear(sz, 0.5, 1e-5, "Scaled 2 1 0.5 axis Z scale == 0.5");
                }

                // Nested mirror cancellation inside "Pair mirrored":
                // - "Inner original" inherits parent det -1 -> world det -1 (reverse culling).
                // - "Inner mirrored" mirrors X inside mirrored parent -> (-1) * (-1) = +1 (normal culling).
                if (const PlannedNode* pair_mirrored = FindDirectChildByLabel(plan.root_node, "Pair mirrored")) {
                    const auto parent_world = MultiplyRowMatrices4x4(
                        pair_mirrored->local_matrix_ue,
                        plan.root_node.local_matrix_ue);
                    const PlannedNode* inner_orig = FindDirectChildByLabel(*pair_mirrored, "Inner original");
                    const PlannedNode* inner_mir = FindDirectChildByLabel(*pair_mirrored, "Inner mirrored");
                    ctx.Check(inner_orig != nullptr && inner_mir != nullptr, "Pair mirrored has Inner original and Inner mirrored");
                    if (inner_orig && inner_mir) {
                        const auto world_inner_orig = MultiplyRowMatrices4x4(inner_orig->local_matrix_ue, parent_world);
                        const auto world_inner_mir = MultiplyRowMatrices4x4(inner_mir->local_matrix_ue, parent_world);
                        ctx.CheckNear(
                            Determinant3x3(world_inner_orig),
                            -1.0,
                            1e-4,
                            "Pair mirrored / Inner original world det == -1");
                        ctx.CheckNear(
                            Determinant3x3(world_inner_mir),
                            +1.0,
                            1e-4,
                            "Pair mirrored / Inner mirrored double-mirror world det == +1");
                    }
                }
            }
        }
    }

    // SPEC section 8: 40 Deck board placements in garden_studio.skp all keep unchanged actor_label "Deck board"
    // (spaces preserved, no numeric suffix added), while name_is_generated nodes keep the library's generated name.
    {
        const std::filesystem::path garden_skp = repo_root / "tests" / "models" / "garden_studio.skp";
        const LoadedImportPlan garden_loaded = LoadedImportPlan::FromFile(PathToUtf8String(garden_skp));
        ctx.Check(garden_loaded.ok() && garden_loaded.plan() != nullptr, "garden_studio loaded for Deck board label check");
        if (garden_loaded.ok() && garden_loaded.plan() != nullptr) {
            std::size_t deck_board_labels = 0;
            for (const PlannedNode& child : garden_loaded.plan()->root_node.children) {
                if (child.actor_label == "Deck board") {
                    ++deck_board_labels;
                }
            }
            ctx.CheckEq(deck_board_labels, std::size_t{40}, "40 actors keep exact label 'Deck board'");
        }

        openskp::InstancedScene gen_scene;
        gen_scene.scene_hierarchy.name = "ROOT";
        gen_scene.scene_hierarchy.definition_name = "ROOT_MODEL";
        openskp::InstancedNode gen_child;
        gen_child.name = "Group 7";
        gen_child.name_is_generated = true;
        gen_child.definition_name = "Group7#1";
        gen_scene.scene_hierarchy.children.push_back(std::move(gen_child));

        const LoadedImportPlan gen_loaded = LoadedImportPlan::FromScene(gen_scene, "My Garden File");
        ctx.Check(gen_loaded.ok() && gen_loaded.plan() != nullptr, "generated-name scene loaded");
        if (gen_loaded.ok() && gen_loaded.plan() != nullptr) {
            const ImportPlan& plan = *gen_loaded.plan();
            ctx.CheckEq(plan.root_node.actor_label, std::string("My Garden File"), "root actor named after file");
            ctx.CheckEq(plan.root_node.children.size(), std::size_t{1}, "generated-name child present");
            if (!plan.root_node.children.empty()) {
                ctx.Check(plan.root_node.children[0].name_is_generated, "name_is_generated flag preserved");
                ctx.CheckEq(
                    plan.root_node.children[0].actor_label,
                    std::string("Group 7"),
                    "generated node name used unchanged as actor_label (SPEC section 8)");
            }
        }
    }
}

void TestTagsAndHiddenThings(const std::filesystem::path& repo_root, TestContext& ctx) {
    // 1. garden_studio.skp: 9 tags (including 3 zero-node tags Annotations, Glazing, Layer0 not inflated by ROOT),
    // 0 hidden nodes, 0 not-visible nodes, all 99 placed nodes effective_visible == true (SPEC section 9, D-16).
    {
        const std::filesystem::path skp_path = repo_root / "tests" / "models" / "garden_studio.skp";
        const std::filesystem::path json_path = repo_root / "tests" / "expected" / "garden_studio.json";
        json expected;
        if (!LoadExpectedJson(json_path, expected, ctx)) {
            return;
        }

        const LoadedImportPlan loaded = LoadedImportPlan::FromFile(PathToUtf8String(skp_path));
        ctx.Check(loaded.ok() && loaded.plan() != nullptr, "garden_studio loaded for tags & hidden test");
        if (loaded.ok() && loaded.plan() != nullptr) {
            const ImportPlan& plan = *loaded.plan();
            VerifyPlanAgainstExpectedJson("garden_studio", plan, expected, ctx);

            ctx.CheckEq(plan.hidden_nodes, std::size_t{0}, "garden_studio hidden_nodes == 0");
            ctx.CheckEq(plan.not_visible_nodes, std::size_t{0}, "garden_studio not_visible_nodes == 0");
            ctx.Check(plan.root_node.effective_visible, "garden_studio root effective_visible == true");
            ctx.Check(!plan.root_node.tag_hidden, "garden_studio root tag_hidden == false");
            ctx.Check(!plan.root_node.ancestor_hidden, "garden_studio root ancestor_hidden == false");

            std::map<std::string, std::size_t> actual_counts_by_tag;
            auto walk_garden = [&](auto& self, const PlannedNode& node, bool is_root) -> void {
                if (!is_root) {
                    ctx.Check(!node.hidden, "garden_studio node not hidden: " + node.actor_label);
                    ctx.Check(!node.tag_hidden, "garden_studio node not tag_hidden: " + node.actor_label);
                    ctx.Check(!node.ancestor_hidden, "garden_studio node not ancestor_hidden: " + node.actor_label);
                    ctx.Check(node.effective_visible, "garden_studio node effective_visible: " + node.actor_label);
                    actual_counts_by_tag[node.tag] += 1;
                }
                for (const PlannedNode& c : node.children) {
                    self(self, c, false);
                }
            };
            walk_garden(walk_garden, plan.root_node, true);

            for (const json& et : expected.at("tags")) {
                const std::string tag_name = et.at("name").get<std::string>();
                const std::size_t exp_nodes = et.at("nodes").get<std::size_t>();
                const std::size_t got_nodes = actual_counts_by_tag.count(tag_name) ? actual_counts_by_tag[tag_name] : 0;
                ctx.CheckEq(got_nodes, exp_nodes, "garden_studio non-root nodes on tag " + tag_name);
            }
        }
    }

    // 2. hidden_tags.skp: 10 placed nodes across 4 tags (Furniture: 3, Layer0: 3, Plants: 2, Switched off: 2 hidden),
    // 2 instance-hidden nodes (Hidden crate, Hidden group), 6 total not-visible nodes (including children inside
    // switched-off or hidden parent groups), 4 visible nodes, and Wall with a hidden top has 20 triangles (hidden face omitted).
    {
        const std::filesystem::path skp_path = repo_root / "tests" / "models" / "hidden_tags.skp";
        const std::filesystem::path json_path = repo_root / "tests" / "expected" / "hidden_tags.json";
        json expected;
        if (!LoadExpectedJson(json_path, expected, ctx)) {
            return;
        }

        const LoadedImportPlan loaded = LoadedImportPlan::FromFile(PathToUtf8String(skp_path));
        ctx.Check(loaded.ok() && loaded.plan() != nullptr, "hidden_tags loaded for tags & hidden test");
        if (loaded.ok() && loaded.plan() != nullptr) {
            const ImportPlan& plan = *loaded.plan();
            VerifyPlanAgainstExpectedJson("hidden_tags", plan, expected, ctx);

            ctx.CheckEq(plan.total_nodes, std::size_t{10}, "hidden_tags total_nodes == 10");
            ctx.CheckEq(plan.nodes_with_mesh, std::size_t{8}, "hidden_tags nodes_with_mesh == 8");
            ctx.CheckEq(plan.hidden_nodes, std::size_t{2}, "hidden_tags hidden_nodes == 2");
            ctx.CheckEq(plan.not_visible_nodes, std::size_t{6}, "hidden_tags not_visible_nodes == 6");
            ctx.Check(plan.root_node.effective_visible, "hidden_tags root effective_visible == true");

            auto expect_node_vis = [&](const PlannedNode* node,
                                       const char* expected_label,
                                       const char* expected_tag,
                                       bool exp_hidden,
                                       bool exp_tag_hidden,
                                       bool exp_ancestor_hidden,
                                       bool exp_effective_visible,
                                       bool exp_has_mesh) {
                ctx.Check(node != nullptr, std::string("hidden_tags has node ") + expected_label);
                if (!node) {
                    return;
                }
                const std::string pfx = std::string("hidden_tags[") + expected_label + "] ";
                ctx.CheckEq(node->tag, std::string(expected_tag), pfx + "tag");
                ctx.CheckEq(node->hidden, exp_hidden, pfx + "hidden");
                ctx.CheckEq(node->tag_hidden, exp_tag_hidden, pfx + "tag_hidden");
                ctx.CheckEq(node->ancestor_hidden, exp_ancestor_hidden, pfx + "ancestor_hidden");
                ctx.CheckEq(node->effective_visible, exp_effective_visible, pfx + "effective_visible");
                ctx.CheckEq(node->mesh_index.has_value(), exp_has_mesh, pfx + "has_mesh");
            };

            expect_node_vis(
                FindDirectChildByLabel(plan.root_node, "Visible crate"),
                "Visible crate", "Furniture", false, false, false, true, true);
            expect_node_vis(
                FindDirectChildByLabel(plan.root_node, "Hidden crate"),
                "Hidden crate", "Furniture", true, false, false, false, true);
            expect_node_vis(
                FindDirectChildByLabel(plan.root_node, "Crate on a switched-off tag"),
                "Crate on a switched-off tag", "Switched off", false, true, false, false, true);
            expect_node_vis(
                FindDirectChildByLabel(plan.root_node, "Plant one"),
                "Plant one", "Plants", false, false, false, true, true);
            expect_node_vis(
                FindDirectChildByLabel(plan.root_node, "Plant two"),
                "Plant two", "Plants", false, false, false, true, true);

            const PlannedNode* group_switched_off =
                FindDirectChildByLabel(plan.root_node, "Group on a switched-off tag");
            expect_node_vis(
                group_switched_off,
                "Group on a switched-off tag", "Switched off", false, true, false, false, false);
            if (group_switched_off) {
                expect_node_vis(
                    FindDirectChildByLabel(*group_switched_off, "Crate inside"),
                    "Crate inside", "Furniture", false, false, true, false, true);
            }

            const PlannedNode* hidden_group = FindDirectChildByLabel(plan.root_node, "Hidden group");
            expect_node_vis(
                hidden_group,
                "Hidden group", "Layer0", true, false, false, false, false);
            if (hidden_group) {
                expect_node_vis(
                    FindDirectChildByLabel(*hidden_group, "Crate inside a hidden group"),
                    "Crate inside a hidden group", "Layer0", false, false, true, false, true);
            }

            const PlannedNode* wall_hidden_top =
                FindDirectChildByLabel(plan.root_node, "Wall with a hidden top");
            expect_node_vis(
                wall_hidden_top,
                "Wall with a hidden top", "Layer0", false, false, false, true, true);
            if (wall_hidden_top && wall_hidden_top->mesh_index.has_value() &&
                *wall_hidden_top->mesh_index < plan.meshes.size()) {
                const PlannedMesh& wall_mesh = plan.meshes[*wall_hidden_top->mesh_index];
                ctx.CheckEq(
                    wall_mesh.triangle_count,
                    std::size_t{20},
                    "Wall with a hidden top omits hidden top face (20 triangles = 5 faces * 4 front+back tris)");
            }
        }
    }

    // 3. Synthetic multi-level ancestor propagation and root tag isolation:
    {
        openskp::InstancedScene synth;
        synth.layer_hidden["Layer0"] = false;
        synth.layer_hidden["OffLayer"] = true;
        synth.layer_hidden["OnLayer"] = false;
        synth.layer_hidden["UnusedOffLayer"] = true;

        synth.scene_hierarchy.name = "ROOT";
        synth.scene_hierarchy.definition_name = "ROOT_MODEL";
        // Even if ROOT carries a switched-off layer string in synthetic input, root itself stays visible
        // and does not increment UnusedOffLayer's node_count.
        synth.scene_hierarchy.layer = "UnusedOffLayer";

        openskp::InstancedNode outer;
        outer.name = "Outer on OffLayer";
        outer.definition_name = "OuterDef";
        outer.layer = "OffLayer";

        openskp::InstancedNode mid;
        mid.name = "Mid on OnLayer";
        mid.definition_name = "MidDef";
        mid.layer = "OnLayer";

        openskp::InstancedNode leaf_vis_tag;
        leaf_vis_tag.name = "Leaf on OnLayer";
        leaf_vis_tag.definition_name = "LeafDef";
        leaf_vis_tag.layer = "OnLayer";

        openskp::InstancedNode leaf_both;
        leaf_both.name = "Leaf hidden and OffLayer";
        leaf_both.definition_name = "LeafDef";
        leaf_both.layer = "OffLayer";
        leaf_both.hidden = true;

        mid.children.push_back(std::move(leaf_vis_tag));
        mid.children.push_back(std::move(leaf_both));
        outer.children.push_back(std::move(mid));
        synth.scene_hierarchy.children.push_back(std::move(outer));

        const LoadedImportPlan loaded = LoadedImportPlan::FromScene(synth, "synth_vis");
        ctx.Check(loaded.ok() && loaded.plan() != nullptr, "synth_vis FromScene succeeded");
        if (loaded.ok() && loaded.plan() != nullptr) {
            const ImportPlan& plan = *loaded.plan();
            ctx.Check(plan.root_node.effective_visible, "synth_vis root stays visible");
            ctx.CheckEq(plan.total_nodes, std::size_t{4}, "synth_vis total_nodes == 4");
            ctx.CheckEq(plan.hidden_nodes, std::size_t{1}, "synth_vis hidden_nodes == 1");
            ctx.CheckEq(plan.not_visible_nodes, std::size_t{4}, "synth_vis all 4 descendants inherit non-visibility");

            std::map<std::string, PlannedTag> tags_by_name;
            for (const PlannedTag& pt : plan.tags) {
                tags_by_name[pt.name] = pt;
            }
            ctx.CheckEq(tags_by_name["UnusedOffLayer"].node_count, std::size_t{0}, "ROOT not counted on UnusedOffLayer");
            ctx.Check(tags_by_name["UnusedOffLayer"].hidden, "UnusedOffLayer keeps hidden == true");
            ctx.CheckEq(tags_by_name["OffLayer"].node_count, std::size_t{2}, "OffLayer has 2 nodes");
            ctx.CheckEq(tags_by_name["OnLayer"].node_count, std::size_t{2}, "OnLayer has 2 nodes");

            const PlannedNode& n_outer = plan.root_node.children[0];
            const PlannedNode& n_mid = n_outer.children[0];
            const PlannedNode& n_leaf1 = n_mid.children[0];
            const PlannedNode& n_leaf2 = n_mid.children[1];

            ctx.Check(n_outer.tag_hidden && !n_outer.ancestor_hidden && !n_outer.effective_visible, "outer flags");
            ctx.Check(!n_mid.tag_hidden && n_mid.ancestor_hidden && !n_mid.effective_visible, "mid inherits ancestor_hidden");
            ctx.Check(!n_leaf1.tag_hidden && n_leaf1.ancestor_hidden && !n_leaf1.effective_visible, "depth-3 leaf inherits ancestor_hidden");
            ctx.Check(n_leaf2.hidden && n_leaf2.tag_hidden && n_leaf2.ancestor_hidden && !n_leaf2.effective_visible, "combined hidden+tag_hidden+ancestor_hidden");
        }
    }
}

void TestNamesAndDamagedFiles(const std::filesystem::path& repo_root, TestContext& ctx) {
    ctx.CheckEq(SanitizeUnrealAssetName("Garden studio"), std::string("Garden_studio"), "space to underscore");
    ctx.CheckEq(SanitizeUnrealAssetName("Group1#1"), std::string("Group1_1"), "hash to underscore");
    ctx.CheckEq(SanitizeUnrealAssetName("A/B:C.D"), std::string("A_B_C_D"), "path/punctuation to underscore");
    ctx.CheckEq(SanitizeUnrealAssetName("", "Default"), std::string("Default"), "empty uses fallback");
    ctx.CheckEq(SanitizeUnrealAssetName("none"), std::string("none_"), "reserved FName None avoided");
    {
        const OwnedUtf8String owned = SanitizeUnrealAssetNameOwned("Garden studio 2025 / long model name");
        ctx.CheckEq(
            std::string(owned.view()),
            std::string("Garden_studio_2025___long_model_name"),
            "SanitizeUnrealAssetNameOwned long heap string");
    }

    // D-15 six parent material selection & D-17 sRGB <-> linear IEC 61966-2-1 round-trip:
    {
        ctx.CheckEq(
            std::string(SelectParentMaterialAssetName(MaterialAlphaMode::Opaque, false)),
            std::string("M_OpenSKP_Opaque"),
            "Opaque one-sided parent");
        ctx.CheckEq(
            std::string(SelectParentMaterialAssetName(MaterialAlphaMode::Opaque, true)),
            std::string("M_OpenSKP_Opaque_TwoSided"),
            "Opaque two-sided parent");
        ctx.CheckEq(
            std::string(SelectParentMaterialAssetName(MaterialAlphaMode::Masked, false)),
            std::string("M_OpenSKP_Masked"),
            "Masked one-sided parent");
        ctx.CheckEq(
            std::string(SelectParentMaterialAssetName(MaterialAlphaMode::Masked, true)),
            std::string("M_OpenSKP_Masked_TwoSided"),
            "Masked two-sided parent");
        ctx.CheckEq(
            std::string(SelectParentMaterialAssetName(MaterialAlphaMode::Translucent, false)),
            std::string("M_OpenSKP_Translucent"),
            "Translucent one-sided parent");
        ctx.CheckEq(
            std::string(SelectParentMaterialAssetName(MaterialAlphaMode::Translucent, true)),
            std::string("M_OpenSKP_Translucent_TwoSided"),
            "Translucent two-sided parent");

        for (int byte_val = 0; byte_val <= 255; ++byte_val) {
            const float srgb = static_cast<float>(byte_val) / 255.0f;
            const float lin = SrgbToLinearChannel(srgb);
            const float back = LinearToSrgbChannel(lin);
            ctx.CheckNear(back, srgb, 1e-5, "sRGB <-> linear round-trip byte " + std::to_string(byte_val));
        }
    }

    // Case-insensitive mesh/texture numbering in library order (SPEC section 8):
    {
        const std::vector<std::string> assigned =
            AssignUniqueAssetNamesInOrder({"Glass", "glass", "GLASS"});
        const std::vector<std::string> expected = {"Glass", "glass_2", "GLASS_3"};
        ctx.Check(assigned == expected, "AssignUniqueAssetNamesInOrder({'Glass', 'glass', 'GLASS'})");

        const std::vector<std::string> skipped =
            AssignUniqueAssetNamesInOrder({"Glass", "GLASS_2", "glass"});
        const std::vector<std::string> expected_skipped = {"Glass", "GLASS_2", "glass_3"};
        ctx.Check(skipped == expected_skipped, "AssignUniqueAssetNamesInOrder skips case-insensitive clash");
    }

    // Case-insensitive material grouping with D-20 fixed ordering and mesh definitions:
    {
        openskp::InstancedScene scene;

        // Three materials differing only in ASCII case, plus a real "glass_2" and
        // a named "DEFAULT" alongside an unnamed "" material.
        openskp::GltfMaterial m_glass_title;
        m_glass_title.name = "Glass";
        openskp::GltfMaterial m_glass_lower;
        m_glass_lower.name = "glass";
        openskp::GltfMaterial m_glass_upper;
        m_glass_upper.name = "GLASS";
        openskp::GltfMaterial m_glass_2;
        m_glass_2.name = "glass_2";
        openskp::GltfMaterial m_default_upper;
        m_default_upper.name = "DEFAULT";
        openskp::GltfMaterial m_unnamed;
        m_unnamed.name = "";

        // Put them in an arbitrary order to confirm D-20 order is independent of library order.
        scene.gltf_materials = {
            m_glass_lower,
            m_glass_2,
            m_unnamed,
            m_glass_title,
            m_default_upper,
            m_glass_upper,
        };

        // Three textures differing only in case, in library order: Wood.png, wood.png, WOOD.png.
        for (const char* tex_name : {"Wood.png", "wood.png", "WOOD.png"}) {
            openskp::SceneTexture tex;
            tex.filename = tex_name;
            tex.mime_type = "image/png";
            tex.data = {0x89, 0x50, 0x4E, 0x47};
            scene.textures.push_back(std::move(tex));
        }

        // Three mesh definitions differing only in case, in library order: Chair, chair, CHAIR.
        for (int i = 0; i < 3; ++i) {
            openskp::InstancedMeshResource res;
            res.id = "mesh_" + std::to_string(i);
            res.definition_id = static_cast<openskp::EntityId>(i + 1);
            res.definition_name = (i == 0) ? "Chair" : (i == 1 ? "chair" : "CHAIR");
            openskp::LocalPrimitive prim;
            prim.positions = {0.0f, 0.0f, 0.0f, 1.0f, 0.0f, 0.0f, 0.0f, 0.0f, 1.0f};
            prim.normals = {0.0f, 1.0f, 0.0f, 0.0f, 1.0f, 0.0f, 0.0f, 1.0f, 0.0f};
            prim.uvs = {0.0f, 0.0f, 1.0f, 0.0f, 0.0f, 1.0f};
            prim.indices = {0, 2, 1};
            prim.material_index = 0;
            res.primitives.push_back(std::move(prim));
            scene.mesh_resources.push_back(std::move(res));
        }

        const LoadedImportPlan loaded = LoadedImportPlan::FromScene(scene, "case_test");
        ctx.Check(loaded.ok() && loaded.plan() != nullptr, "case_test FromScene succeeded");
        if (loaded.ok() && loaded.plan() != nullptr) {
            const ImportPlan& plan = *loaded.plan();
            ctx.CheckEq(plan.meshes.size(), std::size_t{3}, "case_test mesh count");
            ctx.CheckEq(plan.meshes[0].asset_name, std::string("Chair"), "case_test mesh 0");
            ctx.CheckEq(plan.meshes[1].asset_name, std::string("chair_2"), "case_test mesh 1");
            ctx.CheckEq(plan.meshes[2].asset_name, std::string("CHAIR_3"), "case_test mesh 2");

            ctx.CheckEq(plan.textures.size(), std::size_t{3}, "case_test texture count");
            ctx.CheckEq(plan.textures[0].asset_name, std::string("Wood"), "case_test texture 0");
            ctx.CheckEq(plan.textures[1].asset_name, std::string("wood_2"), "case_test texture 1");
            ctx.CheckEq(plan.textures[2].asset_name, std::string("WOOD_3"), "case_test texture 2");

            // D-20 rule 1: named "DEFAULT" before unnamed "" -> "DEFAULT", "Default_2".
            // D-20 rule 2: character code order "GLASS" (71,76) < "Glass" (71,108) < "glass" (103,108),
            // and existing "glass_2" pushes "Glass" to "Glass_3" and "glass" to "glass_4".
            const std::vector<std::string> expected_mat_assets = {
                "DEFAULT", "Default_2", "GLASS", "glass_2", "Glass_3", "glass_4"
            };
            ctx.CheckEq(plan.materials.size(), expected_mat_assets.size(), "case_test material count");
            for (std::size_t i = 0; i < std::min(plan.materials.size(), expected_mat_assets.size()); ++i) {
                ctx.CheckEq(plan.materials[i].asset_name, expected_mat_assets[i], "case_test material name");
            }

            // SPEC section 6: V becomes 1 - V while U is kept unscaled.
            // Input prim.uvs was {(0, 0), (1, 0), (0, 1)} -> expected {(0, 1), (1, 1), (0, 0)}.
            ctx.CheckEq(plan.meshes[0].sections.size(), std::size_t{1}, "case_test mesh 0 section count");
            if (!plan.meshes[0].sections.empty()) {
                const auto& uvs = plan.meshes[0].sections[0].uvs;
                ctx.CheckEq(uvs.size(), std::size_t{3}, "case_test mesh 0 uv count");
                if (uvs.size() == 3) {
                    ctx.CheckNear(uvs[0].x, 0.0f, 1e-6, "uv[0].u unchanged");
                    ctx.CheckNear(uvs[0].y, 1.0f, 1e-6, "uv[0].v = 1 - 0 = 1");
                    ctx.CheckNear(uvs[1].x, 1.0f, 1e-6, "uv[1].u unchanged");
                    ctx.CheckNear(uvs[1].y, 1.0f, 1e-6, "uv[1].v = 1 - 0 = 1");
                    ctx.CheckNear(uvs[2].x, 0.0f, 1e-6, "uv[2].u unchanged");
                    ctx.CheckNear(uvs[2].y, 0.0f, 1e-6, "uv[2].v = 1 - 1 = 0");
                }
            }
        }
    }

    // Shared texture across multiple materials + tiled UVs (> 1 and < 0) preserve U and convert V -> 1 - V:
    {
        openskp::InstancedScene shared_tex_scene;
        openskp::SceneTexture shared_tex;
        shared_tex.filename = "textures/brick wall.png";
        shared_tex.mime_type = "image/png";
        shared_tex.data = {0x89, 0x50, 0x4E, 0x47, 0x0D, 0x0A, 0x1A, 0x0A};
        shared_tex_scene.textures.push_back(shared_tex);

        openskp::GltfMaterial mat_warm;
        mat_warm.name = "Warm brick";
        mat_warm.colorized = false;
        mat_warm.pbr_metallic_roughness.base_color_factor = {0.9, 0.7, 0.6, 1.0};
        mat_warm.pbr_metallic_roughness.base_color_texture = std::size_t{0};

        openskp::GltfMaterial mat_cool;
        mat_cool.name = "Cool brick";
        mat_cool.colorized = true;
        mat_cool.pbr_metallic_roughness.base_color_factor = {0.6, 0.7, 0.8, 0.75};
        mat_cool.pbr_metallic_roughness.base_color_texture = std::size_t{0};

        openskp::GltfMaterial mat_translucent_tex;
        mat_translucent_tex.name = "Frosted glass";
        mat_translucent_tex.colorized = false;
        mat_translucent_tex.pbr_metallic_roughness.base_color_factor = {0.5, 0.6, 0.7, 0.4};
        mat_translucent_tex.pbr_metallic_roughness.base_color_texture = std::size_t{0};

        openskp::GltfMaterial mat_plain;
        mat_plain.name = "Plain paint";
        mat_plain.colorized = false;
        mat_plain.pbr_metallic_roughness.base_color_factor = {0.5, 0.4, 0.3, 0.65};

        shared_tex_scene.gltf_materials = {mat_warm, mat_cool, mat_translucent_tex, mat_plain};

        openskp::InstancedMeshResource wall_res;
        wall_res.id = "mesh_wall";
        wall_res.definition_id = openskp::EntityId{1};
        wall_res.definition_name = "Wall";
        openskp::LocalPrimitive prim;
        prim.positions = {0.0f, 0.0f, 0.0f, 2.0f, 0.0f, 0.0f, 2.0f, 3.0f, 0.0f};
        prim.normals = {0.0f, 0.0f, 1.0f, 0.0f, 0.0f, 1.0f, 0.0f, 0.0f, 1.0f};
        prim.uvs = {-2.5f, -1.25f, 4.5f, 0.0f, 4.5f, 2.75f};
        prim.indices = {0, 1, 2};
        prim.material_index = 0;
        wall_res.primitives.push_back(std::move(prim));
        shared_tex_scene.mesh_resources.push_back(std::move(wall_res));

        const LoadedImportPlan shared_loaded = LoadedImportPlan::FromScene(shared_tex_scene, "shared_tex");
        ctx.Check(shared_loaded.ok() && shared_loaded.plan() != nullptr, "shared_tex FromScene succeeded");
        if (shared_loaded.ok() && shared_loaded.plan() != nullptr) {
            const ImportPlan& plan = *shared_loaded.plan();
            ctx.CheckEq(plan.textures.size(), std::size_t{1}, "one PlannedTexture shared by textured materials");
            ctx.CheckEq(plan.textures[0].asset_name, std::string("brick_wall"), "sanitized texture stem");
            ctx.CheckEq(plan.textures[0].bytes.size(), std::size_t{8}, "texture bytes preserved");
            ctx.CheckEq(plan.materials.size(), std::size_t{4}, "four materials in plan");

            for (const PlannedMaterial& pm : plan.materials) {
                if (pm.asset_name == "Warm_brick") {
                    ctx.Check(pm.texture_index.has_value() && *pm.texture_index == 0, "Warm_brick references texture 0");
                    ctx.Check(!pm.colorized, "Warm_brick is not colorized");
                    ctx.Check(pm.alpha_mode == MaterialAlphaMode::Masked, "opaque-factor textured material uses Masked");
                    ctx.CheckNear(pm.base_color_srgb[0], 0.9f, 1e-6, "Warm_brick keeps library sRGB R");
                    ctx.CheckNear(pm.base_color_linear[0], 1.0f, 1e-6, "Warm_brick non-colorized linear R == 1");
                    ctx.CheckNear(pm.base_color_linear[1], 1.0f, 1e-6, "Warm_brick non-colorized linear G == 1");
                    ctx.CheckNear(pm.base_color_linear[2], 1.0f, 1e-6, "Warm_brick non-colorized linear B == 1");
                    ctx.CheckNear(pm.base_color_linear[3], 1.0f, 1e-6, "Warm_brick non-colorized alpha == 1");
                } else if (pm.asset_name == "Cool_brick") {
                    ctx.Check(pm.texture_index.has_value() && *pm.texture_index == 0, "Cool_brick references texture 0");
                    ctx.Check(pm.colorized, "Cool_brick is colorized");
                    ctx.Check(pm.alpha_mode == MaterialAlphaMode::Translucent, "alpha < 1 textured material uses Translucent");
                    ctx.CheckNear(pm.base_color_srgb[0], 0.6f, 1e-6, "Cool_brick keeps library sRGB R");
                    ctx.CheckNear(pm.base_color_linear[0], SrgbToLinearChannel(0.6f), 1e-6, "Cool_brick colorized linear R");
                    ctx.CheckNear(pm.base_color_linear[1], SrgbToLinearChannel(0.7f), 1e-6, "Cool_brick colorized linear G");
                    ctx.CheckNear(pm.base_color_linear[2], SrgbToLinearChannel(0.8f), 1e-6, "Cool_brick colorized linear B");
                    ctx.CheckNear(pm.base_color_linear[3], 0.75f, 1e-6, "Cool_brick colorized alpha preserved");
                } else if (pm.asset_name == "Frosted_glass") {
                    ctx.Check(!pm.colorized, "Frosted_glass is not colorized");
                    ctx.CheckNear(pm.base_color_srgb[0], 0.5f, 1e-6, "Frosted_glass keeps library sRGB R");
                    ctx.CheckNear(pm.base_color_linear[0], 1.0f, 1e-6, "Frosted_glass non-colorized linear R == 1");
                    ctx.CheckNear(pm.base_color_linear[1], 1.0f, 1e-6, "Frosted_glass non-colorized linear G == 1");
                    ctx.CheckNear(pm.base_color_linear[2], 1.0f, 1e-6, "Frosted_glass non-colorized linear B == 1");
                    ctx.CheckNear(pm.base_color_linear[3], 0.4f, 1e-6, "Frosted_glass non-colorized alpha == 0.4");
                } else if (pm.asset_name == "Plain_paint") {
                    ctx.Check(!pm.texture_index.has_value(), "Plain_paint is untextured");
                    ctx.CheckNear(pm.base_color_linear[0], SrgbToLinearChannel(0.5f), 1e-6, "Plain_paint untextured linear R");
                    ctx.CheckNear(pm.base_color_linear[1], SrgbToLinearChannel(0.4f), 1e-6, "Plain_paint untextured linear G");
                    ctx.CheckNear(pm.base_color_linear[2], SrgbToLinearChannel(0.3f), 1e-6, "Plain_paint untextured linear B");
                    ctx.CheckNear(pm.base_color_linear[3], 0.65f, 1e-6, "Plain_paint untextured alpha == 0.65");
                }
            }
            const auto& uvs = plan.meshes[0].sections[0].uvs;
            ctx.CheckNear(uvs[0].x, -2.5f, 1e-6, "tiled uv[0].u unscaled");
            ctx.CheckNear(uvs[0].y, 2.25f, 1e-6, "tiled uv[0].v = 1 - (-1.25) = 2.25");
            ctx.CheckNear(uvs[1].x, 4.5f, 1e-6, "tiled uv[1].u unscaled");
            ctx.CheckNear(uvs[1].y, 1.0f, 1e-6, "tiled uv[1].v = 1 - 0 = 1");
            ctx.CheckNear(uvs[2].x, 4.5f, 1e-6, "tiled uv[2].u unscaled");
            ctx.CheckNear(uvs[2].y, -1.75f, 1e-6, "tiled uv[2].v = 1 - 2.75 = -1.75");
        }
    }

    // Out-of-range primitive.material_index must fail cleanly rather than silently pointing at material 0:
    {
        openskp::InstancedScene bad_scene;
        openskp::GltfMaterial mat;
        mat.name = "OnlyMat";
        bad_scene.gltf_materials.push_back(mat);

        openskp::InstancedMeshResource res;
        res.id = "mesh_bad";
        res.definition_id = openskp::EntityId{1};
        res.definition_name = "Box";
        openskp::LocalPrimitive prim;
        prim.positions = {0.0f, 0.0f, 0.0f, 1.0f, 0.0f, 0.0f, 0.0f, 0.0f, 1.0f};
        prim.normals = {0.0f, 1.0f, 0.0f, 0.0f, 1.0f, 0.0f, 0.0f, 1.0f, 0.0f};
        prim.uvs = {0.0f, 0.0f, 1.0f, 0.0f, 0.0f, 1.0f};
        prim.indices = {0, 2, 1};
        prim.material_index = 5; // out of range (only 1 material)
        res.primitives.push_back(std::move(prim));
        bad_scene.mesh_resources.push_back(std::move(res));

        const LoadedImportPlan bad_loaded = LoadedImportPlan::FromScene(bad_scene, "bad_mat_idx");
        ctx.Check(!bad_loaded.ok(), "out-of-range material_index fails plan creation");
        ctx.Check(bad_loaded.plan() == nullptr, "out-of-range material_index returns nullptr plan");
        ctx.Check(
            std::string_view(bad_loaded.error()).find("material_index") != std::string_view::npos,
            "out-of-range material_index reports descriptive error");
    }

    const std::vector<std::filesystem::path> bad_files = {
        repo_root / "tests" / "damaged" / "empty.skp",
        repo_root / "tests" / "damaged" / "not_a_model.skp",
        repo_root / "tests" / "damaged" / "cut_in_half.skp",
        repo_root / "tests" / "damaged" / "does_not_exist.skp",
    };

    for (const std::filesystem::path& bad : bad_files) {
        const LoadedImportPlan loaded = LoadedImportPlan::FromFile(PathToUtf8String(bad));
        const std::string label = PathToUtf8String(bad.filename());
        ctx.Check(!loaded.ok(), label + " returns ok() == false");
        ctx.Check(loaded.plan() == nullptr, label + " returns plan() == nullptr");
        ctx.Check(
            loaded.error() != nullptr && std::string_view(loaded.error()).size() > 0,
            label + " returns a non-empty error message");
    }
}

void CollectNodeUidsDepthFirst(
    const PlannedNode& node,
    std::vector<std::string>& out_uids,
    std::set<std::string>& seen_uids,
    const std::string& model_label,
    TestContext& ctx) {
    ctx.Check(!node.uid.empty(), model_label + ": node uid is non-empty");
    ctx.Check(
        node.uid == "root" || node.uid.rfind("root/", 0) == 0,
        model_label + ": node uid '" + node.uid + "' starts at root");
    ctx.Check(
        seen_uids.insert(node.uid).second,
        model_label + ": node uid '" + node.uid + "' is unique within the model");
    out_uids.push_back(node.uid);
    for (const PlannedNode& child : node.children) {
        CollectNodeUidsDepthFirst(child, out_uids, seen_uids, model_label, ctx);
    }
}

void TestReimportDeterminism(const std::filesystem::path& repo_root, TestContext& ctx) {
    // SPEC section 10: importing the same file twice must produce identical section-8 asset names
    // and node UIDs built strictly from those names/paths (never memory addresses or timing counters).
    const std::vector<std::string> models = {
        "garden_studio",
        "unpainted",
        "two_sided",
        "nested_levels",
        "mirrored_scaled",
        "hidden_tags",
    };

    for (const std::string& stem : models) {
        const std::filesystem::path skp_path = repo_root / "tests" / "models" / (stem + ".skp");
        const LoadedImportPlan run1 = LoadedImportPlan::FromFile(PathToUtf8String(skp_path));
        const LoadedImportPlan run2 = LoadedImportPlan::FromFile(PathToUtf8String(skp_path));
        ctx.Check(run1.ok() && run1.plan() != nullptr, stem + " run1 FromFile ok");
        ctx.Check(run2.ok() && run2.plan() != nullptr, stem + " run2 FromFile ok");
        if (!run1.ok() || !run2.ok() || run1.plan() == nullptr || run2.plan() == nullptr) {
            continue;
        }

        const ImportPlan& p1 = *run1.plan();
        const ImportPlan& p2 = *run2.plan();
        ctx.CheckEq(p1.model_name, p2.model_name, stem + ": model_name identical across runs");
        ctx.CheckEq(p1.textures.size(), p2.textures.size(), stem + ": textures.size identical across runs");
        ctx.CheckEq(p1.materials.size(), p2.materials.size(), stem + ": materials.size identical across runs");
        ctx.CheckEq(p1.meshes.size(), p2.meshes.size(), stem + ": meshes.size identical across runs");

        std::set<std::string> lower_tex_names;
        for (std::size_t i = 0; i < p1.textures.size(); ++i) {
            const std::string& name1 = p1.textures[i].asset_name;
            const std::string& name2 = p2.textures[i].asset_name;
            ctx.Check(!name1.empty(), stem + ": texture asset_name non-empty");
            ctx.CheckEq(name1, name2, stem + ": texture[" + std::to_string(i) + "] asset_name identical");
            ctx.CheckEq(
                SanitizeUnrealAssetName(name1, "Texture"),
                name1,
                stem + ": texture '" + name1 + "' is already a valid Unreal asset name");
            ctx.Check(
                lower_tex_names.insert(AsciiLower(name1)).second,
                stem + ": texture '" + name1 + "' is case-insensitively unique");
        }

        std::set<std::string> lower_mat_names;
        for (std::size_t i = 0; i < p1.materials.size(); ++i) {
            const std::string& name1 = p1.materials[i].asset_name;
            const std::string& name2 = p2.materials[i].asset_name;
            ctx.Check(!name1.empty(), stem + ": material asset_name non-empty");
            ctx.CheckEq(name1, name2, stem + ": material[" + std::to_string(i) + "] asset_name identical");
            ctx.CheckEq(
                SanitizeUnrealAssetName(name1, "Default"),
                name1,
                stem + ": material '" + name1 + "' is already a valid Unreal asset name");
            ctx.Check(
                lower_mat_names.insert(AsciiLower(name1)).second,
                stem + ": material '" + name1 + "' is case-insensitively unique");
        }

        std::set<std::string> lower_mesh_names;
        for (std::size_t i = 0; i < p1.meshes.size(); ++i) {
            const PlannedMesh& m1 = p1.meshes[i];
            const PlannedMesh& m2 = p2.meshes[i];
            ctx.Check(!m1.asset_name.empty(), stem + ": mesh asset_name non-empty");
            ctx.CheckEq(m1.asset_name, m2.asset_name, stem + ": mesh[" + std::to_string(i) + "] asset_name identical");
            ctx.CheckEq(
                SanitizeUnrealAssetName(m1.asset_name, "Mesh"),
                m1.asset_name,
                stem + ": mesh '" + m1.asset_name + "' is already a valid Unreal asset name");
            ctx.Check(
                lower_mesh_names.insert(AsciiLower(m1.asset_name)).second,
                stem + ": mesh '" + m1.asset_name + "' is case-insensitively unique");
            ctx.CheckEq(m1.sections.size(), m2.sections.size(), stem + ": mesh '" + m1.asset_name + "' sections.size");
            for (std::size_t s = 0; s < m1.sections.size(); ++s) {
                ctx.CheckEq(
                    m1.sections[s].slot_name,
                    m2.sections[s].slot_name,
                    stem + ": mesh '" + m1.asset_name + "' section slot_name identical");
                ctx.CheckEq(
                    m1.sections[s].material_index,
                    m2.sections[s].material_index,
                    stem + ": mesh '" + m1.asset_name + "' section material_index identical");
            }
        }

        std::vector<std::string> uids1;
        std::vector<std::string> uids2;
        std::set<std::string> seen1;
        std::set<std::string> seen2;
        CollectNodeUidsDepthFirst(p1.root_node, uids1, seen1, stem + " (run1)", ctx);
        CollectNodeUidsDepthFirst(p2.root_node, uids2, seen2, stem + " (run2)", ctx);
        ctx.CheckEq(uids1.size(), uids2.size(), stem + ": scene node uid count identical");
        for (std::size_t i = 0; i < std::min(uids1.size(), uids2.size()); ++i) {
            ctx.CheckEq(uids1[i], uids2[i], stem + ": scene node uid[" + std::to_string(i) + "] identical");
        }
    }

    // D-20 / SPEC sections 8 & 10: reversing the raw gltf_materials order in an InstancedScene
    // must still assign identical material asset_names and mesh section bindings for reimport.
    {
        openskp::InstancedScene forward_scene;
        auto make_mat = [](const std::string& name, float r, bool double_sided) {
            openskp::GltfMaterial m;
            m.name = name;
            m.pbr_metallic_roughness.base_color_factor = {r, 0.5f, 0.5f, 1.0f};
            m.double_sided = double_sided;
            return m;
        };
        forward_scene.gltf_materials.push_back(make_mat("", 0.8f, false));
        forward_scene.gltf_materials.push_back(make_mat("", 0.3f, false));
        forward_scene.gltf_materials.push_back(make_mat("Wood Trim", 0.6f, true));
        forward_scene.gltf_materials.push_back(make_mat("Wood Trim", 0.6f, false));

        openskp::InstancedMeshResource res;
        res.id = "mesh_panel";
        res.definition_id = openskp::EntityId{10};
        res.definition_name = "Wall Panel";
        for (int mat_idx = 0; mat_idx < 4; ++mat_idx) {
            openskp::LocalPrimitive prim;
            prim.positions = {0.0f, 0.0f, 0.0f, 1.0f, 0.0f, 0.0f, 0.0f, 1.0f, 0.0f};
            prim.normals = {0.0f, 0.0f, 1.0f, 0.0f, 0.0f, 1.0f, 0.0f, 0.0f, 1.0f};
            prim.uvs = {0.0f, 0.0f, 1.0f, 0.0f, 0.0f, 1.0f};
            prim.indices = {0, 1, 2};
            prim.material_index = mat_idx;
            res.primitives.push_back(std::move(prim));
        }
        forward_scene.mesh_resources.push_back(res);

        openskp::InstancedScene reverse_scene = forward_scene;
        std::reverse(reverse_scene.gltf_materials.begin(), reverse_scene.gltf_materials.end());
        for (openskp::LocalPrimitive& prim : reverse_scene.mesh_resources[0].primitives) {
            prim.material_index = 3 - prim.material_index;
        }

        const LoadedImportPlan fwd = LoadedImportPlan::FromScene(forward_scene, "perm_test");
        const LoadedImportPlan rev = LoadedImportPlan::FromScene(reverse_scene, "perm_test");
        ctx.Check(fwd.ok() && rev.ok(), "permuted material order scenes both build valid plans");
        if (fwd.ok() && rev.ok() && fwd.plan() && rev.plan()) {
            std::map<std::string, std::pair<bool, int>> fwd_by_name;
            std::map<std::string, std::pair<bool, int>> rev_by_name;
            for (const PlannedMaterial& pm : fwd.plan()->materials) {
                fwd_by_name[pm.asset_name] = {pm.double_sided, RoundRgba255(pm.base_color_srgb)[0]};
            }
            for (const PlannedMaterial& pm : rev.plan()->materials) {
                rev_by_name[pm.asset_name] = {pm.double_sided, RoundRgba255(pm.base_color_srgb)[0]};
            }
            ctx.Check(fwd_by_name == rev_by_name, "D-20 material asset names match regardless of input order");

            const auto& fwd_secs = fwd.plan()->meshes[0].sections;
            const auto& rev_secs = rev.plan()->meshes[0].sections;
            ctx.CheckEq(fwd_secs.size(), rev_secs.size(), "permuted scene mesh section count matches");
            for (std::size_t s = 0; s < std::min(fwd_secs.size(), rev_secs.size()); ++s) {
                ctx.CheckEq(fwd_secs[s].slot_name, rev_secs[s].slot_name, "A-to-Z section slot_name identical");
                ctx.CheckEq(
                    fwd.plan()->materials[fwd_secs[s].material_index].asset_name,
                    rev.plan()->materials[rev_secs[s].material_index].asset_name,
                    "section bound material asset_name identical across permuted input order");
            }
        }
    }
}

void TestDamagedFiles(const std::filesystem::path& repo_root, TestContext& ctx) {
    // SPEC section 11 & tests/damaged/README.md:
    // Zero-byte, renamed-text, and half-truncated .skp files must fail cleanly without throwing
    // or crashing, returning ok() == false, plan() == nullptr, and a non-empty library error message.
    const std::filesystem::path empty_skp = repo_root / "tests" / "damaged" / "empty.skp";
    const std::filesystem::path text_skp = repo_root / "tests" / "damaged" / "not_a_model.skp";
    const std::filesystem::path half_skp = repo_root / "tests" / "damaged" / "cut_in_half.skp";
    const std::filesystem::path garden_skp = repo_root / "tests" / "models" / "garden_studio.skp";

    ctx.Check(std::filesystem::exists(empty_skp), "tests/damaged/empty.skp exists");
    ctx.Check(std::filesystem::exists(text_skp), "tests/damaged/not_a_model.skp exists");
    ctx.Check(std::filesystem::exists(half_skp), "tests/damaged/cut_in_half.skp exists");
    ctx.Check(std::filesystem::exists(garden_skp), "tests/models/garden_studio.skp exists");

    if (std::filesystem::exists(empty_skp)) {
        ctx.CheckEq(std::filesystem::file_size(empty_skp), static_cast<std::uintmax_t>(0), "empty.skp is 0 bytes");
    }
    if (std::filesystem::exists(text_skp)) {
        ctx.Check(std::filesystem::file_size(text_skp) > 0, "not_a_model.skp is non-empty text");
    }
    if (std::filesystem::exists(half_skp) && std::filesystem::exists(garden_skp)) {
        const auto half_sz = std::filesystem::file_size(half_skp);
        const auto full_sz = std::filesystem::file_size(garden_skp);
        ctx.Check(half_sz > 0 && half_sz < full_sz, "cut_in_half.skp is strictly truncated from garden_studio.skp");
    }

    auto verify_bad_file = [&](const std::filesystem::path& p, const std::string& label) {
        const LoadedImportPlan loaded = LoadedImportPlan::FromFile(PathToUtf8String(p));
        ctx.Check(!loaded.ok(), label + ": ok() == false");
        ctx.Check(loaded.plan() == nullptr, label + ": plan() == nullptr");
        const char* err = loaded.error();
        ctx.Check(err != nullptr && std::string_view(err).size() > 0, label + ": non-empty library error text");
    };

    verify_bad_file(empty_skp, "tests/damaged/empty.skp");
    verify_bad_file(text_skp, "tests/damaged/not_a_model.skp");
    verify_bad_file(half_skp, "tests/damaged/cut_in_half.skp");

    // Also verify freshly generated temporary 0-byte, renamed-text, and truncated .skp files:
    std::error_code ec;
    const std::filesystem::path temp_dir = std::filesystem::temp_directory_path(ec) / "openskp_core_damaged_check";
    std::filesystem::remove_all(temp_dir, ec);
    std::filesystem::create_directories(temp_dir, ec);
    if (!ec) {
        const std::filesystem::path gen_zero = temp_dir / "gen_zero.skp";
        const std::filesystem::path gen_text = temp_dir / "gen_text.skp";
        const std::filesystem::path gen_half = temp_dir / "gen_half.skp";

        {
            std::ofstream out_zero(gen_zero, std::ios::binary);
        }
        {
            std::ofstream out_text(gen_text, std::ios::binary);
            out_text << "This is plain text renamed to .skp, not a SketchUp model.\n";
        }
        {
            std::ifstream in_full(garden_skp, std::ios::binary);
            std::vector<char> bytes((std::istreambuf_iterator<char>(in_full)), std::istreambuf_iterator<char>());
            if (!bytes.empty()) {
                std::ofstream out_half(gen_half, std::ios::binary);
                out_half.write(bytes.data(), static_cast<std::streamsize>(bytes.size() / 2));
            }
        }

        verify_bad_file(gen_zero, "generated 0-byte .skp");
        verify_bad_file(gen_text, "generated renamed text .skp");
        verify_bad_file(gen_half, "generated half-truncated .skp");

        std::filesystem::remove_all(temp_dir, ec);
    }

    // Confirm valid imports continue working cleanly right after damaged-file failures:
    const LoadedImportPlan valid_after = LoadedImportPlan::FromFile(PathToUtf8String(garden_skp));
    ctx.Check(
        valid_after.ok() && valid_after.plan() != nullptr,
        "valid garden_studio.skp still loads cleanly after damaged-file failures");
}

void TestFarOriginMeshOrigin(const std::filesystem::path& repo_root, TestContext& ctx) {
    const std::filesystem::path skp_path = repo_root / "tests" / "models" / "far_origin.skp";
    const std::filesystem::path json_path = repo_root / "tests" / "expected" / "far_origin.json";

    json expected;
    if (!LoadExpectedJson(json_path, expected, ctx)) {
        return;
    }

    // 1. Build ImportPlan and validate against far_origin.json.
    const LoadedImportPlan loaded = LoadedImportPlan::FromFile(PathToUtf8String(skp_path));
    ctx.Check(loaded.ok() && loaded.plan() != nullptr, "far_origin: LoadedImportPlan::FromFile ok");
    if (!loaded.ok() || loaded.plan() == nullptr) {
        return;
    }
    const ImportPlan& plan = *loaded.plan();
    VerifyPlanAgainstExpectedJson("far_origin", plan, expected, ctx);

    // 2. Verify local vertices of Far parent stay near (0, 0, 0) instead of 15,000+ cm away,
    // proving OpenSKP 1.10.0 shifted vertices by a non-zero >100 m mesh_origin.
    bool saw_far_mesh = false;
    for (const PlannedMesh& mesh : plan.meshes) {
        if (mesh.definition_name == "Far parent") {
            saw_far_mesh = true;
            for (const PlannedSection& sec : mesh.sections) {
                for (const Vec3f& v : sec.positions_cm) {
                    ctx.Check(
                        std::abs(v.x) < 500.0f && std::abs(v.y) < 500.0f && std::abs(v.z) < 500.0f,
                        "far_origin: Far parent local vertex kept near origin by mesh_origin");
                }
            }
        }
    }
    ctx.Check(saw_far_mesh, "far_origin: found Far parent mesh in ImportPlan");

    // 3. Verify Far parent's local_matrix_ue folded +mesh_origin and Nested child's local_matrix_ue undid -mesh_origin.
    bool checked_far_and_child_local = false;
    for (const PlannedNode& root_child : plan.root_node.children) {
        if (root_child.actor_label == "Far parent") {
            ctx.CheckNear(root_child.local_matrix_ue[12], 600.0, 0.1, "Far parent local translation X");
            ctx.CheckNear(root_child.local_matrix_ue[13], -200.0, 0.1, "Far parent local translation Y");
            ctx.CheckNear(root_child.local_matrix_ue[14], 200.0, 0.1, "Far parent local translation Z");
            ctx.CheckEq(root_child.children.size(), std::size_t{1}, "Far parent direct child count");
            if (!root_child.children.empty()) {
                const PlannedNode& nested = root_child.children[0];
                ctx.CheckEq(nested.actor_label, std::string("Nested child"), "Far parent child name");
                ctx.CheckNear(nested.local_matrix_ue[12], -50.0, 0.1, "Nested child local translation X (mesh_origin undone)");
                ctx.CheckNear(nested.local_matrix_ue[13], 50.0, 0.1, "Nested child local translation Y (mesh_origin undone)");
                ctx.CheckNear(nested.local_matrix_ue[14], 100.0, 0.1, "Nested child local translation Z (mesh_origin undone)");
                checked_far_and_child_local = true;
            }
        }
    }
    ctx.Check(checked_far_and_child_local, "far_origin: verified Far parent + Nested child local matrices");

    // 4. Verify exact accumulated world bounds of each placed node (Origin marker, Far parent, Nested child).
    auto multiply_row = [](const std::array<double, 16>& a, const std::array<double, 16>& b) {
        std::array<double, 16> out{};
        for (std::size_t r = 0; r < 4; ++r) {
            for (std::size_t c = 0; c < 4; ++c) {
                double sum = 0.0;
                for (std::size_t k = 0; k < 4; ++k) {
                    sum += a[r * 4 + k] * b[k * 4 + c];
                }
                out[r * 4 + c] = sum;
            }
        }
        return out;
    };
    auto transform_pt = [](const Vec3f& p, const std::array<double, 16>& m) {
        return Vec3d{
            p.x * m[0] + p.y * m[4] + p.z * m[8] + m[12],
            p.x * m[1] + p.y * m[5] + p.z * m[9] + m[13],
            p.x * m[2] + p.y * m[6] + p.z * m[10] + m[14],
        };
    };

    struct NodeBox {
        Vec3d min_cm{1e30, 1e30, 1e30};
        Vec3d max_cm{-1e30, -1e30, -1e30};
        Vec3d pivot_cm{0.0, 0.0, 0.0};
        bool found = false;
    };
    std::map<std::string, NodeBox> boxes_by_name;

    auto walk = [&](auto& self, const PlannedNode& node, const std::array<double, 16>& parent_world) -> void {
        const std::array<double, 16> world = multiply_row(node.local_matrix_ue, parent_world);
        if (node.mesh_index.has_value() && !node.actor_label.empty()) {
            const PlannedMesh& mesh = plan.meshes[*node.mesh_index];
            NodeBox box;
            box.found = true;
            box.pivot_cm = Vec3d{world[12], world[13], world[14]};
            for (const PlannedSection& sec : mesh.sections) {
                for (const Vec3f& v : sec.positions_cm) {
                    const Vec3d wp = transform_pt(v, world);
                    box.min_cm.x = std::min(box.min_cm.x, wp.x);
                    box.min_cm.y = std::min(box.min_cm.y, wp.y);
                    box.min_cm.z = std::min(box.min_cm.z, wp.z);
                    box.max_cm.x = std::max(box.max_cm.x, wp.x);
                    box.max_cm.y = std::max(box.max_cm.y, wp.y);
                    box.max_cm.z = std::max(box.max_cm.z, wp.z);
                }
            }
            boxes_by_name[node.actor_label] = box;
        }
        for (const PlannedNode& child : node.children) {
            self(self, child, world);
        }
    };
    const std::array<double, 16> identity = {
        1, 0, 0, 0,
        0, 1, 0, 0,
        0, 0, 1, 0,
        0, 0, 0, 1,
    };
    walk(walk, plan.root_node, identity);

    auto check_box = [&](const std::string& name, Vec3d exp_min, Vec3d exp_max) {
        const auto it = boxes_by_name.find(name);
        ctx.Check(it != boxes_by_name.end() && it->second.found, "far_origin: found world box for " + name);
        if (it == boxes_by_name.end()) {
            return;
        }
        ctx.CheckNear(it->second.min_cm.x, exp_min.x, 0.1, name + " world min X");
        ctx.CheckNear(it->second.min_cm.y, exp_min.y, 0.1, name + " world min Y");
        ctx.CheckNear(it->second.min_cm.z, exp_min.z, 0.1, name + " world min Z");
        ctx.CheckNear(it->second.max_cm.x, exp_max.x, 0.1, name + " world max X");
        ctx.CheckNear(it->second.max_cm.y, exp_max.y, 0.1, name + " world max Y");
        ctx.CheckNear(it->second.max_cm.z, exp_max.z, 0.1, name + " world max Z");
    };

    check_box("Origin marker", {0.0, -100.0, 0.0}, {100.0, 0.0, 100.0});
    check_box("Far parent", {400.0, -300.0, 0.0}, {800.0, -100.0, 300.0});
    check_box("Nested child", {550.0, -250.0, 300.0}, {650.0, -150.0, 400.0});

    // Far parent's pivot shifted to mesh_origin folded into its world transform:
    const auto far_it = boxes_by_name.find("Far parent");
    if (far_it != boxes_by_name.end()) {
        ctx.CheckNear(far_it->second.pivot_cm.x, 600.0, 0.1, "Far parent pivot X");
        ctx.CheckNear(far_it->second.pivot_cm.y, -200.0, 0.1, "Far parent pivot Y");
        ctx.CheckNear(far_it->second.pivot_cm.z, 200.0, 0.1, "Far parent pivot Z");
    }

    // 5. Reimport determinism: loading a second time produces identical UIDs, matrices, and bounds.
    const LoadedImportPlan loaded2 = LoadedImportPlan::FromFile(PathToUtf8String(skp_path));
    ctx.Check(loaded2.ok() && loaded2.plan() != nullptr, "far_origin: second load ok");
    if (loaded2.ok() && loaded2.plan() != nullptr) {
        const ImportPlan& plan2 = *loaded2.plan();
        ctx.CheckEq(plan2.meshes.size(), plan.meshes.size(), "far_origin reimport mesh count");
        ctx.CheckEq(plan2.materials.size(), plan.materials.size(), "far_origin reimport material count");
        ctx.CheckEq(plan2.root_node.children.size(), plan.root_node.children.size(), "far_origin reimport root children");
        for (std::size_t i = 0; i < plan.meshes.size() && i < plan2.meshes.size(); ++i) {
            ctx.CheckEq(plan2.meshes[i].asset_name, plan.meshes[i].asset_name, "far_origin reimport mesh asset_name");
        }
    }
}

void TestPlacementIds(const std::filesystem::path& repo_root, TestContext& ctx) {
    // 1. Determinism and case-insensitive uniqueness across all reimport-relevant models
    // (including nested_levels.skp where SketchUp repeats inner InstancedNode::guid across instances).
    const std::vector<std::string> stems = {
        "garden_studio",
        "garden_studio_su2017",
        "garden_studio_su2025",
        "nested_levels",
        "reimport_before_2021",
        "reimport_after_2021",
        "reimport_before_classic",
        "reimport_after_classic",
    };

    for (const std::string& stem : stems) {
        const std::filesystem::path skp_path = repo_root / "tests" / "models" / (stem + ".skp");
        const LoadedImportPlan run1 = LoadedImportPlan::FromFile(PathToUtf8String(skp_path));
        const LoadedImportPlan run2 = LoadedImportPlan::FromFile(PathToUtf8String(skp_path));
        ctx.Check(run1.ok() && run1.plan() != nullptr, stem + " run1 FromFile ok");
        ctx.Check(run2.ok() && run2.plan() != nullptr, stem + " run2 FromFile ok");
        if (!run1.ok() || !run2.ok() || run1.plan() == nullptr || run2.plan() == nullptr) {
            continue;
        }

        std::vector<std::string> uids1;
        std::vector<std::string> uids2;
        std::set<std::string> seen1;
        std::set<std::string> seen2;
        CollectNodeUidsDepthFirst(run1.plan()->root_node, uids1, seen1, stem + " (run1)", ctx);
        CollectNodeUidsDepthFirst(run2.plan()->root_node, uids2, seen2, stem + " (run2)", ctx);
        ctx.Check(uids1 == uids2, stem + ": placement UIDs identical across runs");

        // Also enforce case-insensitive uniqueness (Unreal TMap<FString, ...> ignores ASCII case).
        std::set<std::string> seen_lower;
        for (const std::string& uid : uids1) {
            ctx.Check(
                seen_lower.insert(AsciiLower(uid)).second,
                stem + ": placement UID '" + uid + "' is case-insensitively unique");
        }
    }

    // 2. nested_levels.skp: repeated component instances (Room west / Room east) share inner GUIDs
    // in SketchUp, so their hierarchical placement UIDs must still be 22 distinct GUID-path IDs.
    {
        const LoadedImportPlan loaded = LoadedImportPlan::FromFile(
            PathToUtf8String(repo_root / "tests" / "models" / "nested_levels.skp"));
        ctx.Check(loaded.ok() && loaded.plan() != nullptr, "nested_levels loaded for placement ID check");
        if (loaded.ok() && loaded.plan() != nullptr) {
            std::vector<std::string> desk_uids;
            auto walk = [&](auto& self, const PlannedNode& node) -> void {
                if (node.actor_label == "Desk") {
                    desk_uids.push_back(node.uid);
                    ctx.Check(!node.source_guid.empty(), "nested_levels Desk has non-empty source_guid");
                    ctx.Check(
                        node.uid.find("/g_") != std::string::npos,
                        "nested_levels Desk UID uses GUID path tokens: " + node.uid);
                }
                for (const PlannedNode& child : node.children) {
                    self(self, child);
                }
            };
            walk(walk, loaded.plan()->root_node);
            ctx.Check(desk_uids.size() >= 2, "nested_levels has multiple Desk placements");
            std::set<std::string> unique_desks(desk_uids.begin(), desk_uids.end());
            ctx.CheckEq(unique_desks.size(), desk_uids.size(), "nested_levels Desk placements have unique UIDs");
        }
    }

    // 3. Before/after reimport pairs: surviving placements keep identical UIDs (including rename),
    // removed placement disappears, and added placement gets a fresh UID.
    auto check_before_after_pair = [&](const std::string& format_tag, const std::string& expected_prefix) {
        const LoadedImportPlan before_loaded = LoadedImportPlan::FromFile(
            PathToUtf8String(repo_root / "tests" / "models" / ("reimport_before_" + format_tag + ".skp")));
        const LoadedImportPlan after_loaded = LoadedImportPlan::FromFile(
            PathToUtf8String(repo_root / "tests" / "models" / ("reimport_after_" + format_tag + ".skp")));
        ctx.Check(before_loaded.ok() && before_loaded.plan() != nullptr, "reimport_before_" + format_tag + " ok");
        ctx.Check(after_loaded.ok() && after_loaded.plan() != nullptr, "reimport_after_" + format_tag + " ok");
        if (!before_loaded.ok() || !after_loaded.ok() ||
            before_loaded.plan() == nullptr || after_loaded.plan() == nullptr) {
            return;
        }

        auto map_by_label = [](const PlannedNode& root) {
            std::map<std::string, const PlannedNode*> by_label;
            for (const PlannedNode& child : root.children) {
                by_label[child.actor_label] = &child;
            }
            return by_label;
        };

        const auto before_map = map_by_label(before_loaded.plan()->root_node);
        const auto after_map = map_by_label(after_loaded.plan()->root_node);

        auto require_same_uid = [&](const std::string& before_label, const std::string& after_label) {
            const auto it_b = before_map.find(before_label);
            const auto it_a = after_map.find(after_label);
            ctx.Check(it_b != before_map.end(), format_tag + " before has '" + before_label + "'");
            ctx.Check(it_a != after_map.end(), format_tag + " after has '" + after_label + "'");
            if (it_b != before_map.end() && it_a != after_map.end()) {
                ctx.Check(
                    it_b->second->uid.rfind(expected_prefix, 0) == 0,
                    format_tag + " '" + before_label + "' UID starts with '" + expected_prefix + "': " + it_b->second->uid);
                ctx.CheckEq(
                    it_a->second->uid,
                    it_b->second->uid,
                    format_tag + " surviving UID matches for '" + before_label + "' -> '" + after_label + "'");
            }
        };

        require_same_uid("Base", "Base");
        require_same_uid("Moving box", "Moving box");
        require_same_uid("Shaping block", "Shaping block");
        require_same_uid("Old name", "New name");

        const auto it_removed = before_map.find("To remove");
        const auto it_added = after_map.find("Added post");
        ctx.Check(it_removed != before_map.end(), format_tag + " before has 'To remove'");
        ctx.Check(it_added != after_map.end(), format_tag + " after has 'Added post'");
        if (it_removed != before_map.end() && it_added != after_map.end()) {
            ctx.Check(
                it_removed->second->uid != it_added->second->uid,
                format_tag + " removed UID != added UID");
            for (const auto& kv : after_map) {
                ctx.Check(
                    kv.second->uid != it_removed->second->uid,
                    format_tag + " removed UID does not appear in after");
            }
            for (const auto& kv : before_map) {
                ctx.Check(
                    kv.second->uid != it_added->second->uid,
                    format_tag + " added UID did not appear in before");
            }
        }
    };

    check_before_after_pair("2021", "root/g_");
    check_before_after_pair("classic", "root/p_");

    // 4. Synthetic edge case: duplicate direct-sibling GUIDs (malformed file) still get unique UIDs.
    {
        openskp::InstancedScene scene;
        openskp::InstancedNode c1;
        c1.name = "A";
        c1.definition_name = "Box";
        c1.guid = "aabbccdd11223344aabbccdd11223344";
        openskp::InstancedNode c2 = c1;
        c2.name = "B";
        c2.guid = "AABBCCDD11223344AABBCCDD11223344"; // same GUID differing only in case
        scene.scene_hierarchy.children.push_back(std::move(c1));
        scene.scene_hierarchy.children.push_back(std::move(c2));

        const LoadedImportPlan loaded = LoadedImportPlan::FromScene(scene, "dup_guid");
        ctx.Check(loaded.ok() && loaded.plan() != nullptr, "dup_guid plan ok");
        if (loaded.ok() && loaded.plan() != nullptr) {
            ctx.CheckEq(loaded.plan()->root_node.children.size(), std::size_t{2}, "dup_guid 2 children");
            const std::string& u0 = loaded.plan()->root_node.children[0].uid;
            const std::string& u1 = loaded.plan()->root_node.children[1].uid;
            ctx.CheckEq(u0, std::string("root/g_AABBCCDD11223344AABBCCDD11223344"), "dup_guid child 0 normalized");
            ctx.CheckEq(u1, std::string("root/g_AABBCCDD11223344AABBCCDD11223344_1"), "dup_guid child 1 disambiguated");
            ctx.Check(AsciiLower(u0) != AsciiLower(u1), "dup_guid children case-insensitively distinct");
        }
    }
}

void TestSkewedParts(const std::filesystem::path& repo_root, TestContext& ctx) {
    // 1. skewed.skp: verify exact bounds under Unreal's shear-free TRS hierarchy, preserved actor
    // rotations on skewed placements, corrected normals, and untouched unskewed parts (Reference + Aligned block).
    {
        const std::filesystem::path skp_path = repo_root / "tests" / "models" / "skewed.skp";
        const std::filesystem::path json_path = repo_root / "tests" / "expected" / "skewed.json";
        json expected;
        if (LoadExpectedJson(json_path, expected, ctx)) {
            const LoadedImportPlan loaded = LoadedImportPlan::FromFile(PathToUtf8String(skp_path));
            ctx.Check(loaded.ok() && loaded.plan() != nullptr, "skewed.skp loaded");
            if (loaded.ok() && loaded.plan() != nullptr) {
                const ImportPlan& plan = *loaded.plan();
                const json& counts = expected.at("counts");
                ctx.CheckEq(plan.total_nodes, counts.at("nodes").get<std::size_t>(), "skewed total_nodes == 10");
                ctx.CheckEq(plan.nodes_with_mesh, counts.at("nodes_with_mesh").get<std::size_t>(), "skewed nodes_with_mesh == 5");
                ctx.CheckEq(plan.materials.size(), counts.at("materials").get<std::size_t>(), "skewed materials == 3");
                ctx.CheckEq(plan.textures.size(), counts.at("textures").get<std::size_t>(), "skewed textures == 0");
                ctx.CheckEq(plan.tags.size(), counts.at("tags").get<std::size_t>(), "skewed tags == 1");
                ctx.CheckEq(plan.scene_count, counts.at("scenes").get<std::size_t>(), "skewed scenes == 2");

                // Keeping each actor's real rotation produces 4 Static Mesh assets on skewed.skp:
                // - Block (Reference + Aligned block, placed 2x)
                // - Block_skewed (Turned 30 deg: W_ue has Yaw -30 deg)
                // - Block_skewed_2 (Deep turned 40 deg: W_ue has Yaw -40 deg)
                // - Block_skewed_3 (Mirrored turned 30 deg: Unreal's negative-scale composition shifts
                //   W_ue Yaw to +31.90 deg, giving a distinct residual B from Turned 30 deg)
                ctx.CheckEq(plan.meshes.size(), std::size_t{4}, "skewed creates 4 meshes (1 base + 3 skewed variants)");
                if (plan.meshes.size() == 4) {
                    ctx.CheckEq(plan.meshes[0].asset_name, std::string("Block"), "skewed mesh[0] == Block");
                    ctx.Check(!plan.meshes[0].is_skewed_variant, "skewed mesh[0] is not skewed variant");
                    ctx.CheckEq(plan.meshes[0].placed_count, std::size_t{2}, "Block placed_count == 2 (Reference + Aligned)");

                    ctx.CheckEq(plan.meshes[1].asset_name, std::string("Block_skewed"), "skewed mesh[1] == Block_skewed");
                    ctx.Check(plan.meshes[1].is_skewed_variant, "skewed mesh[1] is skewed variant");
                    ctx.CheckEq(plan.meshes[1].placed_count, std::size_t{1}, "Block_skewed placed_count == 1 (Turned 30 deg)");

                    ctx.CheckEq(plan.meshes[2].asset_name, std::string("Block_skewed_2"), "skewed mesh[2] == Block_skewed_2");
                    ctx.Check(plan.meshes[2].is_skewed_variant, "skewed mesh[2] is skewed variant");
                    ctx.CheckEq(plan.meshes[2].placed_count, std::size_t{1}, "Block_skewed_2 placed_count == 1 (Deep turned 40 deg)");

                    ctx.CheckEq(plan.meshes[3].asset_name, std::string("Block_skewed_3"), "skewed mesh[3] == Block_skewed_3");
                    ctx.Check(plan.meshes[3].is_skewed_variant, "skewed mesh[3] is skewed variant");
                    ctx.CheckEq(plan.meshes[3].placed_count, std::size_t{1}, "Block_skewed_3 placed_count == 1 (Mirrored turned 30 deg)");
                }

                // Verify skewed placements keep their real local turn on the actor (not zeroed to identity):
                auto find_node_recursive = [](auto& self, const PlannedNode& root, const std::string& label) -> const PlannedNode* {
                    if (root.actor_label == label) {
                        return &root;
                    }
                    for (const PlannedNode& child : root.children) {
                        if (const PlannedNode* hit = self(self, child, label)) {
                            return hit;
                        }
                    }
                    return nullptr;
                };
                auto check_local_yaw_deg = [&](const std::string& label, double expected_yaw_deg) {
                    const PlannedNode* node = find_node_recursive(find_node_recursive, plan.root_node, label);
                    ctx.Check(node != nullptr, "skewed found node " + label);
                    if (!node) {
                        return;
                    }
                    const UnrealTRS trs = DecomposeMatrixToUnrealTRS(node->local_matrix_ue);
                    const double yaw_rad = 2.0 * std::atan2(trs.rotation_xyzw[2], trs.rotation_xyzw[3]);
                    const double yaw_deg = yaw_rad * (180.0 / 3.14159265358979323846);
                    ctx.CheckNear(yaw_deg, expected_yaw_deg, 0.05, label + " keeps local yaw " + std::to_string(expected_yaw_deg) + " deg");
                };
                check_local_yaw_deg("Turned 30 deg", -30.0);
                check_local_yaw_deg("Deep turned 40 deg", -25.0);
                check_local_yaw_deg("Mirrored turned 30 deg", -30.0);

                // Verify every baked mesh's vertex normals match its baked triangle face normals (winding intact).
                for (const PlannedMesh& mesh : plan.meshes) {
                    for (const PlannedSection& sec : mesh.sections) {
                        for (std::size_t k = 0; k + 2 < sec.indices.size(); k += 3) {
                            const Vec3f& p0 = sec.positions_cm[sec.indices[k + 0]];
                            const Vec3f& p1 = sec.positions_cm[sec.indices[k + 1]];
                            const Vec3f& p2 = sec.positions_cm[sec.indices[k + 2]];
                            const Vec3f gn = ComputeUnrealTriangleNormal(p0, p1, p2);
                            for (std::size_t c = 0; c < 3; ++c) {
                                const Vec3f& vn = sec.normals[sec.indices[k + c]];
                                const double dot = static_cast<double>(gn.x) * vn.x +
                                                   static_cast<double>(gn.y) * vn.y +
                                                   static_cast<double>(gn.z) * vn.z;
                                ctx.Check(dot > 0.999, "skewed baked normal aligns with geometric normal on " + mesh.asset_name);
                            }
                        }
                    }
                }

                // Compute world bounds via Unreal's shear-free TRS hierarchy and compare with expected bounds.unreal_cm:
                Vec3d trs_min{1e30, 1e30, 1e30};
                Vec3d trs_max{-1e30, -1e30, -1e30};
                auto walk_trs = [&](auto& self, const PlannedNode& node, const UnrealTRS& parent_trs) -> void {
                    const UnrealTRS local_trs = DecomposeMatrixToUnrealTRS(node.local_matrix_ue);
                    const UnrealTRS world_trs = ComposeUnrealTRS(local_trs, parent_trs);
                    if (node.mesh_index.has_value() && *node.mesh_index < plan.meshes.size()) {
                        const std::array<double, 16> m = UnrealTRSToRowMatrix(world_trs);
                        for (const PlannedSection& sec : plan.meshes[*node.mesh_index].sections) {
                            for (const Vec3f& p : sec.positions_cm) {
                                const double wx = p.x * m[0] + p.y * m[4] + p.z * m[8] + m[12];
                                const double wy = p.x * m[1] + p.y * m[5] + p.z * m[9] + m[13];
                                const double wz = p.x * m[2] + p.y * m[6] + p.z * m[10] + m[14];
                                if (wx < trs_min.x) trs_min.x = wx;
                                if (wy < trs_min.y) trs_min.y = wy;
                                if (wz < trs_min.z) trs_min.z = wz;
                                if (wx > trs_max.x) trs_max.x = wx;
                                if (wy > trs_max.y) trs_max.y = wy;
                                if (wz > trs_max.z) trs_max.z = wz;
                            }
                        }
                    }
                    for (const PlannedNode& child : node.children) {
                        self(self, child, world_trs);
                    }
                };
                UnrealTRS id_trs;
                walk_trs(walk_trs, plan.root_node, id_trs);

                const json& exp_bounds = expected.at("bounds").at("unreal_cm");
                ctx.CheckNear(trs_min.x, exp_bounds.at("min")[0].get<double>(), 0.1, "skewed TRS bounds.min.x");
                ctx.CheckNear(trs_min.y, exp_bounds.at("min")[1].get<double>(), 0.1, "skewed TRS bounds.min.y");
                ctx.CheckNear(trs_min.z, exp_bounds.at("min")[2].get<double>(), 0.1, "skewed TRS bounds.min.z");
                ctx.CheckNear(trs_max.x, exp_bounds.at("max")[0].get<double>(), 0.1, "skewed TRS bounds.max.x");
                ctx.CheckNear(trs_max.y, exp_bounds.at("max")[1].get<double>(), 0.1, "skewed TRS bounds.max.y");
                ctx.CheckNear(trs_max.z, exp_bounds.at("max")[2].get<double>(), 0.1, "skewed TRS bounds.max.z");
            }
        }
    }

    // 1b. Synthetic sharing + offset grandchild under skewed parent:
    // Two 30-deg-turned placements inside two 2x-stretched groups (one rotated 90 deg in world)
    // must keep their real turn AND share ONE baked mesh; a grandchild with a non-zero local
    // translation inside a skewed intermediate group must still land within 0.001 cm.
    {
        openskp::InstancedScene synth;
        openskp::GltfMaterial mat;
        mat.name = "Sand";
        mat.double_sided = true;
        synth.gltf_materials.push_back(mat);

        openskp::InstancedMeshResource res;
        res.id = "mesh_0";
        res.definition_id = openskp::EntityId{1};
        res.definition_name = "Block";
        openskp::LocalPrimitive prim;
        // 1m x 0.6m x 0.4m box triangle corner sample (glTF Y-up metres)
        prim.positions = {
            0.0f, 0.0f, 0.0f,
            1.0f, 0.0f, 0.0f,
            1.0f, 0.4f, 0.6f,
        };
        prim.normals = {
            0.0f, 1.0f, 0.0f,
            0.0f, 1.0f, 0.0f,
            0.0f, 1.0f, 0.0f,
        };
        prim.uvs = {0.0f, 0.0f, 1.0f, 0.0f, 1.0f, 1.0f};
        prim.indices = {0, 1, 2};
        prim.material_index = 0;
        res.primitives.push_back(std::move(prim));
        synth.mesh_resources.push_back(std::move(res));

        // glTF column-major helper for Y-up rotation around +Y (which maps to Unreal Z-up yaw)
        auto make_gltf_rot_y = [](double deg, double tx, double tz) {
            const double rad = deg * (3.14159265358979323846 / 180.0);
            const double c = std::cos(rad);
            const double s = std::sin(rad);
            // Column-major: col0=(c, 0, -s, 0), col1=(0, 1, 0, 0), col2=(s, 0, c, 0), col3=(tx, 0, tz, 1)
            return std::array<double, 16>{
                c, 0.0, -s, 0.0,
                0.0, 1.0, 0.0, 0.0,
                s, 0.0, c, 0.0,
                tx, 0.0, tz, 1.0,
            };
        };
        auto mul_gltf_col = [](const std::array<double, 16>& a, const std::array<double, 16>& b) {
            std::array<double, 16> out{};
            for (std::size_t col = 0; col < 4; ++col) {
                for (std::size_t row = 0; row < 4; ++row) {
                    double sum = 0.0;
                    for (std::size_t k = 0; k < 4; ++k) {
                        sum += a[k * 4 + row] * b[col * 4 + k];
                    }
                    out[col * 4 + row] = sum;
                }
            }
            return out;
        };

        const std::array<double, 16> scale_x2 = {
            2.0, 0.0, 0.0, 0.0,
            0.0, 1.0, 0.0, 0.0,
            0.0, 0.0, 1.0, 0.0,
            0.0, 0.0, 0.0, 1.0,
        };

        // Group A: scale X by 2, child turned 30 deg
        openskp::InstancedNode group_a;
        group_a.name = "Group A";
        group_a.definition_name = "GroupA";
        group_a.matrix = scale_x2;
        openskp::InstancedNode child_a;
        child_a.name = "Copy A";
        child_a.definition_name = "Block";
        child_a.mesh_resource_id = "mesh_0";
        child_a.matrix = make_gltf_rot_y(30.0, 0.0, 0.0);
        group_a.children.push_back(child_a);

        // Group B: rotated 90 deg in world AND stretched 2x along its local X; child turned 30 deg
        openskp::InstancedNode group_b;
        group_b.name = "Group B";
        group_b.definition_name = "GroupB";
        group_b.matrix = mul_gltf_col(make_gltf_rot_y(90.0, 5.0, 0.0), scale_x2);
        openskp::InstancedNode child_b = child_a;
        child_b.name = "Copy B";
        group_b.children.push_back(child_b);

        // Group C: 2x stretch -> intermediate group turned 15 deg -> grandchild with non-zero translation (0.5m, 0.3m) and 25 deg turn
        openskp::InstancedNode group_c;
        group_c.name = "Group C";
        group_c.definition_name = "GroupC";
        group_c.matrix = scale_x2;
        openskp::InstancedNode mid_c;
        mid_c.name = "Mid C";
        mid_c.definition_name = "MidC";
        mid_c.matrix = make_gltf_rot_y(15.0, 0.25, 0.0);
        openskp::InstancedNode leaf_c;
        leaf_c.name = "Offset Leaf C";
        leaf_c.definition_name = "Block";
        leaf_c.mesh_resource_id = "mesh_0";
        leaf_c.matrix = make_gltf_rot_y(25.0, 0.5, 0.3);
        mid_c.children.push_back(leaf_c);
        group_c.children.push_back(mid_c);

        // Also keep one unskewed reference so base Block remains placed
        openskp::InstancedNode ref;
        ref.name = "Ref";
        ref.definition_name = "Block";
        ref.mesh_resource_id = "mesh_0";
        synth.scene_hierarchy.children = {ref, group_a, group_b, group_c};

        const LoadedImportPlan synth_loaded = LoadedImportPlan::FromScene(synth, "synth_skew_share");
        ctx.Check(synth_loaded.ok() && synth_loaded.plan() != nullptr, "synth_skew_share FromScene ok");
        if (synth_loaded.ok() && synth_loaded.plan() != nullptr) {
            const ImportPlan& sp = *synth_loaded.plan();
            // 3 meshes total: Block (Ref), Block_skewed (shared by Copy A & Copy B!), Block_skewed_2 (Offset Leaf C)
            ctx.CheckEq(sp.meshes.size(), std::size_t{3}, "synth_skew_share creates 3 meshes (Copy A and Copy B share 1)");
            if (sp.meshes.size() == 3) {
                ctx.CheckEq(sp.meshes[1].placed_count, std::size_t{2}, "Copy A and Copy B share Block_skewed despite 90-deg parent rotation");
            }
            // Check exact vertex positions for Offset Leaf C under Unreal TRS composition:
            const PlannedNode& n_gc = sp.root_node.children[3];
            const PlannedNode& n_mc = n_gc.children[0];
            const PlannedNode& n_lc = n_mc.children[0];
            const UnrealTRS w_gc = DecomposeMatrixToUnrealTRS(n_gc.local_matrix_ue);
            const UnrealTRS w_mc = ComposeUnrealTRS(DecomposeMatrixToUnrealTRS(n_mc.local_matrix_ue), w_gc);
            const UnrealTRS w_lc = ComposeUnrealTRS(DecomposeMatrixToUnrealTRS(n_lc.local_matrix_ue), w_mc);
            const std::array<double, 16> m_ue = UnrealTRSToRowMatrix(w_lc);
            // Exact world of leaf_c origin (0,0,0) in SketchUp -> UE cm:
            // glTF world = group_c * mid_c * leaf_c
            const std::array<double, 16> g_exact = mul_gltf_col(group_c.matrix, mul_gltf_col(mid_c.matrix, leaf_c.matrix));
            const double ex_x = g_exact[12] * 100.0;
            const double ex_y = g_exact[14] * 100.0;
            const double ex_z = g_exact[13] * 100.0;
            ctx.CheckNear(m_ue[12], ex_x, 0.01, "Offset Leaf C world pivot X matches exact SketchUp world");
            ctx.CheckNear(m_ue[13], ex_y, 0.01, "Offset Leaf C world pivot Y matches exact SketchUp world");
            ctx.CheckNear(m_ue[14], ex_z, 0.01, "Offset Leaf C world pivot Z matches exact SketchUp world");
        }
    }

    // 2. Compare the Unreal TRS world position of EVERY placed vertex (including every corner)
    // against SketchUp's exact world position across ALL test models within 0.1 cm (#12 Done when).
    const std::vector<std::string> all_models = {
        "attributes",
        "far_origin",
        "garden_studio",
        "garden_studio_su2017",
        "garden_studio_su2025",
        "hidden_tags",
        "mirrored_scaled",
        "nested_levels",
        "reimport_before_2021",
        "reimport_after_2021",
        "reimport_before_classic",
        "reimport_after_classic",
        "skewed",
        "two_sided",
        "unpainted",
    };

    for (const std::string& stem : all_models) {
        const std::filesystem::path skp_path = repo_root / "tests" / "models" / (stem + ".skp");
        double max_err_cm = -1.0;
        std::size_t verts_checked = 0;
        const bool ok = MeasureMaxUnrealTRSVertexErrorCm(PathToUtf8String(skp_path), max_err_cm, verts_checked);
        ctx.Check(ok, "[" + stem + "] MeasureMaxUnrealTRSVertexErrorCm succeeded");
        ctx.Check(verts_checked > 0, "[" + stem + "] checked > 0 placed vertices");
        ctx.Check(
            max_err_cm <= 0.1,
            "[" + stem + "] max Unreal TRS vertex error <= 0.1 cm (got " + std::to_string(max_err_cm) + " cm)");

        if (stem != "skewed") {
            const LoadedImportPlan loaded = LoadedImportPlan::FromFile(PathToUtf8String(skp_path));
            if (loaded.ok() && loaded.plan() != nullptr) {
                std::size_t skewed_variant_count = 0;
                for (const PlannedMesh& m : loaded.plan()->meshes) {
                    if (m.is_skewed_variant) {
                        ++skewed_variant_count;
                    }
                }
                ctx.CheckEq(
                    skewed_variant_count,
                    std::size_t{0},
                    "[" + stem + "] non-skewed model has 0 skewed mesh variants");
            }
        }
    }
}

void TestScenesAsCameras(const std::filesystem::path& repo_root, TestContext& ctx) {
    constexpr double kPi = 3.14159265358979323846;
    auto angle_deg_between = [&](const Vec3d& a, const Vec3d& b) {
        const double la = std::sqrt(a.x * a.x + a.y * a.y + a.z * a.z);
        const double lb = std::sqrt(b.x * b.x + b.y * b.y + b.z * b.z);
        if (la <= 1e-12 || lb <= 1e-12) {
            return 180.0;
        }
        double c = (a.x * b.x + a.y * b.y + a.z * b.z) / (la * lb);
        if (c > 1.0) c = 1.0;
        if (c < -1.0) c = -1.0;
        return std::acos(c) * (180.0 / kPi);
    };

    // 1. Check all 15 test models against expected["views"]:
    // positions within 0.1 cm, angles within 0.1 deg, perspective/ortho mode, FOV / ortho height.
    const std::vector<std::string> all_models = {
        "attributes",
        "far_origin",
        "garden_studio",
        "garden_studio_su2017",
        "garden_studio_su2025",
        "hidden_tags",
        "mirrored_scaled",
        "nested_levels",
        "reimport_before_2021",
        "reimport_after_2021",
        "reimport_before_classic",
        "reimport_after_classic",
        "skewed",
        "two_sided",
        "unpainted",
    };

    for (const std::string& stem : all_models) {
        const std::filesystem::path skp_path = repo_root / "tests" / "models" / (stem + ".skp");
        const std::filesystem::path json_path = repo_root / "tests" / "expected" / (stem + ".json");
        json expected;
        if (!LoadExpectedJson(json_path, expected, ctx)) {
            continue;
        }

        const LoadedImportPlan loaded = LoadedImportPlan::FromFile(PathToUtf8String(skp_path));
        ctx.Check(loaded.ok() && loaded.plan() != nullptr, "[" + stem + "] loaded for scenes_as_cameras");
        if (!loaded.ok() || loaded.plan() == nullptr) {
            continue;
        }
        const ImportPlan& plan = *loaded.plan();
        const json& exp_views = expected.at("views");
        ctx.CheckEq(plan.cameras.size(), exp_views.size(), "[" + stem + "] camera count matches expected views");

        std::set<std::string> seen_uids;
        for (std::size_t i = 0; i < std::min(plan.cameras.size(), exp_views.size()); ++i) {
            const PlannedCamera& cam = plan.cameras[i];
            const json& ev = exp_views[i];
            const std::string pfx = "[" + stem + "/" + cam.name + "] ";

            ctx.CheckEq(cam.name, ev.at("name").get<std::string>(), pfx + "scene name");
            ctx.Check(seen_uids.insert(AsciiLower(cam.uid)).second, pfx + "unique camera uid: " + cam.uid);

            const Vec3d exp_eye{
                ev.at("eye_unreal_cm")[0].get<double>(),
                ev.at("eye_unreal_cm")[1].get<double>(),
                ev.at("eye_unreal_cm")[2].get<double>(),
            };
            const Vec3d exp_target{
                ev.at("target_unreal_cm")[0].get<double>(),
                ev.at("target_unreal_cm")[1].get<double>(),
                ev.at("target_unreal_cm")[2].get<double>(),
            };
            const Vec3d exp_up{
                ev.at("up")[0].get<double>(),
                ev.at("up")[1].get<double>(),
                ev.at("up")[2].get<double>(),
            };

            const double eye_dist = std::sqrt(
                (cam.eye_cm.x - exp_eye.x) * (cam.eye_cm.x - exp_eye.x) +
                (cam.eye_cm.y - exp_eye.y) * (cam.eye_cm.y - exp_eye.y) +
                (cam.eye_cm.z - exp_eye.z) * (cam.eye_cm.z - exp_eye.z));
            const double tgt_dist = std::sqrt(
                (cam.target_cm.x - exp_target.x) * (cam.target_cm.x - exp_target.x) +
                (cam.target_cm.y - exp_target.y) * (cam.target_cm.y - exp_target.y) +
                (cam.target_cm.z - exp_target.z) * (cam.target_cm.z - exp_target.z));
            ctx.Check(eye_dist <= 0.1, pfx + "eye_cm within 0.1 cm (err=" + std::to_string(eye_dist) + ")");
            ctx.Check(tgt_dist <= 0.1, pfx + "target_cm within 0.1 cm (err=" + std::to_string(tgt_dist) + ")");

            // Matrix translation matches eye_cm:
            ctx.CheckNear(cam.world_matrix_ue[12], cam.eye_cm.x, 1e-6, pfx + "matrix tx == eye_cm.x");
            ctx.CheckNear(cam.world_matrix_ue[13], cam.eye_cm.y, 1e-6, pfx + "matrix ty == eye_cm.y");
            ctx.CheckNear(cam.world_matrix_ue[14], cam.eye_cm.z, 1e-6, pfx + "matrix tz == eye_cm.z");

            // Forward and orthonormalized up angles match expected within 0.1 deg, and rotation matrix is proper (det == +1):
            // (Some classic SketchUp files store un-orthogonalized world-up [0, 0, 1] in page.up.)
            const Vec3d exp_fwd{
                exp_target.x - exp_eye.x,
                exp_target.y - exp_eye.y,
                exp_target.z - exp_eye.z,
            };
            const Vec3d exp_right{
                exp_up.y * exp_fwd.z - exp_up.z * exp_fwd.y,
                exp_up.z * exp_fwd.x - exp_up.x * exp_fwd.z,
                exp_up.x * exp_fwd.y - exp_up.y * exp_fwd.x,
            };
            const Vec3d exp_true_up{
                exp_fwd.y * exp_right.z - exp_fwd.z * exp_right.y,
                exp_fwd.z * exp_right.x - exp_fwd.x * exp_right.z,
                exp_fwd.x * exp_right.y - exp_fwd.y * exp_right.x,
            };
            const double fwd_err_deg = angle_deg_between(cam.forward, exp_fwd);
            const double up_err_deg = angle_deg_between(cam.up, exp_true_up);
            ctx.Check(fwd_err_deg <= 0.1, pfx + "forward angle within 0.1 deg (err=" + std::to_string(fwd_err_deg) + ")");
            ctx.Check(up_err_deg <= 0.1, pfx + "up angle within 0.1 deg (err=" + std::to_string(up_err_deg) + ")");

            const auto& m = cam.world_matrix_ue;
            const double det =
                m[0] * (m[5] * m[10] - m[6] * m[9]) -
                m[1] * (m[4] * m[10] - m[6] * m[8]) +
                m[2] * (m[4] * m[9] - m[5] * m[8]);
            ctx.CheckNear(det, 1.0, 1e-6, pfx + "camera rotation determinant == +1");

            const bool exp_parallel = ev.at("parallel").get<bool>();
            ctx.CheckEq(cam.parallel, exp_parallel, pfx + "parallel projection flag");
            ctx.CheckNear(cam.aspect_ratio, 16.0 / 9.0, 1e-6, pfx + "aspect_ratio == 16/9");

            if (exp_parallel) {
                const double exp_h = ev.at("ortho_height_cm").get<double>();
                ctx.CheckNear(cam.ortho_height_cm, exp_h, 0.1, pfx + "ortho_height_cm within 0.1 cm");
                ctx.CheckNear(cam.ortho_width_16_9_cm, exp_h * (16.0 / 9.0), 0.2, pfx + "ortho_width_16_9_cm == height * 16/9");
            } else {
                const double exp_vfov = ev.at("fov_vertical_degrees").get<double>();
                const double exp_hfov = ev.at("fov_horizontal_degrees_16_9").get<double>();
                ctx.CheckNear(cam.fov_vertical_deg, exp_vfov, 0.1, pfx + "fov_vertical_deg within 0.1 deg");
                ctx.CheckNear(cam.fov_horizontal_16_9_deg, exp_hfov, 0.1, pfx + "fov_horizontal_16_9_deg within 0.1 deg");
            }
        }
    }

    // 2. Synthetic edge cases:
    // - A scene with use_camera() == false (capture_flags bit 0 cleared) produces no camera.
    // - A scene without eye/target/up produces no camera.
    // - Duplicate scene names keep their exact label and get distinct deterministic UIDs.
    {
        openskp::InstancedScene synth;

        openskp::Page no_cam_flag;
        no_cam_flag.name = "Tag toggle only";
        no_cam_flag.eye = openskp::Vec3{100.0, 0.0, 100.0};
        no_cam_flag.target = openskp::Vec3{0.0, 0.0, 0.0};
        no_cam_flag.up = openskp::Vec3{0.0, 0.0, 1.0};
        no_cam_flag.capture_flags = std::uint32_t{0}; // PAGE_USE_CAMERA (0x001) cleared!

        openskp::Page missing_eye;
        missing_eye.name = "No eye";
        missing_eye.target = openskp::Vec3{0.0, 0.0, 0.0};
        missing_eye.up = openskp::Vec3{0.0, 0.0, 1.0};
        missing_eye.capture_flags = std::uint32_t{1};

        openskp::Page valid1;
        valid1.name = "View";
        valid1.eye = openskp::Vec3{100.0, -200.0, 50.0};
        valid1.target = openskp::Vec3{0.0, 0.0, 0.0};
        valid1.up = openskp::Vec3{0.0, 0.0, 1.0};
        valid1.fov = 40.0;
        valid1.capture_flags = std::uint32_t{1};

        openskp::Page valid2 = valid1;
        valid2.parallel = true;
        valid2.ortho_height = 500.0; // inches -> 1270.0 cm

        synth.pages = {no_cam_flag, missing_eye, valid1, valid2};

        const LoadedImportPlan loaded = LoadedImportPlan::FromScene(synth, "synth_cams");
        ctx.Check(loaded.ok() && loaded.plan() != nullptr, "synth_cams FromScene ok");
        if (loaded.ok() && loaded.plan() != nullptr) {
            const ImportPlan& sp = *loaded.plan();
            ctx.CheckEq(sp.scene_count, std::size_t{4}, "synth_cams scene_count counts all 4 pages");
            ctx.CheckEq(sp.cameras.size(), std::size_t{2}, "synth_cams emits only the 2 scenes that save a camera");
            if (sp.cameras.size() == 2) {
                ctx.CheckEq(sp.cameras[0].name, std::string("View"), "synth_cams cam[0] keeps exact name");
                ctx.CheckEq(sp.cameras[1].name, std::string("View"), "synth_cams cam[1] keeps exact name");
                ctx.Check(sp.cameras[0].uid != sp.cameras[1].uid, "synth_cams duplicate names get distinct UIDs");
                ctx.Check(!sp.cameras[0].parallel, "synth_cams cam[0] is perspective");
                ctx.Check(sp.cameras[1].parallel, "synth_cams cam[1] is parallel");
                ctx.CheckNear(sp.cameras[1].ortho_height_cm, 1270.0, 0.01, "synth_cams cam[1] ortho_height_cm == 500 * 2.54");
                ctx.CheckNear(sp.cameras[0].eye_cm.x, 254.0, 0.01, "synth_cams eye.x inches -> cm");
                ctx.CheckNear(sp.cameras[0].eye_cm.y, 508.0, 0.01, "synth_cams eye.y flipped and inches -> cm");
                ctx.CheckNear(sp.cameras[0].eye_cm.z, 127.0, 0.01, "synth_cams eye.z inches -> cm");
            }
        }
    }
}

void TestActorAttributes(const std::filesystem::path& repo_root, TestContext& ctx) {
    // 1. attributes.skp: verify every placement's Dynamic Component properties
    // ("dynamic_attributes.<key>") and attribute_dictionaries ("<dictionary>.<key>")
    // match tests/expected/attributes.json, including empty values, same key in two
    // dictionaries, non-English UTF-8 text, and zero extra attributes on Plain block (#14).
    {
        const std::filesystem::path skp_path = repo_root / "tests" / "models" / "attributes.skp";
        const std::filesystem::path json_path = repo_root / "tests" / "expected" / "attributes.json";
        json expected;
        if (LoadExpectedJson(json_path, expected, ctx)) {
            const LoadedImportPlan loaded = LoadedImportPlan::FromFile(PathToUtf8String(skp_path));
            ctx.Check(loaded.ok() && loaded.plan() != nullptr, "attributes.skp loaded");
            if (loaded.ok() && loaded.plan() != nullptr) {
                const ImportPlan& plan = *loaded.plan();

                std::map<std::string, std::map<std::string, std::string>> actual_by_path;
                auto walk = [&](auto& self, const PlannedNode& node, const std::string& path) -> void {
                    ctx.CheckEq(
                        node.skipped_reserved_attribute_keys.size(),
                        std::size_t{0},
                        "attributes.skp [" + path + "] has 0 skipped reserved keys");
                    if (!node.attributes.empty()) {
                        auto& kv_map = actual_by_path[path];
                        for (const PlannedAttribute& a : node.attributes) {
                            kv_map[a.key] = a.value;
                        }
                    }
                    for (const PlannedNode& child : node.children) {
                        self(self, child, path + "/" + child.source_name);
                    }
                };
                walk(walk, plan.root_node, plan.root_node.source_name);

                std::map<std::string, std::map<std::string, std::string>> expected_by_path;
                for (const json& entry : expected.at("attributes")) {
                    const std::string path = entry.at("path").get<std::string>();
                    auto& kv_map = expected_by_path[path];
                    if (entry.contains("properties")) {
                        for (auto it = entry.at("properties").begin(); it != entry.at("properties").end(); ++it) {
                            kv_map["dynamic_attributes." + it.key()] = it.value().get<std::string>();
                        }
                    }
                    if (entry.contains("attribute_dictionaries")) {
                        for (auto dit = entry.at("attribute_dictionaries").begin();
                             dit != entry.at("attribute_dictionaries").end();
                             ++dit) {
                            const std::string dict_name = dit.key();
                            for (auto kit = dit.value().begin(); kit != dit.value().end(); ++kit) {
                                kv_map[dict_name + "." + kit.key()] = kit.value().get<std::string>();
                            }
                        }
                    }
                }

                ctx.CheckEq(
                    actual_by_path.size(),
                    expected_by_path.size(),
                    "attributes.skp node count with attributes == 3 (Plain block has none)");
                ctx.Check(
                    actual_by_path.find("ROOT/Plain block") == actual_by_path.end(),
                    "attributes.skp Plain block has no attributes");

                for (const auto& exp_pair : expected_by_path) {
                    const auto act_it = actual_by_path.find(exp_pair.first);
                    ctx.Check(act_it != actual_by_path.end(), "attributes.skp found node " + exp_pair.first);
                    if (act_it == actual_by_path.end()) {
                        continue;
                    }
                    ctx.CheckEq(
                        act_it->second.size(),
                        exp_pair.second.size(),
                        "attributes.skp [" + exp_pair.first + "] attribute key count");
                    for (const auto& kv : exp_pair.second) {
                        const auto val_it = act_it->second.find(kv.first);
                        ctx.Check(
                            val_it != act_it->second.end(),
                            "attributes.skp [" + exp_pair.first + "] has key '" + kv.first + "'");
                        if (val_it != act_it->second.end()) {
                            ctx.CheckEq(
                                val_it->second,
                                kv.second,
                                "attributes.skp [" + exp_pair.first + "] key '" + kv.first + "' value");
                        }
                    }
                }
            }
        }
    }

    // 2. All other 14 test models have zero SketchUp attributes (no regressions).
    const std::vector<std::string> non_attr_models = {
        "far_origin",
        "garden_studio",
        "garden_studio_su2017",
        "garden_studio_su2025",
        "hidden_tags",
        "mirrored_scaled",
        "nested_levels",
        "reimport_before_2021",
        "reimport_after_2021",
        "reimport_before_classic",
        "reimport_after_classic",
        "skewed",
        "two_sided",
        "unpainted",
    };
    for (const std::string& stem : non_attr_models) {
        const std::filesystem::path skp_path = repo_root / "tests" / "models" / (stem + ".skp");
        const LoadedImportPlan loaded = LoadedImportPlan::FromFile(PathToUtf8String(skp_path));
        ctx.Check(loaded.ok() && loaded.plan() != nullptr, "[" + stem + "] loaded for attribute absence check");
        if (!loaded.ok() || loaded.plan() == nullptr) {
            continue;
        }
        std::size_t total_attrs = 0;
        auto count_attrs = [&](auto& self, const PlannedNode& node) -> void {
            total_attrs += node.attributes.size();
            for (const PlannedNode& c : node.children) {
                self(self, c);
            }
        };
        count_attrs(count_attrs, loaded.plan()->root_node);
        ctx.CheckEq(total_attrs, std::size_t{0}, "[" + stem + "] has 0 SketchUp attributes");
    }

    // 3. Reserved prefix guard (#14 review): SketchUp dictionaries named "OpenSKP" (any case)
    // or starting with "Interchange" (any case) must never overwrite plugin/Interchange metadata;
    // colliding keys are skipped and recorded in skipped_reserved_attribute_keys while safe keys stay.
    {
        openskp::InstancedScene synth;
        openskp::InstancedNode item;
        item.name = "Guarded part";
        item.definition_name = "Part";
        item.properties["fire_rating"] = "EI60";
        item.attribute_dictionaries["BIM"]["sku"] = "SAFE-1";
        item.attribute_dictionaries["OpenSKP"]["PlacementUid"] = "hijack";
        item.attribute_dictionaries["openskp"]["SketchUpName"] = "hijack_lower";
        item.attribute_dictionaries["Interchange"]["FactoryNodeUid"] = "hijack_ic";
        item.attribute_dictionaries["InterchangeCustom"]["foo"] = "hijack_ic_prefix";
        synth.scene_hierarchy.children.push_back(std::move(item));

        const LoadedImportPlan loaded = LoadedImportPlan::FromScene(synth, "reserved_guard");
        ctx.Check(loaded.ok() && loaded.plan() != nullptr, "reserved_guard FromScene ok");
        if (loaded.ok() && loaded.plan() != nullptr) {
            const PlannedNode& n = loaded.plan()->root_node.children[0];
            ctx.CheckEq(n.attributes.size(), std::size_t{2}, "reserved_guard keeps only 2 safe attributes");
            if (n.attributes.size() == 2) {
                ctx.CheckEq(n.attributes[0].key, std::string("BIM.sku"), "safe attr[0] key");
                ctx.CheckEq(n.attributes[0].value, std::string("SAFE-1"), "safe attr[0] value");
                ctx.CheckEq(n.attributes[1].key, std::string("dynamic_attributes.fire_rating"), "safe attr[1] key");
                ctx.CheckEq(n.attributes[1].value, std::string("EI60"), "safe attr[1] value");
            }
            ctx.CheckEq(
                n.skipped_reserved_attribute_keys.size(),
                std::size_t{4},
                "reserved_guard recorded all 4 colliding OpenSKP/Interchange keys");
            for (const PlannedAttribute& a : n.attributes) {
                const std::string low = AsciiLower(a.key);
                ctx.Check(low.rfind("openskp.", 0) != 0, "reserved_guard no OpenSKP.* key leaked");
                ctx.Check(low.rfind("interchange", 0) != 0, "reserved_guard no Interchange* key leaked");
            }
        }
    }
}

void TestAllTestModels(const std::filesystem::path& repo_root, TestContext& ctx) {
    const std::vector<std::string> stems = {
        "far_origin",
        "garden_studio",
        "garden_studio_su2017",
        "garden_studio_su2025",
        "hidden_tags",
        "mirrored_scaled",
        "nested_levels",
        "reimport_before_2021",
        "reimport_after_2021",
        "reimport_before_classic",
        "reimport_after_classic",
        "two_sided",
        "unpainted",
    };

    for (const std::string& stem : stems) {
        const std::filesystem::path skp_path = repo_root / "tests" / "models" / (stem + ".skp");
        const std::filesystem::path json_path = repo_root / "tests" / "expected" / (stem + ".json");

        json expected;
        if (!LoadExpectedJson(json_path, expected, ctx)) {
            continue;
        }

        const LoadedImportPlan loaded = LoadedImportPlan::FromFile(PathToUtf8String(skp_path));
        ctx.Check(
            loaded.ok() && loaded.plan() != nullptr,
            "[" + stem + "] LoadedImportPlan::FromFile succeeded: " + std::string(loaded.error()));
        if (!loaded.ok() || loaded.plan() == nullptr) {
            continue;
        }

        VerifyPlanAgainstExpectedJson(stem, *loaded.plan(), expected, ctx);
    }
}

} // namespace

int main(int argc, char** argv) {
    const std::filesystem::path repo_root(OPENSKP_REPO_ROOT);
    const std::string filter = (argc >= 2) ? std::string(argv[1]) : std::string("all");

    TestContext ctx;
    bool ran_any = false;

    if (filter == "all" || filter == "garden_studio_plan") {
        ran_any = true;
        TestGardenStudioPlan(repo_root, ctx);
    }
    if (filter == "all" || filter == "garden_studio_triangle_winding") {
        ran_any = true;
        TestGardenStudioTriangleWinding(repo_root, ctx);
    }
    if (filter == "all" || filter == "material_naming_d20") {
        ran_any = true;
        TestMaterialNamingD20(repo_root, ctx);
    }
    if (filter == "all" || filter == "front_and_back_faces") {
        ran_any = true;
        TestFrontAndBackFaces(repo_root, ctx);
    }
    if (filter == "all" || filter == "nested_and_mirrored_plans") {
        ran_any = true;
        TestNestedAndMirroredPlans(repo_root, ctx);
    }
    if (filter == "all" || filter == "tags_and_hidden_things") {
        ran_any = true;
        TestTagsAndHiddenThings(repo_root, ctx);
    }
    if (filter == "all" || filter == "reimport_determinism") {
        ran_any = true;
        TestReimportDeterminism(repo_root, ctx);
    }
    if (filter == "all" || filter == "damaged_files") {
        ran_any = true;
        TestDamagedFiles(repo_root, ctx);
    }
    if (filter == "all" || filter == "names_and_damaged_files") {
        ran_any = true;
        TestNamesAndDamagedFiles(repo_root, ctx);
    }
    if (filter == "all" || filter == "far_origin_mesh_origin") {
        ran_any = true;
        TestFarOriginMeshOrigin(repo_root, ctx);
    }
    if (filter == "all" || filter == "placement_ids") {
        ran_any = true;
        TestPlacementIds(repo_root, ctx);
    }
    if (filter == "all" || filter == "skewed_parts") {
        ran_any = true;
        TestSkewedParts(repo_root, ctx);
    }
    if (filter == "all" || filter == "scenes_as_cameras") {
        ran_any = true;
        TestScenesAsCameras(repo_root, ctx);
    }
    if (filter == "all" || filter == "actor_attributes") {
        ran_any = true;
        TestActorAttributes(repo_root, ctx);
    }
    if (filter == "all" || filter == "all_test_models") {
        ran_any = true;
        TestAllTestModels(repo_root, ctx);
    }

    if (!ran_any) {
        std::cerr << "Unknown test suite: " << filter << "\n";
        return 2;
    }

    if (ctx.failures > 0) {
        std::cerr << "FAILED (" << ctx.failures << " failure(s)) in " << filter << "\n";
        return 1;
    }

    std::cout << "ok    " << filter << "\n";
    return 0;
}
