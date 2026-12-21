"""Pure SWF v8 transform authoring the lobby Share / Copy Invite Link buttons.

Adds two vector-drawn, scaling-grid-free buttons (`ai1copylink_btn` and
`ai2copylink_btn`) to `last_stand_info_mc` for both `LSS` and `LSSFS`, plus the
pool-free AVM1 receivers (`Receive_SetLssCopyLinkState`,
`Receive_SetLssCopyLinkText`) and native tooltip / audio / callback wiring
(`OnLssCopyLobbyLink`). For `LSS`, this transform also aligns Row 3
`ai2kinddropdown` Y-placement from 5746 to 5655 twips (`2990 + 2665`), matching
the exact `party_member` row pitch.
"""
from __future__ import annotations

import math
import struct
from typing import NamedTuple

from ui.codec import gfx_codec as codec
from ui.codec import toolchain
from ui.lobby import lobby_action_tails as safety
from ui.lobby import lobby_base_layout as enc
from ui.lobby import party_panel_interactions as avm

# ---------------------------------------------------------------------------
# Public contract constants (consumed by movie producers & packaging tests)
# ---------------------------------------------------------------------------

VARIANT_LSS = "lss"
VARIANT_LSSFS = "lssfs"

STATE_RECEIVER = "Receive_SetLssCopyLinkState"
TEXT_RECEIVER = "Receive_SetLssCopyLinkText"
APPLY_HELPER = "LssApplyCopyLinkButtons"
POSITION_HELPER = "LssPositionCopyLinkSlot"
SET_ENABLED_HELPER = "LssCopyLinkSetEnabled"
CALLBACK_NAME = "OnLssCopyLobbyLink"

DEFAULT_COPY_TOOLTIP = "Copy invite link"
DEFAULT_COPIED_TOOLTIP = "Link copied!"

BUTTON_NAMES = ("ai1copylink_btn", "ai2copylink_btn")
BUTTON_DEPTHS = (30, 31)
OFFSTAGE_TWIPS = (-100000, -100000)

# Private character IDs disjoint from LSS (<= 1082) and LSSFS (<= 1108).
CHAR_IDS = {
    "share_up": 1120,
    "share_over": 1121,
    "share_down": 1122,
    "copied_up": 1123,
    "copied_over": 1124,
    "copied_down": 1125,
    "hit_shape": 1126,
    "share_btn": 1127,
    "copied_btn": 1128,
    "share_mc": 1129,
    "copied_mc": 1130,
    "button_mc": 1131,
}

# Stock Final Stand 0.81 `last_stand_matchmaking.gfx` contains a duplicate
# character ID 142 (`0x8E`): `ImportAssets2(142, "$TitleFont")` AND a
# `DefineSprite(142)` placed once by `Sprite 316` (`PlaceObject3`). Once total
# resources cross Scaleform's 384 (512 * 3/4) GHashSet rehash threshold, the
# duplicate key flips lookup order and crashes `GFxResourceBinding::SetBindData`
# (`0x00DE57BC`). Remap the colliding `DefineSprite(142)` to free ID 1132.
FS_COLLIDING_SPRITE_ID = 142
FS_DEDUP_SPRITE_TARGET_ID = 1132

# Cloned native `button_scroll*` DefineShape (tag 2) IDs reused from the lobby
# SWF (`600/601/602`, referencing bitmaps `55/57/58` defined earlier in the tag
# stream) so the Share housing matches the native `<- OPEN ->` arrows 1:1.
NATIVE_HOUSING_SOURCE_IDS = (600, 601, 602)
NATIVE_HOUSING_CLONE_IDS = {
    "housing_up": 1133,
    "housing_over": 1134,
    "housing_down": 1135,
}
# Exact 32/28 scale matching `PRODUCT_SLOT_KIND_ARROW_SIZE_PX = 32` (`round(65536 * 32 / 28) = 74898`),
# aligning the 28x28 `button_scroll*` bounds (`[-560..0, 0..560]`) to native `<- OPEN ->`.
NATIVE_HOUSING_MATRIX = {
    "scale_x": 74898,
    "scale_y": 74898,
    "rot0": 0,
    "rot1": 0,
    "tx": 320,
    "ty": -318,
}
COPIED_HOUSING_CXFORM = (132, 272, 112, 256)
COPIED_OVER_CXFORM = (148, 278, 128, 256)

# Share button housing and hit-box geometry (twips; 20 twips = 1 stage px).
OUTER_HALO_HALF_TWIPS = 270        # 27 x 27 stage-px outer halo / hit box
INNER_FRAME_HALF_TWIPS = 220       # 22 x 22 stage-px inner frame

# Angular checkmark matching the native `ready_mc` 6-vertex parallel-cut
# polygon silhouette (normalized around (0, 0) in inner frame units).
CHECKMARK_NORMALIZED_VERTICES: tuple[tuple[float, float], ...] = (
    (-0.360, -0.151),
    (-0.095, +0.076),
    (+0.360, -0.340),
    (+0.360, -0.076),
    (-0.095, +0.340),
    (-0.360, +0.113),
)
CHECKMARK_SCALE_TWIPS = 280        # ~202 x 190 twips matching Share `<` (~192 x 192 twips) margins
CHECKMARK_CENTER_Y_TWIPS = -6      # align vertically with shifted native housing well (`ty = -318`)
CHECKMARK_VERTICES_TWIPS: tuple[tuple[int, int], ...] = tuple(
    (round(vx * CHECKMARK_SCALE_TWIPS), round(vy * CHECKMARK_SCALE_TWIPS) + CHECKMARK_CENTER_Y_TWIPS)
    for vx, vy in CHECKMARK_NORMALIZED_VERTICES
)

# Dynamic X alignment parameters (stage-px, multiplied by 20 when stored in twips).
NAME_TEXT_SCALE_NUM = 98952
NAME_TEXT_SCALE_DEN = 100000
TEXT_GAP_PX = 15
# Center offset from text right edge: 15 px gap + 11 px half inner frame.
CENTER_OFFSET_AFTER_TEXT_PX = TEXT_GAP_PX + (INNER_FRAME_HALF_TWIPS // 20)  # 26 px
FALLBACK_CHAR_WIDTH_TENTHS = 115   # 11.5 px per character if textWidth <= 0
FALLBACK_EMPTY_WIDTH_PX = 149      # English "Invite Friend?" width fallback
MIN_KIND_CLEARANCE_PX = 42         # >= 42 stage-px clearance before `<- OPEN ->`
OUTER_HALF_TENTHS_PX = OUTER_HALO_HALF_TWIPS // 2  # 135 => 13.5 px

# Verified `name_txt` left edge and static fallback Y center in `last_stand_info_mc`
# local twips for standalone LSS (after Row 3 alignment to ty=5655).
LSS_SLOT_LAYOUT_TWIPS = (
    # (name_left_twips, kind_left_twips, center_y_twips)
    (18041, 24553, 3338),  # Row 2 (party_member_02_mc): 902.05, 1227.65, 166.90 px
    (18041, 24553, 6003),  # Row 3 (party_member_03_mc): 902.05, 1227.65, 300.15 px
)

# Verified `name_txt` left edge in Final Stand `last_stand_info_mc` local twips.
LSSFS_NAME_LEFT_TWIPS = (-6541, 9976)  # -327.05 px, +498.80 px
LSSFS_KIND_HALF_WIDTH_TWIPS = 80 * 20  # PRODUCT_SLOT_KIND_HALF_WIDTH_PX * 20

# SWF identity CXFORMWITHALPHA (hasAdd=0, hasMult=0, nBits=1 => 0b000001_00 = 0x04).
_IDENTITY_CXFORM_ALPHA = b"\x04"
_IDENTITY_MATRIX = b"\x00"


class SlotGeometry(NamedTuple):
    """Anchor geometry for one companion slot in `last_stand_info_mc` local twips."""

    name_left_twips: int
    kind_left_twips: int
    center_y_twips: int


# ---------------------------------------------------------------------------
# Minimal pure SWF v8 DefineShape3 (tag 32) vector encoder
# ---------------------------------------------------------------------------

def _rgba(hex_rgb: str, alpha: int = 255) -> bytes:
    value = hex_rgb.lstrip("#")
    if len(value) != 6:
        raise ValueError(f"Expected 6-digit hex color, got {hex_rgb!r}")
    return bytes((int(value[0:2], 16), int(value[2:4], 16), int(value[4:6], 16), alpha))


def _solid_fill(hex_rgb: str, alpha: int = 255) -> bytes:
    return b"\x00" + _rgba(hex_rgb, alpha)


def _linear_gradient_vertical(
    y_top: int,
    y_bottom: int,
    stops: tuple[tuple[int, str, int], ...],
    cx: int = 0,
) -> bytes:
    cy = round((y_top + y_bottom) / 2)
    half_h = max(1, round((y_bottom - y_top) / 2))
    # Rotate SWF horizontal [-16384..+16384] gradient 90 degrees clockwise.
    rot = half_h * 4
    mat = codec.encode_matrix({
        "scale_x": 0,
        "scale_y": 0,
        "rot0": rot,
        "rot1": -rot,
        "tx": cx,
        "ty": cy,
    })
    grad = bytearray((len(stops) & 0x0F,))
    for ratio, color, alpha in stops:
        grad.append(ratio & 0xFF)
        grad.extend(_rgba(color, alpha))
    return b"\x10" + mat + bytes(grad)


def _signed_bits_needed(*values: int) -> int:
    nb = 2
    for value in values:
        while not (-(1 << (nb - 1)) <= value < (1 << (nb - 1))):
            nb += 1
    return nb


def _unsigned_bits_needed(max_value: int) -> int:
    if max_value <= 0:
        return 0
    return max_value.bit_length()


def _write_polygon(
    bw: codec.BitWriter,
    points: tuple[tuple[int, int], ...],
    fill_idx: int,
    fill_bits: int,
) -> None:
    """Emit a closed clockwise polygon filled on its right side (FillStyle1)."""
    if len(points) < 3:
        raise ValueError("Polygon requires at least 3 vertices")
    x0, y0 = points[0]
    move_bits = _signed_bits_needed(x0, y0)
    # StyleChangeRecord: TypeFlag=0, NewStyles=0, LineStyle=0, Fill1=1, Fill0=0, MoveTo=1.
    bw.u(0, 1)
    bw.u(0, 1)  # StateNewStyles
    bw.u(0, 1)  # StateLineStyle
    bw.u(1, 1)  # StateFillStyle1
    bw.u(0, 1)  # StateFillStyle0
    bw.u(1, 1)  # StateMoveTo
    bw.u(move_bits, 5)
    bw.s(x0, move_bits)
    bw.s(y0, move_bits)
    bw.u(fill_idx, fill_bits)

    cx, cy = x0, y0
    for nx, ny in (*points[1:], points[0]):
        dx, dy = nx - cx, ny - cy
        if dx == 0 and dy == 0:
            continue
        bw.u(1, 1)  # TypeFlag = 1 (Edge)
        bw.u(1, 1)  # StraightFlag = 1
        nb = _signed_bits_needed(dx, dy)
        bw.u(nb - 2, 4)
        if dx == 0:
            bw.u(0, 1)  # GeneralLineFlag = 0
            bw.u(1, 1)  # VertLineFlag = 1 (vertical)
            bw.s(dy, nb)
        elif dy == 0:
            bw.u(0, 1)  # GeneralLineFlag = 0
            bw.u(0, 1)  # VertLineFlag = 0 (horizontal)
            bw.s(dx, nb)
        else:
            bw.u(1, 1)  # GeneralLineFlag = 1
            bw.s(dx, nb)
            bw.s(dy, nb)
        cx, cy = nx, ny


def _rect_poly(x0: int, y0: int, x1: int, y1: int) -> tuple[tuple[int, int], ...]:
    """Clockwise rectangle polygon in SWF y-down coordinates."""
    return ((x0, y0), (x1, y0), (x1, y1), (x0, y1))


def _encode_cxform_alpha(
    r_mult: int = 256,
    g_mult: int = 256,
    b_mult: int = 256,
    a_mult: int = 256,
    r_add: int = 0,
    g_add: int = 0,
    b_add: int = 0,
    a_add: int = 0,
) -> bytes:
    """Encode a SWF `CXFORMWITHALPHA` record (signed 8.8 fixed multipliers + signed adds)."""
    mults = (r_mult, g_mult, b_mult, a_mult)
    adds = (r_add, g_add, b_add, a_add)
    has_mult = mults != (256, 256, 256, 256)
    has_add = adds != (0, 0, 0, 0)
    if not has_mult and not has_add:
        return _IDENTITY_CXFORM_ALPHA
    values: list[int] = []
    if has_mult:
        values.extend(mults)
    if has_add:
        values.extend(adds)
    nbits = _signed_bits_needed(*values)
    bw = codec.BitWriter()
    bw.u(1 if has_add else 0, 1)
    bw.u(1 if has_mult else 0, 1)
    bw.u(nbits, 4)
    if has_mult:
        for val in mults:
            bw.s(val, nbits)
    if has_add:
        for val in adds:
            bw.s(val, nbits)
    return bw.bytes()


def _chamfer_box_poly(
    x0: int,
    y0: int,
    x1: int,
    y1: int,
    cut: int,
) -> tuple[tuple[int, int], ...]:
    """Clockwise chamfered axis-aligned box `(x0..x1, y0..y1)` in SWF y-down coordinates."""
    if cut <= 0:
        return _rect_poly(x0, y0, x1, y1)
    return (
        (x0 + cut, y0),
        (x1 - cut, y0),
        (x1, y0 + cut),
        (x1, y1 - cut),
        (x1 - cut, y1),
        (x0 + cut, y1),
        (x0, y1 - cut),
        (x0, y0 + cut),
    )


def _share_glyph_union_poly(
    *,
    shift_x: int = 0,
    shift_y: int = 0,
    node_r: int = 28,
    strut_hw: int = 10,
    arc_steps: int = 16,
) -> tuple[tuple[int, int], ...]:
    """Single unified clockwise silhouette polygon for the 3-node `<` Share glyph."""
    left = (-58 + shift_x, -8 + shift_y)
    top_r = (54 + shift_x, -74 + shift_y)
    bot_r = (54 + shift_x, 58 + shift_y)
    alpha = math.asin(strut_hw / node_r)
    theta_top = math.atan2(top_r[1] - left[1], top_r[0] - left[0])
    theta_bot = math.atan2(bot_r[1] - left[1], bot_r[0] - left[0])

    def _arc(cx: int, cy: int, a0: float, a1: float, *, steps: int) -> list[tuple[int, int]]:
        pts: list[tuple[int, int]] = []
        for idx in range(steps + 1):
            ang = a0 + (a1 - a0) * idx / steps
            pt = (round(cx + node_r * math.cos(ang)), round(cy + node_r * math.sin(ang)))
            if not pts or pt != pts[-1]:
                pts.append(pt)
        return pts

    # Walk clockwise around the union envelope in SWF y-down coordinates.
    inner_span = theta_bot - theta_top - 2.0 * alpha
    inner_steps = max(2, round(arc_steps * inner_span / (2.0 * math.pi)))
    segments = (
        _arc(left[0], left[1], theta_bot + alpha, theta_top - alpha + 2.0 * math.pi, steps=arc_steps),
        _arc(top_r[0], top_r[1], theta_top + math.pi + alpha, theta_top + math.pi - alpha + 2.0 * math.pi, steps=arc_steps),
        _arc(left[0], left[1], theta_top + alpha, theta_bot - alpha, steps=inner_steps),
        _arc(bot_r[0], bot_r[1], theta_bot + math.pi + alpha, theta_bot + math.pi - alpha + 2.0 * math.pi, steps=arc_steps),
    )
    pts: list[tuple[int, int]] = []
    for seg in segments:
        for pt in seg:
            if not pts or pt != pts[-1]:
                pts.append(pt)
    if len(pts) > 1 and pts[-1] == pts[0]:
        pts.pop()
    return _ensure_clockwise(tuple(pts))


def _ensure_clockwise(points: tuple[tuple[int, int], ...]) -> tuple[tuple[int, int], ...]:
    """Ensure clockwise winding in SWF y-down coordinates for FillStyle1."""
    # In y-down screen coordinates, signed area sum(x_i*y_{i+1} - x_{i+1}*y_i) > 0 is clockwise.
    signed_area2 = sum(
        a[0] * b[1] - b[0] * a[1]
        for a, b in zip(points, (*points[1:], points[0]), strict=True)
    )
    if signed_area2 == 0:
        raise ValueError("Degenerate zero-area polygon")
    return points if signed_area2 > 0 else tuple(reversed(points))


def _build_define_shape3(
    shape_id: int,
    bounds: tuple[int, int, int, int],
    layers: tuple[tuple[bytes, tuple[tuple[int, int], ...]], ...],
) -> bytes:
    """Encode a multi-layer DefineShape3 (tag 32) using StateNewStyles per layer."""
    if not layers:
        raise ValueError("DefineShape3 requires at least one layer")
    out = bytearray()
    out.extend(struct.pack("<H", shape_id))
    out.extend(codec.encode_rect(*bounds))

    first_fill, first_poly = layers[0]
    out.append(1)          # FillStyleCount = 1
    out.extend(first_fill)
    out.append(0)          # LineStyleCount = 0
    out.append(0x10)       # NumFillBits = 1, NumLineBits = 0

    bw = codec.BitWriter()
    _write_polygon(bw, _ensure_clockwise(first_poly), 1, 1)

    for fill_bytes, poly in layers[1:]:
        # Emit StateNewStyles=1 with all other style flags 0 so each layer paints
        # cleanly on top of previous layers without XOR cancellation.
        bw.u(0, 1)  # TypeFlag = 0
        bw.u(1, 1)  # StateNewStyles = 1
        bw.u(0, 1)  # StateLineStyle = 0
        bw.u(0, 1)  # StateFillStyle1 = 0
        bw.u(0, 1)  # StateFillStyle0 = 0
        bw.u(0, 1)  # StateMoveTo = 0
        out.extend(bw.bytes())
        out.append(1)          # FillStyleCount = 1
        out.extend(fill_bytes)
        out.append(0)          # LineStyleCount = 0
        out.append(0x10)       # NumFillBits = 1, NumLineBits = 0
        bw = codec.BitWriter()
        _write_polygon(bw, _ensure_clockwise(poly), 1, 1)

    # EndShapeRecord: 6 zero bits.
    bw.u(0, 6)
    out.extend(bw.bytes())
    return codec.emit_long_tag(32, bytes(out))


# ---------------------------------------------------------------------------
# Artwork builders: Native Scroll Housing (600/601/602) + Crisp Raised Glyph
# ---------------------------------------------------------------------------

def _arrow_erase_patch_layers(
    top_rgb: str,
    mid_rgb: str,
    bot_rgb: str,
) -> list[tuple[bytes, tuple[tuple[int, int], ...]]]:
    """Feathered steel well patch covering only the baked native scroll arrow & shadow."""
    layers: list[tuple[bytes, tuple[tuple[int, int], ...]]] = []
    # Three nested chamfered bands shifted to `ty = -318` leave Relic's cyan rim
    # and dark inner bevels completely untouched while covering `button_scrollup.dds`
    # arrow texels (`u=10..17, v=10..16`) and the unified glyph/shadow (`y=-102..+106`).
    bands = (
        (124, -123, 105, 24, 95),
        (115, -115, 97, 20, 185),
        (106, -107, 89, 16, 255),
    )
    for hx, y0, y1, cut, alpha in bands:
        grad = _linear_gradient_vertical(
            y0,
            y1,
            ((0, top_rgb, alpha), (140, mid_rgb, alpha), (255, bot_rgb, alpha)),
        )
        layers.append((grad, _chamfer_box_poly(-hx, y0, hx, y1, cut)))
    return layers


def _share_icon_layers(
    *,
    face_stops: tuple[tuple[int, str, int], ...],
    bevel_color: str = "#6ab6c8",
    shadow_color: str = "#0b1116",
    shadow_alpha: int = 235,
    shift_x: int = 0,
    shift_y: int = 0,
    pressed: bool = False,
) -> list[tuple[bytes, tuple[tuple[int, int], ...]]]:
    """Build 3-layer raised 3-node `<` Share silhouette matching Relic bevels."""
    face_poly = _share_glyph_union_poly(shift_x=shift_x, shift_y=shift_y)
    sh_dx, sh_dy = (4, 12) if pressed else (6, 20)
    bevel_dy = 4 if pressed else 6
    shadow_poly = tuple((x + sh_dx, y + sh_dy) for x, y in face_poly)
    bevel_poly = tuple((x, y + bevel_dy) for x, y in face_poly)
    face_fill = _linear_gradient_vertical(
        min(y for _, y in face_poly),
        max(y for _, y in face_poly),
        face_stops,
        cx=shift_x,
    )
    return [
        (_solid_fill(shadow_color, shadow_alpha), shadow_poly),
        (_solid_fill(bevel_color, 255), bevel_poly),
        (face_fill, face_poly),
    ]


def _extract_native_housing_tags(movie: codec.Movie) -> tuple[bytes, bytes, bytes]:
    """Clone native `DefineShape` 600/601/602 (`button_scroll*`) into private IDs 1133..1135."""
    by_id: dict[int, list[bytes]] = {sid: [] for sid in NATIVE_HOUSING_SOURCE_IDS}
    for tag in movie.tags:
        if tag.code == 2 and tag.len >= 2:
            cid = struct.unpack_from("<H", movie.d, tag.body)[0]
            if cid in by_id:
                by_id[cid].append(movie.d[tag.body:tag.body + tag.len])

    present = [sid for sid in NATIVE_HOUSING_SOURCE_IDS if by_id[sid]]
    toolchain.require(bool(present), "COPY_LINK_NATIVE_HOUSING_MISSING")
    toolchain.require(
        all(len(by_id[sid]) == 1 and len(by_id[sid][0]) >= 2 for sid in NATIVE_HOUSING_SOURCE_IDS),
        "COPY_LINK_NATIVE_HOUSING_INCOMPLETE",
    )

    clones: list[bytes] = []
    for src_id, key in zip(NATIVE_HOUSING_SOURCE_IDS, ("housing_up", "housing_over", "housing_down"), strict=True):
        body = bytearray(by_id[src_id][0])
        struct.pack_into("<H", body, 0, NATIVE_HOUSING_CLONE_IDS[key])
        clones.append(codec.emit_long_tag(2, bytes(body)))
    return clones[0], clones[1], clones[2]


def _build_art_tags(
    native_housing_tags: tuple[bytes, bytes, bytes],
) -> tuple[bytes, ...]:
    """Construct 15 Share & Copied SWF character tags with zero DefineScalingGrid.

    Emits the 3 native `button_scroll*` housing clones (`1133..1135`) plus the 12
    overlay/button/sprite tags (`CHAR_IDS` `1120..1131`) driven by 3-frame
    `DefineSprite` timelines (`share_mc`, `copied_mc`) and hit-only
    `DefineButton2` targets (`share_btn`, `copied_btn`).
    """
    bounds = (-OUTER_HALO_HALF_TWIPS, OUTER_HALO_HALF_TWIPS,
              -OUTER_HALO_HALF_TWIPS, OUTER_HALO_HALF_TWIPS)
    cyan_patch = _arrow_erase_patch_layers("#2b3b43", "#31464e", "#304e58")
    emerald_patch = _arrow_erase_patch_layers("#163f1d", "#194a22", "#195326")

    # Invisible full-bounds anchor keeps overlay DefineShape3 bounds exact (-270..270)
    # without touching the native housing pixels.
    bounds_anchor: list[tuple[bytes, tuple[tuple[int, int], ...]]] = [
        (_solid_fill("#000000", 0), _rect_poly(-OUTER_HALO_HALF_TWIPS, -OUTER_HALO_HALF_TWIPS,
                                               OUTER_HALO_HALF_TWIPS, OUTER_HALO_HALF_TWIPS)),
    ]

    share_up_icon = _share_icon_layers(
        face_stops=((0, "#ffffff", 255), (140, "#eefcff", 255), (255, "#c4f2fc", 255)),
    )
    share_over_icon = _share_icon_layers(
        face_stops=((0, "#ffffff", 255), (150, "#f6ffff", 255), (255, "#d8f9ff", 255)),
    )
    share_down_icon = _share_icon_layers(
        face_stops=((0, "#e2f7fc", 255), (140, "#c8eef7", 255), (255, "#9cdce9", 255)),
        bevel_color="#4f8ea0",
        shift_x=6,
        shift_y=10,
        pressed=True,
    )

    default_layers = bounds_anchor + cyan_patch + share_up_icon
    hover_layers = bounds_anchor + cyan_patch + share_over_icon
    down_layers = bounds_anchor + cyan_patch + share_down_icon

    def _copied_checkmark_layers(
        *,
        shift_x: int = 0,
        shift_y: int = 0,
        pressed: bool = False,
    ) -> list[tuple[bytes, tuple[tuple[int, int], ...]]]:
        """Sharp 6-vertex ready_mc checkmark with 3D bevel and cast shadow."""
        check_poly = tuple((vx + shift_x, vy + shift_y) for vx, vy in CHECKMARK_VERTICES_TWIPS)
        sh_dx, sh_dy = (4, 12) if pressed else (6, 20)
        bevel_dy = 4 if pressed else 6
        shadow_poly = tuple((vx + sh_dx, vy + sh_dy) for vx, vy in check_poly)
        bevel_poly = tuple((vx, vy + bevel_dy) for vx, vy in check_poly)

        check_stack: list[tuple[bytes, tuple[tuple[int, int], ...]]] = [
            (_solid_fill("#041408", 235), shadow_poly),
            (_solid_fill("#48bd66", 255), bevel_poly),
            (
                _linear_gradient_vertical(
                    min(y for _, y in check_poly),
                    max(y for _, y in check_poly),
                    ((0, "#f8fffa", 255), (140, "#c8f9d3", 255), (255, "#8ef0a5", 255)),
                ),
                check_poly,
            ),
        ]

        return bounds_anchor + emerald_patch + check_stack

    copied_up_layers = _copied_checkmark_layers()
    copied_over_layers = _copied_checkmark_layers()
    copied_down_layers = _copied_checkmark_layers(shift_x=8, shift_y=12, pressed=True)
    hit_layers = ((_solid_fill("#ffffff", 255), _rect_poly(-OUTER_HALO_HALF_TWIPS, -OUTER_HALO_HALF_TWIPS,
                                                           OUTER_HALO_HALF_TWIPS, OUTER_HALO_HALF_TWIPS)),)

    def _hit_only_button2(button_id: int, hit_id: int) -> bytes:
        """Emit a hit-only DefineButton2 with zero visual frames so Over can never stick."""
        body = bytearray(struct.pack("<HBH", button_id, 0, 0))
        body.extend(struct.pack("<BHH", 0x08, hit_id, 1))
        body.extend(_IDENTITY_MATRIX)
        body.extend(_IDENTITY_CXFORM_ALPHA)
        body.append(0)
        return codec.emit_long_tag(34, bytes(body))

    def _place2(
        depth: int,
        char_id: int,
        *,
        mat: bytes = _IDENTITY_MATRIX,
        cx: bytes = _IDENTITY_CXFORM_ALPHA,
        name: str | None = None,
    ) -> bytes:
        flags = 0x06  # PlaceFlagHasCharacter | PlaceFlagHasMatrix
        has_cx = cx != _IDENTITY_CXFORM_ALPHA
        if has_cx:
            flags |= 0x08
        if name is not None:
            flags |= 0x20
        body = bytearray(struct.pack("<BHH", flags, depth, char_id))
        body.extend(mat)
        if has_cx:
            body.extend(cx)
        if name is not None:
            body.extend(name.encode("ascii"))
            body.append(0)
        return codec.emit_long_tag(26, bytes(body))

    def _remove2(depth: int) -> bytes:
        return codec.make_tag(28, struct.pack("<H", depth))

    def _place_identity(name: str, depth: int, char_id: int) -> bytes:
        return _place2(depth, char_id, name=name)

    def _sprite(sprite_id: int, children: tuple[bytes, ...]) -> bytes:
        body = struct.pack("<HH", sprite_id, 1) + b"".join(children) + codec.make_tag(1, b"") + codec.make_tag(0, b"")
        return codec.emit_long_tag(39, body)

    def _state_sprite(
        sprite_id: int,
        up_id: int,
        over_id: int,
        down_id: int,
        btn_id: int,
        *,
        base_cx: bytes = _IDENTITY_CXFORM_ALPHA,
        over_cx: bytes = _IDENTITY_CXFORM_ALPHA,
    ) -> bytes:
        housing_mat = codec.encode_matrix(NATIVE_HOUSING_MATRIX)
        stop_action = codec.make_tag(12, b"\x07\x00")
        show_frame = codec.make_tag(1, b"")
        end_tag = codec.make_tag(0, b"")

        timeline: list[bytes] = []
        # Frame 1 (Up)
        timeline.append(_place2(1, NATIVE_HOUSING_CLONE_IDS["housing_up"], mat=housing_mat, cx=base_cx))
        timeline.append(_place2(2, up_id))
        timeline.append(_place2(5, btn_id, name="btn"))
        timeline.append(stop_action)
        timeline.append(show_frame)

        # Frame 2 (Over)
        timeline.append(_remove2(2))
        timeline.append(_place2(2, over_id))
        timeline.append(_place2(3, NATIVE_HOUSING_CLONE_IDS["housing_over"], mat=housing_mat, cx=over_cx))
        timeline.append(show_frame)

        # Frame 3 (Down)
        timeline.append(_remove2(2))
        timeline.append(_place2(2, down_id))
        timeline.append(_remove2(3))
        timeline.append(_place2(3, NATIVE_HOUSING_CLONE_IDS["housing_down"], mat=housing_mat))
        timeline.append(show_frame)
        timeline.append(end_tag)

        return codec.emit_long_tag(39, struct.pack("<HH", sprite_id, 3) + b"".join(timeline))

    share_button_tag = _hit_only_button2(CHAR_IDS["share_btn"], CHAR_IDS["hit_shape"])
    copied_button_tag = _hit_only_button2(CHAR_IDS["copied_btn"], CHAR_IDS["hit_shape"])
    share_sprite_tag = _state_sprite(
        CHAR_IDS["share_mc"],
        CHAR_IDS["share_up"],
        CHAR_IDS["share_over"],
        CHAR_IDS["share_down"],
        CHAR_IDS["share_btn"],
    )
    copied_sprite_tag = _state_sprite(
        CHAR_IDS["copied_mc"],
        CHAR_IDS["copied_up"],
        CHAR_IDS["copied_over"],
        CHAR_IDS["copied_down"],
        CHAR_IDS["copied_btn"],
        base_cx=_encode_cxform_alpha(*COPIED_HOUSING_CXFORM),
        over_cx=_encode_cxform_alpha(*COPIED_OVER_CXFORM),
    )

    return (
        *native_housing_tags,
        _build_define_shape3(CHAR_IDS["share_up"], bounds, tuple(default_layers)),
        _build_define_shape3(CHAR_IDS["share_over"], bounds, tuple(hover_layers)),
        _build_define_shape3(CHAR_IDS["share_down"], bounds, tuple(down_layers)),
        _build_define_shape3(CHAR_IDS["copied_up"], bounds, tuple(copied_up_layers)),
        _build_define_shape3(CHAR_IDS["copied_over"], bounds, tuple(copied_over_layers)),
        _build_define_shape3(CHAR_IDS["copied_down"], bounds, tuple(copied_down_layers)),
        _build_define_shape3(CHAR_IDS["hit_shape"], bounds, hit_layers),
        share_button_tag,
        copied_button_tag,
        share_sprite_tag,
        copied_sprite_tag,
        _sprite(CHAR_IDS["button_mc"], (
            _place_identity("share_mc", 1, CHAR_IDS["share_mc"]),
            _place_identity("copied_mc", 2, CHAR_IDS["copied_mc"]),
        )),
    )


# ---------------------------------------------------------------------------
# Pool-free AVM1 emitters
# ---------------------------------------------------------------------------

def _as_rational(num: int, den: int) -> bytes:
    return avm.number(num) + avm.number(den) + b"\x0D"


def _as_twips(twips: int) -> bytes:
    return _as_rational(twips, 20)


def _as_bool_coerce(expr: bytes) -> bytes:
    return expr + b"\x12\x12"


def _as_play_sound(sound_name: str) -> bytes:
    audio = avm.variable("FrontEndAudio")
    sound = avm.member(avm.member(audio, "Sound"), sound_name)
    return avm.guarded(
        avm.defined(audio),
        avm.call_method(audio, "PlaySound", (sound,)) + b"\x17",
    )


def _as_goto_frame(target: bytes, frame: int) -> bytes:
    return avm.call_method(target, "gotoAndStop", (avm.number(frame),)) + b"\x17"


def _as_hit_test(target: bytes) -> bytes:
    root = avm.variable("_root")
    return avm.call_method(
        target,
        "hitTest",
        (avm.member(root, "_xmouse"), avm.member(root, "_ymouse"), avm.push(b"\x05\x00")),
    )


def _as_click_handler(slot: int) -> bytes:
    # PreloadThis (0x0001) | SuppressArguments (0x0008) | SuppressSuper (0x0020) = 0x0029.
    parent = avm.member(avm.push(enc.reg(1)), "_parent")
    btn = avm.member(avm.variable("last_stand_info_mc"), BUTTON_NAMES[slot])
    target_frame = avm.choose(_as_hit_test(parent), avm.number(2), avm.number(1))
    body = (
        _as_play_sound("button_click")
        + avm.guarded(
            avm.defined(parent),
            avm.call_method(parent, "gotoAndStop", (target_frame,)) + b"\x17",
        )
        + avm.guarded(
            avm.defined(avm.variable("FEMovieLoader")),
            avm.call_method(
                avm.variable("FEMovieLoader"),
                "ExecuteCallback",
                (btn, avm.literal(CALLBACK_NAME), avm.literal(str(slot))),
            ) + b"\x17",
        )
        + avm.push(b"\x03") + b"\x3E"
    )
    return enc.enc_define_function2("", 0, 2, 0x0029, [], body)


def _as_rollover_handler() -> bytes:
    parent = avm.member(avm.push(enc.reg(1)), "_parent")
    body = (
        _as_play_sound("mouse_rollover")
        + avm.guarded(avm.defined(parent), _as_goto_frame(parent, 2))
        + avm.push(b"\x03") + b"\x3E"
    )
    return enc.enc_define_function2("", 0, 2, 0x0029, [], body)


def _as_goto_frame_handler(frame: int) -> bytes:
    parent = avm.member(avm.push(enc.reg(1)), "_parent")
    body = (
        avm.guarded(avm.defined(parent), _as_goto_frame(parent, frame))
        + avm.push(b"\x03") + b"\x3E"
    )
    return enc.enc_define_function2("", 0, 2, 0x0029, [], body)


def _as_set_enabled_definition() -> bytes:
    """Define LssCopyLinkSetEnabled(en) bound as `btn.SetEnabled` (PreloadThis -> reg1)."""
    # PreloadThis (0x0001) | SuppressArguments (0x0008) | SuppressSuper (0x0020) = 0x0029.
    # Register 1 = this, Register 2 = en.
    this_ref = avm.push(enc.reg(1))
    en_bool = avm.variable("enVal")
    copied_flag = avm.equal(avm.member(this_ref, "_lssCopied"), avm.push(b"\x05\x01"))
    share_mc = avm.member(this_ref, "share_mc")
    copied_mc = avm.member(this_ref, "copied_mc")
    body = (
        avm.local("enVal", _as_bool_coerce(avm.push(enc.reg(2))))
        + avm.set_member(this_ref, "enabled", en_bool)
        + avm.guarded(
            avm.defined(share_mc),
            avm.set_member(avm.member(share_mc, "btn"), "enabled", en_bool + copied_flag + b"\x12\x10")
            + avm.guarded(en_bool + b"\x12", _as_goto_frame(share_mc, 1)),
        )
        + avm.guarded(
            avm.defined(copied_mc),
            avm.set_member(avm.member(copied_mc, "btn"), "enabled", en_bool + copied_flag + b"\x10")
            + avm.guarded(en_bool + b"\x12", _as_goto_frame(copied_mc, 1)),
        )
        + avm.push(b"\x03") + b"\x3E"
    )
    return enc.enc_define_function2(
        SET_ENABLED_HELPER, 1, 3, 0x0029, [(2, "en")], body,
    )


def _as_position_slot_body(slot: int, geom: SlotGeometry, *, read_kind_bounds_y: bool) -> bytes:
    """Emit dynamic X alignment (from name_txt.textWidth * 0.98952) & exact center Y."""
    panel = avm.variable("last_stand_info_mc")
    btn = avm.member(panel, BUTTON_NAMES[slot])
    pp = avm.variable("party_panel_mc")
    party = avm.member(pp, "party_mc")
    row = avm.member(party, f"party_member_0{slot + 2}_mc")
    nt = avm.member(row, "name_txt")

    tw = avm.variable("lssTw")
    raw_tw = avm.member(nt, "textWidth")
    raw_txt = avm.member(nt, "text")
    txt_len = avm.member(raw_txt, "length")

    tw_from_metric = raw_tw + _as_rational(NAME_TEXT_SCALE_NUM, NAME_TEXT_SCALE_DEN) + b"\x0C"
    tw_from_len = txt_len + _as_rational(FALLBACK_CHAR_WIDTH_TENTHS, 10) + b"\x0C"

    nt_ok = avm.all_of(avm.defined(pp), avm.defined(party), avm.defined(row), avm.defined(nt))
    has_metric = avm.all_of(
        avm.equal(raw_tw + b"\x44", avm.literal("number")),
        raw_tw + avm.number(0) + b"\x67",
    )
    has_text = avm.all_of(
        avm.equal(raw_txt + b"\x44", avm.literal("string")),
        txt_len + avm.number(0) + b"\x67",
    )

    measure = (
        avm.local("lssTw", avm.number(FALLBACK_EMPTY_WIDTH_PX))
        + avm.guarded(
            nt_ok,
            avm.choose(
                has_metric,
                avm.literal("lssTw") + tw_from_metric + b"\x1D",
                avm.guarded(has_text, avm.literal("lssTw") + tw_from_len + b"\x1D"),
            ),
        )
    )

    # cx = clamp(name_left + tw + 26, name_left + 26, kind_left - 42 - 13.5)
    min_cx_twips = geom.name_left_twips + CENTER_OFFSET_AFTER_TEXT_PX * 20
    max_cx_twips = geom.kind_left_twips - MIN_KIND_CLEARANCE_PX * 20 - OUTER_HALO_HALF_TWIPS
    cx_var = avm.variable("lssCx")
    cx_calc = (
        avm.local("lssCx", _as_twips(min_cx_twips) + tw + b"\x47")
        + avm.guarded(
            cx_var + _as_twips(min_cx_twips) + b"\x48",
            avm.literal("lssCx") + _as_twips(min_cx_twips) + b"\x1D",
        )
        + avm.guarded(
            cx_var + _as_twips(max_cx_twips) + b"\x67",
            avm.literal("lssCx") + _as_twips(max_cx_twips) + b"\x1D",
        )
    )

    # Exact horizontal-axis Y center.
    cy_var = avm.variable("lssCy")
    cy_calc = avm.local("lssCy", _as_twips(geom.center_y_twips))
    if read_kind_bounds_y:
        box = avm.member(panel, enc.SLOT_CONTROL_SPECS[slot]["name"])
        kb = avm.member(box, "_lss_slot_kind_bounds")
        kb_mid = (avm.member(kb, "yMin") + avm.member(kb, "yMax") + b"\x47"
                  + avm.number(2) + b"\x0D")
        cy_calc += avm.guarded(
            avm.all_of(avm.defined(box), avm.defined(kb),
                       avm.equal(avm.member(kb, "yMin") + b"\x44", avm.literal("number")),
                       avm.equal(avm.member(kb, "yMax") + b"\x44", avm.literal("number"))),
            avm.literal("lssCy") + kb_mid + b"\x1D",
        )

    active_child = avm.choose(
        avm.equal(avm.member(btn, "_lssCopied"), avm.push(b"\x05\x01")),
        avm.member(btn, "copied_mc"),
        avm.member(btn, "share_mc"),
    )
    child_var = avm.variable("lssActiveChild")
    stale_hover_guard = (
        avm.local("lssActiveChild", active_child)
        + avm.guarded(
            avm.defined(child_var),
            avm.guarded(
                avm.equal(avm.member(child_var, "_currentframe"), avm.number(2)),
                avm.guarded(_as_hit_test(child_var) + b"\x12", _as_goto_frame(child_var, 1)),
            ),
        )
    )

    return avm.guarded(
        avm.all_of(avm.defined(panel), avm.defined(btn), avm.equal(avm.member(btn, "_visible"), avm.push(b"\x05\x01"))),
        measure + cx_calc + cy_calc
        + avm.set_member(btn, "_x", cx_var)
        + avm.set_member(btn, "_y", cy_var)
        + stale_hover_guard,
    )


def _as_position_helper_definition(
    geometries: tuple[SlotGeometry, SlotGeometry],
    *,
    read_kind_bounds_y: bool,
) -> bytes:
    """Define LssPositionCopyLinkSlot(slot) for initial placement and onEnterFrame refresh."""
    slot_arg = avm.push(enc.reg(1))
    body = (
        avm.guarded(
            avm.equal(slot_arg, avm.number(0)),
            _as_position_slot_body(0, geometries[0], read_kind_bounds_y=read_kind_bounds_y),
        )
        + avm.guarded(
            avm.equal(slot_arg, avm.number(1)),
            _as_position_slot_body(1, geometries[1], read_kind_bounds_y=read_kind_bounds_y),
        )
        + avm.push(b"\x03") + b"\x3E"
    )
    return enc.enc_define_function2(POSITION_HELPER, 1, 2, 0x002A, [(1, "slot")], body)


def _as_on_enter_frame_handler(slot: int) -> bytes:
    body = (
        enc.call_function_actions(POSITION_HELPER, (avm.number(slot),)) + b"\x17"
        + avm.push(b"\x03") + b"\x3E"
    )
    return enc.enc_define_function2("", 0, 1, 0x002A, [], body)


def _as_apply_helper_definition() -> bytes:
    """Define LssApplyCopyLinkButtons() toggling visibility, enabled, state, tooltips, and position."""
    panel = avm.variable("last_stand_info_mc")
    bool_true = avm.push(b"\x05\x01")
    bool_false = avm.push(b"\x05\x00")
    undef = avm.push(b"\x03")
    tt_generic = avm.member(avm.variable("TooltipType"), "TypeGeneric")
    copy_tip = avm.variable("g_lssCopyLinkTooltip")
    copied_tip = avm.variable("g_lssCopyLinkCopiedTooltip")

    init_tips = (
        avm.guarded(
            avm.defined(copy_tip) + b"\x12",
            avm.literal("g_lssCopyLinkTooltip") + avm.literal(DEFAULT_COPY_TOOLTIP) + b"\x1D",
        )
        + avm.guarded(
            avm.defined(copied_tip) + b"\x12",
            avm.literal("g_lssCopyLinkCopiedTooltip") + avm.literal(DEFAULT_COPIED_TOOLTIP) + b"\x1D",
        )
    )

    slot_blocks = b""
    for slot in (0, 1):
        btn_name = BUTTON_NAMES[slot]
        btn = avm.member(panel, btn_name)
        share_mc = avm.member(btn, "share_mc")
        copied_mc = avm.member(btn, "copied_mc")
        share_btn = avm.member(share_mc, "btn")
        copied_btn = avm.member(copied_mc, "btn")
        show_var = avm.equal(avm.variable(f"g_lssCopyLinkShow{slot + 1}"), bool_true)
        copied_var = avm.equal(avm.variable(f"g_lssCopyLinkCopied{slot + 1}"), bool_true)

        # Bind handlers once per button instance.
        rollover_fn = avm.variable("lssRollOverFn")
        rollout_fn = avm.variable("lssRollOutFn")
        press_fn = avm.variable("lssPressFn")
        bind_once = avm.guarded(
            avm.equal(avm.member(btn, "_lssHandlersBound"), bool_true) + b"\x12",
            avm.local("lssRollOverFn", _as_rollover_handler())
            + avm.local("lssRollOutFn", _as_goto_frame_handler(1))
            + avm.local("lssPressFn", _as_goto_frame_handler(3))
            + avm.set_member(btn, "SetEnabled", avm.variable(SET_ENABLED_HELPER))
            + avm.set_member(share_btn, "onRollOver", rollover_fn)
            + avm.set_member(copied_btn, "onRollOver", rollover_fn)
            + avm.set_member(share_btn, "onRollOut", rollout_fn)
            + avm.set_member(copied_btn, "onRollOut", rollout_fn)
            + avm.set_member(share_btn, "onDragOut", rollout_fn)
            + avm.set_member(copied_btn, "onDragOut", rollout_fn)
            + avm.set_member(share_btn, "onReleaseOutside", rollout_fn)
            + avm.set_member(copied_btn, "onReleaseOutside", rollout_fn)
            + avm.set_member(share_btn, "onPress", press_fn)
            + avm.set_member(copied_btn, "onPress", press_fn)
            + avm.set_member(share_btn, "onRelease", _as_click_handler(slot))
            + avm.set_member(copied_btn, "onRelease", _as_click_handler(slot))
            + avm.set_member(btn, "_lssHandlersBound", bool_true),
        )

        # Active state: visible + enabled + target tooltips + dynamic position + sprite frame sync.
        active_mc = avm.variable("lssActiveSprite")
        inactive_mc = avm.variable("lssInactiveSprite")
        show_branch = (
            avm.set_member(btn, "_visible", bool_true)
            + avm.set_member(share_mc, "_visible", copied_var + b"\x12")
            + avm.set_member(copied_mc, "_visible", copied_var)
            + avm.call_method(btn, "SetEnabled", (bool_true,)) + b"\x17"
            + avm.set_member(share_mc, "tooltip_type", tt_generic)
            + avm.set_member(share_mc, "tooltip_title", avm.literal(""))
            + avm.set_member(share_mc, "tooltip_description", copy_tip)
            + avm.set_member(share_btn, "tooltip_type", tt_generic)
            + avm.set_member(share_btn, "tooltip_title", avm.literal(""))
            + avm.set_member(share_btn, "tooltip_description", copy_tip)
            + avm.set_member(copied_mc, "tooltip_type", tt_generic)
            + avm.set_member(copied_mc, "tooltip_title", avm.literal(""))
            + avm.set_member(copied_mc, "tooltip_description", copied_tip)
            + avm.set_member(copied_btn, "tooltip_type", tt_generic)
            + avm.set_member(copied_btn, "tooltip_title", avm.literal(""))
            + avm.set_member(copied_btn, "tooltip_description", copied_tip)
            + avm.set_member(btn, "tooltip_type", tt_generic)
            + avm.set_member(btn, "tooltip_title", avm.literal(""))
            + avm.set_member(
                btn,
                "tooltip_description",
                avm.choose(copied_var, copied_tip, copy_tip),
            )
            + enc.call_function_actions(POSITION_HELPER, (avm.number(slot),)) + b"\x17"
            + avm.local("lssActiveSprite", avm.choose(copied_var, copied_mc, share_mc))
            + avm.local("lssInactiveSprite", avm.choose(copied_var, share_mc, copied_mc))
            + avm.guarded(avm.defined(inactive_mc), _as_goto_frame(inactive_mc, 1))
            + avm.guarded(
                avm.defined(active_mc),
                avm.choose(
                    _as_hit_test(active_mc),
                    avm.guarded(
                        avm.equal(avm.member(active_mc, "_currentframe"), avm.number(3)) + b"\x12",
                        _as_goto_frame(active_mc, 2),
                    ),
                    _as_goto_frame(active_mc, 1),
                ),
            )
            + avm.set_member(btn, "onEnterFrame", _as_on_enter_frame_handler(slot))
        )

        # Hidden state: invisible + disabled + frame-1 reset + offstage + cleared tooltip + cleared onEnterFrame.
        hide_branch = (
            avm.set_member(btn, "onEnterFrame", undef)
            + avm.call_method(btn, "SetEnabled", (bool_false,)) + b"\x17"
            + avm.guarded(avm.defined(share_mc), _as_goto_frame(share_mc, 1))
            + avm.guarded(avm.defined(copied_mc), _as_goto_frame(copied_mc, 1))
            + avm.set_member(share_mc, "_visible", bool_false)
            + avm.set_member(copied_mc, "_visible", bool_false)
            + avm.set_member(btn, "_visible", bool_false)
            + avm.set_member(btn, "_x", _as_twips(OFFSTAGE_TWIPS[0]))
            + avm.set_member(btn, "_y", _as_twips(OFFSTAGE_TWIPS[1]))
            + avm.set_member(share_btn, "tooltip_type", undef)
            + avm.set_member(copied_btn, "tooltip_type", undef)
            + avm.set_member(share_mc, "tooltip_type", undef)
            + avm.set_member(copied_mc, "tooltip_type", undef)
            + avm.set_member(btn, "tooltip_type", undef)
        )

        slot_blocks += avm.guarded(
            avm.defined(btn),
            bind_once
            + avm.set_member(btn, "_lssCopied", copied_var)
            + avm.choose(show_var, show_branch, hide_branch),
        )

    body = (
        init_tips
        + avm.guarded(avm.defined(panel), slot_blocks)
        + undef + b"\x3E"
    )
    return enc.enc_define_function2(APPLY_HELPER, 0, 1, 0x002A, [], body)


def _as_state_receiver_definition() -> bytes:
    """Define Receive_SetLssCopyLinkState(show1, show2, copied1, copied2)."""
    body = (
        avm.literal("g_lssCopyLinkShow1") + _as_bool_coerce(avm.push(enc.reg(1))) + b"\x1D"
        + avm.literal("g_lssCopyLinkShow2") + _as_bool_coerce(avm.push(enc.reg(2))) + b"\x1D"
        + avm.literal("g_lssCopyLinkCopied1") + _as_bool_coerce(avm.push(enc.reg(3))) + b"\x1D"
        + avm.literal("g_lssCopyLinkCopied2") + _as_bool_coerce(avm.push(enc.reg(4))) + b"\x1D"
        + enc.call_function_actions(APPLY_HELPER, ()) + b"\x17"
        + avm.push(b"\x03") + b"\x3E"
    )
    return enc.enc_define_function2(
        STATE_RECEIVER, 4, 5, 0x002A,
        [(1, "show1"), (2, "show2"), (3, "copied1"), (4, "copied2")],
        body,
    )


def _as_text_receiver_definition() -> bytes:
    """Define Receive_SetLssCopyLinkText(copyTooltip, copiedTooltip)."""
    def _nonempty_str(reg_idx: int) -> bytes:
        val = avm.push(enc.reg(reg_idx))
        return avm.all_of(
            avm.equal(val + b"\x44", avm.literal("string")),
            avm.equal(val, avm.literal("")) + b"\x12",
        )

    body = (
        avm.guarded(
            _nonempty_str(1),
            avm.literal("g_lssCopyLinkTooltip") + avm.push(enc.reg(1)) + b"\x1D",
        )
        + avm.guarded(
            _nonempty_str(2),
            avm.literal("g_lssCopyLinkCopiedTooltip") + avm.push(enc.reg(2)) + b"\x1D",
        )
        + enc.call_function_actions(APPLY_HELPER, ()) + b"\x17"
        + avm.push(b"\x03") + b"\x3E"
    )
    return enc.enc_define_function2(
        TEXT_RECEIVER, 2, 3, 0x002A,
        [(1, "copyTooltip"), (2, "copiedTooltip")],
        body,
    )


def build_copy_link_action_block(
    geometries: tuple[SlotGeometry, SlotGeometry],
    *,
    read_kind_bounds_y: bool,
) -> bytes:
    """Build the complete pool-free AVM1 function block for Copy Link buttons."""
    block = (
        _as_set_enabled_definition()
        + _as_position_helper_definition(geometries, read_kind_bounds_y=read_kind_bounds_y)
        + _as_apply_helper_definition()
        + _as_state_receiver_definition()
        + _as_text_receiver_definition()
    )
    _require_no_pool_references(block)
    safety._branches(block)
    return block


def _require_no_pool_references(code: bytes) -> None:
    """Verify emitted AVM1 uses only inline literals and never constant-pool indices."""
    for action in codec.iter_actions(code):
        op = action["op"]
        if op == 0x96:
            pos = action["payload"]
            end = action["nxt"]
            while pos < end:
                kind = code[pos]
                pos += 1
                if kind == 0:
                    pos = code.index(b"\0", pos, end) + 1
                elif kind in (1, 7):
                    pos += 4
                elif kind in (2, 3):
                    pass
                elif kind in (4, 5):
                    pos += 1
                elif kind == 6:
                    pos += 8
                else:
                    raise toolchain.Refusal("COPY_LINK_POOL_REF", f"push kind {kind}")
        elif op in (0x8E, 0x9B):
            _require_no_pool_references(code[action["code_off"]:action["nxt"]])


# ---------------------------------------------------------------------------
# Movie transform (shared between LSS and LSSFS, exact whole-movie inverse)
# ---------------------------------------------------------------------------

def _movie_shape(raw: bytes, label: str) -> codec.Movie:
    toolchain.require(
        len(raw) >= 8 and raw[:4] == b"GFX\x08" and struct.unpack_from("<I", raw, 4)[0] == len(raw),
        label + "_HEADER",
    )
    movie = codec.Movie(raw)
    toolchain.require(bool(movie.tags) and movie.tags[-1].code == 0, label + "_END")
    cursor = movie.first_tag
    for idx, tag in enumerate(movie.tags):
        toolchain.require(
            tag.off == cursor and tag.body in (tag.off + 2, tag.off + 6)
            and tag.body + tag.len <= len(raw) and tag.raw == raw[tag.off:tag.body + tag.len]
            and (tag.code != 0 or (idx == len(movie.tags) - 1 and tag.len == 0)),
            label + "_TAG_BOUNDS",
        )
        cursor = tag.body + tag.len
    toolchain.require(cursor == len(raw), label + "_TRAILING")
    return movie


def _occupied_char_ids(movie: codec.Movie) -> set[int]:
    ids: set[int] = set()
    for tag in movie.tags:
        if tag.code in enc.CHARACTER_DEFINITION_TAG_CODES and tag.len >= 2:
            ids.add(struct.unpack_from("<H", movie.d, tag.body)[0])
        elif tag.code == 71:
            body = movie.d[tag.body:tag.body + tag.len]
            end = body.find(b"\0")
            if end >= 0 and end + 5 <= len(body):
                count = struct.unpack_from("<H", body, end + 3)[0]
                at = end + 5
                for _ in range(count):
                    if at + 2 > len(body):
                        break
                    ids.add(struct.unpack_from("<H", body, at)[0])
                    name_end = body.find(b"\0", at + 2)
                    if name_end < 0:
                        break
                    at = name_end + 1
    return ids


def _duplicate_char_ids(movie: codec.Movie) -> list[int]:
    seen: set[int] = set()
    dups: list[int] = []
    for tag in movie.tags:
        if tag.code in enc.CHARACTER_DEFINITION_TAG_CODES and tag.len >= 2:
            cid = struct.unpack_from("<H", movie.d, tag.body)[0]
            if cid in seen:
                dups.append(cid)
            seen.add(cid)
        elif tag.code == 71:
            body = movie.d[tag.body:tag.body + tag.len]
            end = body.find(b"\0")
            toolchain.require(end >= 0 and end + 5 <= len(body), "COPY_LINK_IMPORT_MALFORMED")
            count = struct.unpack_from("<H", body, end + 3)[0]
            at = end + 5
            for _ in range(count):
                toolchain.require(at + 2 <= len(body), "COPY_LINK_IMPORT_MALFORMED")
                cid = struct.unpack_from("<H", body, at)[0]
                if cid in seen:
                    dups.append(cid)
                seen.add(cid)
                name_end = body.find(b"\0", at + 2)
                toolchain.require(name_end >= 0, "COPY_LINK_IMPORT_MALFORMED")
                at = name_end + 1
    return dups


def _place3_char_offset(body: bytes) -> int | None:
    """Return byte offset of CharacterId inside a PlaceObject3 body, or None."""
    if len(body) < 4:
        return None
    flags1, flags2 = body[0], body[1]
    if not (flags1 & 0x02):
        return None
    pos = 4
    if flags2 & 0x08:  # PlaceFlagHasClassName
        end = body.find(b"\0", pos)
        if end < 0:
            return None
        pos = end + 1
    if pos + 2 > len(body):
        return None
    return pos


def _remap_sprite_id_and_refs(
    movie: codec.Movie,
    tags: list[bytes],
    *,
    old_id: int,
    new_id: int,
) -> tuple[dict[int, bytes], dict]:
    """Remap a colliding DefineSprite (`old_id` -> `new_id`) and its PlaceObject2/3 references."""
    has_import = False
    for tag in movie.tags:
        if tag.code == 71:
            body = movie.d[tag.body:tag.body + tag.len]
            end = body.find(b"\0")
            if end >= 0 and end + 5 <= len(body):
                count = struct.unpack_from("<H", body, end + 3)[0]
                at = end + 5
                for _ in range(count):
                    if at + 2 > len(body):
                        break
                    if struct.unpack_from("<H", body, at)[0] == old_id:
                        has_import = True
                    name_end = body.find(b"\0", at + 2)
                    if name_end < 0:
                        break
                    at = name_end + 1
    sprite_indices = [
        idx for idx, tag in enumerate(movie.tags)
        if tag.code == 39 and tag.len >= 2 and struct.unpack_from("<H", movie.d, tag.body)[0] == old_id
    ]
    if not (has_import and sprite_indices):
        return {}, {"deduplicated": False, "old_id": old_id, "new_id": new_id, "ref_count": 0}

    toolchain.require(len(sprite_indices) == 1, "COPY_LINK_DEDUP_SPRITE_NOT_UNIQUE")
    sprite_idx = sprite_indices[0]
    originals: dict[int, bytes] = {}

    def _reemit(tag: codec.Tag, body: bytes) -> bytes:
        return codec.emit_long_tag(tag.code, body) if tag.body == tag.off + 6 else codec.make_tag(tag.code, body)

    # 1. Rewrite DefineSprite header char ID `old_id -> new_id`.
    sp_tag = movie.tags[sprite_idx]
    sp_body = bytearray(movie.d[sp_tag.body:sp_tag.body + sp_tag.len])
    struct.pack_into("<H", sp_body, 0, new_id)
    originals[sprite_idx] = sp_tag.raw
    tags[sprite_idx] = _reemit(sp_tag, bytes(sp_body))

    # 2. Rewrite every PlaceObject2/PlaceObject3 referencing `old_id` -> `new_id`.
    ref_count = 0
    for idx, tag in enumerate(movie.tags):
        if tag.code == 26:
            pl = codec.decode_place(movie, tag)
            if pl["char"] == old_id:
                body = bytearray(movie.d[tag.body:tag.body + tag.len])
                struct.pack_into("<H", body, 3, new_id)
                originals[idx] = tag.raw
                tags[idx] = _reemit(tag, bytes(body))
                ref_count += 1
        elif tag.code == 70:
            body = bytearray(movie.d[tag.body:tag.body + tag.len])
            cid_off = _place3_char_offset(bytes(body))
            if cid_off is not None and struct.unpack_from("<H", body, cid_off)[0] == old_id:
                struct.pack_into("<H", body, cid_off, new_id)
                originals[idx] = tag.raw
                tags[idx] = _reemit(tag, bytes(body))
                ref_count += 1
        elif tag.code == 39 and idx != sprite_idx:
            children = codec.sprite_children(movie.d, tag)
            changed = False
            rebuilt_children: list[bytes] = []
            for child in children:
                if child.code == 26:
                    pl = codec.decode_place(movie, child)
                    if pl["char"] == old_id:
                        cbody = bytearray(movie.d[child.body:child.body + child.len])
                        struct.pack_into("<H", cbody, 3, new_id)
                        rebuilt_children.append(_reemit(child, bytes(cbody)))
                        changed = True
                        ref_count += 1
                        continue
                elif child.code == 70:
                    cbody = bytearray(movie.d[child.body:child.body + child.len])
                    cid_off = _place3_char_offset(bytes(cbody))
                    if cid_off is not None and struct.unpack_from("<H", cbody, cid_off)[0] == old_id:
                        struct.pack_into("<H", cbody, cid_off, new_id)
                        rebuilt_children.append(_reemit(child, bytes(cbody)))
                        changed = True
                        ref_count += 1
                        continue
                rebuilt_children.append(child.raw)
            if changed:
                head = movie.d[tag.body:tag.body + 4]
                originals[idx] = tag.raw
                tags[idx] = _reemit(tag, head + b"".join(rebuilt_children))

    toolchain.require(ref_count >= 1, "COPY_LINK_DEDUP_NO_REFS")
    return originals, {"deduplicated": True, "old_id": old_id, "new_id": new_id, "ref_count": ref_count}


def _place_offstage(name: str, depth: int, char_id: int) -> bytes:
    mat = codec.encode_matrix({
        "scale_x": 65536, "scale_y": 65536, "rot0": 0, "rot1": 0,
        "tx": OFFSTAGE_TWIPS[0], "ty": OFFSTAGE_TWIPS[1],
    })
    body = struct.pack("<BHH", 0x26, depth, char_id) + mat + name.encode("ascii") + b"\0"
    return codec.emit_long_tag(26, body)


def _rewrite_info_sprite(
    movie: codec.Movie,
    info_tag: codec.Tag,
    *,
    align_lss_row3: bool,
) -> tuple[bytes, dict]:
    """Update `last_stand_info_mc` sprite: add copy-link buttons and fix LSS Row 3 ty."""
    sprite_id, frame_count = struct.unpack_from("<HH", movie.d, info_tag.body)
    toolchain.require(frame_count == 1, "COPY_LINK_INFO_FRAMES")
    children = codec.sprite_children(movie.d, info_tag)
    toolchain.require(len(children) >= 2 and children[-2].code == 1 and children[-1].code == 0,
                      "COPY_LINK_INFO_TAIL")

    occupied_depths: set[int] = set()
    existing_names: set[str] = set()
    ai1_ty: int | None = None
    ai2_ty_before: int | None = None
    ai2_ty_after: int | None = None
    new_children: list[bytes] = []

    for child in children[:-2]:
        if child.code == 26:
            placed = codec.decode_place(movie, child)
            occupied_depths.add(placed["depth"])
            if placed["name"]:
                existing_names.add(placed["name"])
            if align_lss_row3 and placed["name"] == "ai1kinddropdown":
                ai1_ty = placed["matrix"]["ty"]
            if align_lss_row3 and placed["name"] == "ai2kinddropdown":
                ai2_ty_before = placed["matrix"]["ty"]
                toolchain.require(
                    ai2_ty_before == enc.STAGE_AI2_KIND_TY_TWIPS and placed["flags"] == 0x26,
                    "COPY_LINK_ROW3_PREIMAGE",
                )
                updated_mat = dict(placed["matrix"])
                updated_mat["ty"] = enc.ALIGNED_AI2_KIND_TY_TWIPS
                ai2_ty_after = updated_mat["ty"]
                rebuilt_body = (
                    struct.pack("<BHH", 0x26, placed["depth"], placed["char"])
                    + codec.encode_matrix(updated_mat)
                    + b"ai2kinddropdown\0"
                )
                new_children.append(codec.emit_long_tag(26, rebuilt_body))
                continue
        new_children.append(child.raw)

    toolchain.require(occupied_depths.isdisjoint(BUTTON_DEPTHS), "COPY_LINK_DEPTH_COLLISION")
    toolchain.require(existing_names.isdisjoint(BUTTON_NAMES), "COPY_LINK_NAME_COLLISION")
    if align_lss_row3:
        toolchain.require(
            ai1_ty == enc.SLOT_CONTROL_SPECS[0]["ty"]
            and ai2_ty_after == ai1_ty + enc.PARTY_MEMBER_ROW_PITCH_TWIPS,
            "COPY_LINK_ROW3_PITCH_MISMATCH",
        )

    for name, depth in zip(BUTTON_NAMES, BUTTON_DEPTHS, strict=True):
        new_children.append(_place_offstage(name, depth, CHAR_IDS["button_mc"]))

    new_children.extend((children[-2].raw, children[-1].raw))
    sprite_body = struct.pack("<HH", sprite_id, frame_count) + b"".join(new_children)
    return codec.emit_long_tag(39, sprite_body), {
        "sprite_id": sprite_id,
        "button_depths": list(BUTTON_DEPTHS),
        "row3_aligned": align_lss_row3,
        "ai1_kind_ty_twips": ai1_ty,
        "ai2_kind_ty_before_twips": ai2_ty_before,
        "ai2_kind_ty_after_twips": ai2_ty_after,
    }


def _slot_geometries(
    variant: str,
    kind_centers_twips: tuple[tuple[int, int], tuple[int, int]] | None,
) -> tuple[SlotGeometry, SlotGeometry]:
    if variant == VARIANT_LSS:
        return tuple(SlotGeometry(*row) for row in LSS_SLOT_LAYOUT_TWIPS)  # type: ignore[return-value]
    if variant == VARIANT_LSSFS:
        toolchain.require(
            kind_centers_twips is not None and len(kind_centers_twips) == 2,
            "COPY_LINK_FS_CENTERS_REQUIRED",
        )
        assert kind_centers_twips is not None
        return (
            SlotGeometry(
                LSSFS_NAME_LEFT_TWIPS[0],
                kind_centers_twips[0][0] - LSSFS_KIND_HALF_WIDTH_TWIPS,
                kind_centers_twips[0][1],
            ),
            SlotGeometry(
                LSSFS_NAME_LEFT_TWIPS[1],
                kind_centers_twips[1][0] - LSSFS_KIND_HALF_WIDTH_TWIPS,
                kind_centers_twips[1][1],
            ),
        )
    raise toolchain.Refusal("COPY_LINK_UNKNOWN_VARIANT", variant)


def derive_copy_link_button(
    data: bytes,
    *,
    variant: str = VARIANT_LSS,
    kind_centers_twips: tuple[tuple[int, int], tuple[int, int]] | None = None,
) -> tuple[bytes, dict]:
    """Append vector Copy Link buttons, AVM1 receivers, and (for LSS) Row 3 alignment."""
    movie = _movie_shape(data, "COPY_LINK_INPUT")
    geometries = _slot_geometries(variant, kind_centers_twips)
    align_lss_row3 = variant == VARIANT_LSS

    native_housing_tags = _extract_native_housing_tags(movie)
    occupied = _occupied_char_ids(movie)
    new_char_ids = {*CHAR_IDS.values(), *NATIVE_HOUSING_CLONE_IDS.values()}
    if variant == VARIANT_LSSFS:
        new_char_ids.add(FS_DEDUP_SPRITE_TARGET_ID)
    toolchain.require(occupied.isdisjoint(new_char_ids), "COPY_LINK_CHAR_COLLISION")

    # Locate `last_stand_info_mc` sprite definition.
    root_places = [codec.decode_place(movie, tag) for tag in movie.places(None) if tag.code == 26]
    info_hits = [place for place in root_places if place["name"] == "last_stand_info_mc"]
    toolchain.require(len(info_hits) == 1, "COPY_LINK_INFO_PLACE_NOT_UNIQUE")
    info_char = info_hits[0]["char"]
    info_indices = [
        idx for idx, tag in enumerate(movie.tags)
        if tag.code == 39 and tag.len >= 2 and struct.unpack_from("<H", data, tag.body)[0] == info_char
    ]
    toolchain.require(len(info_indices) == 1, "COPY_LINK_INFO_SPRITE_NOT_UNIQUE")
    info_index = info_indices[0]

    # Locate unique root DoAction tag.
    root_indices = [idx for idx, tag in enumerate(movie.tags) if tag.code == 12]
    toolchain.require(len(root_indices) == 1, "COPY_LINK_ROOT_ACTION_NOT_UNIQUE")
    root_index = root_indices[0]
    root_tag = movie.tags[root_index]
    stream = data[root_tag.body:root_tag.body + root_tag.len]

    for fn_name in (STATE_RECEIVER, TEXT_RECEIVER, APPLY_HELPER, POSITION_HELPER, SET_ENABLED_HELPER):
        toolchain.require(not codec.find_function_actions(stream, (fn_name,)),
                          "COPY_LINK_RECEIVER_EXISTS", fn_name)
    tooltip_getter_before = codec.find_function_actions(stream, ("Receive_GetTooltipInfo",))
    toolchain.require(len(tooltip_getter_before) == 1, "COPY_LINK_GETTER_MISSING")
    getter_bytes_before = stream[tooltip_getter_before[0]["off"]:tooltip_getter_before[0]["nxt"]]

    first = codec.iter_actions(stream)[0]
    toolchain.require(first["op"] == 0x88, "COPY_LINK_ROOT_POOL")
    insert = first["nxt"]
    toolchain.require(
        all((src >= insert) == (tgt >= insert) for src, tgt, _ in safety._branches(stream)),
        "COPY_LINK_BRANCH_CROSSES_INSERT",
    )

    art_tags = _build_art_tags(native_housing_tags)
    toolchain.require(all(codec.walk_tags(t, 0, len(t))[0].code != 78 for t in art_tags),
                      "COPY_LINK_SCALING_GRID_FORBIDDEN")
    new_info_tag, info_facts = _rewrite_info_sprite(
        movie, movie.tags[info_index], align_lss_row3=align_lss_row3,
    )
    action_block = build_copy_link_action_block(
        geometries, read_kind_bounds_y=(variant == VARIANT_LSS),
    )
    new_stream = stream[:insert] + action_block + stream[insert:]
    safety._branches(new_stream)

    tags = [tag.raw for tag in movie.tags]
    dedup_originals: dict[int, bytes] = {}
    dedup_facts = {"deduplicated": False, "old_id": FS_COLLIDING_SPRITE_ID,
                   "new_id": FS_DEDUP_SPRITE_TARGET_ID, "ref_count": 0}
    if variant == VARIANT_LSSFS:
        dedup_originals, dedup_facts = _remap_sprite_id_and_refs(
            movie, tags, old_id=FS_COLLIDING_SPRITE_ID, new_id=FS_DEDUP_SPRITE_TARGET_ID,
        )
        toolchain.require(info_index not in dedup_originals and root_index not in dedup_originals,
                          "COPY_LINK_DEDUP_TARGET_OVERLAP")
    tags[root_index] = codec.emit_long_tag(12, new_stream)
    tags[info_index] = new_info_tag
    tags[info_index:info_index] = art_tags

    output = bytearray(data[:movie.first_tag] + b"".join(tags))
    struct.pack_into("<I", output, 4, len(output))
    result = bytes(output)

    # Full readback & exact whole-movie inverse check.
    after = _movie_shape(result, "COPY_LINK_RESULT")
    toolchain.require(_duplicate_char_ids(after) == [], "COPY_LINK_DUPLICATE_CHAR_IDS_REMAIN")
    toolchain.require(
        after.first_tag == movie.first_tag and result[:4] == data[:4]
        and result[8:after.first_tag] == data[8:movie.first_tag],
        "COPY_LINK_HEADER_CHANGED",
    )
    art_end = info_index + len(art_tags)
    toolchain.require(
        tuple(tag.raw for tag in after.tags[info_index:art_end]) == art_tags,
        "COPY_LINK_ART_READBACK",
    )
    after_without_art = after.tags[:info_index] + after.tags[art_end:]
    toolchain.require(len(after_without_art) == len(movie.tags), "COPY_LINK_TAG_COUNT")
    changed_indices = [
        idx for idx, (old_t, new_t) in enumerate(zip(movie.tags, after_without_art, strict=True))
        if old_t.raw != new_t.raw
    ]
    expected_changed = {info_index, root_index, *dedup_originals}
    toolchain.require(set(changed_indices) == expected_changed, "COPY_LINK_OTHER_TAGS_CHANGED")

    root_after = after_without_art[root_index]
    stream_after = result[root_after.body:root_after.body + root_after.len]
    toolchain.require(
        stream_after[insert:insert + len(action_block)] == action_block,
        "COPY_LINK_ACTIONS_READBACK",
    )
    restored_stream = stream_after[:insert] + stream_after[insert + len(action_block):]
    toolchain.require(restored_stream == stream, "COPY_LINK_ACTION_INVERSE")

    tooltip_getter_after = codec.find_function_actions(stream_after, ("Receive_GetTooltipInfo",))
    toolchain.require(
        len(tooltip_getter_after) == 1
        and stream_after[tooltip_getter_after[0]["off"]:tooltip_getter_after[0]["nxt"]] == getter_bytes_before,
        "COPY_LINK_GETTER_CHANGED",
    )

    # Verify exact inverse of `last_stand_info_mc` sprite back to original bytes.
    after_info = after_without_art[info_index]
    after_children = codec.sprite_children(after.d, after_info)
    restored_children: list[bytes] = []
    removed_buttons = 0
    for child in after_children[:-2]:
        if child.code == 26:
            pl = codec.decode_place(after, child)
            if pl["name"] in BUTTON_NAMES:
                removed_buttons += 1
                continue
            if align_lss_row3 and pl["name"] == "ai2kinddropdown":
                toolchain.require(pl["matrix"]["ty"] == enc.ALIGNED_AI2_KIND_TY_TWIPS,
                                  "COPY_LINK_ROW3_READBACK")
                orig_mat = dict(pl["matrix"])
                orig_mat["ty"] = enc.STAGE_AI2_KIND_TY_TWIPS
                # Note: original base PlaceObject2 tag may have used short header if < 63 bytes;
                # match original tag length encoding via codec.make_tag.
                orig_body = (
                    struct.pack("<BHH", 0x26, pl["depth"], pl["char"])
                    + codec.encode_matrix(orig_mat)
                    + b"ai2kinddropdown\0"
                )
                # Preserve exact original short vs long header matching the source sprite child.
                orig_tag = next(
                    t for t in codec.sprite_children(movie.d, movie.tags[info_index])
                    if t.code == 26 and codec.decode_place(movie, t)["name"] == "ai2kinddropdown"
                )
                expected_tag = (
                    codec.emit_long_tag(26, orig_body)
                    if orig_tag.body == orig_tag.off + 6
                    else codec.make_tag(26, orig_body)
                )
                restored_children.append(expected_tag)
                continue
        restored_children.append(child.raw)
    toolchain.require(removed_buttons == 2, "COPY_LINK_BUTTON_READBACK")
    restored_children.extend((after_children[-2].raw, after_children[-1].raw))
    orig_info_head = movie.d[movie.tags[info_index].body:movie.tags[info_index].body + 4]
    orig_info_body = orig_info_head + b"".join(restored_children)
    restored_info = (
        codec.emit_long_tag(39, orig_info_body)
        if movie.tags[info_index].body == movie.tags[info_index].off + 6
        else codec.make_tag(39, orig_info_body)
    )
    toolchain.require(restored_info == movie.tags[info_index].raw, "COPY_LINK_INFO_INVERSE")

    rebuilt_tags = [tag.raw for tag in after_without_art]
    # Invert any deduplicated Final Stand sprite back to its exact original tag bytes.
    if dedup_originals:
        for d_idx, orig_raw in dedup_originals.items():
            # Verify exact inverse by remapping new_id -> old_id on the transformed tag.
            after_tag = after_without_art[d_idx]
            remapped_back = bytearray(result[after_tag.body:after_tag.body + after_tag.len])
            if after_tag.code == 39:
                cur_id = struct.unpack_from("<H", remapped_back, 0)[0]
                if cur_id == FS_DEDUP_SPRITE_TARGET_ID:
                    struct.pack_into("<H", remapped_back, 0, FS_COLLIDING_SPRITE_ID)
                else:
                    # Remap child PlaceObject2/3 references back from new_id -> old_id.
                    sub = []
                    for child in codec.sprite_children(after.d, after_tag):
                        if child.code == 26 and codec.decode_place(after, child)["char"] == FS_DEDUP_SPRITE_TARGET_ID:
                            cb = bytearray(after.d[child.body:child.body + child.len])
                            struct.pack_into("<H", cb, 3, FS_COLLIDING_SPRITE_ID)
                            sub.append(codec.emit_long_tag(26, bytes(cb)) if child.body == child.off + 6 else codec.make_tag(26, bytes(cb)))
                        elif child.code == 70:
                            cb = bytearray(after.d[child.body:child.body + child.len])
                            co = _place3_char_offset(bytes(cb))
                            if co is not None and struct.unpack_from("<H", cb, co)[0] == FS_DEDUP_SPRITE_TARGET_ID:
                                struct.pack_into("<H", cb, co, FS_COLLIDING_SPRITE_ID)
                                sub.append(codec.emit_long_tag(70, bytes(cb)) if child.body == child.off + 6 else codec.make_tag(70, bytes(cb)))
                            else:
                                sub.append(child.raw)
                        else:
                            sub.append(child.raw)
                    remapped_back = bytearray(after.d[after_tag.body:after_tag.body + 4] + b"".join(sub))
            elif after_tag.code == 26:
                struct.pack_into("<H", remapped_back, 3, FS_COLLIDING_SPRITE_ID)
            elif after_tag.code == 70:
                co = _place3_char_offset(bytes(remapped_back))
                toolchain.require(co is not None, "COPY_LINK_DEDUP_INVERSE_OFFSET")
                assert co is not None
                struct.pack_into("<H", remapped_back, co, FS_COLLIDING_SPRITE_ID)
            restored_d = (
                codec.emit_long_tag(after_tag.code, bytes(remapped_back))
                if after_tag.body == after_tag.off + 6
                else codec.make_tag(after_tag.code, bytes(remapped_back))
            )
            toolchain.require(restored_d == orig_raw, "COPY_LINK_DEDUP_INVERSE")
            rebuilt_tags[d_idx] = restored_d
    rebuilt_tags[root_index] = (
        codec.emit_long_tag(12, restored_stream)
        if root_tag.body == root_tag.off + 6
        else codec.make_tag(12, restored_stream)
    )
    rebuilt_tags[info_index] = restored_info
    inverse_movie = bytearray(result[:after.first_tag] + b"".join(rebuilt_tags))
    struct.pack_into("<I", inverse_movie, 4, len(inverse_movie))
    toolchain.require(bytes(inverse_movie) == data, "COPY_LINK_MOVIE_INVERSE")

    return result, {
        "variant": variant,
        "bytes": len(result),
        "sha256": toolchain.sha(result),
        "art_tags_added": len(art_tags),
        "char_ids": dict(CHAR_IDS),
        "native_scroll_housing": True,
        "native_housing_ids": dict(NATIVE_HOUSING_CLONE_IDS),
        "scaling_grid_tags_added": 0,
        "duplicate_char_ids": 0,
        "fs_sprite_142_dedup": dedup_facts,
        "button_names": list(BUTTON_NAMES),
        "receivers_added": [STATE_RECEIVER, TEXT_RECEIVER],
        "callback": CALLBACK_NAME,
        "checkmark_vertices_twips": [list(pt) for pt in CHECKMARK_VERTICES_TWIPS],
        "slot_geometries_twips": [list(g) for g in geometries],
        "info_sprite": info_facts,
        "native_tooltip_getter_unchanged": True,
        "movie_inverse": True,
    }
