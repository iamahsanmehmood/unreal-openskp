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

    meshes = [r for r in rows if r[0] == "mesh"]
    if len(meshes) != len(expected["meshes"]):
        problems.append(f"meshes: {len(meshes)}, expected {len(expected['meshes'])}")
    for row, want in zip(meshes, expected["meshes"]):
        got = (row[1], int(row[2]), sorted(x for x in row[3].split(",") if x), int(row[4]), int(row[5]))
        wanted = (want["definition"], want["sections"], want["materials"], want["triangles"], want["vertices"])
        if got != wanted:
            problems.append(f"mesh {row[1]}: {got}, expected {wanted}")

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

    materials = {r[1]: r for r in rows if r[0] == "material"}
    for want in expected["materials"]:
        row = materials.get(want["name"])
        if row is None:
            problems.append(f"material {want['name']}: missing")
            continue
        colour = [float(x) for x in row[2].split(",")]
        if any(abs(a - b) > 1e-4 for a, b in zip(colour, want["base_color"])):
            problems.append(f"material {want['name']}: colour {colour}, expected {want['base_color']}")
        if (row[3] != "-1") != (want["texture"] is not None):
            problems.append(f"material {want['name']}: texture differs")
        if bool(int(row[4])) != want["double_sided"]:
            problems.append(f"material {want['name']}: double_sided differs")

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
