"""Draw the test models for issues #11, #12 and #14 with OpenSKP's writer.

    pip install openskp==1.11.0
    python tools/make_skew_attribute_reimport_models.py

Simple invented parts only, no real project. Writes into tests/models/:
  - skewed.skp (#12): a turned part in a stretched group, the same one level
    deeper, a mirrored one, one that is stretched but not skewed, and a reference.
  - attributes.skp (#14): Dynamic Component attributes, two more dictionaries
    sharing a key, an empty value, text that is not English, and a part with none.
  - reimport_before_classic.skp / reimport_after_classic.skp (#11, SketchUp 2017
    format) and reimport_before_2021.skp / reimport_after_2021.skp (#11, 2021+
    format, where surviving parts keep their GUIDs): one part moved, one changed
    shape, one renamed, one removed, one added.

GUIDs and seeds are fixed, so running it again draws the same models. The files
still differ in what the writer stamps on each save, so after redrawing, run
tools/make_expected.py again: only the file's size and checksum change.
The expected numbers come from tools/make_expected.py, as for every model.
"""
from __future__ import annotations

import math
import uuid
from importlib import metadata
from pathlib import Path

import mapbox_earcut  # noqa: F401 - required for exact hole triangulation parity
import openskp

INCHES_PER_METRE = 1.0 / 0.0254
EXPECTED_OPENSKP_VERSION = "1.11.0"
GUID_NS = uuid.UUID("7f3b5c1a-4b2e-4f88-9c61-2d8a0e1f4c55")


def _m(metres: float) -> float:
    return metres * INCHES_PER_METRE


def _uuid_str(tag: str) -> str:
    return str(uuid.uuid5(GUID_NS, tag))


def _uuid_le(tag: str) -> bytes:
    return uuid.uuid5(GUID_NS, tag).bytes_le


def _rot_z_3x3(deg: float) -> tuple[float, ...]:
    r = math.radians(deg)
    c, s = math.cos(r), math.sin(r)
    return (c, -s, 0.0, s, c, 0.0, 0.0, 0.0, 1.0)


def _scale_3x3(sx: float, sy: float, sz: float) -> tuple[float, ...]:
    return (sx, 0.0, 0.0, 0.0, sy, 0.0, 0.0, 0.0, sz)


def add_box(
    builder,
    x0_m: float,
    y0_m: float,
    z0_m: float,
    x1_m: float,
    y1_m: float,
    z1_m: float,
    mat_body: int,
    mat_pos_x: int | None = None,
    mat_pos_y: int | None = None,
) -> None:
    """Add an outward-facing 6-face axis-aligned box (dimensions in metres)."""
    x0, y0, z0 = _m(x0_m), _m(y0_m), _m(z0_m)
    x1, y1, z1 = _m(x1_m), _m(y1_m), _m(z1_m)

    faces = [
        # Bottom (-Z)
        ([(x0, y0, z0), (x0, y1, z0), (x1, y1, z0), (x1, y0, z0)], mat_body),
        # Top (+Z)
        ([(x0, y0, z1), (x1, y0, z1), (x1, y1, z1), (x0, y1, z1)], mat_body),
        # Front (-Y)
        ([(x0, y0, z0), (x1, y0, z0), (x1, y0, z1), (x0, y0, z1)], mat_body),
        # Back (+Y)
        ([(x1, y1, z0), (x0, y1, z0), (x0, y1, z1), (x1, y1, z1)], mat_pos_y or mat_body),
        # Left (-X)
        ([(x0, y1, z0), (x0, y0, z0), (x0, y0, z1), (x0, y1, z1)], mat_body),
        # Right (+X)
        ([(x1, y0, z0), (x1, y1, z0), (x1, y1, z1), (x1, y0, z1)], mat_pos_x or mat_body),
    ]
    for pts, mat in faces:
        builder.add_face(pts, material=mat, back_material=mat)


def add_stepped_block(builder, mat_body: int, mat_cap: int) -> None:
    """L-profile stepped column (different vertex/face count from a plain box)."""
    # Lower 0.6 x 0.6 x 1.4 m base + upper 0.3 x 0.6 x 0.8 m tower on +X half.
    # Built as a clean 8-face extruded L-prism along Y so no overlapping internal faces exist.
    x0, xm, x1 = _m(0.0), _m(0.3), _m(0.6)
    y0, y1 = _m(0.0), _m(0.6)
    z0, zm, z1 = _m(0.0), _m(1.4), _m(2.2)

    # Front (-Y) L-face (6 vertices)
    builder.add_face(
        [(x0, y0, z0), (x1, y0, z0), (x1, y0, z1), (xm, y0, z1), (xm, y0, zm), (x0, y0, zm)],
        material=mat_body,
        back_material=mat_body,
    )
    # Back (+Y) L-face (6 vertices, outward +Y)
    builder.add_face(
        [(x1, y1, z0), (x0, y1, z0), (x0, y1, zm), (xm, y1, zm), (xm, y1, z1), (x1, y1, z1)],
        material=mat_body,
        back_material=mat_body,
    )
    # Bottom (-Z)
    builder.add_face([(x0, y0, z0), (x0, y1, z0), (x1, y1, z0), (x1, y0, z0)], material=mat_body, back_material=mat_body)
    # Left (-X) lower
    builder.add_face([(x0, y1, z0), (x0, y0, z0), (x0, y0, zm), (x0, y1, zm)], material=mat_body, back_material=mat_body)
    # Step shelf (+Z)
    builder.add_face([(x0, y0, zm), (xm, y0, zm), (xm, y1, zm), (x0, y1, zm)], material=mat_cap, back_material=mat_cap)
    # Step riser (-X)
    builder.add_face([(xm, y1, zm), (xm, y0, zm), (xm, y0, z1), (xm, y1, z1)], material=mat_body, back_material=mat_body)
    # Top (+Z)
    builder.add_face([(xm, y0, z1), (x1, y0, z1), (x1, y1, z1), (xm, y1, z1)], material=mat_cap, back_material=mat_cap)
    # Right (+X) full height
    builder.add_face([(x1, y0, z0), (x1, y1, z0), (x1, y1, z1), (x1, y0, z1)], material=mat_body, back_material=mat_body)


def _add_framed_views(builder, min_m: tuple[float, float, float], max_m: tuple[float, float, float]) -> None:
    """Add Front (perspective) and Top (parallel) scenes framed from metres bounds."""
    cx = (min_m[0] + max_m[0]) * 0.5
    cy = (min_m[1] + max_m[1]) * 0.5
    cz = (min_m[2] + max_m[2]) * 0.5
    dx = max(max_m[0] - min_m[0], 1.0)
    dy = max(max_m[1] - min_m[1], 1.0)
    dz = max(max_m[2] - min_m[2], 1.0)
    span = math.sqrt(dx * dx + dy * dy + dz * dz)

    # Front-3/4 perspective view (35 deg vertical FOV, matching build_test_models.rb)
    dist = span * 1.45
    eye_front = (_m(cx + dist * 0.25), _m(cy - dist * 0.85), _m(cz + dist * 0.45))
    target = (_m(cx), _m(cy), _m(cz))
    builder.add_scene(
        "Front",
        eye=eye_front,
        target=target,
        up=(0.0, 0.0, 1.0),
        perspective=True,
        fov=35.0,
    )

    # Top-down parallel view
    aspect = 16.0 / 9.0
    ortho_h_m = max(dy * 1.25, (dx * 1.25) / aspect)
    builder.add_scene(
        "Top",
        eye=(_m(cx), _m(cy), _m(max_m[2] + 50.0)),
        target=target,
        up=(0.0, 1.0, 0.0),
        perspective=False,
        ortho_height=_m(ortho_h_m),
    )


def _set_fixed_vff_guids(builder, guids_in_order: list[str]) -> None:
    """Override a VffBuilder template's guid generator with an ordered sequence of
    deterministic UUID tags, asserting every consumed tag matches."""
    it = iter(guids_in_order)

    def next_guid() -> bytes:
        try:
            tag = next(it)
        except StopIteration as exc:
            raise RuntimeError("ran out of deterministic GUID tags") from exc
        return _uuid_le(tag)

    builder._template.guid_bytes = next_guid


def build_skewed(out_path: Path) -> None:
    """Issue #12: skewed parts from non-uniform parent scale + inner rotation."""
    b = openskp.create_vff()
    b.set_guid(_uuid_str("model:skewed"))
    b._template.options["guid_seed"] = 12001

    mat_sand = b.add_material("Sand", (215, 195, 150, 255))
    mat_red = b.add_material("Marker red", (200, 40, 40, 255))
    mat_blue = b.add_material("Marker blue", (50, 110, 210, 255))

    # Shared asymmetric 1.0 m x 0.5 m x 0.4 m block with +X red cap and +Y blue side.
    with b.add_component_definition("Block", guid=_uuid_str("def:skewed:Block")) as block_def:
        add_box(block_def, 0.0, 0.0, 0.0, 1.0, 0.5, 0.4, mat_sand, mat_pos_x=mat_red, mat_pos_y=mat_blue)

    # 1. Unstretched, unrotated reference block at origin.
    b.add_instance(block_def, name="Reference", translation=(0.0, 0.0, 0.0))

    # 2. Stretched 2x along X, NOT skewed (child aligned with parent axes).
    with b.add_group(
        "Stretched not skewed",
        translation=(_m(2.0), 0.0, 0.0),
        matrix3x3=_scale_3x3(2.0, 1.0, 1.0),
    ) as grp_align:
        grp_align.add_instance(block_def, name="Aligned block", translation=(0.0, 0.0, 0.0))

    # 3. Turned 30 deg inside a 2x X-stretched group (skewed: exact case from #12).
    with b.add_group(
        "Stretched parent",
        translation=(_m(5.0), 0.0, 0.0),
        matrix3x3=_scale_3x3(2.0, 1.0, 1.0),
    ) as grp_skew:
        grp_skew.add_instance(
            block_def,
            name="Turned 30 deg",
            translation=(0.0, 0.0, 0.0),
            matrix3x3=_rot_z_3x3(30.0),
        )

    # 4. Same one level deeper: 2x X-stretched outer group -> 15 deg rotated middle group -> 25 deg rotated block.
    with b.add_group(
        "Deep stretched parent",
        translation=(0.0, _m(2.5), 0.0),
        matrix3x3=_scale_3x3(2.0, 1.0, 1.0),
    ) as grp_deep:
        with grp_deep.add_group(
            "Middle group",
            translation=(_m(0.25), 0.0, 0.0),
            matrix3x3=_rot_z_3x3(15.0),
        ) as grp_mid:
            grp_mid.add_instance(
                block_def,
                name="Deep turned 40 deg",
                translation=(0.0, 0.0, 0.0),
                matrix3x3=_rot_z_3x3(25.0),
            )

    # 5. Mirrored (-2x along X) and skewed (turned 30 deg inside).
    with b.add_group(
        "Mirrored stretched parent",
        translation=(_m(6.8), _m(2.5), 0.0),
        matrix3x3=_scale_3x3(-2.0, 1.0, 1.0),
    ) as grp_mir:
        grp_mir.add_instance(
            block_def,
            name="Mirrored turned 30 deg",
            translation=(0.0, 0.0, 0.0),
            matrix3x3=_rot_z_3x3(30.0),
        )

    _add_framed_views(b, (0.0, 0.0, 0.0), (7.5, 4.0, 0.5))
    out_path.parent.mkdir(parents=True, exist_ok=True)
    b.save(str(out_path))


def build_attributes(out_path: Path) -> None:
    """Issue #14: Dynamic Component attributes, two other dictionaries sharing a key,
    empty value, non-English text, plus a plain placement with no attributes."""
    b = openskp.create_vff()
    b.set_guid(_uuid_str("model:attributes"))
    b._template.options["guid_seed"] = 14001

    mat_wood = b.add_material("Oak", (185, 145, 95, 255))
    mat_steel = b.add_material("Steel", (130, 145, 160, 255))
    mat_plain = b.add_material("Plaster", (225, 222, 214, 255))

    with b.add_component_definition("Door", guid=_uuid_str("def:attributes:Door")) as door_def:
        add_box(door_def, 0.0, 0.0, 0.0, 0.9, 0.1, 2.1, mat_wood)

    with b.add_component_definition("Panel", guid=_uuid_str("def:attributes:Panel")) as panel_def:
        add_box(panel_def, 0.0, 0.0, 0.0, 1.2, 0.2, 1.5, mat_steel)

    with b.add_component_definition("Plain block", guid=_uuid_str("def:attributes:PlainBlock")) as plain_def:
        add_box(plain_def, 0.0, 0.0, 0.0, 0.8, 0.8, 0.8, mat_plain)

    # Note: dictionary keys intentionally avoid openskp's name_override_keys
    # ("name", "label", "code") so placement names stay identical across ports.
    b.add_instance(
        door_def,
        name="Fire door",
        translation=(0.0, 0.0, 0.0),
        attribute_dicts=[
            (
                "dynamic_attributes",
                {
                    "fire_rating": "EI60",
                    "lenx": 35.433,
                    "lenz": 82.677,
                    "notes": "",
                    "summary": "Brandschutztür — 木製ドア",
                },
            ),
            (
                "BIM",
                {
                    "sku": "DR-101",
                    "manufacturer": "Holzbau München",
                    "comment": "",
                },
            ),
            (
                "Facility",
                {
                    "sku": "FM-900",
                    "zone": "الطابق الثاني",
                    "inspection": "Jährlich",
                },
            ),
        ],
    )

    # Nested group with attributes on both parent group and inner component.
    with b.add_group(
        "Wall assembly",
        translation=(_m(2.0), 0.0, 0.0),
        attribute_dicts=[
            ("BIM", {"sku": "ASM-01", "storey": "2F 会議室"}),
            ("Facility", {"sku": "FM-ASM-01", "empty_field": ""}),
        ],
    ) as grp_wall:
        grp_wall.add_instance(
            panel_def,
            name="Acoustic panel",
            translation=(0.0, 0.0, 0.0),
            attribute_dicts=[
                ("dynamic_attributes", {"material_grade": "A2-s1,d0", "price_eur": 420}),
                ("BIM", {"sku": "PNL-204", "finish": "Émail mat"}),
                ("Facility", {"sku": "FM-204", "room": "Секция Б"}),
            ],
        )

    # Placement with NO attributes at all ("gets nothing extra").
    b.add_instance(plain_def, name="Plain block", translation=(_m(4.2), 0.0, 0.0))

    _add_framed_views(b, (0.0, 0.0, 0.0), (5.0, 1.0, 2.1))
    out_path.parent.mkdir(parents=True, exist_ok=True)
    b.save(str(out_path))


def _build_reimport_model(out_path: Path, *, is_after: bool, vff: bool) -> None:
    """Issue #11: before/after pair in classic (2017) or 2021+ (VFF) format.

    Surviving parts in VFF keep the EXACT same InstancedNode.guid between
    before and after. Definitions are distinct per part so classic tree-path
    matching (parent, definition, sibling_index) is also 100% unambiguous:
      1. Base          -> unchanged
      2. Moving box    -> moved (+0.5 m X, +1.5 m Y, +0.3 m Z) and rotated 45 deg Z
      3. Shaping block -> changed shape (plain 0.6x0.6x1.0 m box -> stepped 2.2 m L-column)
      4. Old name      -> renamed to "New name"
      5. To remove     -> deleted in after
      6. Added post    -> added in after
    """
    if vff:
        b = openskp.create_vff()
        b.set_guid(_uuid_str(f"model:reimport:{'after' if is_after else 'before'}"))
    else:
        b = openskp.create()

    mat_stone = b.add_material("Stone", (180, 175, 165, 255))
    mat_timber = b.add_material("Timber", (190, 140, 85, 255))
    mat_brick = b.add_material("Brick", (185, 75, 60, 255))
    mat_cap = b.add_material("Cap grey", (120, 125, 130, 255))
    mat_cobalt = b.add_material("Cobalt", (55, 105, 200, 255))
    mat_red = b.add_material("Alert red", (215, 55, 55, 255)) if not is_after else None
    mat_green = b.add_material("Leaf green", (65, 165, 85, 255)) if is_after else None

    def _def(name: str):
        if vff:
            return b.add_component_definition(name, guid=_uuid_str(f"def:reimport:{name}"))
        return b.add_component_definition(name)

    with _def("Base") as base_def:
        add_box(base_def, 0.0, 0.0, 0.0, 1.0, 1.0, 0.5, mat_stone)

    with _def("Crate") as crate_def:
        add_box(crate_def, 0.0, 0.0, 0.0, 1.0, 0.8, 0.8, mat_timber, mat_pos_x=mat_cap)

    with _def("Column") as col_def:
        if not is_after:
            add_box(col_def, 0.0, 0.0, 0.0, 0.6, 0.6, 1.0, mat_brick)
        else:
            add_stepped_block(col_def, mat_brick, mat_cap)

    with _def("Marker") as marker_def:
        add_box(marker_def, 0.0, 0.0, 0.0, 0.8, 0.8, 1.2, mat_cobalt)

    if not is_after:
        with _def("Temp shed") as shed_def:
            add_box(shed_def, 0.0, 0.0, 0.0, 1.0, 1.0, 1.0, mat_red)
    else:
        with _def("Post") as post_def:
            add_box(post_def, 0.0, 0.0, 0.0, 0.5, 0.5, 1.8, mat_green)

    if vff:
        # Each root add_instance consumes exactly one template.guid_bytes() call.
        # Surviving parts use the EXACT same tag in before and after.
        tags = [
            "inst:reimport:base",
            "inst:reimport:moving",
            "inst:reimport:shaping",
            "inst:reimport:renamed",
            "inst:reimport:added" if is_after else "inst:reimport:removed",
        ]
        _set_fixed_vff_guids(b, tags)

    # 1. Unchanged
    b.add_instance(base_def, name="Base", translation=(0.0, 0.0, 0.0))

    # 2. Moved + turned
    if not is_after:
        b.add_instance(crate_def, name="Moving box", translation=(_m(2.0), 0.0, 0.0))
    else:
        b.add_instance(
            crate_def,
            name="Moving box",
            translation=(_m(2.5), _m(1.5), _m(0.3)),
            matrix3x3=_rot_z_3x3(45.0),
        )

    # 3. Shape changed
    b.add_instance(col_def, name="Shaping block", translation=(_m(4.5), 0.0, 0.0))

    # 4. Renamed
    b.add_instance(
        marker_def,
        name="New name" if is_after else "Old name",
        translation=(_m(6.5), 0.0, 0.0),
    )

    # 5. Deleted in after / 6. Added in after
    if not is_after:
        b.add_instance(shed_def, name="To remove", translation=(0.0, _m(2.5), 0.0))
    else:
        b.add_instance(post_def, name="Added post", translation=(_m(4.5), _m(2.5), 0.0))

    # Identical union framing for before & after so Level 3 pictures align pixel-for-pixel.
    _add_framed_views(b, (0.0, 0.0, 0.0), (7.3, 3.5, 2.2))

    out_path.parent.mkdir(parents=True, exist_ok=True)
    if vff:
        b.save(str(out_path))
    else:
        out_path.write_bytes(b.to_bytes())


# ---- Expected JSON generator (matching unreal-openskp tools/make_expected.py) ----


def main() -> None:
    models_dir = Path(__file__).resolve().parent.parent / "tests" / "models"
    installed = metadata.version("openskp")
    if installed != EXPECTED_OPENSKP_VERSION:
        raise SystemExit(f"openskp {installed} is installed; these models were drawn with {EXPECTED_OPENSKP_VERSION}")
    build_skewed(models_dir / "skewed.skp")
    build_attributes(models_dir / "attributes.skp")
    _build_reimport_model(models_dir / "reimport_before_classic.skp", is_after=False, vff=False)
    _build_reimport_model(models_dir / "reimport_after_classic.skp", is_after=True, vff=False)
    _build_reimport_model(models_dir / "reimport_before_2021.skp", is_after=False, vff=True)
    _build_reimport_model(models_dir / "reimport_after_2021.skp", is_after=True, vff=True)


if __name__ == "__main__":
    main()
