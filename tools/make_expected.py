"""Write the expected numbers for one .skp file.

    python tools/make_expected.py tests/models/garden_studio.skp tests/expected/garden_studio.json

The numbers come from OpenSKP itself (pip install openskp==1.10.0), with its
default options, so they are the same on every machine. The plugin's tests
compare what Unreal imported against this file. Never edit the JSON by hand:
change the model or this script, run it again and commit both.

Units: OpenSKP's instanced scene is in metres, Y up (glTF). The "unreal_cm"
values use the rule in docs/SPEC.md section 3:
    Unreal (X, Y, Z) cm = scene (x, z, y) m * 100
which is the same as SketchUp (x, -y, z) inches * 2.54.
"""
import hashlib
import json
import math
import sys
from importlib import metadata
from pathlib import Path

import openskp

SCHEMA = 1
OPENSKP_VERSION = "1.10.0"


def to_unreal_cm(p):
    return [round(p[0] * 100.0, 3), round(p[2] * 100.0, 3), round(p[1] * 100.0, 3)]


def inches_to_unreal_cm(p):
    """A SketchUp point (inches, Z up) in Unreal centimetres."""
    return [round(p[0] * 2.54, 3), round(-p[1] * 2.54, 3), round(p[2] * 2.54, 3)]


def view(page):
    """A saved SketchUp scene as a camera for the test pictures."""
    out = {
        "name": page.name,
        "eye_unreal_cm": inches_to_unreal_cm(page.eye),
        "target_unreal_cm": inches_to_unreal_cm(page.target),
        "up": [round(page.up[0], 5), round(-page.up[1], 5), round(page.up[2], 5)],
        "parallel": bool(page.parallel),
        "hidden_tags": list(page.hidden_layers),
    }
    if page.parallel:
        out["ortho_height_cm"] = round(page.ortho_height * 2.54, 3)
    else:
        # SketchUp's angle is the vertical one; Unreal's camera angle is horizontal.
        out["fov_vertical_degrees"] = page.fov
        out["fov_horizontal_degrees_16_9"] = round(
            math.degrees(2 * math.atan(math.tan(math.radians(page.fov) / 2) * 16 / 9)), 3)
    return out


def walk(node, depth, visit):
    visit(node, depth)
    for child in node.children:
        walk(child, depth + 1, visit)


def tree(node):
    out = {"name": node.name, "definition": node.definition_name, "tag": node.layer}
    if node.hidden:
        out["hidden"] = True
    if node.mesh_resource_id is not None:
        out["mesh"] = node.mesh_resource_id
    if node.children:
        out["children"] = [tree(c) for c in node.children]
    return out


def attributes(root):
    """Every node with attribute data, by its path of names from the root.

    "properties" are the Dynamic Component values, "attribute_dictionaries" the
    other dictionaries, both sorted by key. Nodes with neither are left out.
    """
    out = []

    def visit(node, path):
        props = dict(sorted((node.properties or {}).items()))
        dicts = {name: dict(sorted(values.items()))
                 for name, values in sorted((node.attribute_dictionaries or {}).items())}
        if props or dicts:
            entry = {"path": "/".join(path), "node": node.name}
            if props:
                entry["properties"] = props
            if dicts:
                entry["attribute_dictionaries"] = dicts
            out.append(entry)
        for child in node.children:
            visit(child, path + [child.name])

    visit(root, [root.name])
    return sorted(out, key=lambda e: e["path"])


def main(model_path, out_path):
    model_path = Path(model_path)
    data = model_path.read_bytes()
    scene = openskp.SkpFile.open(model_path).build_instanced_scene()

    placements = {}
    stats = {"nodes": 0, "nodes_with_mesh": 0, "hidden_nodes": 0, "max_depth": 0}
    by_tag = {}

    def visit(node, depth):
        if depth == 0:
            if node.mesh_resource_id is not None:
                placements[node.mesh_resource_id] = placements.get(node.mesh_resource_id, 0) + 1
            return
        stats["nodes"] += 1
        stats["max_depth"] = max(stats["max_depth"], depth)
        if node.hidden:
            stats["hidden_nodes"] += 1
        by_tag[node.layer] = by_tag.get(node.layer, 0) + 1
        if node.mesh_resource_id is not None:
            stats["nodes_with_mesh"] += 1
            placements[node.mesh_resource_id] = placements.get(node.mesh_resource_id, 0) + 1

    walk(scene.scene_hierarchy, 0, visit)

    material_names = [m.get("name", "") for m in scene.gltf_materials]
    meshes = []
    totals = {"primitives": 0, "triangles": 0, "back_triangles": 0, "vertices": 0}
    for res in scene.mesh_resources:
        tris = sum(len(p.indices) // 3 for p in res.primitives)
        back = sum(len(p.back_triangles) for p in res.primitives)
        verts = sum(len(p.positions) // 3 for p in res.primitives)
        totals["primitives"] += len(res.primitives)
        totals["triangles"] += tris
        totals["back_triangles"] += back
        totals["vertices"] += verts
        meshes.append({
            "id": res.id,
            "definition": res.definition_name,
            "placed": placements.get(res.id, 0),
            "sections": len(res.primitives),
            "triangles": tris,
            "back_triangles": back,
            "vertices": verts,
            # A to Z: the library's own order differs between its language ports.
            "materials": sorted(material_names[p.material_index] for p in res.primitives),
        })

    materials = []
    for m in scene.gltf_materials:
        pbr = m.get("pbrMetallicRoughness", {})
        tex = pbr.get("baseColorTexture")
        materials.append({
            "name": m.get("name", ""),
            "base_color": [round(v, 4) for v in pbr.get("baseColorFactor", [1, 1, 1, 1])],
            "texture": tex.get("index") if isinstance(tex, dict) else tex,
            "double_sided": bool(m.get("doubleSided", False)),
            "alpha_mode": m.get("alphaMode", "OPAQUE"),
        })

    materials.sort(key=lambda m: m["name"])

    textures = [{
        "filename": t.filename,
        "mime_type": t.mime_type,
        "bytes": len(t.data),
        "sha256": hashlib.sha256(t.data).hexdigest(),
    } for t in scene.textures]

    bounds = None
    if scene.bounds is not None:
        lo, hi = to_unreal_cm(scene.bounds.min), to_unreal_cm(scene.bounds.max)
        bounds = {
            "scene_m_y_up": {"min": [round(v, 5) for v in scene.bounds.min],
                             "max": [round(v, 5) for v in scene.bounds.max]},
            "unreal_cm": {"min": lo, "max": hi,
                          "size": [round(hi[i] - lo[i], 3) for i in range(3)]},
        }

    expected = {
        "schema": SCHEMA,
        "source": {
            "file": model_path.name,
            "bytes": len(data),
            "sha256": hashlib.sha256(data).hexdigest(),
        },
        "generated_with": {
            "library": "openskp (Python)",
            "version": OPENSKP_VERSION,
            "options": "defaults: unpainted_faces=style, include_hidden=false, original_textures=false",
        },
        "counts": {
            "meshes": len(scene.mesh_resources),
            "mesh_sections": totals["primitives"],
            "triangles": totals["triangles"],
            "back_triangles": totals["back_triangles"],
            "vertices": totals["vertices"],
            "materials": len(materials),
            "textures": len(textures),
            "nodes": stats["nodes"],
            "nodes_with_mesh": stats["nodes_with_mesh"],
            "hidden_nodes": stats["hidden_nodes"],
            "max_depth": stats["max_depth"],
            "tags": len(scene.layer_hidden),
            "scenes": len(scene.pages),
        },
        "bounds": bounds,
        "tags": [{"name": name, "hidden": bool(hidden), "nodes": by_tag.get(name, 0)}
                 for name, hidden in sorted(scene.layer_hidden.items())],
        "meshes": meshes,
        "materials": materials,
        "textures": textures,
        "views": [view(p) for p in scene.pages],
        "hierarchy": tree(scene.scene_hierarchy),
    }
    # Only in files whose model has attribute data, so the others stay as they were.
    attrs = attributes(scene.scene_hierarchy)
    if attrs:
        expected["attributes"] = attrs
    Path(out_path).write_text(json.dumps(expected, indent=2, ensure_ascii=False) + "\n", encoding="utf-8")
    print(f"wrote {out_path}: {expected['counts']}")


def check_environment():
    """Stop unless this is the pinned library with its triangulator.

    Without mapbox_earcut the library falls back to a simpler triangulation that
    fills in holes, and the triangle counts come out wrong without any error.
    """
    try:
        installed = metadata.version("openskp")
    except metadata.PackageNotFoundError:
        installed = None
    if installed != OPENSKP_VERSION:
        sys.exit(f"openskp {installed} is installed; the expected numbers need {OPENSKP_VERSION}. "
                 f"Use a clean environment: pip install openskp=={OPENSKP_VERSION}")
    try:
        import mapbox_earcut  # noqa: F401
    except ImportError:
        sys.exit("mapbox_earcut is missing, so faces with holes would be counted wrongly. "
                 f"Use a clean environment: pip install openskp=={OPENSKP_VERSION}")


if __name__ == "__main__":
    if len(sys.argv) != 3:
        sys.exit(__doc__)
    check_environment()
    main(sys.argv[1], sys.argv[2])
