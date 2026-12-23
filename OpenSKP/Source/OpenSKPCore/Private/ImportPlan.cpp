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

bool IsReservedMetadataKey(std::string_view key) noexcept {
    // Reserve any key starting with "OpenSKP." or "Interchange" (ASCII case-insensitive),
    // because Unreal's TMap<FString, FString> ignores ASCII case and reimport/Interchange
    // rely on OpenSKP.* and Interchange* metadata entries (#14).
    const std::string lower = AsciiLowerKey(key);
    return lower.rfind("openskp.", 0) == 0 || lower.rfind("interchange", 0) == 0;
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

constexpr std::array<double, 16> kIdentityRowMatrix4x4{
    1.0, 0.0, 0.0, 0.0,
    0.0, 1.0, 0.0, 0.0,
    0.0, 0.0, 1.0, 0.0,
    0.0, 0.0, 0.0, 1.0,
};

struct Mat3d {
    // Row-major 3x3: m[r * 3 + c]
    std::array<double, 9> m{
        1.0, 0.0, 0.0,
        0.0, 1.0, 0.0,
        0.0, 0.0, 1.0,
    };
};

Mat3d ExtractLinear3x3(const std::array<double, 16>& m4) noexcept {
    Mat3d out;
    for (std::size_t r = 0; r < 3; ++r) {
        for (std::size_t c = 0; c < 3; ++c) {
            out.m[r * 3 + c] = m4[r * 4 + c];
        }
    }
    return out;
}

double Determinant3x3(const Mat3d& a) noexcept {
    const auto& m = a.m;
    return m[0] * (m[4] * m[8] - m[5] * m[7])
         - m[1] * (m[3] * m[8] - m[5] * m[6])
         + m[2] * (m[3] * m[7] - m[4] * m[6]);
}

bool Invert3x3(const Mat3d& a, Mat3d& out_inv) noexcept {
    const auto& m = a.m;
    const double c00 = (m[4] * m[8] - m[5] * m[7]);
    const double c01 = -(m[3] * m[8] - m[5] * m[6]);
    const double c02 = (m[3] * m[7] - m[4] * m[6]);
    const double det = m[0] * c00 + m[1] * c01 + m[2] * c02;
    if (!std::isfinite(det) || std::fabs(det) <= 1e-12) {
        return false;
    }
    const double inv_det = 1.0 / det;
    out_inv.m[0] = c00 * inv_det;
    out_inv.m[3] = c01 * inv_det;
    out_inv.m[6] = c02 * inv_det;

    out_inv.m[1] = -(m[1] * m[8] - m[2] * m[7]) * inv_det;
    out_inv.m[4] = (m[0] * m[8] - m[2] * m[6]) * inv_det;
    out_inv.m[7] = -(m[0] * m[7] - m[1] * m[6]) * inv_det;

    out_inv.m[2] = (m[1] * m[5] - m[2] * m[4]) * inv_det;
    out_inv.m[5] = -(m[0] * m[5] - m[2] * m[3]) * inv_det;
    out_inv.m[8] = (m[0] * m[4] - m[1] * m[3]) * inv_det;
    return true;
}

Mat3d Multiply3x3(const Mat3d& a, const Mat3d& b) noexcept {
    Mat3d out{};
    for (std::size_t r = 0; r < 3; ++r) {
        for (std::size_t c = 0; c < 3; ++c) {
            out.m[r * 3 + c] =
                a.m[r * 3 + 0] * b.m[0 * 3 + c] +
                a.m[r * 3 + 1] * b.m[1 * 3 + c] +
                a.m[r * 3 + 2] * b.m[2 * 3 + c];
        }
    }
    return out;
}

Mat3d Transpose3x3(const Mat3d& a) noexcept {
    Mat3d out{};
    for (std::size_t r = 0; r < 3; ++r) {
        for (std::size_t c = 0; c < 3; ++c) {
            out.m[r * 3 + c] = a.m[c * 3 + r];
        }
    }
    return out;
}

Vec3d TransformVecRow3x3(const Vec3d& v, const Mat3d& a) noexcept {
    return Vec3d{
        v.x * a.m[0] + v.y * a.m[3] + v.z * a.m[6],
        v.x * a.m[1] + v.y * a.m[4] + v.z * a.m[7],
        v.x * a.m[2] + v.y * a.m[5] + v.z * a.m[8],
    };
}

std::array<double, 4> NormalizeQuat(const std::array<double, 4>& q) noexcept {
    const double len = std::sqrt(q[0] * q[0] + q[1] * q[1] + q[2] * q[2] + q[3] * q[3]);
    if (!std::isfinite(len) || len <= 1e-12) {
        return {0.0, 0.0, 0.0, 1.0};
    }
    return {q[0] / len, q[1] / len, q[2] / len, q[3] / len};
}

std::array<double, 4> MultiplyQuats(
    const std::array<double, 4>& a,
    const std::array<double, 4>& b) noexcept {
    // Hamilton product a * b with (x, y, z, w).
    return NormalizeQuat({
        a[3] * b[0] + a[0] * b[3] + a[1] * b[2] - a[2] * b[1],
        a[3] * b[1] - a[0] * b[2] + a[1] * b[3] + a[2] * b[0],
        a[3] * b[2] + a[0] * b[1] - a[1] * b[0] + a[2] * b[3],
        a[3] * b[3] - a[0] * b[0] - a[1] * b[1] - a[2] * b[2],
    });
}

Mat3d QuatToRowRotationMatrix(const std::array<double, 4>& q_in) noexcept {
    const auto q = NormalizeQuat(q_in);
    const double x = q[0], y = q[1], z = q[2], w = q[3];
    const double x2 = x + x, y2 = y + y, z2 = z + z;
    const double xx = x * x2, xy = x * y2, xz = x * z2;
    const double yy = y * y2, yz = y * z2, zz = z * z2;
    const double wx = w * x2, wy = w * y2, wz = w * z2;
    Mat3d out{};
    out.m[0] = 1.0 - (yy + zz);
    out.m[1] = xy + wz;
    out.m[2] = xz - wy;
    out.m[3] = xy - wz;
    out.m[4] = 1.0 - (xx + zz);
    out.m[5] = yz + wx;
    out.m[6] = xz + wy;
    out.m[7] = yz - wx;
    out.m[8] = 1.0 - (xx + yy);
    return out;
}

std::array<double, 4> RowRotationMatrixToQuat(const Mat3d& rot) noexcept {
    const auto& m = rot.m;
    const double trace = m[0] + m[4] + m[8];
    double x = 0.0, y = 0.0, z = 0.0, w = 1.0;
    if (trace > 0.0) {
        const double inv_s = 1.0 / std::sqrt(trace + 1.0);
        const double s = 0.5 * inv_s;
        w = 0.5 / inv_s;
        x = (m[5] - m[7]) * s;
        y = (m[6] - m[2]) * s;
        z = (m[1] - m[3]) * s;
    } else if (m[0] >= m[4] && m[0] >= m[8]) {
        const double s = 2.0 * std::sqrt(std::max(0.0, 1.0 + m[0] - m[4] - m[8]));
        if (s > 1e-12) {
            w = (m[5] - m[7]) / s;
            x = 0.25 * s;
            y = (m[1] + m[3]) / s;
            z = (m[2] + m[6]) / s;
        }
    } else if (m[4] >= m[8]) {
        const double s = 2.0 * std::sqrt(std::max(0.0, 1.0 + m[4] - m[0] - m[8]));
        if (s > 1e-12) {
            w = (m[6] - m[2]) / s;
            x = (m[1] + m[3]) / s;
            y = 0.25 * s;
            z = (m[5] + m[7]) / s;
        }
    } else {
        const double s = 2.0 * std::sqrt(std::max(0.0, 1.0 + m[8] - m[0] - m[4]));
        if (s > 1e-12) {
            w = (m[1] - m[3]) / s;
            x = (m[2] + m[6]) / s;
            y = (m[5] + m[7]) / s;
            z = 0.25 * s;
        }
    }
    return NormalizeQuat({x, y, z, w});
}

struct SkewBakeCacheKey {
    std::size_t source_mesh_index = 0;
    std::array<std::int64_t, 9> quantized_bake{};

    bool operator<(const SkewBakeCacheKey& other) const noexcept {
        if (source_mesh_index != other.source_mesh_index) {
            return source_mesh_index < other.source_mesh_index;
        }
        return quantized_bake < other.quantized_bake;
    }
};

std::array<std::int64_t, 9> QuantizeBakeMatrix(const Mat3d& bake) noexcept {
    std::array<std::int64_t, 9> q{};
    for (std::size_t i = 0; i < 9; ++i) {
        const double scaled = std::isfinite(bake.m[i]) ? bake.m[i] * 10000.0 : 0.0;
        const std::int64_t rounded = static_cast<std::int64_t>(std::llround(scaled));
        q[i] = (rounded == 0) ? 0 : rounded;
    }
    return q;
}

double MaxMeshVertexWorldErrorCm(
    const PlannedMesh& mesh,
    const std::array<double, 16>& exact_world,
    const std::array<double, 16>& ue_world) noexcept {
    double max_err_sq = 0.0;
    for (const PlannedSection& sec : mesh.sections) {
        for (const Vec3f& pos : sec.positions_cm) {
            const Vec3d p_exact = TransformPointRowMatrix(pos, exact_world);
            const Vec3d p_ue = TransformPointRowMatrix(pos, ue_world);
            const double dx = p_exact.x - p_ue.x;
            const double dy = p_exact.y - p_ue.y;
            const double dz = p_exact.z - p_ue.z;
            const double err_sq = dx * dx + dy * dy + dz * dz;
            if (err_sq > max_err_sq) {
                max_err_sq = err_sq;
            }
        }
    }
    return std::sqrt(max_err_sq);
}

// SPEC sections 4 & 5 (#12): detect placements where Unreal's shear-free FTransform
// hierarchy would place any mesh vertex more than 0.01 cm from SketchUp's exact world
// position. For those placements only, keep the actor's decomposed local rotation and
// scale (adjusting only its local pivot translation when an ancestor's shear moved the
// pivot) and bake only the residual linear transform
//   B = L_exact * inv(L_child_ue)   (always det(B) > 0)
// into a shared Static Mesh variant (updating normals by transpose(inv(B)) and keeping
// triangle winding intact). Models with no skewed placements are left unchanged.
void ResolveSkewedPlacements(ImportPlan& plan) {
    constexpr double kSkewToleranceCm = 0.01;

    const std::size_t base_mesh_count = plan.meshes.size();
    std::vector<PlannedMesh> baked_meshes;
    std::map<SkewBakeCacheKey, std::size_t> baked_index_by_key;

    std::set<std::string, UnsignedLexCompare> used_mesh_names_lower;
    for (const PlannedMesh& m : plan.meshes) {
        used_mesh_names_lower.insert(AsciiLowerKey(m.asset_name));
    }
    std::unordered_map<std::size_t, std::size_t> next_variant_ordinal_by_source;

    auto allocate_baked_asset_name = [&](std::size_t source_mesh_idx) -> std::string {
        const std::string& base_name = plan.meshes[source_mesh_idx].asset_name;
        std::size_t& ord = next_variant_ordinal_by_source[source_mesh_idx];
        while (true) {
            ++ord;
            const std::string candidate = (ord == 1)
                ? (base_name + "_skewed")
                : (base_name + "_skewed_" + std::to_string(ord));
            const std::string key_lower = AsciiLowerKey(candidate);
            if (used_mesh_names_lower.insert(key_lower).second) {
                return candidate;
            }
        }
    };

    auto get_or_create_baked_mesh = [&](std::size_t source_mesh_idx, const Mat3d& bake) -> std::size_t {
        SkewBakeCacheKey key;
        key.source_mesh_index = source_mesh_idx;
        key.quantized_bake = QuantizeBakeMatrix(bake);
        const auto it = baked_index_by_key.find(key);
        if (it != baked_index_by_key.end()) {
            return it->second;
        }

        const PlannedMesh& src = plan.meshes[source_mesh_idx];
        PlannedMesh baked;
        const std::size_t new_index = base_mesh_count + baked_meshes.size();
        baked.resource_id = src.resource_id + "_skewed_" + std::to_string(baked_meshes.size() + 1);
        baked.definition_name = src.definition_name;
        baked.is_root_loose_geometry = src.is_root_loose_geometry;
        baked.is_skewed_variant = true;
        baked.asset_name = allocate_baked_asset_name(source_mesh_idx);
        baked.triangle_count = src.triangle_count;
        baked.back_triangle_count = src.back_triangle_count;
        baked.vertex_count = src.vertex_count;
        baked.placed_count = 0;

        Mat3d inv_bake{};
        const bool has_inv = Invert3x3(bake, inv_bake);
        const Mat3d normal_mat = has_inv ? Transpose3x3(inv_bake) : bake;

        baked.sections.reserve(src.sections.size());
        for (const PlannedSection& src_sec : src.sections) {
            PlannedSection dst_sec = src_sec;
            for (Vec3f& p : dst_sec.positions_cm) {
                const Vec3d q = TransformVecRow3x3(
                    Vec3d{static_cast<double>(p.x), static_cast<double>(p.y), static_cast<double>(p.z)},
                    bake);
                p = Vec3f{static_cast<float>(q.x), static_cast<float>(q.y), static_cast<float>(q.z)};
            }
            for (Vec3f& n : dst_sec.normals) {
                const Vec3d nt = TransformVecRow3x3(
                    Vec3d{static_cast<double>(n.x), static_cast<double>(n.y), static_cast<double>(n.z)},
                    normal_mat);
                const double len = std::sqrt(nt.x * nt.x + nt.y * nt.y + nt.z * nt.z);
                if (std::isfinite(len) && len > 1e-12) {
                    n = Vec3f{
                        static_cast<float>(nt.x / len),
                        static_cast<float>(nt.y / len),
                        static_cast<float>(nt.z / len),
                    };
                } else {
                    n = Vec3f{0.0f, 0.0f, 1.0f};
                }
            }
            baked.sections.push_back(std::move(dst_sec));
        }

        baked_meshes.push_back(std::move(baked));
        baked_index_by_key.emplace(key, new_index);
        return new_index;
    };

    auto walk = [&](auto& self,
                    PlannedNode& node,
                    const std::array<double, 16>& parent_exact_world,
                    const UnrealTRS& parent_ue_world) -> void {
        const std::array<double, 16> node_exact_world =
            MultiplyRowMatrices(node.local_matrix_ue, parent_exact_world);
        const UnrealTRS node_local_trs = DecomposeMatrixToUnrealTRS(node.local_matrix_ue);
        UnrealTRS node_ue_world = ComposeUnrealTRS(node_local_trs, parent_ue_world);

        if (node.mesh_index.has_value() && *node.mesh_index < base_mesh_count) {
            const std::size_t src_idx = *node.mesh_index;
            const std::array<double, 16> ue_world_mat = UnrealTRSToRowMatrix(node_ue_world);
            const double max_err = MaxMeshVertexWorldErrorCm(plan.meshes[src_idx], node_exact_world, ue_world_mat);

            if (max_err > kSkewToleranceCm) {
                const std::array<double, 16> parent_ue_mat = UnrealTRSToRowMatrix(parent_ue_world);
                const Mat3d l_parent_ue = ExtractLinear3x3(parent_ue_mat);
                Mat3d inv_l_parent_ue{};
                if (Invert3x3(l_parent_ue, inv_l_parent_ue)) {
                    const Mat3d l_exact = ExtractLinear3x3(node_exact_world);

                    // Keep the actor's real decomposed rotation and scale (SPEC section 4, #12),
                    // adjusting only the local pivot translation when an ancestor's shear caused
                    // Unreal's world pivot to drift from SketchUp's exact world pivot.
                    UnrealTRS kept_local = node_local_trs;
                    const double dx_pivot = node_ue_world.translation.x - node_exact_world[12];
                    const double dy_pivot = node_ue_world.translation.y - node_exact_world[13];
                    const double dz_pivot = node_ue_world.translation.z - node_exact_world[14];
                    if (dx_pivot * dx_pivot + dy_pivot * dy_pivot + dz_pivot * dz_pivot > 1e-12) {
                        const Vec3d delta_t{
                            node_exact_world[12] - parent_ue_mat[12],
                            node_exact_world[13] - parent_ue_mat[13],
                            node_exact_world[14] - parent_ue_mat[14],
                        };
                        kept_local.translation = TransformVecRow3x3(delta_t, inv_l_parent_ue);
                    }

                    const UnrealTRS kept_world = ComposeUnrealTRS(kept_local, parent_ue_world);
                    const Mat3d l_child_ue = ExtractLinear3x3(UnrealTRSToRowMatrix(kept_world));
                    Mat3d inv_l_child_ue{};
                    if (Invert3x3(l_child_ue, inv_l_child_ue)) {
                        const Mat3d bake = Multiply3x3(l_exact, inv_l_child_ue);
                        const std::size_t baked_idx = get_or_create_baked_mesh(src_idx, bake);

                        if (plan.meshes[src_idx].placed_count > 0) {
                            plan.meshes[src_idx].placed_count -= 1;
                        }
                        baked_meshes[baked_idx - base_mesh_count].placed_count += 1;
                        node.mesh_index = baked_idx;
                        node.local_matrix_ue = UnrealTRSToRowMatrix(kept_local);
                        node_ue_world = kept_world;
                    }
                }
            }
        }

        for (PlannedNode& child : node.children) {
            self(self, child, node_exact_world, node_ue_world);
        }
    };

    UnrealTRS identity_trs;
    walk(walk, plan.root_node, kIdentityRowMatrix4x4, identity_trs);

    if (baked_meshes.empty()) {
        return;
    }

    plan.meshes.reserve(base_mesh_count + baked_meshes.size());
    for (PlannedMesh& bm : baked_meshes) {
        plan.meshes.push_back(std::move(bm));
    }

    // If every placement of an original mesh was skewed (placed_count == 0), drop the
    // unplaced base mesh so Content Browser imports never emit orphan unused assets.
    bool has_unplaced = false;
    for (const PlannedMesh& m : plan.meshes) {
        if (m.placed_count == 0) {
            has_unplaced = true;
            break;
        }
    }
    if (has_unplaced) {
        std::vector<std::size_t> remap(plan.meshes.size(), std::size_t(-1));
        std::vector<PlannedMesh> compacted;
        compacted.reserve(plan.meshes.size());
        for (std::size_t i = 0; i < plan.meshes.size(); ++i) {
            if (plan.meshes[i].placed_count > 0) {
                remap[i] = compacted.size();
                compacted.push_back(std::move(plan.meshes[i]));
            }
        }
        plan.meshes = std::move(compacted);
        auto remap_nodes = [&](auto& self, PlannedNode& node) -> void {
            if (node.mesh_index.has_value() && *node.mesh_index < remap.size()) {
                node.mesh_index = remap[*node.mesh_index];
            }
            for (PlannedNode& child : node.children) {
                self(self, child);
            }
        };
        remap_nodes(remap_nodes, plan.root_node);
    }

    plan.total_sections = 0;
    plan.total_triangles = 0;
    plan.total_back_triangles = 0;
    plan.total_vertices = 0;
    for (const PlannedMesh& m : plan.meshes) {
        plan.total_sections += m.sections.size();
        plan.total_triangles += m.triangle_count;
        plan.total_back_triangles += m.back_triangle_count;
        plan.total_vertices += m.vertex_count;
    }
}

ImportPlan BuildPlanFromSceneInternal(
    const openskp::InstancedScene& scene,
    std::string model_name,
    bool resolve_skewed) {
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

        // Collect SketchUp Dynamic Component properties ("dynamic_attributes.<key>") and
        // attribute dictionary entries ("<dictionary>.<key>") as unchanged text (#14).
        // Skip keys colliding with reserved plugin/Interchange prefixes so they can never
        // overwrite OpenSKP.* or Interchange* metadata used by reimport.
        if (!src_node.properties.empty() || !src_node.attribute_dictionaries.empty()) {
            std::map<std::string, std::string, UnsignedLexCompare> collected_attrs;
            std::set<std::string, UnsignedLexCompare> skipped_reserved;

            for (const auto& prop_kv : src_node.properties) {
                const std::string full_key = "dynamic_attributes." + prop_kv.first;
                if (IsReservedMetadataKey(full_key)) {
                    skipped_reserved.insert(full_key);
                    continue;
                }
                collected_attrs[full_key] = prop_kv.second;
            }
            for (const auto& dict_kv : src_node.attribute_dictionaries) {
                const std::string& dict_name = dict_kv.first;
                for (const auto& entry_kv : dict_kv.second) {
                    const std::string full_key = dict_name + "." + entry_kv.first;
                    if (IsReservedMetadataKey(full_key)) {
                        skipped_reserved.insert(full_key);
                        continue;
                    }
                    collected_attrs[full_key] = entry_kv.second;
                }
            }

            out.attributes.reserve(collected_attrs.size());
            for (auto& kv : collected_attrs) {
                out.attributes.push_back(PlannedAttribute{kv.first, std::move(kv.second)});
            }
            out.skipped_reserved_attribute_keys.assign(skipped_reserved.begin(), skipped_reserved.end());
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

    // 4b. Bake skewed placements into shared Static Mesh variants (SPEC sections 4 & 5, #12).
    if (resolve_skewed) {
        ResolveSkewedPlacements(plan);
    }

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

    // 6. Saved SketchUp scenes as cameras (SPEC section 14, #13).
    // Unlike mesh geometry (Y-up metres), openskp::Page camera coordinates and
    // ortho_height stay in SketchUp's native inches with Z up. Convert via
    //   Unreal (X, Y, Z) cm = (x, -y, z) * 2.54.
    {
        constexpr double kInchesToCm = 2.54;
        constexpr double kAspect16x9 = 16.0 / 9.0;
        constexpr double kPi = 3.14159265358979323846;

        auto cross3 = [](const Vec3d& a, const Vec3d& b) noexcept {
            return Vec3d{
                a.y * b.z - a.z * b.y,
                a.z * b.x - a.x * b.z,
                a.x * b.y - a.y * b.x,
            };
        };
        auto norm3 = [](const Vec3d& v) noexcept {
            return std::sqrt(v.x * v.x + v.y * v.y + v.z * v.z);
        };
        auto is_finite3 = [](const Vec3d& v) noexcept {
            return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z);
        };

        std::unordered_map<std::string, std::size_t> camera_uid_ordinals;
        std::set<std::string, UnsignedLexCompare> used_camera_uids_lower;
        plan.cameras.reserve(scene.pages.size());

        for (const openskp::Page& page : scene.pages) {
            const std::optional<bool> saves_cam = page.use_camera();
            if (saves_cam.has_value() && !(*saves_cam)) {
                continue;
            }
            if (!page.eye.has_value() || !page.target.has_value() || !page.up.has_value()) {
                continue;
            }

            const Vec3d eye_cm{
                (*page.eye)[0] * kInchesToCm,
                -(*page.eye)[1] * kInchesToCm,
                (*page.eye)[2] * kInchesToCm,
            };
            const Vec3d target_cm{
                (*page.target)[0] * kInchesToCm,
                -(*page.target)[1] * kInchesToCm,
                (*page.target)[2] * kInchesToCm,
            };
            const Vec3d raw_up{
                (*page.up)[0],
                -(*page.up)[1],
                (*page.up)[2],
            };
            if (!is_finite3(eye_cm) || !is_finite3(target_cm) || !is_finite3(raw_up)) {
                continue;
            }

            const Vec3d look{
                target_cm.x - eye_cm.x,
                target_cm.y - eye_cm.y,
                target_cm.z - eye_cm.z,
            };
            const double look_len = norm3(look);
            if (!std::isfinite(look_len) || look_len <= 1e-8) {
                continue;
            }
            const Vec3d fwd{look.x / look_len, look.y / look_len, look.z / look_len};

            Vec3d up_in = raw_up;
            const double raw_up_len = norm3(up_in);
            if (!std::isfinite(raw_up_len) || raw_up_len <= 1e-8) {
                up_in = (std::fabs(fwd.z) > 0.99) ? Vec3d{0.0, -1.0, 0.0} : Vec3d{0.0, 0.0, 1.0};
            } else {
                up_in = Vec3d{up_in.x / raw_up_len, up_in.y / raw_up_len, up_in.z / raw_up_len};
            }

            // Unreal camera local axes in left-handed Z-up space:
            // +X = forward, +Y = right = normalize(up x forward), +Z = true_up = forward x right.
            Vec3d right_raw = cross3(up_in, fwd);
            double right_len = norm3(right_raw);
            if (!std::isfinite(right_len) || right_len <= 1e-8) {
                const Vec3d fallback_up = (std::fabs(fwd.z) > 0.99)
                    ? Vec3d{0.0, -1.0, 0.0}
                    : Vec3d{0.0, 0.0, 1.0};
                right_raw = cross3(fallback_up, fwd);
                right_len = norm3(right_raw);
            }
            const Vec3d right{
                right_raw.x / right_len,
                right_raw.y / right_len,
                right_raw.z / right_len,
            };
            const Vec3d true_up_raw = cross3(fwd, right);
            const double true_up_len = norm3(true_up_raw);
            const Vec3d true_up{
                true_up_raw.x / true_up_len,
                true_up_raw.y / true_up_len,
                true_up_raw.z / true_up_len,
            };

            PlannedCamera cam;
            cam.name = page.name.empty() ? std::string("Scene") : page.name;
            const std::string key = SanitizeUnrealAssetName(cam.name, "Scene");
            const std::string key_lower = AsciiLowerKey(key);
            std::size_t& ord_ref = camera_uid_ordinals[key_lower];
            std::size_t ord = ord_ref++;
            std::string uid = "c_" + key + "_" + std::to_string(ord);
            while (used_camera_uids_lower.find(AsciiLowerKey(uid)) != used_camera_uids_lower.end()) {
                ord = ord_ref++;
                uid = "c_" + key + "_" + std::to_string(ord);
            }
            used_camera_uids_lower.insert(AsciiLowerKey(uid));
            cam.uid = std::move(uid);

            cam.eye_cm = eye_cm;
            cam.target_cm = target_cm;
            cam.forward = fwd;
            cam.right = right;
            cam.up = true_up;
            cam.world_matrix_ue = {
                fwd.x, fwd.y, fwd.z, 0.0,
                right.x, right.y, right.z, 0.0,
                true_up.x, true_up.y, true_up.z, 0.0,
                eye_cm.x, eye_cm.y, eye_cm.z, 1.0,
            };
            cam.parallel = page.parallel;
            cam.aspect_ratio = kAspect16x9;

            const double vfov = (std::isfinite(page.fov) && page.fov > 0.0 && page.fov < 179.0)
                ? page.fov
                : 35.0;
            cam.fov_vertical_deg = vfov;
            cam.fov_horizontal_16_9_deg =
                2.0 * std::atan(std::tan((vfov * kPi / 180.0) * 0.5) * kAspect16x9) * (180.0 / kPi);

            if (page.parallel) {
                const double h_in = (std::isfinite(page.ortho_height) && page.ortho_height > 0.0)
                    ? page.ortho_height
                    : 0.0;
                cam.ortho_height_cm = h_in * kInchesToCm;
                cam.ortho_width_16_9_cm = cam.ortho_height_cm * kAspect16x9;
            }

            plan.cameras.push_back(std::move(cam));
        }
    }

    return plan;
}

ImportPlan BuildPlanFromScene(const openskp::InstancedScene& scene, std::string model_name) {
    return BuildPlanFromSceneInternal(scene, std::move(model_name), /*resolve_skewed=*/true);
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

UnrealTRS DecomposeMatrixToUnrealTRS(const std::array<double, 16>& row_matrix) noexcept {
    UnrealTRS out;
    out.translation = Vec3d{row_matrix[12], row_matrix[13], row_matrix[14]};

    Mat3d u{};
    double scales[3] = {1.0, 1.0, 1.0};
    for (std::size_t r = 0; r < 3; ++r) {
        const double rx = row_matrix[r * 4 + 0];
        const double ry = row_matrix[r * 4 + 1];
        const double rz = row_matrix[r * 4 + 2];
        const double len = std::sqrt(rx * rx + ry * ry + rz * rz);
        scales[r] = len;
        if (std::isfinite(len) && len > 1e-8) {
            u.m[r * 3 + 0] = rx / len;
            u.m[r * 3 + 1] = ry / len;
            u.m[r * 3 + 2] = rz / len;
        } else {
            u.m[r * 3 + 0] = (r == 0) ? 1.0 : 0.0;
            u.m[r * 3 + 1] = (r == 1) ? 1.0 : 0.0;
            u.m[r * 3 + 2] = (r == 2) ? 1.0 : 0.0;
        }
    }

    if (Determinant3x3(u) < 0.0) {
        scales[0] = -scales[0];
        u.m[0] = -u.m[0];
        u.m[1] = -u.m[1];
        u.m[2] = -u.m[2];
    }

    out.scale = Vec3d{scales[0], scales[1], scales[2]};
    out.rotation_xyzw = RowRotationMatrixToQuat(u);
    return out;
}

std::array<double, 16> UnrealTRSToRowMatrix(const UnrealTRS& trs) noexcept {
    const Mat3d rot = QuatToRowRotationMatrix(trs.rotation_xyzw);
    std::array<double, 16> out = kIdentityRowMatrix4x4;
    const double s[3] = {trs.scale.x, trs.scale.y, trs.scale.z};
    for (std::size_t r = 0; r < 3; ++r) {
        for (std::size_t c = 0; c < 3; ++c) {
            out[r * 4 + c] = s[r] * rot.m[r * 3 + c];
        }
    }
    out[12] = trs.translation.x;
    out[13] = trs.translation.y;
    out[14] = trs.translation.z;
    return out;
}

UnrealTRS ComposeUnrealTRS(const UnrealTRS& child, const UnrealTRS& parent) noexcept {
    const bool has_negative_scale =
        child.scale.x < 0.0 || child.scale.y < 0.0 || child.scale.z < 0.0 ||
        parent.scale.x < 0.0 || parent.scale.y < 0.0 || parent.scale.z < 0.0;
    if (has_negative_scale) {
        // Match Unreal's FTransform negative-scale composition: multiply matrices with scale,
        // keep DesiredScale = child.scale * parent.scale, normalize each basis row, reapply
        // the signs of DesiredScale to the normalized rows, and extract the rotation quaternion.
        const std::array<double, 16> prod = MultiplyRowMatrices(
            UnrealTRSToRowMatrix(child),
            UnrealTRSToRowMatrix(parent));
        const Vec3d desired_scale{
            child.scale.x * parent.scale.x,
            child.scale.y * parent.scale.y,
            child.scale.z * parent.scale.z,
        };
        const double desired_arr[3] = {desired_scale.x, desired_scale.y, desired_scale.z};

        Mat3d axes{};
        bool zero_axis = false;
        for (std::size_t r = 0; r < 3; ++r) {
            const double rx = prod[r * 4 + 0];
            const double ry = prod[r * 4 + 1];
            const double rz = prod[r * 4 + 2];
            const double len = std::sqrt(rx * rx + ry * ry + rz * rz);
            const double sign = (desired_arr[r] < 0.0) ? -1.0 : 1.0;
            if (std::isfinite(len) && len > 1e-8) {
                axes.m[r * 3 + 0] = sign * (rx / len);
                axes.m[r * 3 + 1] = sign * (ry / len);
                axes.m[r * 3 + 2] = sign * (rz / len);
            } else {
                zero_axis = true;
                axes.m[r * 3 + 0] = 0.0;
                axes.m[r * 3 + 1] = 0.0;
                axes.m[r * 3 + 2] = 0.0;
            }
        }

        UnrealTRS out;
        out.translation = Vec3d{prod[12], prod[13], prod[14]};
        out.scale = desired_scale;
        out.rotation_xyzw = zero_axis
            ? std::array<double, 4>{0.0, 0.0, 0.0, 1.0}
            : RowRotationMatrixToQuat(axes);
        return out;
    }

    UnrealTRS out;
    out.rotation_xyzw = MultiplyQuats(parent.rotation_xyzw, child.rotation_xyzw);
    out.scale = Vec3d{
        child.scale.x * parent.scale.x,
        child.scale.y * parent.scale.y,
        child.scale.z * parent.scale.z,
    };
    const Vec3d scaled_t{
        child.translation.x * parent.scale.x,
        child.translation.y * parent.scale.y,
        child.translation.z * parent.scale.z,
    };
    const Mat3d parent_rot = QuatToRowRotationMatrix(parent.rotation_xyzw);
    const Vec3d rotated_t = TransformVecRow3x3(scaled_t, parent_rot);
    out.translation = Vec3d{
        rotated_t.x + parent.translation.x,
        rotated_t.y + parent.translation.y,
        rotated_t.z + parent.translation.z,
    };
    return out;
}

bool MeasureMaxUnrealTRSVertexErrorCm(
    std::string_view utf8_path,
    double& out_max_error_cm,
    std::size_t& out_vertices_checked) noexcept {
    out_max_error_cm = 0.0;
    out_vertices_checked = 0;
    try {
        const std::filesystem::path fs_path = PathFromUtf8(utf8_path);
        const std::string model_stem = PathToUtf8(fs_path.stem());
        const openskp::InstancedScene scene =
            openskp::SkpFile::open(fs_path).build_instanced_scene();

        const ImportPlan exact_plan =
            BuildPlanFromSceneInternal(scene, model_stem, /*resolve_skewed=*/false);
        const ImportPlan ue_plan =
            BuildPlanFromSceneInternal(scene, model_stem, /*resolve_skewed=*/true);

        double max_err_sq = 0.0;
        std::size_t checked = 0;

        auto walk = [&](auto& self,
                        const PlannedNode& exact_node,
                        const std::array<double, 16>& parent_exact_world,
                        const PlannedNode& ue_node,
                        const UnrealTRS& parent_ue_world) -> bool {
            const std::array<double, 16> exact_world =
                MultiplyRowMatrices(exact_node.local_matrix_ue, parent_exact_world);
            const UnrealTRS ue_local = DecomposeMatrixToUnrealTRS(ue_node.local_matrix_ue);
            const UnrealTRS ue_world = ComposeUnrealTRS(ue_local, parent_ue_world);

            if (exact_node.mesh_index.has_value() != ue_node.mesh_index.has_value()) {
                return false;
            }
            if (exact_node.mesh_index.has_value()) {
                const PlannedMesh& exact_mesh = exact_plan.meshes[*exact_node.mesh_index];
                const PlannedMesh& ue_mesh = ue_plan.meshes[*ue_node.mesh_index];
                if (exact_mesh.sections.size() != ue_mesh.sections.size()) {
                    return false;
                }
                const std::array<double, 16> ue_world_mat = UnrealTRSToRowMatrix(ue_world);
                for (std::size_t s = 0; s < exact_mesh.sections.size(); ++s) {
                    const auto& exact_pos = exact_mesh.sections[s].positions_cm;
                    const auto& ue_pos = ue_mesh.sections[s].positions_cm;
                    if (exact_pos.size() != ue_pos.size()) {
                        return false;
                    }
                    for (std::size_t v = 0; v < exact_pos.size(); ++v) {
                        const Vec3d pe = TransformPointRowMatrix(exact_pos[v], exact_world);
                        const Vec3d pu = TransformPointRowMatrix(ue_pos[v], ue_world_mat);
                        const double dx = pe.x - pu.x;
                        const double dy = pe.y - pu.y;
                        const double dz = pe.z - pu.z;
                        const double err_sq = dx * dx + dy * dy + dz * dz;
                        if (err_sq > max_err_sq) {
                            max_err_sq = err_sq;
                        }
                        ++checked;
                    }
                }
            }

            if (exact_node.children.size() != ue_node.children.size()) {
                return false;
            }
            for (std::size_t i = 0; i < exact_node.children.size(); ++i) {
                if (!self(self, exact_node.children[i], exact_world, ue_node.children[i], ue_world)) {
                    return false;
                }
            }
            return true;
        };

        UnrealTRS identity_trs;
        if (!walk(walk, exact_plan.root_node, kIdentityRowMatrix4x4, ue_plan.root_node, identity_trs)) {
            return false;
        }
        out_max_error_cm = std::sqrt(max_err_sq);
        out_vertices_checked = checked;
        return true;
    } catch (...) {
        return false;
    }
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
