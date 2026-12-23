// Copyright (c) 2026 Noor Ali and Ahsan Mehmood (OpenSKP). MIT License.

#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "OpenSKPCore/Export.h"

namespace openskp {
struct InstancedScene;
}

namespace openskp_unreal {

struct Vec2f {
    float x = 0.0f;
    float y = 0.0f;
};

struct Vec3f {
    float x = 0.0f;
    float y = 0.0f;
    float z = 0.0f;
};

struct Vec3d {
    double x = 0.0;
    double y = 0.0;
    double z = 0.0;
};

// Ordered Opaque < Masked < Translucent to match D-20 tie-breaker rule 6 (SPEC section 8).
enum class MaterialAlphaMode : int {
    Opaque = 0,
    Masked = 1,
    Translucent = 2,
};

OPENSKPCORE_API const char* MaterialAlphaModeToGltfString(MaterialAlphaMode mode) noexcept;

// Returns the shipped D-15 parent material asset name in OpenSKP/Content/Materials/
// for the given alpha mode and sidedness (SPEC section 6).
OPENSKPCORE_API const char* SelectParentMaterialAssetName(
    MaterialAlphaMode alpha_mode,
    bool double_sided) noexcept;

struct PlannedTexture {
    std::string filename;
    std::string asset_name;
    std::string mime_type;
    std::vector<std::uint8_t> bytes;
};

struct PlannedMaterial {
    std::string source_name;
    std::string asset_name;
    std::array<float, 4> base_color_srgb{1.0f, 1.0f, 1.0f, 1.0f};
    std::array<float, 4> base_color_linear{1.0f, 1.0f, 1.0f, 1.0f};
    std::optional<std::size_t> texture_index;
    bool double_sided = false;
    bool colorized = false;
    MaterialAlphaMode alpha_mode = MaterialAlphaMode::Opaque;
};

struct PlannedSection {
    std::string slot_name;
    std::string material_source_name;
    std::size_t material_index = 0;
    std::vector<Vec3f> positions_cm;
    std::vector<Vec3f> normals;
    std::vector<Vec2f> uvs;
    std::vector<std::uint32_t> indices;
    std::size_t back_triangle_count = 0;
    bool unpainted_back = false;
};

struct PlannedMesh {
    std::string resource_id;
    std::string definition_name;
    bool is_root_loose_geometry = false;
    bool is_skewed_variant = false;
    std::string asset_name;
    std::vector<PlannedSection> sections;
    std::size_t triangle_count = 0;
    std::size_t back_triangle_count = 0;
    std::size_t vertex_count = 0;
    std::size_t placed_count = 0;
};

struct PlannedAttribute {
    std::string key;
    std::string value;
};

struct PlannedNode {
    std::string uid;
    std::string source_guid;
    std::string source_name;
    std::string actor_label;
    bool name_is_generated = false;
    std::string definition_name;
    std::string tag;
    bool hidden = false;
    bool tag_hidden = false;
    bool ancestor_hidden = false;
    bool effective_visible = true;
    std::optional<std::size_t> mesh_index;
    // SketchUp Dynamic Component properties ("dynamic_attributes.<key>") and attribute
    // dictionary entries ("<dictionary>.<key>"), sorted by key (#14). Empty when the
    // placement has no SketchUp attributes. Any key starting with "OpenSKP." or
    // "Interchange" (case-insensitively) is skipped and recorded in
    // skipped_reserved_attribute_keys so SketchUp data never overwrites plugin metadata.
    std::vector<PlannedAttribute> attributes;
    std::vector<std::string> skipped_reserved_attribute_keys;
    // Row-vector 4x4 matrix in Unreal space (centimetres, Z up, left-handed),
    // matching FMatrix::M[r][c] = local_matrix_ue[r * 4 + c]:
    // rows 0..2 are the local X, Y, Z axes; row 3 is (Tx, Ty, Tz, 1) in cm.
    std::array<double, 16> local_matrix_ue{
        1.0, 0.0, 0.0, 0.0,
        0.0, 1.0, 0.0, 0.0,
        0.0, 0.0, 1.0, 0.0,
        0.0, 0.0, 0.0, 1.0,
    };
    std::vector<PlannedNode> children;
};

struct PlannedTag {
    std::string name;
    bool hidden = false;
    std::size_t node_count = 0;
};

struct PlannedCamera {
    std::string uid;
    std::string name;
    Vec3d eye_cm{};
    Vec3d target_cm{};
    Vec3d forward{};
    Vec3d right{};
    Vec3d up{};
    // Row-vector 4x4 camera-to-world matrix in Unreal space (cm, Z up, left-handed):
    // row 0 = forward (+X), row 1 = right (+Y), row 2 = true up (+Z), row 3 = (eye_cm, 1).
    std::array<double, 16> world_matrix_ue{
        1.0, 0.0, 0.0, 0.0,
        0.0, 1.0, 0.0, 0.0,
        0.0, 0.0, 1.0, 0.0,
        0.0, 0.0, 0.0, 1.0,
    };
    bool parallel = false;
    double aspect_ratio = 16.0 / 9.0;
    double fov_vertical_deg = 35.0;
    double fov_horizontal_16_9_deg = 58.544;
    double ortho_height_cm = 0.0;
    double ortho_width_16_9_cm = 0.0;
};

struct ImportPlan {
    std::string model_name;
    std::vector<PlannedMaterial> materials;
    std::vector<PlannedTexture> textures;
    std::vector<PlannedMesh> meshes;
    std::vector<PlannedTag> tags;
    std::vector<PlannedCamera> cameras;
    PlannedNode root_node;

    std::size_t total_sections = 0;
    std::size_t total_triangles = 0;
    std::size_t total_back_triangles = 0;
    std::size_t total_vertices = 0;
    std::size_t total_nodes = 0;
    std::size_t nodes_with_mesh = 0;
    std::size_t hidden_nodes = 0;
    std::size_t not_visible_nodes = 0;
    std::size_t max_depth = 0;
    std::size_t scene_count = 0;

    bool has_bounds = false;
    Vec3d bounds_min_cm{};
    Vec3d bounds_max_cm{};
};

// Owns ImportPlan and error storage inside OpenSKPCore so CRT allocations are
// never freed across module/DLL boundaries in Unreal modules (SPEC section 3, rule 2).
class OPENSKPCORE_API LoadedImportPlan {
public:
    static LoadedImportPlan FromFile(std::string_view utf8_path) noexcept;
    static LoadedImportPlan FromScene(
        const openskp::InstancedScene& scene,
        std::string_view model_name) noexcept;

    LoadedImportPlan() noexcept = default;
    LoadedImportPlan(LoadedImportPlan&& other) noexcept;
    LoadedImportPlan& operator=(LoadedImportPlan&& other) noexcept;
    ~LoadedImportPlan() noexcept;

    LoadedImportPlan(const LoadedImportPlan&) = delete;
    LoadedImportPlan& operator=(const LoadedImportPlan&) = delete;

    bool ok() const noexcept;
    const char* error() const noexcept;
    const ImportPlan* plan() const noexcept;

private:
    struct Impl;
    Impl* impl_ = nullptr;
};

OPENSKPCORE_API float SrgbToLinearChannel(float srgb) noexcept;
OPENSKPCORE_API float LinearToSrgbChannel(float linear) noexcept;

// Owns a UTF-8 string inside OpenSKPCore so DLL callers (Unreal modules using
// FMemory/Mimalloc) never free OpenSKPCore CRT heap buffers inline (SPEC section 3, rule 2).
class OPENSKPCORE_API OwnedUtf8String {
public:
    OwnedUtf8String() noexcept = default;
    OwnedUtf8String(OwnedUtf8String&& other) noexcept;
    OwnedUtf8String& operator=(OwnedUtf8String&& other) noexcept;
    ~OwnedUtf8String() noexcept;

    OwnedUtf8String(const OwnedUtf8String&) = delete;
    OwnedUtf8String& operator=(const OwnedUtf8String&) = delete;

    const char* c_str() const noexcept;
    std::size_t size() const noexcept;
    std::string_view view() const noexcept;

private:
    struct Impl;
    Impl* impl_ = nullptr;
    friend OPENSKPCORE_API OwnedUtf8String SanitizeUnrealAssetNameOwned(
        std::string_view raw_name,
        std::string_view fallback) noexcept;
};

// DLL-safe asset name sanitizer for Unreal modules (freed inside OpenSKPCore).
OPENSKPCORE_API OwnedUtf8String SanitizeUnrealAssetNameOwned(
    std::string_view raw_name,
    std::string_view fallback = "Asset") noexcept;

// Plain std::string helpers for static C++ callers (core-tests). Do not call
// these across DLL boundaries from Unreal modules; use SanitizeUnrealAssetNameOwned.
OPENSKPCORE_API std::string SanitizeUnrealAssetName(
    std::string_view raw_name,
    std::string_view fallback = "Asset");

// Assigns unique asset names in the given order, comparing without regard to
// ASCII case. The first occurrence keeps its original spelling; subsequent
// clashes receive _2, _3, skipping any name already taken (SPEC section 8).
OPENSKPCORE_API std::vector<std::string> AssignUniqueAssetNamesInOrder(
    const std::vector<std::string>& base_names);

// Case-insensitive A-to-Z ordering for Unreal asset and slot names (ASCII case
// folded first, byte values as tie-break).
OPENSKPCORE_API bool AsciiCaseInsensitiveLess(std::string_view a, std::string_view b) noexcept;

// Computes Unreal's left-handed geometric front-face normal: normalize((p2 - p0) x (p1 - p0)).
OPENSKPCORE_API Vec3f ComputeUnrealTriangleNormal(
    const Vec3f& p0,
    const Vec3f& p1,
    const Vec3f& p2) noexcept;

// Transforms all placed mesh vertices through the PlannedNode hierarchy to compute
// the placed world-space axis-aligned bounding box in Unreal centimetres.
OPENSKPCORE_API bool ComputePlacedWorldBoundsCm(
    const ImportPlan& plan,
    Vec3d& out_min_cm,
    Vec3d& out_max_cm) noexcept;

// Pure translation / quaternion-rotation / scale transform matching Unreal's FTransform
// (no shear). Used both to detect skewed placements in OpenSKPCore and to verify in
// Level 1 tests that Unreal's TRS hierarchy places every vertex at its exact position.
struct UnrealTRS {
    Vec3d translation{};
    std::array<double, 4> rotation_xyzw{0.0, 0.0, 0.0, 1.0};
    Vec3d scale{1.0, 1.0, 1.0};
};

OPENSKPCORE_API UnrealTRS DecomposeMatrixToUnrealTRS(
    const std::array<double, 16>& row_matrix) noexcept;

OPENSKPCORE_API UnrealTRS ComposeUnrealTRS(
    const UnrealTRS& child,
    const UnrealTRS& parent) noexcept;

OPENSKPCORE_API std::array<double, 16> UnrealTRSToRowMatrix(
    const UnrealTRS& trs) noexcept;

// Opens utf8_path, compares every placed vertex's exact SketchUp world position against
// the world position produced by Unreal's shear-free FTransform hierarchy on the built
// ImportPlan, and returns the maximum distance error in Unreal centimetres.
OPENSKPCORE_API bool MeasureMaxUnrealTRSVertexErrorCm(
    std::string_view utf8_path,
    double& out_max_error_cm,
    std::size_t& out_vertices_checked) noexcept;

} // namespace openskp_unreal
