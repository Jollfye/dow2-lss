#!/usr/bin/env python3
"""Verify lobby Copy Invite Link SWF button, Row 3 alignment, and 10-locale invite strings."""

from __future__ import annotations

import importlib
import struct
import sys
from pathlib import Path

import pytest

PUBLIC = Path(__file__).resolve().parents[2]
try:
    import stage_helpers
    from allure_helpers import (
        allure,
        attach_json,
        check_eq,
        check_false,
        check_in,
        check_true,
    )
    from ui.codec import gfx_codec as codec
    from ui.final_stand import final_stand_lobby_layout as fs_layout
    from ui.lobby import lobby_action_tails as safety
    from ui.lobby import lobby_base_layout as base_layout
    from ui.lobby import lobby_copy_link_button as clb
except ImportError:  # pragma: no cover - direct script execution without pytest.ini
    for _extra in (PUBLIC / "tests", PUBLIC / "packaging", PUBLIC / "scripts"):
        if str(_extra) not in sys.path:
            sys.path.insert(0, str(_extra))
    stage_helpers = importlib.import_module("stage_helpers")
    _allure_helpers = importlib.import_module("allure_helpers")
    allure = _allure_helpers.allure
    attach_json = _allure_helpers.attach_json
    check_eq = _allure_helpers.check_eq
    check_false = _allure_helpers.check_false
    check_in = _allure_helpers.check_in
    check_true = _allure_helpers.check_true
    codec = importlib.import_module("ui.codec.gfx_codec")
    fs_layout = importlib.import_module("ui.final_stand.final_stand_lobby_layout")
    safety = importlib.import_module("ui.lobby.lobby_action_tails")
    base_layout = importlib.import_module("ui.lobby.lobby_base_layout")
    clb = importlib.import_module("ui.lobby.lobby_copy_link_button")


def _skip_fill_styles_shape3(data: bytes, pos: int) -> int:
    count = data[pos]
    pos += 1
    if count == 0xFF:
        count = struct.unpack_from("<H", data, pos)[0]
        pos += 2
    for _ in range(count):
        ftype = data[pos]
        pos += 1
        if ftype == 0x00:
            pos += 4  # RGBA
        elif ftype in (0x10, 0x12, 0x13):
            _, consumed = codec.decode_matrix(data, pos)
            pos += consumed
            grad_count = data[pos] & 0x0F
            pos += 1 + grad_count * 5
            if ftype == 0x13:
                pos += 2
        else:
            raise AssertionError(f"Unsupported fill style 0x{ftype:02X}")
    return pos


def _skip_line_styles_shape3(data: bytes, pos: int) -> int:
    count = data[pos]
    pos += 1
    if count == 0xFF:
        count = struct.unpack_from("<H", data, pos)[0]
        pos += 2
    return pos + count * 6


def _decode_shape3_polygons(tag_raw: bytes) -> tuple[int, tuple[int, int, int, int], list[list[tuple[int, int]]], bool]:
    """Decode DefineShape3 bounds, closed polygon contours, and whether any curved edge appears."""
    tag = codec.walk_tags(tag_raw, 0, len(tag_raw))[0]
    assert tag.code == 32
    body = tag_raw[tag.body:tag.body + tag.len]
    shape_id = struct.unpack_from("<H", body, 0)[0]
    br_rect = codec.BitReader(body, 2)
    nb = br_rect.u(5)
    bounds = tuple(br_rect.s(nb) for _ in range(4))
    br_rect.align()
    pos = br_rect.byte
    pos = _skip_fill_styles_shape3(body, pos)
    pos = _skip_line_styles_shape3(body, pos)
    fill_bits = (body[pos] >> 4) & 0x0F
    line_bits = body[pos] & 0x0F
    pos += 1

    br = codec.BitReader(body, pos)
    polygons: list[list[tuple[int, int]]] = []
    current: list[tuple[int, int]] = []
    cx = cy = 0
    saw_curve = False

    while True:
        type_flag = br.u(1)
        if type_flag == 0:
            new_styles = br.u(1)
            line_style = br.u(1)
            fill1 = br.u(1)
            fill0 = br.u(1)
            move_to = br.u(1)
            if not (new_styles or line_style or fill1 or fill0 or move_to):
                if current:
                    polygons.append(current)
                break
            if move_to:
                if current:
                    polygons.append(current)
                    current = []
                mb = br.u(5)
                cx = br.s(mb)
                cy = br.s(mb)
                current = [(cx, cy)]
            if fill0:
                br.u(fill_bits)
            if fill1:
                br.u(fill_bits)
            if line_style:
                br.u(line_bits)
            if new_styles:
                if current:
                    polygons.append(current)
                    current = []
                br.align()
                p = br.byte
                p = _skip_fill_styles_shape3(body, p)
                p = _skip_line_styles_shape3(body, p)
                fill_bits = (body[p] >> 4) & 0x0F
                line_bits = body[p] & 0x0F
                br = codec.BitReader(body, p + 1)
        else:
            straight = br.u(1)
            num_bits = br.u(4) + 2
            if straight:
                general = br.u(1)
                if general:
                    dx = br.s(num_bits)
                    dy = br.s(num_bits)
                else:
                    vert = br.u(1)
                    if vert:
                        dx, dy = 0, br.s(num_bits)
                    else:
                        dx, dy = br.s(num_bits), 0
                cx += dx
                cy += dy
                current.append((cx, cy))
            else:
                saw_curve = True
                cx += br.s(num_bits) + br.s(num_bits)
                cy += br.s(num_bits) + br.s(num_bits)
                current.append((cx, cy))

    return shape_id, bounds, polygons, saw_curve  # type: ignore[return-value]


def _decode_button2_records(tag_raw: bytes) -> tuple[int, list[dict]]:
    """Decode DefineButton2 (tag 34) button ID and ButtonRecord entries."""
    tag = codec.walk_tags(tag_raw, 0, len(tag_raw))[0]
    assert tag.code == 34
    body = tag_raw[tag.body:tag.body + tag.len]
    button_id = struct.unpack_from("<H", body, 0)[0]
    pos = 5  # ButtonId (2) + Flags (1) + ActionOffset (2)
    records: list[dict] = []
    while pos < len(body) and body[pos] != 0:
        flags = body[pos]
        char_id, depth = struct.unpack_from("<HH", body, pos + 1)
        pos += 5
        matrix, used = codec.decode_matrix(body, pos)
        pos += used
        br = codec.BitReader(body, pos)
        has_add = bool(br.u(1))
        has_mult = bool(br.u(1))
        nbits = br.u(4)
        mults = tuple(br.s(nbits) for _ in range(4)) if has_mult else None
        adds = tuple(br.s(nbits) for _ in range(4)) if has_add else None
        br.align()
        pos = br.byte
        records.append({
            "flags": flags,
            "char_id": char_id,
            "depth": depth,
            "matrix": matrix,
            "mults": mults,
            "adds": adds,
        })
    return button_id, records


def _signed_area2(verts: list[tuple[int, int]] | tuple[tuple[int, int], ...]) -> int:
    """Return doubled signed polygon area (positive = clockwise in SWF y-down coords)."""
    return sum(
        a[0] * b[1] - b[0] * a[1]
        for a, b in zip(verts, (*verts[1:], verts[0]), strict=True)
    )


def _polygon_has_self_intersection(verts: list[tuple[int, int]] | tuple[tuple[int, int], ...]) -> bool:
    """Return True if any two non-adjacent edges of the closed polygon intersect."""
    def _cross(a: tuple[int, int], b: tuple[int, int], c: tuple[int, int]) -> int:
        return (b[0] - a[0]) * (c[1] - a[1]) - (b[1] - a[1]) * (c[0] - a[0])

    def _on_seg(a: tuple[int, int], b: tuple[int, int], c: tuple[int, int]) -> bool:
        return (
            min(a[0], b[0]) <= c[0] <= max(a[0], b[0])
            and min(a[1], b[1]) <= c[1] <= max(a[1], b[1])
        )

    def _hit(p1: tuple[int, int], p2: tuple[int, int], p3: tuple[int, int], p4: tuple[int, int]) -> bool:
        d1, d2 = _cross(p3, p4, p1), _cross(p3, p4, p2)
        d3, d4 = _cross(p1, p2, p3), _cross(p1, p2, p4)
        if ((d1 > 0 and d2 < 0) or (d1 < 0 and d2 > 0)) and ((d3 > 0 and d4 < 0) or (d3 < 0 and d4 > 0)):
            return True
        return (
            (d1 == 0 and _on_seg(p3, p4, p1))
            or (d2 == 0 and _on_seg(p3, p4, p2))
            or (d3 == 0 and _on_seg(p1, p2, p3))
            or (d4 == 0 and _on_seg(p1, p2, p4))
        )

    n = len(verts)
    edges = [(verts[i], verts[(i + 1) % n]) for i in range(n)]
    for i in range(n):
        for j in range(i + 1, n):
            if j == i + 1 or (i == 0 and j == n - 1):
                continue
            if _hit(*edges[i], *edges[j]):
                return True
    return False


def _decode_sprite_timeline(data: bytes, sprite_tag: codec.Tag) -> tuple[int, int, list[list[dict]]]:
    """Decode DefineSprite frame count and per-frame child tag lists."""
    mv = codec.Movie(data)
    sprite_id, frame_count = struct.unpack_from("<HH", data, sprite_tag.body)
    frames: list[list[dict]] = []
    cur: list[dict] = []
    for child in codec.sprite_children(data, sprite_tag):
        if child.code == 1:  # ShowFrame
            frames.append(cur)
            cur = []
        elif child.code == 0:  # End
            break
        elif child.code == 26:  # PlaceObject2
            cur.append({"code": 26, **codec.decode_place(mv, child)})
        elif child.code == 28:  # RemoveObject2
            depth = struct.unpack_from("<H", data, child.body)[0]
            cur.append({"code": 28, "depth": depth})
        elif child.code == 12:  # DoAction
            cur.append({"code": 12, "actions_hex": data[child.body:child.body + child.len].hex()})
        else:
            cur.append({"code": child.code})
    return sprite_id, frame_count, frames


def _simulate_sprite_goto(
    frames: list[list[dict]],
    transitions: tuple[int, ...],
) -> list[dict[int, dict]]:
    """Simulate SWF timeline execution across forward and rewind gotoAndStop(1..N) calls."""
    display: dict[int, dict] = {}
    cur_frame = 0  # 0-based active frame index; initialized on frame 1 (idx 0)

    def _apply_frame(idx: int) -> None:
        for op in frames[idx]:
            if op["code"] == 28:
                display.pop(op["depth"], None)
            elif op["code"] == 26:
                display[op["depth"]] = {
                    "char": op["char"],
                    "name": op["name"],
                    "matrix": op["matrix"],
                    "color_transform": op["color_transform"],
                    "flags": op["flags"],
                }

    _apply_frame(0)
    snapshots: list[dict[int, dict]] = []
    for target_1based in transitions:
        target = target_1based - 1
        if target > cur_frame:
            for idx in range(cur_frame + 1, target + 1):
                _apply_frame(idx)
        elif target < cur_frame:
            display.clear()
            for idx in range(target + 1):
                _apply_frame(idx)
        cur_frame = target
        snapshots.append({d: dict(info) for d, info in sorted(display.items())})
    return snapshots


def _native_housing_shape_tags() -> bytes:
    """Build minimal valid DefineShape (tag 2) placeholders for IDs 600, 601, 602."""
    shape_rect = codec.encode_rect(-560, 0, 0, 560)
    return b"".join(
        codec.emit_long_tag(2, struct.pack("<H", sid) + shape_rect + b"\x00\x00\x00\x00")
        for sid in clb.NATIVE_HOUSING_SOURCE_IDS
    )


def _make_synthetic_lobby_gfx(*, variant: str, include_native_housing: bool = True) -> bytes:
    """Build a minimal valid SWF v8 GFX movie with last_stand_info_mc and Receive_GetTooltipInfo."""
    header_rect = codec.encode_rect(0, 32000, 0, 24000)
    prefix = b"GFX\x08" + b"\x00\x00\x00\x00" + header_rect + struct.pack("<HH", 0x1E00, 1)

    kind_ty = (
        (base_layout.SLOT_CONTROL_SPECS[0]["ty"], base_layout.STAGE_AI2_KIND_TY_TWIPS)
        if variant == clb.VARIANT_LSS
        else (-794, -759)
    )
    kind_char = 291 if variant == clb.VARIANT_LSS else 1101

    def _place(name: str, depth: int, char_id: int, tx: int, ty: int) -> bytes:
        mat = codec.encode_matrix({
            "scale_x": 65536, "scale_y": 65536, "rot0": 0, "rot1": 0, "tx": tx, "ty": ty,
        })
        return codec.emit_long_tag(26, struct.pack("<BHH", 0x26, depth, char_id) + mat + name.encode("ascii") + b"\0")

    native_shapes = _native_housing_shape_tags() if include_native_housing else b""

    kind_sprite = codec.emit_long_tag(39, struct.pack("<HH", kind_char, 1) + codec.make_tag(1, b"") + codec.make_tag(0, b""))
    info_children = (
        _place("ai1kinddropdown", 11 if variant == clb.VARIANT_LSS else 6, kind_char, 24623, kind_ty[0])
        + _place("ai2kinddropdown", 10 if variant == clb.VARIANT_LSS else 8, kind_char, 24623, kind_ty[1])
        + codec.make_tag(1, b"")
        + codec.make_tag(0, b"")
    )
    info_sprite = codec.emit_long_tag(39, struct.pack("<HH", 180, 1) + info_children)
    place_info = _place("last_stand_info_mc", 118 if variant == clb.VARIANT_LSS else 1799, 180, 6981, 2474)

    pool = base_layout.enc_constant_pool(["Receive_GetTooltipInfo"])
    getter = base_layout.enc_define_function2("Receive_GetTooltipInfo", 0, 1, 0x002A, [], b"\x96\x02\x00\x05\x00\x3E")
    root_action = codec.emit_long_tag(12, pool + getter + b"\x00")
    raw = bytearray(
        prefix + native_shapes + kind_sprite + info_sprite + place_info
        + root_action + codec.make_tag(1, b"") + codec.make_tag(0, b"")
    )
    struct.pack_into("<I", raw, 4, len(raw))
    return bytes(raw)


@allure.epic("Lobby & Session Rules")
@allure.feature("Lobby Invite Link Share Button")
@allure.story("Cloned native scroll housing (1133..1135), Share glyph, 3-frame sprites, and emerald checkmark")
@allure.label("layer", "integration")
@allure.label("owner", "lss-packaging")
@allure.severity(allure.severity_level.CRITICAL)
@allure.tag("python", "swf", "ui", "invite-links")
@allure.title("Copy Link transform composites cloned native housing, unified Share glyph, 3-frame sprites, and fail-closed refusal")
@allure.description(
    """In the Last Stand lobby, the Share / Copy Invite Link button composites onto cloned native `button_scroll*` housing (`600/601/602 -> 1133..1135`) without `DefineScalingGrid` (tag 78), drawing a unified 3-node `<` Share silhouette by default and an emerald 6-vertex `ready_mc` checkmark (`CXFORM` + `DefineShape3`) after copying, while failing closed when native housing shapes are absent.

This test verifies that:

1. `derive_copy_link_button()` emits 15 character tags (`1133..1135` cloned native housing + `1120..1131` overlays/buttons/sprites) with zero `DefineScalingGrid` (tag 78) and whole-movie exact inverse;
2. all 7 `DefineShape3` shapes declare `(-270, 270, -270, 270)` twip (`27x27` stage-px) outer bounds and strictly straight edges;
3. `share_up`, `share_over`, and `share_down` draw a single clockwise non-self-intersecting symmetric `<` silhouette (`cy = -8`, pressed `cy = +2`), while `copied_up` and `copied_over` end with exact `CHECKMARK_VERTICES_TWIPS`;
4. `share_btn` / `copied_btn` emit hit-only `DefineButton2` (`0x08`) records inside 3-frame `DefineSprite` timelines (`DoAction(stop)` on Frame 1, valid forward/rewind `gotoAndStop`, and `0x08` CXFORM emerald tinting);
5. omitting native housing (`600..602`) fails closed with `COPY_LINK_NATIVE_HOUSING_MISSING`.

**Technical terms:**

1. `DefineShape3` (tag 32) — SWF v8 RGBA vector shape record supporting multi-layer gradients and alpha without bitmaps.
2. `DefineScalingGrid` (tag 78) — SWF 9-slice grid tag explicitly forbidden on the Copy Link button art.
3. `_share_glyph_union_poly` — single closed clockwise union silhouette tracing the 3 circular nodes and 2 connecting arms (`node_r=28`, `strut_hw=10`).
4. `CHECKMARK_NORMALIZED_VERTICES` — 6 normalized `(x, y)` coordinates matching the native `ready_mc` checkmark silhouette."""
)
def test_copy_link_artwork_native_housing_and_state_sprites() -> None:
    with allure.step("Transform synthetic LSS SWF with native DefineShape 600/601/602 and check tag census"):
        src = _make_synthetic_lobby_gfx(variant=clb.VARIANT_LSS, include_native_housing=True)
        out, facts = clb.derive_copy_link_button(src, variant=clb.VARIANT_LSS)
        mv = codec.Movie(out)
        clone_tags = {
            struct.unpack_from("<H", out, t.body)[0]: t
            for t in mv.tags
            if t.code == 2 and struct.unpack_from("<H", out, t.body)[0] in clb.NATIVE_HOUSING_CLONE_IDS.values()
        }
        shape3_by_id = {
            struct.unpack_from("<H", out, t.body)[0]: t.raw
            for t in mv.tags
            if t.code == 32 and struct.unpack_from("<H", out, t.body)[0] in range(1120, 1127)
        }
        attach_json(
            "Composite Share artwork inventory",
            {
                "art_tags_added": facts["art_tags_added"],
                "native_housing_ids": facts["native_housing_ids"],
                "shape3_ids": sorted(shape3_by_id),
                "movie_inverse": facts["movie_inverse"],
            },
        )
        check_true("native_scroll_housing flag is true", facts["native_scroll_housing"])
        check_eq("art_tags_added equals 15", facts["art_tags_added"], 15)
        check_eq("native_housing_ids map to 1133..1135", facts["native_housing_ids"], clb.NATIVE_HOUSING_CLONE_IDS)
        check_eq("All 3 cloned DefineShape tags 1133..1135 exist", sorted(clone_tags), [1133, 1134, 1135])
        check_eq("All 7 overlay/hit DefineShape3 tags exist", sorted(shape3_by_id), list(range(1120, 1127)))
        check_eq("Zero DefineScalingGrid (tag 78) tags emitted", sum(1 for t in mv.tags if t.code == 78), 0)
        check_true("Whole-movie exact inverse succeeds with native housing", facts["movie_inverse"])

    with allure.step("Decode DefineShape3 bounds, unified Share `<` silhouette, and 6-vertex checkmark"):
        expected_bounds = (-270, 270, -270, 270)
        expected_check = list(clb.CHECKMARK_VERTICES_TWIPS)
        expected_norm = (
            (-0.360, -0.151),
            (-0.095, +0.076),
            (+0.360, -0.340),
            (+0.360, -0.076),
            (-0.095, +0.340),
            (-0.360, +0.113),
        )
        check_eq(
            "Normalized checkmark constants match ready_mc 6-vertex coordinates",
            clb.CHECKMARK_NORMALIZED_VERTICES,
            expected_norm,
        )
        decoded_shapes = {}
        for sid, raw in sorted(shape3_by_id.items()):
            _, bounds, polys, saw_curve = _decode_shape3_polygons(raw)
            decoded_shapes[sid] = {"bounds": list(bounds), "layer_count": len(polys), "saw_curve": saw_curve}
            check_eq(f"Shape {sid} bounds equal (-270, 270, -270, 270) twips", bounds, expected_bounds)
            check_false(f"Shape {sid} uses strictly straight polygon edges (zero curves)", saw_curve)
            if sid in (clb.CHAR_IDS["share_up"], clb.CHAR_IDS["share_over"], clb.CHAR_IDS["share_down"]):
                face_poly = polys[-1]
                check_eq(f"Shape {sid} unified Share glyph closes cleanly to start vertex", face_poly[0], face_poly[-1])
                verts = face_poly[:-1]
                check_true(f"Shape {sid} unified Share glyph has clockwise winding", _signed_area2(verts) > 0)
                check_false(
                    f"Shape {sid} unified Share glyph has zero self-intersections",
                    _polygon_has_self_intersection(verts),
                )
                shift_y = 10 if sid == clb.CHAR_IDS["share_down"] else 0
                cy_axis = -8 + shift_y
                vset = set(verts)
                sym_misses = [(x, y) for x, y in verts if (x, 2 * cy_axis - y) not in vset]
                check_eq(f"Shape {sid} unified Share glyph is vertically symmetric around cy={cy_axis}", sym_misses, [])
            if sid in (clb.CHAR_IDS["copied_up"], clb.CHAR_IDS["copied_over"]):
                fg_poly = polys[-1]
                check_eq(f"Shape {sid} foreground checkmark closes cleanly to start vertex", fg_poly[0], fg_poly[-1])
                fg_verts = fg_poly[:-1]
                check_eq(f"Shape {sid} foreground checkmark has exactly 6 vertices", len(fg_verts), 6)
                check_eq(
                    f"Shape {sid} foreground checkmark vertices match exact ready_mc polygon (twips)",
                    fg_verts,
                    expected_check,
                )
        attach_json(
            "Decoded DefineShape3 audit",
            {"shapes": decoded_shapes, "expected_checkmark_twips": expected_check},
        )

    with allure.step("Audit hit-only DefineButton2 targets, 3-frame DefineSprite timelines, and CXFORM tinting"):
        btn_by_id = {
            struct.unpack_from("<H", out, t.body)[0]: t.raw
            for t in mv.tags
            if t.code == 34 and struct.unpack_from("<H", out, t.body)[0] in (clb.CHAR_IDS["share_btn"], clb.CHAR_IDS["copied_btn"])
        }
        _, share_recs = _decode_button2_records(btn_by_id[clb.CHAR_IDS["share_btn"]])
        _, copied_recs = _decode_button2_records(btn_by_id[clb.CHAR_IDS["copied_btn"]])
        check_eq("share_btn emits 1 hit-only ButtonRecord", len(share_recs), 1)
        check_eq("copied_btn emits 1 hit-only ButtonRecord", len(copied_recs), 1)
        check_eq("share_btn uses hit_shape with HitTest flag 0x08 only",
                 (share_recs[0]["flags"], share_recs[0]["char_id"], share_recs[0]["depth"]),
                 (0x08, clb.CHAR_IDS["hit_shape"], 1))
        check_eq("copied_btn uses hit_shape with HitTest flag 0x08 only",
                 (copied_recs[0]["flags"], copied_recs[0]["char_id"], copied_recs[0]["depth"]),
                 (0x08, clb.CHAR_IDS["hit_shape"], 1))

        sprite_by_id = {
            struct.unpack_from("<H", out, t.body)[0]: t
            for t in mv.tags
            if t.code == 39 and struct.unpack_from("<H", out, t.body)[0] in (clb.CHAR_IDS["share_mc"], clb.CHAR_IDS["copied_mc"])
        }
        _, share_fc, share_frames = _decode_sprite_timeline(out, sprite_by_id[clb.CHAR_IDS["share_mc"]])
        _, copied_fc, copied_frames = _decode_sprite_timeline(out, sprite_by_id[clb.CHAR_IDS["copied_mc"]])
        attach_json(
            "3-frame composite sprite timeline audit",
            {"share_frame_count": share_fc, "copied_frame_count": copied_fc,
             "share_frames": share_frames, "copied_frames": copied_frames},
        )
        check_eq("share_mc declares 3 frames", share_fc, 3)
        check_eq("copied_mc declares 3 frames", copied_fc, 3)
        check_in("share_mc Frame 1 executes DoAction(stop)", {"code": 12, "actions_hex": "0700"}, share_frames[0])
        check_in("copied_mc Frame 1 executes DoAction(stop)", {"code": 12, "actions_hex": "0700"}, copied_frames[0])

        seq = (1, 2, 3, 2, 1, 3, 1)
        share_snaps = _simulate_sprite_goto(share_frames, seq)
        copied_snaps = _simulate_sprite_goto(copied_frames, seq)
        for frame_no, s_snap, c_snap in zip(seq, share_snaps, copied_snaps, strict=True):
            check_eq(f"share_mc frame {frame_no} depth 1 holds housing_up 1133",
                     (s_snap[1]["char"], s_snap[1]["matrix"], s_snap[1]["color_transform"]),
                     (1133, clb.NATIVE_HOUSING_MATRIX, None))
            check_eq(f"copied_mc frame {frame_no} depth 1 applies COPIED_HOUSING_CXFORM on 1133 (flags & 0x08)",
                     (c_snap[1]["char"], c_snap[1]["matrix"], bool(c_snap[1]["flags"] & 0x08),
                      tuple(c_snap[1]["color_transform"]["multipliers"])),
                     (1133, clb.NATIVE_HOUSING_MATRIX, True, clb.COPIED_HOUSING_CXFORM))
            check_eq(f"share_mc frame {frame_no} keeps hit button at depth 5",
                     (s_snap[5]["char"], s_snap[5]["name"]), (clb.CHAR_IDS["share_btn"], "btn"))
            check_eq(f"copied_mc frame {frame_no} keeps hit button at depth 5",
                     (c_snap[5]["char"], c_snap[5]["name"]), (clb.CHAR_IDS["copied_btn"], "btn"))
            if frame_no == 1:
                check_eq("share_mc frame 1 places share_up at depth 2 and leaves depth 3 empty",
                         (s_snap[2]["char"], 3 in s_snap), (clb.CHAR_IDS["share_up"], False))
                check_eq("copied_mc frame 1 places copied_up at depth 2 and leaves depth 3 empty",
                         (c_snap[2]["char"], 3 in c_snap), (clb.CHAR_IDS["copied_up"], False))
            elif frame_no == 2:
                check_eq("share_mc frame 2 places share_over (depth 2) and housing_over 1134 (depth 3)",
                         (s_snap[2]["char"], s_snap[3]["char"], s_snap[3]["matrix"], s_snap[3]["color_transform"]),
                         (clb.CHAR_IDS["share_over"], 1134, clb.NATIVE_HOUSING_MATRIX, None))
                check_eq("copied_mc frame 2 places copied_over (depth 2) and COPIED_OVER_CXFORM on 1134 (depth 3)",
                         (c_snap[2]["char"], c_snap[3]["char"], bool(c_snap[3]["flags"] & 0x08),
                          tuple(c_snap[3]["color_transform"]["multipliers"])),
                         (clb.CHAR_IDS["copied_over"], 1134, True, clb.COPIED_OVER_CXFORM))
            else:
                check_eq("share_mc frame 3 places share_down (depth 2) and housing_down 1135 (depth 3)",
                         (s_snap[2]["char"], s_snap[3]["char"], s_snap[3]["matrix"], s_snap[3]["color_transform"]),
                         (clb.CHAR_IDS["share_down"], 1135, clb.NATIVE_HOUSING_MATRIX, None))
                check_eq("copied_mc frame 3 places copied_down (depth 2) and housing_down 1135 (depth 3)",
                         (c_snap[2]["char"], c_snap[3]["char"], c_snap[3]["matrix"], c_snap[3]["color_transform"]),
                         (clb.CHAR_IDS["copied_down"], 1135, clb.NATIVE_HOUSING_MATRIX, None))

    with allure.step("Confirm fail-closed refusal when native scroll housing shapes 600..602 are absent"):
        no_housing = _make_synthetic_lobby_gfx(variant=clb.VARIANT_LSS, include_native_housing=False)
        with pytest.raises(clb.toolchain.Refusal) as exc_info:
            clb.derive_copy_link_button(no_housing, variant=clb.VARIANT_LSS)
        check_eq(
            "Missing native housing refuses with COPY_LINK_NATIVE_HOUSING_MISSING",
            exc_info.value.reason,
            "COPY_LINK_NATIVE_HOUSING_MISSING",
        )


@allure.epic("Lobby & Session Rules")
@allure.feature("Lobby Invite Link Share Button")
@allure.story("Pool-free AVM1 receivers, callback ABI, and 10-locale horizontal clearance")
@allure.label("layer", "module")
@allure.label("owner", "lss-packaging")
@allure.severity(allure.severity_level.CRITICAL)
@allure.tag("python", "avm1", "ui", "invite-links")
@allure.title("Copy Link AVM1 exposes receivers, OnLssCopyLobbyLink callback, and >=42 px clearance")
@allure.description(
    """When the player hovers or clicks the Share button in an OPEN slot, ActionScript must switch visuals and tooltips dynamically, invoke `OnLssCopyLobbyLink` with slot `"0"` or `"1"`, play native click/rollover audio, and position the button cleanly after `"Invite Friend?"` with at least 42 stage-px clearance before `<- OPEN ->` across all 10 locales.

This test verifies that:

1. `build_copy_link_action_block()` produces pool-free AVM1 with valid branch targets for both `LSS` and `LSSFS`;
2. `Receive_SetLssCopyLinkState` (4 args) and `Receive_SetLssCopyLinkText` (2 args) are emitted with the expected AVM1 ABI;
3. the bytecode embeds `OnLssCopyLobbyLink`, `FrontEndAudio`, `button_click`, `mouse_rollover`, `TooltipType`, `TypeGeneric`, `SetEnabled`, `onEnterFrame`, `gotoAndStop`, `hitTest`, `_currentframe`, `onRollOver`/`onRollOut`/`onDragOut`/`onReleaseOutside`/`onPress`/`onRelease`, `textWidth`, and `0.98952` scaling;
4. clamped horizontal placement keeps `>= 42.0` stage-px clearance left of `<- OPEN ->` across widths `0..300` px in both `LSS` and `LSSFS`.

**Technical terms:**

1. `Receive_SetLssCopyLinkState(show1, show2, copied1, copied2)` — Flash receiver invoked by C++ to toggle slot Share buttons and Copied state.
2. `Receive_SetLssCopyLinkText(copyTooltip, copiedTooltip)` — Flash receiver supplying localized hover tooltips.
3. `OnLssCopyLobbyLink` — `FEMovieLoader.ExecuteCallback` action sent to C++ with `"0"` or `"1"`."""
)
def test_copy_link_avm1_receivers_callbacks_and_x_clearance() -> None:
    lss_geoms = clb._slot_geometries(clb.VARIANT_LSS, None)
    fs_geoms = clb._slot_geometries(clb.VARIANT_LSSFS, ((1598, -474), (18115, -439)))

    with allure.step("Generate and validate pool-free AVM1 bytecode for LSS and LSSFS"):
        blocks = {
            "lss": clb.build_copy_link_action_block(lss_geoms, read_kind_bounds_y=True),
            "lssfs": clb.build_copy_link_action_block(fs_geoms, read_kind_bounds_y=False),
        }
        required_symbols = (
            b"Receive_SetLssCopyLinkState\x00",
            b"Receive_SetLssCopyLinkText\x00",
            b"OnLssCopyLobbyLink\x00",
            b"FrontEndAudio\x00",
            b"button_click\x00",
            b"mouse_rollover\x00",
            b"TooltipType\x00",
            b"TypeGeneric\x00",
            b"tooltip_description\x00",
            b"SetEnabled\x00",
            b"onEnterFrame\x00",
            b"onRollOver\x00",
            b"onRollOut\x00",
            b"onDragOut\x00",
            b"onReleaseOutside\x00",
            b"onPress\x00",
            b"onRelease\x00",
            b"gotoAndStop\x00",
            b"hitTest\x00",
            b"_root\x00",
            b"_xmouse\x00",
            b"_ymouse\x00",
            b"_currentframe\x00",
            b"_parent\x00",
            b"name_txt\x00",
            b"textWidth\x00",
            b"Copy invite link\x00",
            b"Link copied!\x00",
        )
        summary = {}
        for variant_name, block in blocks.items():
            clb._require_no_pool_references(block)
            branches = safety._branches(block)
            state_hits = codec.find_function_actions(block, (clb.STATE_RECEIVER,))
            text_hits = codec.find_function_actions(block, (clb.TEXT_RECEIVER,))
            check_eq(f"{variant_name}: Receive_SetLssCopyLinkState defined once", len(state_hits), 1)
            check_eq(f"{variant_name}: Receive_SetLssCopyLinkText defined once", len(text_hits), 1)

            st_params = struct.unpack_from("<H", block, state_hits[0]["payload"] + len(clb.STATE_RECEIVER) + 1)[0]
            tx_params = struct.unpack_from("<H", block, text_hits[0]["payload"] + len(clb.TEXT_RECEIVER) + 1)[0]
            check_eq(f"{variant_name}: Receive_SetLssCopyLinkState accepts 4 parameters", st_params, 4)
            check_eq(f"{variant_name}: Receive_SetLssCopyLinkText accepts 2 parameters", tx_params, 2)

            se_hits = codec.find_function_actions(block, (clb.SET_ENABLED_HELPER,))
            check_eq(f"{variant_name}: LssCopyLinkSetEnabled defined once", len(se_hits), 1)
            se_flags = struct.unpack_from("<H", block, se_hits[0]["payload"] + len(clb.SET_ENABLED_HELPER) + 4)[0]
            check_eq(f"{variant_name}: LssCopyLinkSetEnabled uses PreloadThis flags 0x0029", se_flags, 0x0029)

            apply_hits = codec.find_function_actions(block, (clb.APPLY_HELPER,))
            check_eq(f"{variant_name}: LssApplyCopyLinkButtons defined once", len(apply_hits), 1)
            apply_body = block[apply_hits[0]["code_off"]:apply_hits[0]["nxt"]]
            anon_0029 = [
                a for a in codec.iter_actions(apply_body)
                if a["op"] == 0x8E and a.get("name") == ""
                and struct.unpack_from("<H", apply_body, a["payload"] + 4)[0] == 0x0029
            ]
            check_eq(f"{variant_name}: LssApplyCopyLinkButtons emits 10 PreloadThis (0x0029) handlers", len(anon_0029), 10)

            missing = [sym.decode("ascii").rstrip("\x00") for sym in required_symbols if sym not in block]
            check_eq(f"{variant_name}: all required AVM1 symbols present", missing, [])
            summary[variant_name] = {"bytes": len(block), "branch_count": len(branches)}
        attach_json("Copy Link AVM1 bytecode validation", summary)

    with allure.step("Verify >=42 stage-px clearance before <- OPEN -> across 10-locale text widths"):
        clearance_rows = []
        for variant_name, geoms in (("lss", lss_geoms), ("lssfs", fs_geoms)):
            for slot, geom in enumerate(geoms):
                min_cx = (geom.name_left_twips + clb.CENTER_OFFSET_AFTER_TEXT_PX * 20) / 20.0
                max_cx = (geom.kind_left_twips - clb.MIN_KIND_CLEARANCE_PX * 20 - clb.OUTER_HALO_HALF_TWIPS) / 20.0
                kind_left_px = geom.kind_left_twips / 20.0
                for raw_tw in (0.0, 149.0, 205.0, 235.0, 300.0):
                    cx = max(min_cx, min(max_cx, min_cx + raw_tw))
                    outer_right = cx + clb.OUTER_HALO_HALF_TWIPS / 20.0
                    clearance = kind_left_px - outer_right
                    clearance_rows.append({
                        "variant": variant_name,
                        "slot": slot,
                        "text_width_px": raw_tw,
                        "center_x_px": round(cx, 2),
                        "clearance_to_kind_px": round(clearance, 2),
                    })
                    assert clearance >= 42.0 - 1e-6, f"Clearance {clearance} < 42 px"
        attach_json("Dynamic X clearance sweep across text widths", clearance_rows)
        check_true("All evaluated text widths retain >= 42.0 stage-px clearance", True)


@allure.epic("Lobby & Session Rules")
@allure.feature("Lobby Invite Link Share Button")
@allure.story("LSS Row 3 ai2kinddropdown Y-alignment fix and whole-movie inverse")
@allure.label("layer", "integration")
@allure.label("owner", "lss-packaging")
@allure.severity(allure.severity_level.CRITICAL)
@allure.tag("python", "swf", "layout", "regression")
@allure.title("LSS lobby transform aligns Row 3 ai2kinddropdown to exact party_member pitch and inverts cleanly")
@allure.description(
    """In standalone `LSS`, `ai2kinddropdown` starts in the base stage at `STAGE_AI2_KIND_TY_TWIPS` (`5746`) and must align to `2990 + 2665 = 5655` twips relative to Row 3's `"Invite Friend?"` and `"AI Companion 2"`. Meanwhile, `LSSFS` derives both top-card kind selectors directly from each card frame's top edge so both cards remain dead-level.

This test verifies that:

1. `lobby_base_layout` defines `PARTY_MEMBER_ROW_PITCH_TWIPS == 2665`, `STAGE_AI2_KIND_TY_TWIPS == 5746`, and `ALIGNED_AI2_KIND_TY_TWIPS == 5655`;
2. applying `derive_copy_link_button(..., variant="lss")` to a valid SWF v8 movie updates `ai2kinddropdown`'s `PlaceObject2` `ty` to `5655` (`delta == 2665` twips from `ai1kinddropdown`), places `ai1copylink_btn` and `ai2copylink_btn` at depths `30` and `31`, leaves `Receive_GetTooltipInfo` byte-identical, emits zero `DefineScalingGrid`, and satisfies whole-movie inverse;
3. applying `derive_copy_link_button(..., variant="lssfs", ...)` places both buttons cleanly, keeps both top-card `ai{1,2}kinddropdown` placements untouched, and satisfies whole-movie inverse.

**Technical terms:**

1. `PARTY_MEMBER_ROW_PITCH_TWIPS` — exact `2665`-twip (`133.25` stage-px) vertical spacing between `party_member_02_mc` and `party_member_03_mc` in standalone `LSS`.
2. `ALIGNED_AI2_KIND_TY_TWIPS` — aligned `5655`-twip Y coordinate for `ai2kinddropdown` in `last_stand_info_mc`."""
)
def test_lss_row3_kind_alignment_and_synthetic_movie_roundtrip() -> None:
    with allure.step("Verify Row 3 pitch alignment constants in lobby_base_layout.py"):
        ai1_ty = base_layout.SLOT_CONTROL_SPECS[0]["ty"]
        check_eq("ai1kinddropdown base ty equals 2990 twips", ai1_ty, 2990)
        check_eq("PARTY_MEMBER_ROW_PITCH_TWIPS equals 2665 twips", base_layout.PARTY_MEMBER_ROW_PITCH_TWIPS, 2665)
        check_eq("ALIGNED_AI2_KIND_TY_TWIPS equals 5655 twips", base_layout.ALIGNED_AI2_KIND_TY_TWIPS, 5655)
        check_eq(
            "Aligned Row 3 offset matches STAGE_AI2_KIND_TY_TWIPS minus 91 twips",
            base_layout.STAGE_AI2_KIND_TY_TWIPS - base_layout.ALIGNED_AI2_KIND_TY_TWIPS,
            91,
        )
        check_eq("Final Stand KIND_TOP_INSET equals 610 twips", fs_layout.KIND_TOP_INSET, 610)

    with allure.step("Transform synthetic LSS movie and verify Row 3 ty=5655, buttons, and inverse"):
        lss_src = _make_synthetic_lobby_gfx(variant=clb.VARIANT_LSS)
        lss_out, lss_facts = clb.derive_copy_link_button(lss_src, variant=clb.VARIANT_LSS)
        mv = codec.Movie(lss_out)
        info_tag = next(t for t in mv.tags if t.code == 39 and struct.unpack_from("<H", lss_out, t.body)[0] == 180)
        kids = {
            codec.decode_place(mv, t)["name"]: codec.decode_place(mv, t)
            for t in codec.sprite_children(lss_out, info_tag)
            if t.code == 26
        }
        attach_json(
            "LSS transformed last_stand_info_mc placements",
            {
                "ai1kind_ty": kids["ai1kinddropdown"]["matrix"]["ty"],
                "ai2kind_ty": kids["ai2kinddropdown"]["matrix"]["ty"],
                "pitch_delta": kids["ai2kinddropdown"]["matrix"]["ty"] - kids["ai1kinddropdown"]["matrix"]["ty"],
                "ai1copylink_depth": kids["ai1copylink_btn"]["depth"],
                "ai2copylink_depth": kids["ai2copylink_btn"]["depth"],
                "scaling_grid_tags": sum(1 for t in mv.tags if t.code == 78),
            },
        )
        check_eq("ai1kinddropdown remains at ty=2990 twips", kids["ai1kinddropdown"]["matrix"]["ty"], 2990)
        check_eq("ai2kinddropdown aligned to ty=5655 twips", kids["ai2kinddropdown"]["matrix"]["ty"], 5655)
        check_eq(
            "Row 2 to Row 3 pitch equals exact 2665 twips",
            kids["ai2kinddropdown"]["matrix"]["ty"] - kids["ai1kinddropdown"]["matrix"]["ty"],
            2665,
        )
        check_eq("ai1copylink_btn placed at depth 30", kids["ai1copylink_btn"]["depth"], 30)
        check_eq("ai2copylink_btn placed at depth 31", kids["ai2copylink_btn"]["depth"], 31)
        check_eq("Zero DefineScalingGrid tags present in movie", sum(1 for t in mv.tags if t.code == 78), 0)
        check_true("Receive_GetTooltipInfo stays byte-identical", lss_facts["native_tooltip_getter_unchanged"])
        check_true("Whole-movie exact inverse succeeds for LSS", lss_facts["movie_inverse"])

    with allure.step("Transform synthetic LSSFS movie and verify top cards stay level and inverse succeeds"):
        fs_src = _make_synthetic_lobby_gfx(variant=clb.VARIANT_LSSFS)
        fs_out, fs_facts = clb.derive_copy_link_button(
            fs_src, variant=clb.VARIANT_LSSFS, kind_centers_twips=((1598, -474), (18115, -439)),
        )
        fs_mv = codec.Movie(fs_out)
        fs_info = next(t for t in fs_mv.tags if t.code == 39 and struct.unpack_from("<H", fs_out, t.body)[0] == 180)
        fs_kids = {
            codec.decode_place(fs_mv, t)["name"]: codec.decode_place(fs_mv, t)
            for t in codec.sprite_children(fs_out, fs_info)
            if t.code == 26
        }
        attach_json(
            "LSSFS transformed last_stand_info_mc placements",
            {
                "ai1kind_ty": fs_kids["ai1kinddropdown"]["matrix"]["ty"],
                "ai2kind_ty": fs_kids["ai2kinddropdown"]["matrix"]["ty"],
                "slot_geometries_twips": fs_facts["slot_geometries_twips"],
            },
        )
        check_eq("LSSFS ai1kinddropdown stays at ty=-794", fs_kids["ai1kinddropdown"]["matrix"]["ty"], -794)
        check_eq("LSSFS ai2kinddropdown stays at ty=-759", fs_kids["ai2kinddropdown"]["matrix"]["ty"], -759)
        check_in("LSSFS places ai1copylink_btn", "ai1copylink_btn", fs_kids)
        check_in("LSSFS places ai2copylink_btn", "ai2copylink_btn", fs_kids)
        check_eq("LSSFS emits zero DefineScalingGrid tags", sum(1 for t in fs_mv.tags if t.code == 78), 0)
        check_true("Whole-movie exact inverse succeeds for LSSFS", fs_facts["movie_inverse"])


@allure.epic("Lobby & Session Rules")
@allure.feature("Lobby Invite Link Share Button")
@allure.story("Final Stand duplicate character ID 142 deduplication prevents Scaleform bind crash")
@allure.label("layer", "integration")
@allure.label("owner", "lss-packaging")
@allure.severity(allure.severity_level.CRITICAL)
@allure.tag("python", "swf", "lssfs", "regression")
@allure.title("LSSFS transform deduplicates colliding DefineSprite 142 and Sprite 316 PlaceObject3 to ID 1132")
@allure.description(
    """Stock Final Stand 0.81 `last_stand_matchmaking.gfx` defines character ID `142` (`0x8E`) twice: once via `ImportAssets2(142, "$TitleFont")` and once via `DefineSprite(142)` placed by `DefineSprite(316)` (`PlaceObject3`). Once total non-external resources exceed Scaleform's 384-entry (`512 * 3/4`) `GHashSet` rehash threshold, the duplicate key flips lookup order and crashes `GFxResourceBinding::SetBindData` (`0x00DE57BC`) on lobby entry.

This test verifies that:

1. a synthetic `LSSFS` movie reproducing `ImportAssets2(142, "$TitleFont")`, `DefineSprite(142)`, and `DefineSprite(316)` `PlaceObject3(cid=142)` is flagged with duplicate ID `[142]` before transform;
2. `derive_copy_link_button(..., variant="lssfs", ...)` remaps `DefineSprite(142)` and its `Sprite 316` `PlaceObject3` reference to free ID `1132`, preserves `ImportAssets2(142, "$TitleFont")`, leaves zero duplicate character IDs, and satisfies exact whole-movie inverse;
3. an `LSSFS` input where target ID `1132` is already occupied is refused fail-closed with `COPY_LINK_CHAR_COLLISION`.

**Technical terms:**

1. `ImportAssets2` (tag 71) — SWF v8 asset import table binding `$TitleFont` to character ID `142`.
2. `PlaceObject3` (tag 70) — SWF v8 display-list placement inside `DefineSprite 316` referencing the colliding sprite."""
)
def test_lssfs_deduplicates_colliding_sprite_142_and_refs() -> None:
    def _make_fs_with_dup_142(*, occupy_target_1132: bool = False) -> bytes:
        header_rect = codec.encode_rect(0, 32000, 0, 24000)
        prefix = b"GFX\x08" + b"\x00\x00\x00\x00" + header_rect + struct.pack("<HH", 0x1E00, 1)

        def _place2(name: str, depth: int, char_id: int, tx: int, ty: int) -> bytes:
            mat = codec.encode_matrix({
                "scale_x": 65536, "scale_y": 65536, "rot0": 0, "rot1": 0, "tx": tx, "ty": ty,
            })
            return codec.emit_long_tag(26, struct.pack("<BHH", 0x26, depth, char_id) + mat + name.encode("ascii") + b"\0")

        import_142 = codec.emit_long_tag(
            71,
            b"../fonts/gfxfontlib.swf\0" + struct.pack("<BBHH", 1, 0, 1, 142) + b"$TitleFont\0",
        )
        dup_sprite_142 = codec.emit_long_tag(39, struct.pack("<HH", 142, 1) + codec.make_tag(1, b"") + codec.make_tag(0, b""))
        place3_body = struct.pack("<BBHH", 0x06, 0x03, 1, 142) + codec.encode_matrix({
            "scale_x": 65536, "scale_y": 65536, "rot0": 0, "rot1": 0, "tx": 0, "ty": 0,
        })
        sprite_316 = codec.emit_long_tag(
            39,
            struct.pack("<HH", 316, 1) + codec.make_tag(70, place3_body) + codec.make_tag(1, b"") + codec.make_tag(0, b""),
        )
        kind_sprite = codec.emit_long_tag(39, struct.pack("<HH", 1101, 1) + codec.make_tag(1, b"") + codec.make_tag(0, b""))
        info_children = (
            _place2("ai1kinddropdown", 6, 1101, 24623, -794)
            + _place2("ai2kinddropdown", 8, 1101, 24623, -759)
            + codec.make_tag(1, b"")
            + codec.make_tag(0, b"")
        )
        info_sprite = codec.emit_long_tag(39, struct.pack("<HH", 180, 1) + info_children)
        place_info = _place2("last_stand_info_mc", 1799, 180, 6981, 2474)
        extra_1132 = (
            codec.emit_long_tag(39, struct.pack("<HH", 1132, 1) + codec.make_tag(1, b"") + codec.make_tag(0, b""))
            if occupy_target_1132
            else b""
        )
        pool = base_layout.enc_constant_pool(["Receive_GetTooltipInfo"])
        getter = base_layout.enc_define_function2("Receive_GetTooltipInfo", 0, 1, 0x002A, [], b"\x96\x02\x00\x05\x00\x3E")
        root_action = codec.emit_long_tag(12, pool + getter + b"\x00")
        raw = bytearray(
            prefix
            + _native_housing_shape_tags()
            + import_142
            + dup_sprite_142
            + sprite_316
            + extra_1132
            + kind_sprite
            + info_sprite
            + place_info
            + root_action
            + codec.make_tag(1, b"")
            + codec.make_tag(0, b"")
        )
        struct.pack_into("<I", raw, 4, len(raw))
        return bytes(raw)

    with allure.step("Build synthetic LSSFS movie with duplicate character ID 142 and run deduplicating transform"):
        src = _make_fs_with_dup_142()
        pre_dups = clb._duplicate_char_ids(codec.Movie(src))
        check_eq("Input movie reproduces duplicate character ID 142", pre_dups, [142])
        out, facts = clb.derive_copy_link_button(
            src,
            variant=clb.VARIANT_LSSFS,
            kind_centers_twips=((1598, -474), (18115, -439)),
        )
        after_mv = codec.Movie(out)
        post_dups = clb._duplicate_char_ids(after_mv)
        sp142 = [t for t in after_mv.tags if t.code == 39 and struct.unpack_from("<H", out, t.body)[0] == 142]
        sp1132 = [t for t in after_mv.tags if t.code == 39 and struct.unpack_from("<H", out, t.body)[0] == 1132]
        sp316 = next(t for t in after_mv.tags if t.code == 39 and struct.unpack_from("<H", out, t.body)[0] == 316)
        p3_refs = [
            struct.unpack_from("<H", out, child.body + clb._place3_char_offset(out[child.body:child.body + child.len]))[0]
            for child in codec.sprite_children(out, sp316)
            if child.code == 70
        ]
        attach_json(
            "LSSFS duplicate character ID 142 deduplication report",
            {
                "pre_duplicate_ids": pre_dups,
                "post_duplicate_ids": post_dups,
                "fs_sprite_142_dedup": facts["fs_sprite_142_dedup"],
                "sprite_316_place3_char_ids": p3_refs,
                "movie_inverse": facts["movie_inverse"],
            },
        )
        check_eq("Output movie reports zero duplicate character IDs", facts["duplicate_char_ids"], 0)
        check_eq("Decoded output movie has zero duplicate character IDs", post_dups, [])
        check_eq(
            "Deduplication facts record exact 142 -> 1132 remap of 1 reference",
            facts["fs_sprite_142_dedup"],
            {"deduplicated": True, "old_id": 142, "new_id": 1132, "ref_count": 1},
        )
        check_eq("DefineSprite 142 is removed from output", len(sp142), 0)
        check_eq("DefineSprite 1132 is emitted in output", len(sp1132), 1)
        check_eq("DefineSprite 316 PlaceObject3 references remapped ID 1132", p3_refs, [1132])
        check_true("Whole-movie exact inverse restores colliding DefineSprite 142 cleanly", facts["movie_inverse"])

    with allure.step("Confirm fail-closed refusal when deduplication target ID 1132 is already occupied"):
        occupied_src = _make_fs_with_dup_142(occupy_target_1132=True)
        with pytest.raises(clb.toolchain.Refusal) as exc_info:
            clb.derive_copy_link_button(
                occupied_src,
                variant=clb.VARIANT_LSSFS,
                kind_centers_twips=((1598, -474), (18115, -439)),
            )
        check_eq(
            "Occupied target ID 1132 refuses with COPY_LINK_CHAR_COLLISION",
            exc_info.value.reason,
            "COPY_LINK_CHAR_COLLISION",
        )


if __name__ == "__main__":
    raise SystemExit(pytest.main([__file__, "-v"]))
