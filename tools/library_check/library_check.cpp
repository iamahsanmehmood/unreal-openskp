// Prints what the OpenSKP C++ library reads from one .skp file, one fact per line,
// for compare.py to check against tests/expected/*.json.
#include <cstdio>
#include <functional>
#include <map>
#include <openskp/openskp.hpp>

int main(int argc, char** argv) {
  if (argc != 2) {
    std::fprintf(stderr, "usage: library_check model.skp\n");
    return 2;
  }
  try {
    auto scene = openskp::SkpFile::open(argv[1]).build_instanced_scene();
    std::size_t sections = 0, tris = 0, back = 0, verts = 0;
    for (const auto& r : scene.mesh_resources) {
      std::size_t t = 0, v = 0;
      std::printf("mesh|%s|%zu|", r.definition_name.c_str(), r.primitives.size());
      for (const auto& p : r.primitives) {
        t += p.indices.size() / 3;
        v += p.positions.size() / 3;
        back += p.back_triangles.size();
        std::printf("%s,", scene.gltf_materials[p.material_index].name.c_str());
      }
      std::printf("|%zu|%zu\n", t, v);
      sections += r.primitives.size();
      tris += t;
      verts += v;
    }
    std::size_t nodes = 0, with_mesh = 0, depth_max = 0;
    std::map<std::string, std::size_t> by_tag;
    std::function<void(const openskp::InstancedNode&, std::size_t)> walk =
        [&](const openskp::InstancedNode& n, std::size_t depth) {
          if (depth > 0) {
            ++nodes;
            if (n.mesh_resource_id) ++with_mesh;
            if (depth > depth_max) depth_max = depth;
            ++by_tag[n.layer];
          }
          for (const auto& c : n.children) walk(c, depth + 1);
        };
    walk(scene.scene_hierarchy, 0);
    std::printf("counts|meshes=%zu|sections=%zu|triangles=%zu|back=%zu|vertices=%zu|materials=%zu|textures=%zu|nodes=%zu|with_mesh=%zu|depth=%zu|tags=%zu|scenes=%zu\n",
                scene.mesh_resources.size(), sections, tris, back, verts, scene.gltf_materials.size(),
                scene.textures.size(), nodes, with_mesh, depth_max, scene.layer_hidden.size(),
                scene.pages.size());
    for (const auto& [tag, n] : by_tag) std::printf("tag|%s|%zu\n", tag.c_str(), n);
    for (const auto& m : scene.gltf_materials) {
      const auto& c = m.pbr_metallic_roughness.base_color_factor;
      std::printf("material|%s|%.4f,%.4f,%.4f,%.4f|%d|%d\n", m.name.c_str(), c[0], c[1], c[2], c[3],
                  m.pbr_metallic_roughness.base_color_texture ? int(*m.pbr_metallic_roughness.base_color_texture) : -1,
                  int(m.double_sided));
    }
    for (const auto& t : scene.textures)
      std::printf("texture|%s|%s|%zu\n", t.filename.c_str(), t.mime_type.c_str(), t.data.size());
    if (scene.bounds)
      std::printf("bounds|%.5f,%.5f,%.5f|%.5f,%.5f,%.5f\n", scene.bounds->min[0], scene.bounds->min[1],
                  scene.bounds->min[2], scene.bounds->max[0], scene.bounds->max[1], scene.bounds->max[2]);
  } catch (const std::exception& e) {
    std::fprintf(stderr, "error: %s\n", e.what());
    return 1;
  }
}
