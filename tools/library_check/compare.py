"""Compare library_check's output with a tests/expected/*.json file.

    library_check model.skp > out.txt
    python tools/library_check/compare.py out.txt tests/expected/model.json
"""
import json
import sys


def main(out_path, expected_path):
    expected = json.load(open(expected_path, encoding="utf-8"))
    rows = [line.rstrip("\n").split("|") for line in open(out_path, encoding="utf-8")]
    problems = []

    # Meshes are matched by definition name: the expected file is in name order,
    # the library's list is not. Each section prints "<material>," and an
    # unpainted section has an empty material name, so keep the empty entries.
    meshes = [r for r in rows if r[0] == "mesh"]
    if len(meshes) != len(expected["meshes"]):
        problems.append(f"meshes: {len(meshes)}, expected {len(expected['meshes'])}")
    got_meshes = sorted((row[1], int(row[2]), sorted(row[3].split(",")[:-1]), int(row[4]), int(row[5]))
                        for row in meshes)
    wanted_meshes = sorted((m["definition"], m["sections"], sorted(m["materials"]), m["triangles"], m["vertices"])
                           for m in expected["meshes"])
    for got, wanted in zip(got_meshes, wanted_meshes):
        if got != wanted:
            problems.append(f"mesh {got[0]}: {got[1:]}, expected {wanted[0]} {wanted[1:]}")

    counts = dict(pair.split("=") for pair in next(r for r in rows if r[0] == "counts")[1:])
    names = {"meshes": "meshes", "sections": "mesh_sections", "triangles": "triangles",
             "back": "back_triangles", "vertices": "vertices", "materials": "materials",
             "textures": "textures", "nodes": "nodes", "with_mesh": "nodes_with_mesh",
             "depth": "max_depth", "tags": "tags", "scenes": "scenes"}
    for key, name in names.items():
        if int(counts[key]) != expected["counts"][name]:
            problems.append(f"{name}: {counts[key]}, expected {expected['counts'][name]}")

    tags = {r[1]: int(r[2]) for r in rows if r[0] == "tag"}
    for tag in expected["tags"]:
        if tags.get(tag["name"], 0) != tag["nodes"]:
            problems.append(f"tag {tag['name']}: {tags.get(tag['name'], 0)} nodes, expected {tag['nodes']}")

    # Material names are not unique: a model can have two unnamed materials (the
    # style's front and back colours) or one SketchUp material both one- and
    # two-sided. So each expected material is matched with an unused library
    # material that has the same name, colour, texture or not, and Two Sided.
    def same(row, want):
        colour = [float(x) for x in row[2].split(",")]
        return (row[1] == want["name"]
                and all(abs(a - b) <= 1e-4 for a, b in zip(colour, want["base_color"]))
                and (row[3] != "-1") == (want["texture"] is not None)
                and bool(int(row[4])) == want["double_sided"])

    unused = [r for r in rows if r[0] == "material"]
    for want in expected["materials"]:
        match = next((r for r in unused if same(r, want)), None)
        if match is None:
            problems.append(f"material {want['name']!r}: none with colour {want['base_color']}, "
                            f"texture {want['texture'] is not None}, Two Sided {want['double_sided']}")
        else:
            unused.remove(match)
    for row in unused:
        problems.append(f"material {row[1]!r}: not in the expected numbers")

    textures = sorted((r[1], r[2], int(r[3])) for r in rows if r[0] == "texture")
    wanted = sorted((t["filename"], t["mime_type"], t["bytes"]) for t in expected["textures"])
    if textures != wanted:
        problems.append(f"textures: {textures}, expected {wanted}")

    bounds = next((r for r in rows if r[0] == "bounds"), None)
    if bounds and expected["bounds"]:
        got = [float(x) for x in bounds[1].split(",")] + [float(x) for x in bounds[2].split(",")]
        want = expected["bounds"]["scene_m_y_up"]["min"] + expected["bounds"]["scene_m_y_up"]["max"]
        if any(abs(a - b) > 1e-4 for a, b in zip(got, want)):
            problems.append(f"bounds: {got}, expected {want}")

    for problem in problems:
        print(f"FAIL  {problem}")
    if not problems:
        print(f"ok    the C++ library matches {expected_path}")
    return 1 if problems else 0


if __name__ == "__main__":
    if len(sys.argv) != 3:
        sys.exit(__doc__)
    sys.exit(main(sys.argv[1], sys.argv[2]))
