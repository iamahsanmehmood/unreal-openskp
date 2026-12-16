"""Build tests/models/far_origin.skp for testing OpenSKP 1.10.0 mesh_origin handling.

Creates a small, project-owned SketchUp model containing:
  - Origin marker: a 1 m x 1 m x 1 m box near (0, 0, 0) m.
  - Far parent: a component whose 4 m x 2 m x 3 m box is drawn >100 m from its own
    local origin (at local 150..154 m, 200..202 m, 0..3 m) and placed at
    (-146 m, -199 m, 0 m) so its world box lands at (4..8 m, 1..3 m, 0..3 m).
  - Nested child: a 1 m x 1 m x 1 m box drawn at its own local (0..1 m) and placed
    inside Far parent at local (151.5 m, 200.5 m, 3.0 m), so it sits centered on
    top of Far parent at world (5.5..6.5 m, 1.5..2.5 m, 3..4 m).

Usage:
    python tools/make_far_origin_model.py
    python tools/make_expected.py tests/models/far_origin.skp tests/expected/far_origin.json
"""
from __future__ import annotations

import sys
from pathlib import Path

import openskp

INCHES_PER_METRE = 1.0 / 0.0254


def _m(metres: float) -> float:
    return metres * INCHES_PER_METRE


def add_box(builder, x0_m: float, y0_m: float, z0_m: float, x1_m: float, y1_m: float, z1_m: float, material: int) -> None:
    """Add an outward-facing 6-face axis-aligned box (dimensions in metres)."""
    x0, y0, z0 = _m(x0_m), _m(y0_m), _m(z0_m)
    x1, y1, z1 = _m(x1_m), _m(y1_m), _m(z1_m)

    faces = [
        # Bottom (-Z)
        [(x0, y0, z0), (x0, y1, z0), (x1, y1, z0), (x1, y0, z0)],
        # Top (+Z)
        [(x0, y0, z1), (x1, y0, z1), (x1, y1, z1), (x0, y1, z1)],
        # Front (-Y)
        [(x0, y0, z0), (x1, y0, z0), (x1, y0, z1), (x0, y0, z1)],
        # Back (+Y)
        [(x1, y1, z0), (x0, y1, z0), (x0, y1, z1), (x1, y1, z1)],
        # Left (-X)
        [(x0, y1, z0), (x0, y0, z0), (x0, y0, z1), (x0, y1, z1)],
        # Right (+X)
        [(x1, y0, z0), (x1, y1, z0), (x1, y1, z1), (x1, y0, z1)],
    ]
    for pts in faces:
        builder.add_face(pts, material=material, back_material=material)


def build_far_origin_skp(out_path: Path) -> None:
    model = openskp.create_vff()

    mat_origin = model.add_material("Origin blue", [60, 120, 210, 255])
    mat_far = model.add_material("Far stone", [196, 178, 148, 255])
    mat_child = model.add_material("Child coral", [220, 92, 72, 255])

    with model.add_component_definition("Origin marker") as origin_def:
        add_box(origin_def, 0.0, 0.0, 0.0, 1.0, 1.0, 1.0, mat_origin)

    with model.add_component_definition("Nested child") as child_def:
        add_box(child_def, 0.0, 0.0, 0.0, 1.0, 1.0, 1.0, mat_child)

    with model.add_component_definition("Far parent") as far_def:
        # Drawn >100 m from Far parent's own local origin so OpenSKP 1.10.0 assigns a
        # non-zero mesh_origin, folds it into Far parent's matrix, and undoes it on children.
        add_box(far_def, 150.0, 200.0, 0.0, 154.0, 202.0, 3.0, mat_far)
        far_def.add_instance(
            child_def,
            name="Nested child",
            translation=(_m(151.5), _m(200.5), _m(3.0)),
        )

    model.add_instance(origin_def, name="Origin marker", translation=(0.0, 0.0, 0.0))
    model.add_instance(
        far_def,
        name="Far parent",
        translation=(_m(-146.0), _m(-199.0), 0.0),
    )

    model.add_scene(
        "Overview",
        eye=(_m(-4.0), _m(-9.0), _m(6.5)),
        target=(_m(4.0), _m(1.5), _m(1.8)),
        up=(0.0, 0.0, 1.0),
        perspective=True,
        fov=45.0,
    )

    out_path.parent.mkdir(parents=True, exist_ok=True)
    model.save(str(out_path))


def main(argv: list[str]) -> int:
    repo_root = Path(__file__).resolve().parent.parent
    out_path = Path(argv[1]) if len(argv) > 1 else (repo_root / "tests" / "models" / "far_origin.skp")
    build_far_origin_skp(out_path)

    scene = openskp.SkpFile.open(out_path).build_instanced_scene()
    print(f"wrote {out_path} ({out_path.stat().st_size} bytes)")
    for res in scene.mesh_resources:
        print(f"  resource {res.definition_name!r}: origin={res.origin}")

    def show_node(node, indent=0):
        print("  " * indent + f"node {node.name!r} def={node.definition_name!r} mesh_origin={node.mesh_origin}")
        for child in node.children:
            show_node(child, indent + 1)

    show_node(scene.scene_hierarchy)
    if scene.bounds is not None:
        print(f"  bounds scene_m_y_up: min={scene.bounds.min}, max={scene.bounds.max}")
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv))
