// Copyright (c) 2026 Noor Ali and Ahsan Mehmood (OpenSKP). MIT License.

#include "OpenSKPCore/ImportPlan.h"

#include <algorithm>
#include <cmath>
#include <exception>
#include <filesystem>
#include <limits>
#include <map>
#include <new>
#include <set>
#include <stdexcept>
#include <string>
#include <unordered_map>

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

std::string PathToUtf8(const std::filesystem::path& path) {
    const auto u8 = path.u8string();
    return std::string(reinterpret_cast<const char*>(u8.data()), u8.size());
}

unsigned char FoldAsciiLower(unsigned char c) noexcept {
    return (c >= 'A' && c <= 'Z') ? static_cast<unsigned char>(c - 'A' + 'a') : c;
}

std::string AsciiLowerKey(std::string_view s) {
    std::string key;
    key.reserve(s.size());
    for (char ch : s) {
        key.push_back(static_cast<char>(FoldAsciiLower(static_cast<unsigned char>(ch))));
    }
    return key;
}

bool UnsignedLexLess(std::string_view a, std::string_view b) noexcept {
    return std::lexicographical_compare(
        a.begin(), a.end(),
        b.begin(), b.end(),
        [](char ca, char cb) {
            return static_cast<unsigned char>(ca) < static_cast<unsigned char>(cb);
        });
}

struct UnsignedLexCompare {
    bool operator()(std::string_view a, std::string_view b) const noexcept {
        return UnsignedLexLess(a, b);
    }
};

bool EqualsAsciiIgnoreCase(std::string_view a, std::string_view b) noexcept {
    if (a.size() != b.size()) {
        return false;
    }
    for (std::size_t i = 0; i < a.size(); ++i) {
        if (FoldAsciiLower(static_cast<unsigned char>(a[i])) !=
            FoldAsciiLower(static_cast<unsigned char>(b[i]))) {
            return false;
        }
    }
    return true;
}

bool IsAllowedUnrealAsciiAssetChar(unsigned char c) noexcept {
    return (c >= 'A' && c <= 'Z') ||
           (c >= 'a' && c <= 'z') ||
           (c >= '0' && c <= '9') ||
           c == '_' ||
           c == '-';
}

std::string NormalizePlacementGuid(std::string_view raw_guid) {
    std::string out;
    out.reserve(raw_guid.size());
    for (char ch : raw_guid) {
        const unsigned char uc = static_cast<unsigned char>(ch);
        if (uc <= 0x20) {
            continue;
        }
        if (uc >= 'a' && uc <= 'z') {
            out.push_back(static_cast<char>(uc - 'a' + 'A'));
        } else if (IsAllowedUnrealAsciiAssetChar(uc)) {
            out.push_back(ch);
        } else {
            out.push_back('_');
        }
    }
    return out;
}

int ColorFloatToByte255(double value) noexcept {
    if (!std::isfinite(value)) {
        return 0;
    }
    const double clamped = value < 0.0 ? 0.0 : (value > 1.0 ? 1.0 : value);
    return static_cast<int>(std::lround(clamped * 255.0));
}

float ClampUnitFloat(double value) noexcept {
    if (!std::isfinite(value)) {
        return 0.0f;
    }
    if (value < 0.0) {
        return 0.0f;
    }
    if (value > 1.0) {
        return 1.0f;
    }
    return static_cast<float>(value);
}

struct MaterialSortEntry {
    std::size_t library_index = 0;
    std::string base_name;
    bool has_sketchup_name = false;
    std::string source_name;
    bool double_sided = false;
    std::array<int, 4> rgba_255{255, 255, 255, 255};
    bool has_texture = false;
    std::string texture_filename;
    MaterialAlphaMode alpha_mode = MaterialAlphaMode::Opaque;
    PlannedMaterial planned;
};

// Fixed material collision ordering from D-20 (SPEC section 8):
// 1. Named in SketchUp before unnamed
// 2. SketchUp name in character code order
// 3. One-sided before Two Sided
// 4. sRGB colour rounded to 0..255 (R, G, B, A), lowest first
// 5. No texture before textured, then by texture filename
// 6. Opaque, then Masked, then Translucent
//
// Final implementation tie-break (not one of the six D-20 rules): when all six
// keys above are equal, the materials are indistinguishable in every property
// and preserve `library_index`, as SPEC section 8 notes ("Materials that are
// still equal look the same in every way and keep the library's order").
bool MaterialD20Less(const MaterialSortEntry& a, const MaterialSortEntry& b) noexcept {
    if (a.has_sketchup_name != b.has_sketchup_name) {
        return a.has_sketchup_name;
    }
    if (a.source_name != b.source_name) {
        return UnsignedLexLess(a.source_name, b.source_name);
    }
    if (a.double_sided != b.double_sided) {
        return !a.double_sided;
    }
    if (a.rgba_255 != b.rgba_255) {
        return a.rgba_255 < b.rgba_255;
    }
    if (a.has_texture != b.has_texture) {
        return !a.has_texture;
    }
    if (a.has_texture && a.texture_filename != b.texture_filename) {
        return UnsignedLexLess(a.texture_filename, b.texture_filename);
    }
    if (a.alpha_mode != b.alpha_mode) {
        return static_cast<int>(a.alpha_mode) < static_cast<int>(b.alpha_mode);
    }
    return a.library_index < b.library_index;
}

std::array<double, 16> ConvertGltfMatrixToUnrealRowMatrix(const std::array<double, 16>& gltf_col) noexcept {
    // OpenSKP stores node.matrix as a 16-element column-major glTF matrix in metres, Y up.
    // Swapping axes 1 (Y) and 2 (Z), scaling translation by 100 (m -> cm), and transposing
    // into Unreal's row-vector FMatrix layout (M[r][c] = out[r * 4 + c]):
    constexpr std::size_t kPerm[3] = {0, 2, 1};
    std::array<double, 16> ue_row{};

    for (std::size_t r = 0; r < 3; ++r) {
        const std::size_t src_col = kPerm[r];
        for (std::size_t c = 0; c < 3; ++c) {
            ue_row[r * 4 + c] = gltf_col[src_col * 4 + kPerm[c]];
        }
        ue_row[r * 4 + 3] = gltf_col[src_col * 4 + 3];
    }

    for (std::size_t c = 0; c < 3; ++c) {
        ue_row[3 * 4 + c] = gltf_col[3 * 4 + kPerm[c]] * 100.0;
    }
    ue_row[15] = gltf_col[15];
    return ue_row;
}

std::array<double, 16> MultiplyRowMatrices(
    const std::array<double, 16>& a,
    const std::array<double, 16>& b) noexcept {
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
}

Vec3d TransformPointRowMatrix(const Vec3f& pt, const std::array<double, 16>& m) noexcept {
    const double x = static_cast<double>(pt.x);
    const double y = static_cast<double>(pt.y);
    const double z = static_cast<double>(pt.z);
    return Vec3d{
        x * m[0] + y * m[4] + z * m[8] + m[12],
        x * m[1] + y * m[5] + z * m[9] + m[13],
        x * m[2] + y * m[6] + z * m[10] + m[14],
    };
}

ImportPlan BuildPlanFromScene(const openskp::InstancedScene& scene, std::string model_name) {
    ImportPlan plan;
    plan.model_name = model_name.empty() ? std::string("Model") : std::move(model_name);
    plan.scene_count = scene.pages.size();

    if (scene.bounds.has_value()) {
        plan.has_bounds = true;
        plan.bounds_min_cm = Vec3d{
            scene.bounds->min[0] * 100.0,
            scene.bounds->min[2] * 100.0,
            scene.bounds->min[1] * 100.0,
        };
        plan.bounds_max_cm = Vec3d{
            scene.bounds->max[0] * 100.0,
            scene.bounds->max[2] * 100.0,
            scene.bounds->max[1] * 100.0,
        };
    }

    // 1. Textures (library order, unique case-insensitive asset names from filename stem).
    plan.textures.resize(scene.textures.size());
    std::vector<std::string> texture_base_names(scene.textures.size());
    for (std::size_t i = 0; i < scene.textures.size(); ++i) {
        const auto& src_tex = scene.textures[i];
        const std::string stem = PathToUtf8(PathFromUtf8(src_tex.filename).stem());
        texture_base_names[i] = SanitizeUnrealAssetName(stem, "Texture");
        plan.textures[i].filename = src_tex.filename;
        plan.textures[i].mime_type = src_tex.mime_type;
        plan.textures[i].bytes = src_tex.data;
    }
    std::vector<std::string> texture_asset_names = AssignUniqueAssetNamesInOrder(texture_base_names);
    for (std::size_t i = 0; i < plan.textures.size(); ++i) {
        plan.textures[i].asset_name = std::move(texture_asset_names[i]);
    }

    // 2. Materials (D-17 sRGB + linear colours, D-20 fixed collision ordering
    // grouped case-insensitively because Unreal package paths ignore case).
    std::map<std::string, std::vector<MaterialSortEntry>, UnsignedLexCompare> material_groups;
    for (std::size_t i = 0; i < scene.gltf_materials.size(); ++i) {
        const auto& src_mat = scene.gltf_materials[i];
        const auto& pbr = src_mat.pbr_metallic_roughness;

        MaterialSortEntry entry;
        entry.library_index = i;
        entry.has_sketchup_name = !src_mat.name.empty();
        entry.source_name = src_mat.name;
        entry.base_name = entry.has_sketchup_name
            ? SanitizeUnrealAssetName(src_mat.name, "Default")
            : std::string("Default");
        entry.double_sided = src_mat.double_sided;

        for (std::size_t c = 0; c < 4; ++c) {
            entry.rgba_255[c] = ColorFloatToByte255(pbr.base_color_factor[c]);
            entry.planned.base_color_srgb[c] = ClampUnitFloat(pbr.base_color_factor[c]);
        }

        if (pbr.base_color_texture.has_value() && *pbr.base_color_texture < scene.textures.size()) {
            entry.has_texture = true;
            entry.texture_filename = scene.textures[*pbr.base_color_texture].filename;
            entry.planned.texture_index = *pbr.base_color_texture;
        }

        entry.planned.colorized = src_mat.colorized;
        if (entry.has_texture && !src_mat.colorized) {
            // Non-colorized textured material: BaseColorFactor = (1, 1, 1, alpha), matching OpenSKP's glTF writer.
            entry.planned.base_color_linear = {
                1.0f,
                1.0f,
                1.0f,
                entry.planned.base_color_srgb[3],
            };
        } else {
            // Untextured or colorized textured material: convert RGB from sRGB to linear, keep alpha unchanged.
            entry.planned.base_color_linear = {
                SrgbToLinearChannel(entry.planned.base_color_srgb[0]),
                SrgbToLinearChannel(entry.planned.base_color_srgb[1]),
                SrgbToLinearChannel(entry.planned.base_color_srgb[2]),
                entry.planned.base_color_srgb[3],
            };
        }

        if (pbr.base_color_factor[3] < 1.0) {
            entry.alpha_mode = MaterialAlphaMode::Translucent;
        } else if (entry.has_texture) {
            entry.alpha_mode = MaterialAlphaMode::Masked;
        } else {
            entry.alpha_mode = MaterialAlphaMode::Opaque;
        }

        entry.planned.source_name = src_mat.name;
        entry.planned.double_sided = src_mat.double_sided;
        entry.planned.alpha_mode = entry.alpha_mode;

        const std::string group_key = AsciiLowerKey(entry.base_name);
        material_groups[group_key].push_back(std::move(entry));
    }

    std::set<std::string, UnsignedLexCompare> used_material_keys;
    for (auto& kv : material_groups) {
        auto& group = kv.second;
        std::sort(group.begin(), group.end(), MaterialD20Less);
        group[0].planned.asset_name = group[0].base_name;
        used_material_keys.insert(kv.first);
    }

    std::vector<MaterialSortEntry> all_materials;
    all_materials.reserve(scene.gltf_materials.size());
    for (auto& kv : material_groups) {
        auto& group = kv.second;
        std::size_t suffix = 2;
        for (std::size_t k = 1; k < group.size(); ++k) {
            std::string candidate;
            std::string candidate_key;
            do {
                candidate = group[k].base_name + "_" + std::to_string(suffix);
                candidate_key = AsciiLowerKey(candidate);
                ++suffix;
            } while (used_material_keys.find(candidate_key) != used_material_keys.end());
            used_material_keys.insert(std::move(candidate_key));
            group[k].planned.asset_name = std::move(candidate);
        }
        for (auto& item : group) {
            all_materials.push_back(std::move(item));
        }
    }

    std::sort(
        all_materials.begin(),
        all_materials.end(),
        [](const MaterialSortEntry& a, const MaterialSortEntry& b) {
            return AsciiCaseInsensitiveLess(a.planned.asset_name, b.planned.asset_name);
        });

    std::vector<std::size_t> raw_material_to_plan_index(scene.gltf_materials.size(), 0);
    plan.materials.resize(all_materials.size());
    for (std::size_t i = 0; i < all_materials.size(); ++i) {
        raw_material_to_plan_index[all_materials[i].library_index] = i;
        plan.materials[i] = std::move(all_materials[i].planned);
    }

    // 3. Meshes (one per mesh_resource, loose root geometry named after the file,
    // sections ordered A to Z by material asset_name).
    std::vector<std::string> mesh_base_names(scene.mesh_resources.size());
    for (std::size_t i = 0; i < scene.mesh_resources.size(); ++i) {
        const auto& res = scene.mesh_resources[i];
        const bool is_root_loose = !res.definition_id.has_value();
        mesh_base_names[i] = is_root_loose
            ? SanitizeUnrealAssetName(plan.model_name, "Model")
            : SanitizeUnrealAssetName(res.definition_name, "Mesh");
    }
    std::vector<std::string> mesh_asset_names = AssignUniqueAssetNamesInOrder(mesh_base_names);

    std::unordered_map<std::string, std::size_t> mesh_index_by_id;
    plan.meshes.resize(scene.mesh_resources.size());

    for (std::size_t i = 0; i < scene.mesh_resources.size(); ++i) {
        const auto& res = scene.mesh_resources[i];
        PlannedMesh& mesh = plan.meshes[i];
        mesh.resource_id = res.id;
        mesh.definition_name = res.definition_name;
        mesh.is_root_loose_geometry = !res.definition_id.has_value();
        mesh.asset_name = std::move(mesh_asset_names[i]);
        mesh_index_by_id[res.id] = i;

        mesh.sections.reserve(res.primitives.size());
        std::unordered_map<std::size_t, std::size_t> section_index_by_material;

        for (std::size_t prim_idx = 0; prim_idx < res.primitives.size(); ++prim_idx) {
            const auto& prim = res.primitives[prim_idx];
            if (prim.material_index >= raw_material_to_plan_index.size()) {
                throw std::out_of_range(
                    "mesh resource '" + res.id + "' primitive " + std::to_string(prim_idx) +
                    " references out-of-range material_index " + std::to_string(prim.material_index) +
                    " (material count: " + std::to_string(raw_material_to_plan_index.size()) + ")");
            }

            const std::size_t mapped_mat_idx = raw_material_to_plan_index[prim.material_index];
            PlannedSection* sec_ptr = nullptr;
            const auto sec_it = section_index_by_material.find(mapped_mat_idx);
            if (sec_it != section_index_by_material.end()) {
                sec_ptr = &mesh.sections[sec_it->second];
            } else {
                section_index_by_material[mapped_mat_idx] = mesh.sections.size();
                PlannedSection new_sec;
                new_sec.material_index = mapped_mat_idx;
                new_sec.slot_name = plan.materials[mapped_mat_idx].asset_name;
                new_sec.material_source_name = plan.materials[mapped_mat_idx].source_name;
                mesh.sections.push_back(std::move(new_sec));
                sec_ptr = &mesh.sections.back();
            }
            PlannedSection& sec = *sec_ptr;

            const std::size_t vert_offset = sec.positions_cm.size();
            const std::size_t vert_count = prim.positions.size() / 3;
            sec.positions_cm.resize(vert_offset + vert_count);
            for (std::size_t v = 0; v < vert_count; ++v) {
                const float x_m = prim.positions[v * 3 + 0];
                const float y_m = prim.positions[v * 3 + 1];
                const float z_m = prim.positions[v * 3 + 2];
                sec.positions_cm[vert_offset + v] = Vec3f{x_m * 100.0f, z_m * 100.0f, y_m * 100.0f};
            }

            const std::size_t norm_count = prim.normals.size() / 3;
            sec.normals.resize(vert_offset + vert_count);
            for (std::size_t v = 0; v < vert_count; ++v) {
                if (v < norm_count) {
                    const float nx = prim.normals[v * 3 + 0];
                    const float ny = prim.normals[v * 3 + 1];
                    const float nz = prim.normals[v * 3 + 2];
                    const float ux = nx;
                    const float uy = nz;
                    const float uz = ny;
                    const float len = std::sqrt(ux * ux + uy * uy + uz * uz);
                    if (len > 1e-12f) {
                        sec.normals[vert_offset + v] = Vec3f{ux / len, uy / len, uz / len};
                    } else {
                        sec.normals[vert_offset + v] = Vec3f{0.0f, 0.0f, 1.0f};
                    }
                } else {
                    sec.normals[vert_offset + v] = Vec3f{0.0f, 0.0f, 1.0f};
                }
            }

            const std::size_t uv_count = prim.uvs.size() / 2;
            sec.uvs.resize(vert_offset + vert_count);
            for (std::size_t v = 0; v < vert_count; ++v) {
                if (v < uv_count) {
                    // OpenSKP emits SketchUp's bottom-left UV origin (+V upward); Unreal samples
                    // UTexture2D from a top-left UV origin (+V downward) (SPEC section 6).
                    sec.uvs[vert_offset + v] = Vec2f{prim.uvs[v * 2 + 0], 1.0f - prim.uvs[v * 2 + 1]};
                }
            }

            // Keep triangle corner order (i0, i1, i2) unchanged (SPEC section 4), offsetting indices into the section.
            const std::uint32_t idx_offset = static_cast<std::uint32_t>(vert_offset);
            const std::size_t old_idx_count = sec.indices.size();
            sec.indices.resize(old_idx_count + prim.indices.size());
            for (std::size_t k = 0; k < prim.indices.size(); ++k) {
                sec.indices[old_idx_count + k] = prim.indices[k] + idx_offset;
            }
            sec.back_triangle_count += prim.back_triangles.size();
            sec.unpainted_back = sec.unpainted_back || prim.unpainted_back;

            const std::size_t tri_count = prim.indices.size() / 3;
            mesh.triangle_count += tri_count;
            mesh.back_triangle_count += prim.back_triangles.size();
            mesh.vertex_count += vert_count;
        }

        // Order sections A to Z by the material's asset name (SPEC section 5).
        std::sort(
            mesh.sections.begin(),
            mesh.sections.end(),
            [](const PlannedSection& a, const PlannedSection& b) {
                return AsciiCaseInsensitiveLess(a.slot_name, b.slot_name);
            });

        plan.total_sections += mesh.sections.size();
        plan.total_triangles += mesh.triangle_count;
        plan.total_back_triangles += mesh.back_triangle_count;
        plan.total_vertices += mesh.vertex_count;
    }

    // 4. Scene hierarchy and placement statistics.
    std::map<std::string, std::size_t, UnsignedLexCompare> tag_node_counts;

    auto is_tag_switched_off = [&](const std::string& tag_name) -> bool {
        if (tag_name.empty()) {
            return false;
        }
        const auto it = scene.layer_hidden.find(tag_name);
        return (it != scene.layer_hidden.end()) ? it->second : false;
    };

    auto convert_node = [&](auto& self,
                            const openskp::InstancedNode& src_node,
                            std::size_t depth,
                            const std::string& node_uid,
                            bool parent_effective_visible) -> PlannedNode {
        PlannedNode out;
        out.uid = node_uid;
        out.source_guid = (depth == 0) ? std::string() : NormalizePlacementGuid(src_node.guid);
        out.source_name = src_node.name;
        out.actor_label = (depth == 0) ? plan.model_name : src_node.name;
        out.name_is_generated = src_node.name_is_generated;
        out.definition_name = src_node.definition_name;
        out.tag = src_node.layer;
        out.hidden = src_node.hidden.value_or(false);
        out.local_matrix_ue = ConvertGltfMatrixToUnrealRowMatrix(src_node.matrix);

        if (src_node.mesh_resource_id.has_value()) {
            const auto it = mesh_index_by_id.find(*src_node.mesh_resource_id);
            if (it != mesh_index_by_id.end()) {
                out.mesh_index = it->second;
                plan.meshes[it->second].placed_count += 1;
            }
        }

        if (depth == 0) {
            out.tag_hidden = false;
            out.ancestor_hidden = false;
            out.effective_visible = true;
        } else {
            out.tag_hidden = is_tag_switched_off(out.tag);
            out.ancestor_hidden = !parent_effective_visible;
            out.effective_visible = !out.hidden && !out.tag_hidden && !out.ancestor_hidden;

            plan.total_nodes += 1;
            if (depth > plan.max_depth) {
                plan.max_depth = depth;
            }
            if (out.hidden) {
                plan.hidden_nodes += 1;
            }
            if (!out.effective_visible) {
                plan.not_visible_nodes += 1;
            }
            if (out.mesh_index.has_value()) {
                plan.nodes_with_mesh += 1;
            }
            tag_node_counts[out.tag] += 1;
        }

        std::unordered_map<std::string, std::size_t> sibling_guid_ordinals;
        std::unordered_map<std::string, std::size_t> sibling_path_ordinals;
        std::set<std::string, UnsignedLexCompare> used_sibling_tokens_lower;
        out.children.reserve(src_node.children.size());
        for (const auto& child : src_node.children) {
            // Hierarchical placement ID (SPEC section 10):
            // - SketchUp 2021+ / VFF placements carry InstancedNode::guid (unique within the owning
            //   definition, so prefixed with parent_uid to stay unique across repeated component instances).
            // - Classic pre-2021 placements have no GUID and fall back to (parent, definition, sibling_ord).
            const std::string norm_guid = NormalizePlacementGuid(child.guid);
            std::string token;
            if (!norm_guid.empty()) {
                std::size_t dup_ord = sibling_guid_ordinals[AsciiLowerKey(norm_guid)]++;
                token = (dup_ord == 0)
                    ? ("g_" + norm_guid)
                    : ("g_" + norm_guid + "_" + std::to_string(dup_ord));
                while (used_sibling_tokens_lower.find(AsciiLowerKey(token)) != used_sibling_tokens_lower.end()) {
                    ++dup_ord;
                    token = "g_" + norm_guid + "_" + std::to_string(dup_ord);
                }
            } else {
                const std::string key_raw = !child.definition_name.empty() ? child.definition_name : child.name;
                const std::string key = SanitizeUnrealAssetName(key_raw, "Node");
                const std::string key_lower = AsciiLowerKey(key);
                std::size_t& ord_ref = sibling_path_ordinals[key_lower];
                std::size_t ord = ord_ref++;
                token = "p_" + key + "_" + std::to_string(ord);
                while (used_sibling_tokens_lower.find(AsciiLowerKey(token)) != used_sibling_tokens_lower.end()) {
                    ord = ord_ref++;
                    token = "p_" + key + "_" + std::to_string(ord);
                }
            }
            used_sibling_tokens_lower.insert(AsciiLowerKey(token));
            const std::string child_uid = node_uid + "/" + token;
            out.children.push_back(self(self, child, depth + 1, child_uid, out.effective_visible));
        }

        return out;
    };

    plan.root_node = convert_node(convert_node, scene.scene_hierarchy, 0, "root", true);

    // 5. Tags sorted A to Z.
    std::map<std::string, bool, UnsignedLexCompare> all_tags;
    for (const auto& kv : scene.layer_hidden) {
        all_tags[kv.first] = kv.second;
    }
    for (const auto& kv : tag_node_counts) {
        if (!kv.first.empty() && all_tags.find(kv.first) == all_tags.end()) {
            all_tags[kv.first] = false;
        }
    }
    plan.tags.reserve(all_tags.size());
    for (const auto& kv : all_tags) {
        PlannedTag tag;
        tag.name = kv.first;
        tag.hidden = kv.second;
        const auto cnt_it = tag_node_counts.find(kv.first);
        tag.node_count = (cnt_it != tag_node_counts.end()) ? cnt_it->second : 0;
        plan.tags.push_back(std::move(tag));
    }

    return plan;
}

} // namespace

const char* MaterialAlphaModeToGltfString(MaterialAlphaMode mode) noexcept {
    switch (mode) {
    case MaterialAlphaMode::Opaque:
        return "OPAQUE";
    case MaterialAlphaMode::Masked:
        return "MASK";
    case MaterialAlphaMode::Translucent:
        return "BLEND";
    }
    return "OPAQUE";
}

const char* SelectParentMaterialAssetName(
    MaterialAlphaMode alpha_mode,
    bool double_sided) noexcept {
    switch (alpha_mode) {
    case MaterialAlphaMode::Opaque:
        return double_sided ? "M_OpenSKP_Opaque_TwoSided" : "M_OpenSKP_Opaque";
    case MaterialAlphaMode::Masked:
        return double_sided ? "M_OpenSKP_Masked_TwoSided" : "M_OpenSKP_Masked";
    case MaterialAlphaMode::Translucent:
        return double_sided ? "M_OpenSKP_Translucent_TwoSided" : "M_OpenSKP_Translucent";
    }
    return double_sided ? "M_OpenSKP_Opaque_TwoSided" : "M_OpenSKP_Opaque";
}

float SrgbToLinearChannel(float srgb) noexcept {
    if (!std::isfinite(srgb) || srgb <= 0.0f) {
        return 0.0f;
    }
    if (srgb >= 1.0f) {
        return 1.0f;
    }
    if (srgb <= 0.04045f) {
        return srgb / 12.92f;
    }
    return static_cast<float>(std::pow((static_cast<double>(srgb) + 0.055) / 1.055, 2.4));
}

float LinearToSrgbChannel(float linear) noexcept {
    if (!std::isfinite(linear) || linear <= 0.0f) {
        return 0.0f;
    }
    if (linear >= 1.0f) {
        return 1.0f;
    }
    if (linear <= 0.0031308f) {
        return linear * 12.92f;
    }
    return static_cast<float>(1.055 * std::pow(static_cast<double>(linear), 1.0 / 2.4) - 0.055);
}

std::string SanitizeUnrealAssetName(std::string_view raw_name, std::string_view fallback) {
    const std::string_view safe_fallback = fallback.empty() ? std::string_view("Asset") : fallback;
    const std::string_view input = raw_name.empty() ? safe_fallback : raw_name;

    std::string out;
    out.reserve(input.size());
    for (char ch : input) {
        const unsigned char uc = static_cast<unsigned char>(ch);
        if (uc < 0x80) {
            out.push_back(IsAllowedUnrealAsciiAssetChar(uc) ? ch : '_');
        } else {
            out.push_back(ch);
        }
    }

    if (out.empty()) {
        out = std::string(safe_fallback);
    }
    if (EqualsAsciiIgnoreCase(out, "None")) {
        out.push_back('_');
    }
    return out;
}

struct OwnedUtf8String::Impl {
    std::string value;
};

OwnedUtf8String::OwnedUtf8String(OwnedUtf8String&& other) noexcept
    : impl_(other.impl_) {
    other.impl_ = nullptr;
}

OwnedUtf8String& OwnedUtf8String::operator=(OwnedUtf8String&& other) noexcept {
    if (this != &other) {
        delete impl_;
        impl_ = other.impl_;
        other.impl_ = nullptr;
    }
    return *this;
}

OwnedUtf8String::~OwnedUtf8String() noexcept {
    delete impl_;
}

const char* OwnedUtf8String::c_str() const noexcept {
    return impl_ != nullptr ? impl_->value.c_str() : "";
}

std::size_t OwnedUtf8String::size() const noexcept {
    return impl_ != nullptr ? impl_->value.size() : 0;
}

std::string_view OwnedUtf8String::view() const noexcept {
    return impl_ != nullptr ? std::string_view(impl_->value) : std::string_view();
}

OwnedUtf8String SanitizeUnrealAssetNameOwned(
    std::string_view raw_name,
    std::string_view fallback) noexcept {
    OwnedUtf8String result;
    result.impl_ = new (std::nothrow) OwnedUtf8String::Impl();
    if (result.impl_ == nullptr) {
        return result;
    }
    try {
        result.impl_->value = SanitizeUnrealAssetName(raw_name, fallback);
    } catch (...) {
        delete result.impl_;
        result.impl_ = nullptr;
    }
    return result;
}

std::vector<std::string> AssignUniqueAssetNamesInOrder(const std::vector<std::string>& base_names) {
    std::vector<std::string> assigned(base_names.size());
    std::vector<bool> is_first(base_names.size(), false);
    std::set<std::string, UnsignedLexCompare> used_keys;

    for (std::size_t i = 0; i < base_names.size(); ++i) {
        const std::string key = AsciiLowerKey(base_names[i]);
        if (used_keys.insert(key).second) {
            assigned[i] = base_names[i];
            is_first[i] = true;
        }
    }

    std::unordered_map<std::string, std::size_t> next_suffix;
    for (std::size_t i = 0; i < base_names.size(); ++i) {
        if (is_first[i]) {
            continue;
        }
        const std::string group_key = AsciiLowerKey(base_names[i]);
        std::size_t& suffix = next_suffix[group_key];
        if (suffix < 2) {
            suffix = 2;
        }
        std::string candidate;
        std::string candidate_key;
        do {
            candidate = base_names[i] + "_" + std::to_string(suffix);
            candidate_key = AsciiLowerKey(candidate);
            ++suffix;
        } while (used_keys.find(candidate_key) != used_keys.end());

        used_keys.insert(std::move(candidate_key));
        assigned[i] = std::move(candidate);
    }

    return assigned;
}

bool AsciiCaseInsensitiveLess(std::string_view a, std::string_view b) noexcept {
    const std::size_t n = std::min(a.size(), b.size());
    for (std::size_t i = 0; i < n; ++i) {
        const unsigned char la = FoldAsciiLower(static_cast<unsigned char>(a[i]));
        const unsigned char lb = FoldAsciiLower(static_cast<unsigned char>(b[i]));
        if (la != lb) {
            return la < lb;
        }
    }
    if (a.size() != b.size()) {
        return a.size() < b.size();
    }
    return UnsignedLexLess(a, b);
}

Vec3f ComputeUnrealTriangleNormal(const Vec3f& p0, const Vec3f& p1, const Vec3f& p2) noexcept {
    // In Unreal's left-handed coordinate system, front-facing CW triangles have
    // geometric normal (p2 - p0) x (p1 - p0) (FStaticMeshOperations).
    const float e2x = p2.x - p0.x;
    const float e2y = p2.y - p0.y;
    const float e2z = p2.z - p0.z;

    const float e1x = p1.x - p0.x;
    const float e1y = p1.y - p0.y;
    const float e1z = p1.z - p0.z;

    const float cx = e2y * e1z - e2z * e1y;
    const float cy = e2z * e1x - e2x * e1z;
    const float cz = e2x * e1y - e2y * e1x;

    const float len = std::sqrt(cx * cx + cy * cy + cz * cz);
    if (len <= 1e-12f) {
        return Vec3f{0.0f, 0.0f, 0.0f};
    }
    return Vec3f{cx / len, cy / len, cz / len};
}

bool ComputePlacedWorldBoundsCm(
    const ImportPlan& plan,
    Vec3d& out_min_cm,
    Vec3d& out_max_cm) noexcept {
    bool has_any = false;
    Vec3d lo{
        std::numeric_limits<double>::infinity(),
        std::numeric_limits<double>::infinity(),
        std::numeric_limits<double>::infinity(),
    };
    Vec3d hi{
        -std::numeric_limits<double>::infinity(),
        -std::numeric_limits<double>::infinity(),
        -std::numeric_limits<double>::infinity(),
    };

    auto walk = [&](auto& self,
                    const PlannedNode& node,
                    const std::array<double, 16>& parent_world) noexcept -> void {
        const std::array<double, 16> node_world = MultiplyRowMatrices(node.local_matrix_ue, parent_world);

        if (node.mesh_index.has_value() && *node.mesh_index < plan.meshes.size()) {
            const PlannedMesh& mesh = plan.meshes[*node.mesh_index];
            for (const PlannedSection& sec : mesh.sections) {
                for (const Vec3f& pos : sec.positions_cm) {
                    const Vec3d w = TransformPointRowMatrix(pos, node_world);
                    has_any = true;
                    if (w.x < lo.x) lo.x = w.x;
                    if (w.y < lo.y) lo.y = w.y;
                    if (w.z < lo.z) lo.z = w.z;
                    if (w.x > hi.x) hi.x = w.x;
                    if (w.y > hi.y) hi.y = w.y;
                    if (w.z > hi.z) hi.z = w.z;
                }
            }
        }

        for (const PlannedNode& child : node.children) {
            self(self, child, node_world);
        }
    };

    constexpr std::array<double, 16> kIdentity{
        1.0, 0.0, 0.0, 0.0,
        0.0, 1.0, 0.0, 0.0,
        0.0, 0.0, 1.0, 0.0,
        0.0, 0.0, 0.0, 1.0,
    };
    walk(walk, plan.root_node, kIdentity);

    if (!has_any) {
        return false;
    }
    out_min_cm = lo;
    out_max_cm = hi;
    return true;
}

struct LoadedImportPlan::Impl {
    bool ok = false;
    std::string error;
    ImportPlan plan;
};

LoadedImportPlan::LoadedImportPlan(LoadedImportPlan&& other) noexcept
    : impl_(other.impl_) {
    other.impl_ = nullptr;
}

LoadedImportPlan& LoadedImportPlan::operator=(LoadedImportPlan&& other) noexcept {
    if (this != &other) {
        delete impl_;
        impl_ = other.impl_;
        other.impl_ = nullptr;
    }
    return *this;
}

LoadedImportPlan::~LoadedImportPlan() noexcept {
    delete impl_;
}

LoadedImportPlan LoadedImportPlan::FromFile(std::string_view utf8_path) noexcept {
    LoadedImportPlan result;
    result.impl_ = new (std::nothrow) Impl();
    if (result.impl_ == nullptr) {
        return result;
    }

    try {
        const std::filesystem::path fs_path = PathFromUtf8(utf8_path);
        const std::string model_stem = PathToUtf8(fs_path.stem());
        const openskp::InstancedScene scene =
            openskp::SkpFile::open(fs_path).build_instanced_scene();
        result.impl_->plan = BuildPlanFromScene(scene, model_stem);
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

LoadedImportPlan LoadedImportPlan::FromScene(
    const openskp::InstancedScene& scene,
    std::string_view model_name) noexcept {
    LoadedImportPlan result;
    result.impl_ = new (std::nothrow) Impl();
    if (result.impl_ == nullptr) {
        return result;
    }

    try {
        result.impl_->plan = BuildPlanFromScene(scene, std::string(model_name));
        result.impl_->ok = true;
    } catch (const std::exception& ex) {
        result.impl_->ok = false;
        AssignErrorNoexcept(result.impl_->error, ex.what());
    } catch (...) {
        result.impl_->ok = false;
        AssignErrorNoexcept(result.impl_->error, "Unknown error while building SketchUp import plan.");
    }

    return result;
}

bool LoadedImportPlan::ok() const noexcept {
    return impl_ != nullptr && impl_->ok;
}

const char* LoadedImportPlan::error() const noexcept {
    if (impl_ == nullptr) {
        return "Out of memory while reading SketchUp file.";
    }
    if (impl_->ok) {
        return "";
    }
    return impl_->error.empty() ? "Failed to read SketchUp file." : impl_->error.c_str();
}

const ImportPlan* LoadedImportPlan::plan() const noexcept {
    return (impl_ != nullptr && impl_->ok) ? &impl_->plan : nullptr;
}

} // namespace openskp_unreal
