"""Derive the supported matchmaking base from an owned GFX movie."""

from __future__ import annotations

from collections.abc import Sequence
import hashlib
import struct

from ui.codec.gfx_codec import (
    ACTION_FUNCS, BitReader, Movie, _matrix_decode_full, decode_matrix, emit_long_tag,
    encode_matrix, encode_rect, find_function_actions, inject_at_code_start, iter_actions,
    reencode_translation, sprite_children,
)

SOURCE_SIZE = 74456
INFO_SPRITE_TAG_OFF = 41848
INFO_SPRITE_BODY_OFF = 41854
INFO_SPRITE_ID = 180
INFO_SPRITE_LEN = 135
MAP_PLACE_OFF = 41942
MAP_PLACE_BODY_OFF = 41948
MAP_PLACE_BODY_LEN = 26
MAP_PLACE_FLAGS = 38
MAP_PLACE_DEPTH = 4
MAP_PLACE_CHAR = 178
MAP_NAME = "map_dropdown_mc"
MAP_NAME_OFF = 41958
MAP_NAME_INDEX = 10
MAP_MATRIX_BYTES = bytes.fromhex("1c 33 42 c6 00")
NATIVE_DROPDOWN_LABEL_CHAR = 177
NATIVE_DROPDOWN_SPRITE_CHAR = 178
LEVEL_LABEL_CHAR = 290
LEVEL_DROPDOWN_CHAR = 291
KIND_ROW_LABEL_CLONES = ((128, 292), (131, 293), (133, 294))
KIND_ROW_STATE_CLONES = ((129, 295, 128, 292), (132, 296, 131, 293), (134, 297, 133, 294))
KIND_ROW_CHAR = 298
KIND_ROW_SYMBOL = "list_item2_readable"
KIND_ROW_LABEL_RECT_TWIPS = (-40, 8074, -40, 840)
KIND_ROW_LABEL_FONT_HEIGHT_TWIPS = 880
KIND_ROW_CHILD_TY_TWIPS = 41
KIND_ROW_NATIVE_RECT_TWIPS = (-40, 8074, -40, 683)
KIND_ROW_NATIVE_FONT_HEIGHT_TWIPS = 480
KIND_ROW_STATE_SYMBOLS = {source: clone for source, clone, _, _ in KIND_ROW_STATE_CLONES}
KIND_ROW_CHARACTERS = (292, 293, 294, 295, 296, 297, KIND_ROW_CHAR)
CHARACTER_DEFINITION_TAG_CODES = {
    2,
    6,
    7,
    10,
    11,
    14,
    20,
    21,
    22,
    32,
    33,
    34,
    35,
    36,
    37,
    39,
    46,
    48,
    60,
    73,
    75,
    82,
    83,
    87,
    1001,
    1003,
    1004,
    1005,
    1007,
    1009,
    1011,
    1012,
    1013,
    1016,
    1017,
    1019,
    1022,
    1024,
    1025,
    1026,
    1027,
    1028,
    1029,
    1033,
    1034,
    1038,
    1039,
    1040,
    1043,
    1048,
    1049,
    1050,
    1053,
    1054,
}
NATIVE_DROPDOWN_LABEL_RECT_TWIPS = (-40, 7906, -40, 683)
LEVEL_DROPDOWN_LABEL_RECT_TWIPS = (-40, 7906, -40, 1000)
NATIVE_DROPDOWN_LABEL_FONT_ID = 97
NATIVE_DROPDOWN_LABEL_FONT_HEIGHT_TWIPS = 480
LEVEL_DROPDOWN_LABEL_FONT_HEIGHT_TWIPS = 880
LEVEL_LABEL_CAPTURE_SCALE = 0.624
MODE_NAME = "mode_dropdownmc"
MODE_PLACE_TX = 1640
MODE_PLACE_TY = 5680
MODE_PLACE_X_PX = 82.0
MODE_PLACE_Y_PX = 284.0
SLOT_CONTROL_SCALE = 29819
SLOT_CONTROL_SCALE_Y = 38011
PARTY_MEMBER_ROW_PITCH_TWIPS = 2665
STAGE_AI2_KIND_TY_TWIPS = 5746
ALIGNED_AI2_KIND_TY_TWIPS = 2990 + PARTY_MEMBER_ROW_PITCH_TWIPS
SLOT_CONTROL_SPECS = (
    {
        "name": "ai1kinddropdown",
        "callback": "OnSelectAi1Kind",
        "function": "SelAi1KindCB",
        "depth": 11,
        "tx": 24623,
        "ty": 2990,
        "scale_y": SLOT_CONTROL_SCALE_Y,
        "index": 2,
        "character": 291,
        "row_symbol": "list_item2_readable",
    },
    {
        "name": "ai2kinddropdown",
        "callback": "OnSelectAi2Kind",
        "function": "SelAi2KindCB",
        "depth": 10,
        "tx": 24623,
        # Base stage places Row 3 at STAGE_AI2_KIND_TY_TWIPS; final lobby stage
        # aligns this PlaceObject2 to ALIGNED_AI2_KIND_TY_TWIPS (2990 + 2665).
        "ty": STAGE_AI2_KIND_TY_TWIPS,
        "scale_y": SLOT_CONTROL_SCALE_Y,
        "index": 3,
        "character": 291,
        "row_symbol": "list_item2_readable",
    },
)
SLOT_LEVEL_CONTROL_SPECS = (
    {
        "name": "ai1lev_dropdown",
        "callback": "OnSelectAi1Level",
        "function": "SelAi1LevelCB",
        "depth": 9,
        "tx": 25880,
        "ty": 4415,
        "scale": 20972,
        "scale_y": 38011,
        "scrollbox": True,
        "index": 4,
        "character": LEVEL_DROPDOWN_CHAR,
    },
    {
        "name": "ai2lev_dropdown",
        "callback": "OnSelectAi2Level",
        "function": "SelAi2LevelCB",
        "depth": 8,
        "tx": 25880,
        "ty": 7100,
        "scale": 20972,
        "scale_y": 38011,
        "scrollbox": True,
        "index": 5,
        "character": LEVEL_DROPDOWN_CHAR,
    },
)
SLOT_LEVEL_OVERLAY_RECT_PINS_PX = ((1284.72, 220.75, 1441.84, 259.61), (1284.72, 355.0, 1441.84, 393.86))
ALL_COMPANION_CONTROL_SPECS = SLOT_CONTROL_SPECS + SLOT_LEVEL_CONTROL_SPECS
SLOT_POPUP_EXTENT_PX = 341.0
LEVEL_POPUP_ORIGIN_TWIPS = 940
LEVEL_POPUP_ITEM_HEIGHT_PX = 47.0
LEVEL_POPUP_ITEM_COUNT = 20
LEVEL_POPUP_EXTENT_PX = LEVEL_POPUP_ORIGIN_TWIPS / 20.0 + LEVEL_POPUP_ITEM_HEIGHT_PX * LEVEL_POPUP_ITEM_COUNT
MAP_PLACE_TX = 1640
MAP_PLACE_TY = 7080
MAP_DRAWN_PX = (53.0, 354.0, 544.0, 421.0)
PANEL_ROW_GAP_PX = 3.0
DROP_RECT_TWIPS = (-580, 9240, 0, 1340)
PREVIEW_PLACE_OFF = 41904
PREVIEW_PLACE_BODY_OFF = 41910
PREVIEW_PLACE_BODY_LEN = 32
PREVIEW_MATRIX_BODY_OFF = 5
PREVIEW_NAME_INDEX = 15
PREVIEW_NAME = "map_thumbnail_mc"
PREVIEW_CHAR = 162
PREVIEW_DEPTH = 2
PREVIEW_SHIPPED_MATRIX = bytes.fromhex("c5 9b 98 cd cd 38 c4 46 d6 00")
PREVIEW_OWN_TWIPS = (18, 6984, 10, 6976)
PANEL_CONTENT_BOTTOM_PX = 630.4
INFO_PANEL_ROOT_TY_PX = 123.7
LOBBY_CAPTURE_WIDTH_PX = 1365.0
LOBBY_CAPTURE_HEIGHT_PX = 768.0
LOBBY_CAPTURE_Y_SCALE = 768.0 / 1080.0
PARTY_PANEL_CAPTURE_X_OFFSET_PX = 244.0
PARTY_NAME_RIGHT_CAPTURE_PX = 898.0
PARTY_KIND_HEADER_LEFT_CAPTURE_PX = 899.0
PARTY_GEAR_RIGHT_CAPTURE_PX = 1043.0
PARTY_READY_LEFT_CAPTURE_PX = 1147.0
COMPANION_ROW_CAPTURE_BOUNDS_PX = ((169.0, 251.0), (255.0, 335.0))
PARTY_GEAR_TOP_CAPTURE_PX = (208.0, 293.0)
PREVIEW_MATRIX_TX = 1115
PREVIEW_MATRIX_TY = 8414
PREVIEW_MATRIX_SCALE = 39401
PREVIEW_CENTRE_X_PX = 161.0
PREVIEW_MATRIX_CENTRE_TOL_PX = 0.05
POPULATE_RECEIVERS = ("Receive_PopulateDropDownList", "Receive_PopulateDropDownListWithImage")
REG_CALLBACK = "SelSoloModeCB"
MODE_CALLBACK = "OnSelectSoloMode"
ROW_SYMBOL = "list_item2"
ADD2, CALLFUNC, CALLMETHOD, GETMEMBER, GETVAR = (71, 61, 82, 78, 28)
IF, LESS2, NEWOBJ, NOT, POP = (157, 72, 64, 18, 23)
NULL = b"\x02"
STREAM_TAG_OFF = 20626
STREAM_BODY_OFF = 20632
STREAM_LEN = 17495
POOL_STRING_COUNT = 292
NEEDED_CONSTS = (
    "g_dropDownBoxes",
    "length",
    "GenericDropDownBox",
    "NO_FLAG",
    "FLAG_HIDE_UP_WHEN_OVER",
    "FEMovieLoader",
    "last_stand_info_mc",
    "label_txt",
)
DROP_CHILDREN = ("dropdown_list_mc", "background_mc", "selected_item_mc", "dropdown_button_mc", "label_txt")


def refuse(name: str, detail: str) -> None:
    print(f"REFUSED {name}: {detail}")
    raise SystemExit(2)


def enc_constant_pool(strings: list[str]) -> bytes:
    payload = struct.pack("<H", len(strings)) + b"".join((s.encode("latin-1") + b"\x00" for s in strings))
    return bytes([136]) + struct.pack("<H", len(payload)) + payload


def enc_push(values: list[bytes]) -> bytes:
    payload = b"".join(values)
    return bytes([150]) + struct.pack("<H", len(payload)) + payload


def reg(i: int) -> bytes:
    return bytes([4, i])


def const(i: int) -> bytes:
    return bytes([9]) + struct.pack("<H", i)


def number(v: int) -> bytes:
    return b"\x07" + struct.pack("<i", v)


def literal(s: str) -> bytes:
    return b"\x00" + s.encode("latin-1") + b"\x00"


def enc_define_function2(
    name: str, nparams: int, nreg: int, flags: int, params: list[tuple[int, str]], body: bytes
) -> bytes:
    payload = (
        name.encode("latin-1")
        + b"\x00"
        + struct.pack("<H", nparams)
        + bytes([nreg])
        + struct.pack("<H", flags)
    )
    for preg, pname in params:
        payload += bytes([preg]) + pname.encode("latin-1") + b"\x00"
    payload += struct.pack("<H", len(body))
    return bytes([142]) + struct.pack("<H", len(payload)) + payload + body


def read_pool(stream: bytes) -> list[str]:
    if stream[0] != 136:
        raise SystemExit("the action stream does not begin with a ConstantPool")
    size = struct.unpack_from("<H", stream, 1)[0]
    payload = stream[3 : 3 + size]
    n = struct.unpack_from("<H", payload, 0)[0]
    q, out = (2, [])
    for _ in range(n):
        e = payload.index(b"\x00", q)
        out.append(payload[q:e].decode("latin-1"))
        q = e + 1
    if q != len(payload):
        raise SystemExit(f"constant pool not consumed exactly ({q} != {len(payload)})")
    return out


def append_pool_name(stream: bytes, name: str) -> tuple[bytes, list[str]]:
    pool = read_pool(stream)
    if name in pool:
        raise SystemExit(f"the private kind-row name {name!r} already exists in the source pool")
    size = struct.unpack_from("<H", stream, 1)[0]
    old_prefix = stream[: 3 + size]
    if old_prefix != enc_constant_pool(pool):
        raise SystemExit("the source ConstantPool encoding changed")
    extended = pool + [name]
    return (enc_constant_pool(extended) + stream[3 + size :], extended)


def patch_place(
    tag: bytes,
    body_off_in_tag: int,
    *,
    depth: int,
    name: str,
    name_index: int,
    name_len: int,
    matrix: bytes | None = None,
) -> bytes:
    enc = name.encode("latin-1")
    if len(enc) != name_len:
        raise SystemExit(f"the new name {name!r} is {len(enc)} B, the original is {name_len} B")
    body = bytearray(tag[body_off_in_tag:])
    struct.pack_into("<H", body, 1, depth)
    body[name_index : name_index + name_len] = enc
    if matrix is not None:
        if len(matrix) != len(MAP_MATRIX_BYTES):
            raise SystemExit(
                f"the replacement matrix is {len(matrix)} B, the map matrix is {len(MAP_MATRIX_BYTES)} B: the tag length would move"
            )
        body[5 : 5 + len(MAP_MATRIX_BYTES)] = matrix
    if len(body) != len(tag) - body_off_in_tag:
        raise SystemExit("the patch changed the tag length")
    return emit_long_tag(26, bytes(body))


def call_function(name: str, args: list[bytes]) -> bytes:
    return enc_push(list(reversed(args)) + [number(len(args)), literal(name)]) + bytes([CALLFUNC])


def call_function_actions(name: str, args: Sequence[bytes]) -> bytes:
    return b"".join(reversed(args)) + enc_push([number(len(args)), literal(name)]) + bytes([CALLFUNC])


def if_true(body: bytes) -> bytes:
    if len(body) > 32767:
        raise SystemExit("the UI callback branch is longer than AVM1 supports")
    return bytes([IF, 2, 0]) + struct.pack("<h", len(body))


def visible_call(path: str, visible: bytes) -> bytes:
    return call_function_actions("Receive_SetVisible", [enc_push([literal(path)]), visible]) + bytes([POP])


def dropdown_visible_call(index: int, visible: bytes) -> bytes:
    return call_function_actions("Receive_SetDropDownVisible", [enc_push([number(index)]), visible]) + bytes(
        [POP]
    )


def set_start_text(value: str) -> bytes:
    return (
        enc_push([literal("last_stand_btns")])
        + bytes([GETVAR])
        + enc_push([literal("start_search")])
        + bytes([GETMEMBER])
        + enc_push([literal("text_txt")])
        + bytes([GETMEMBER])
        + enc_push([literal("text"), literal(value)])
        + bytes([79])
    )


def selected_global_mode_is(item: int) -> bytes:
    return (
        enc_push([number(0), literal("g_dropDownBoxes")])
        + bytes([GETVAR])
        + enc_push([number(1)])
        + bytes([GETMEMBER])
        + enc_push([literal("GetSelectedItem")])
        + bytes([CALLMETHOD])
        + enc_push([number(item)])
        + bytes([73])
    )


def selected_slot_kind_is_ai(slot: int) -> bytes:
    if slot not in (0, 1):
        raise SystemExit(f"no companion selector for slot {slot}")
    return (
        enc_push([number(0), literal("g_dropDownBoxes")])
        + bytes([GETVAR])
        + enc_push([number(2 + slot)])
        + bytes([GETMEMBER])
        + enc_push([literal("GetSelectedItem")])
        + bytes([CALLMETHOD])
        + enc_push([number(3)])
        + bytes([73, 18])
    )


def global_mode_presentation_projection() -> bytes:
    registered = (
        enc_push([literal("g_dropDownBoxes")])
        + bytes([GETVAR])
        + enc_push([literal("length")])
        + bytes([GETMEMBER])
        + enc_push([number(2)])
        + bytes([LESS2])
    )
    body = b""
    native_rows_visible = selected_global_mode_is(2) + bytes([18])
    for slot in (2, 3):
        body += visible_call(f"_root.party_panel_mc.party_mc.party_member_0{slot}_mc", native_rows_visible)
    ai_controls_visible = selected_global_mode_is(3)
    for name in ("ai1kinddropdown", "ai2kinddropdown"):
        body += visible_call(f"_root.last_stand_info_mc.{name}", ai_controls_visible)
    for slot, control in enumerate(SLOT_LEVEL_CONTROL_SPECS):
        visible_when_used = selected_global_mode_is(3) + selected_slot_kind_is_ai(slot) + bytes([16])
        body += dropdown_visible_call(control["index"], visible_when_used)
    return registered + if_true(body) + body


def global_mode_callback_body() -> bytes:
    return call_function("Receive_SetStartButtonText", [literal("")]) + bytes([POP])


def start_button_text_override() -> bytes:
    dropdown_ready = (
        enc_push([literal("g_dropDownBoxes")])
        + bytes([GETVAR])
        + enc_push([literal("length")])
        + bytes([GETMEMBER])
        + enc_push([number(2)])
        + bytes([LESS2])
    )
    selection_zero = selected_global_mode_is(0)
    selection_vanilla = selected_global_mode_is(1)
    override = set_start_text("Start") + enc_push([b"\x02"]) + bytes([62])
    vanilla = set_start_text("Start Searching") + enc_push([b"\x02"]) + bytes([62])
    choice = selection_vanilla + if_true(override) + override + vanilla
    selected = selection_zero + if_true(choice) + choice
    return global_mode_presentation_projection() + dropdown_ready + if_true(selected) + selected


def patch_scaled_place(
    tag: bytes,
    *,
    depth: int,
    name: str,
    scale: int,
    tx: int,
    ty: int,
    scale_y: int | None = None,
    character: int = NATIVE_DROPDOWN_SPRITE_CHAR,
) -> bytes:
    if len(tag) < 6 or tag[:2] != struct.pack("<H", 26 << 6 | 63):
        raise SystemExit("the scaled clone source is not a long-form PlaceObject2")
    body = tag[6:]
    if len(body) != MAP_PLACE_BODY_LEN or body[MAP_NAME_INDEX:] != MAP_NAME.encode() + b"\x00":
        raise SystemExit("the scaled clone source no longer ends at the measured map instance name")
    if body[0] != MAP_PLACE_FLAGS or struct.unpack_from("<H", body, 3)[0] != MAP_PLACE_CHAR:
        raise SystemExit("the scaled clone source flags or character id moved")
    sy = scale if scale_y is None else scale_y
    matrix = encode_matrix({"scale_x": scale, "scale_y": sy, "rot0": 0, "rot1": 0, "tx": tx, "ty": ty})
    decoded = _matrix_decode_full(matrix, 0)
    semantic_fields = ("scale_x", "scale_y", "rot0", "rot1", "tx", "ty")
    semantic_roundtrip = {field: decoded[field] for field in semantic_fields}
    expected = {"scale_x": scale, "scale_y": sy, "rot0": 0, "rot1": 0, "tx": tx, "ty": ty}
    if (
        semantic_roundtrip != expected
        or decoded["has_scale"] != 1
        or decoded["has_rot"] != 0
        or (decoded["bits"] > len(matrix) * 8)
    ):
        raise SystemExit("the scaled clone MATRIX does not round-trip")
    enc = name.encode("latin-1")
    if len(enc) != len(MAP_NAME):
        raise SystemExit(f"the instance name {name!r} must stay {len(MAP_NAME)} bytes")
    new_body = bytearray(body[:5] + matrix + enc + b"\x00")
    struct.pack_into("<H", new_body, 1, depth)
    struct.pack_into("<H", new_body, 3, character)
    return emit_long_tag(26, bytes(new_body))


def level_label_clone(d: bytes, mv: Movie) -> tuple[bytes, bytes, dict]:
    labels = [
        t
        for t in mv.tags
        if t.code == 37 and struct.unpack_from("<H", d, t.body)[0] == NATIVE_DROPDOWN_LABEL_CHAR
    ]
    dropdowns = [
        t for t in mv.sprites() if struct.unpack_from("<H", d, t.body)[0] == NATIVE_DROPDOWN_SPRITE_CHAR
    ]
    if len(labels) != 1 or len(dropdowns) != 1:
        raise SystemExit("the native dropdown label or sprite is no longer unique")
    used_characters = {
        struct.unpack_from("<H", d, t.body)[0]
        for t in mv.tags
        if t.code in CHARACTER_DEFINITION_TAG_CODES and t.len >= 2
    }
    if used_characters.intersection((LEVEL_LABEL_CHAR, LEVEL_DROPDOWN_CHAR)):
        raise SystemExit("the dedicated level-label character ids are already used")
    label = labels[0]
    label_body = d[label.body : label.body + label.len]
    br = BitReader(label_body, 2)
    nbits = br.u(5)
    rect_values = tuple((br.s(nbits) for _ in range(4)))
    br.align()
    rect_end = br.byte
    if rect_values != NATIVE_DROPDOWN_LABEL_RECT_TWIPS:
        raise SystemExit(f"native dropdown label bounds moved: {rect_values}")
    flags = struct.unpack_from("<H", label_body, rect_end)[0]
    font_id, font_height = struct.unpack_from("<HH", label_body, rect_end + 2)
    if (
        flags != 12685
        or font_id != NATIVE_DROPDOWN_LABEL_FONT_ID
        or font_height != NATIVE_DROPDOWN_LABEL_FONT_HEIGHT_TWIPS
    ):
        raise SystemExit("native dropdown label flags/font metrics moved")
    new_rect = encode_rect(*LEVEL_DROPDOWN_LABEL_RECT_TWIPS)
    if len(new_rect) != rect_end - 2:
        raise SystemExit("the level label bounds would shift native text-field attributes")
    new_label_body = bytearray(label_body[:2] + new_rect + label_body[rect_end:])
    struct.pack_into("<H", new_label_body, 0, LEVEL_LABEL_CHAR)
    level_font_height_off = rect_end + 2 + 2
    struct.pack_into("<H", new_label_body, level_font_height_off, LEVEL_DROPDOWN_LABEL_FONT_HEIGHT_TWIPS)
    label_tag = emit_long_tag(37, bytes(new_label_body))
    dropdown = dropdowns[0]
    label_places = [
        c
        for c in sprite_children(d, dropdown)
        if c.code == 70 and b"label_txt\x00" in d[c.body : c.body + c.len]
    ]
    if len(label_places) != 1:
        raise SystemExit("the native dropdown no longer has one label_txt child")
    child = label_places[0]
    child_body = bytearray(d[child.body : child.body + child.len])
    if struct.unpack_from("<H", child_body, 4)[0] != NATIVE_DROPDOWN_LABEL_CHAR:
        raise SystemExit("the native dropdown label_txt child no longer uses char 177")
    matrix, matrix_len = decode_matrix(child_body, 6)
    if (
        matrix_len != 9
        or matrix["scale_x"] != 65549
        or matrix["scale_y"] != 65441
        or (matrix["tx"] != -6)
        or (matrix["ty"] != 292)
    ):
        raise SystemExit("the native dropdown label placement matrix moved")
    struct.pack_into("<H", child_body, 4, LEVEL_LABEL_CHAR)
    sprite_body = bytearray(d[dropdown.body : dropdown.body + 4])
    struct.pack_into("<H", sprite_body, 0, LEVEL_DROPDOWN_CHAR)
    for c in sprite_children(d, dropdown):
        if c.off == child.off:
            sprite_body += emit_long_tag(c.code, bytes(child_body))
        else:
            sprite_body += c.raw
    sprite_tag = emit_long_tag(39, bytes(sprite_body))
    text_top = matrix["ty"] + matrix["scale_y"] * LEVEL_DROPDOWN_LABEL_RECT_TWIPS[2] / 65536
    text_bottom = matrix["ty"] + matrix["scale_y"] * LEVEL_DROPDOWN_LABEL_RECT_TWIPS[3] / 65536
    if text_top < DROP_RECT_TWIPS[2] or text_bottom > DROP_RECT_TWIPS[3]:
        raise SystemExit(f"the enlarged label leaves the native button: {text_top}..{text_bottom}")
    return (
        label_tag,
        sprite_tag,
        {
            "source_field_char": NATIVE_DROPDOWN_LABEL_CHAR,
            "level_field_char": LEVEL_LABEL_CHAR,
            "source_font_id": font_id,
            "source_font_height_twips": font_height,
            "level_font_height_twips": LEVEL_DROPDOWN_LABEL_FONT_HEIGHT_TWIPS,
            "source_rect_twips": list(rect_values),
            "level_rect_twips": list(LEVEL_DROPDOWN_LABEL_RECT_TWIPS),
            "source_sprite_char": NATIVE_DROPDOWN_SPRITE_CHAR,
            "level_sprite_char": LEVEL_DROPDOWN_CHAR,
            "child_matrix": matrix,
            "text_bounds_after_child_transform_twips": [text_top, text_bottom],
            "control_bounds_twips": [DROP_RECT_TWIPS[2], DROP_RECT_TWIPS[3]],
            "rendered_font_em_px_at_measured_capture_scale": LEVEL_DROPDOWN_LABEL_FONT_HEIGHT_TWIPS
            / 20
            * (38011 / 65536)
            * LEVEL_LABEL_CAPTURE_SCALE,
        },
    )


def kind_row_clones(d: bytes, mv: Movie) -> tuple[list[bytes], int, bytes, dict]:
    used = {
        struct.unpack_from("<H", d, t.body)[0]
        for t in mv.tags
        if t.code in CHARACTER_DEFINITION_TAG_CODES and t.len >= 2
    }
    if used.intersection(KIND_ROW_CHARACTERS):
        raise SystemExit(
            "one of the private kind-row character ids is already used in the full source definition inventory"
        )
    additions: list[bytes] = []
    label_facts = []
    for source_char, target_char in KIND_ROW_LABEL_CLONES:
        hits = [t for t in mv.tags if t.code == 37 and struct.unpack_from("<H", d, t.body)[0] == source_char]
        if len(hits) != 1:
            raise SystemExit(f"native list-row text field {source_char} is not unique")
        tag = hits[0]
        body = d[tag.body : tag.body + tag.len]
        bits = BitReader(body, 2)
        nbits = bits.u(5)
        rect = tuple((bits.s(nbits) for _ in range(4)))
        bits.align()
        rect_end = bits.byte
        flags = struct.unpack_from("<H", body, rect_end)[0]
        font_id, font_height = struct.unpack_from("<HH", body, rect_end + 2)
        if (
            rect != KIND_ROW_NATIVE_RECT_TWIPS
            or flags != 13197
            or font_id != 97
            or (font_height != KIND_ROW_NATIVE_FONT_HEIGHT_TWIPS)
        ):
            raise SystemExit(
                f"native list-row text field {source_char} metrics moved: rect={rect} flags=0x{flags:04X} font={font_id}/{font_height}"
            )
        rect_bytes = encode_rect(*KIND_ROW_LABEL_RECT_TWIPS)
        if len(rect_bytes) != rect_end - 2:
            raise SystemExit("kind list-row text bounds would shift native field attributes")
        new_body = bytearray(body[:2] + rect_bytes + body[rect_end:])
        struct.pack_into("<H", new_body, 0, target_char)
        struct.pack_into("<H", new_body, rect_end + 4, KIND_ROW_LABEL_FONT_HEIGHT_TWIPS)
        additions.append(emit_long_tag(37, bytes(new_body)))
        label_facts.append(
            {
                "source_char": source_char,
                "clone_char": target_char,
                "source_rect_twips": list(rect),
                "clone_rect_twips": list(KIND_ROW_LABEL_RECT_TWIPS),
                "flags": f"0x{flags:04X}",
                "font_id": font_id,
                "source_font_height_twips": font_height,
                "clone_font_height_twips": KIND_ROW_LABEL_FONT_HEIGHT_TWIPS,
            }
        )
    state_facts = []
    for source_state, clone_state, source_label, clone_label in KIND_ROW_STATE_CLONES:
        hits = [t for t in mv.tags if t.code == 39 and struct.unpack_from("<H", d, t.body)[0] == source_state]
        if len(hits) != 1:
            raise SystemExit(f"native list-row state sprite {source_state} is not unique")
        source_sprite = hits[0]
        children = sprite_children(d, source_sprite)
        label_places = [
            c
            for c in children
            if c.code == 70 and c.len >= 15 and (struct.unpack_from("<H", d, c.body + 4)[0] == source_label)
        ]
        if len(label_places) != 1:
            raise SystemExit(f"native list-row state {source_state} does not have one caption field")
        child = label_places[0]
        child_body = bytearray(d[child.body : child.body + child.len])
        matrix, matrix_len = decode_matrix(child_body, 6)
        if (
            matrix_len not in (4, 9)
            or matrix["tx"] not in (425, 426)
            or matrix["ty"] != 268
            or (child_body[6 + matrix_len : 6 + matrix_len + 8] != b"caption\x00")
        ):
            raise SystemExit(f"native list-row state {source_state} caption placement moved: {matrix}")
        new_matrix = encode_matrix(
            {
                "scale_x": matrix["scale_x"],
                "scale_y": matrix["scale_y"],
                "rot0": matrix["rot0"],
                "rot1": matrix["rot1"],
                "tx": matrix["tx"],
                "ty": KIND_ROW_CHILD_TY_TWIPS,
            }
        )
        if len(new_matrix) != matrix_len:
            raise SystemExit(f"native list-row state {source_state} caption matrix changed width")
        struct.pack_into("<H", child_body, 4, clone_label)
        child_body[6 : 6 + matrix_len] = new_matrix
        changed_child = bytearray(child.raw)
        child_body_off = child.body - child.off
        changed_child[child_body_off : child_body_off + child.len] = child_body
        sprite_body = bytearray(d[source_sprite.body : source_sprite.body + 4])
        struct.pack_into("<H", sprite_body, 0, clone_state)
        for c in children:
            sprite_body += bytes(changed_child) if c is child else c.raw
        additions.append(emit_long_tag(39, bytes(sprite_body)))
        field_top = KIND_ROW_CHILD_TY_TWIPS + matrix["scale_y"] * KIND_ROW_LABEL_RECT_TWIPS[2] / 65536
        field_bottom = KIND_ROW_CHILD_TY_TWIPS + matrix["scale_y"] * KIND_ROW_LABEL_RECT_TWIPS[3] / 65536
        if field_top < 0 or field_bottom > 940:
            raise SystemExit(
                f"44px list-row caption leaves its native 47px row: {field_top:.1f}..{field_bottom:.1f} twips"
            )
        state_facts.append(
            {
                "source_state_char": source_state,
                "clone_state_char": clone_state,
                "source_label_char": source_label,
                "clone_label_char": clone_label,
                "source_caption_matrix": matrix,
                "clone_caption_matrix": {**matrix, "ty": KIND_ROW_CHILD_TY_TWIPS},
                "caption_bounds_after_child_twips": [field_top, field_bottom],
                "row_height_twips": 940,
            }
        )
    source_rows = [t for t in mv.tags if t.code == 39 and struct.unpack_from("<H", d, t.body)[0] == 137]
    if len(source_rows) != 1:
        raise SystemExit("the exported native list_item2 row sprite is not unique")
    row = source_rows[0]
    row_body = bytearray(d[row.body : row.body + 4])
    struct.pack_into("<H", row_body, 0, KIND_ROW_CHAR)
    replaced = {source: 0 for source in KIND_ROW_STATE_SYMBOLS}
    for child in sprite_children(d, row):
        if child.code in (4, 26, 70):
            body = d[child.body : child.body + child.len]
            flags_off = child.body - child.off
            if body[0] & 2:
                character = struct.unpack_from("<H", body, 3)[0]
                if character in KIND_ROW_STATE_SYMBOLS:
                    updated = bytearray(child.raw)
                    struct.pack_into("<H", updated, flags_off + 3, KIND_ROW_STATE_SYMBOLS[character])
                    row_body += updated
                    replaced[character] += 1
                    continue
        row_body += child.raw
    if any((count != 1 for count in replaced.values())):
        raise SystemExit(f"list_item2 state placements are not unique: {replaced}")
    additions.append(emit_long_tag(39, bytes(row_body)))
    export_hits = []
    for t in mv.tags:
        if t.code != 56:
            continue
        body = d[t.body : t.body + t.len]
        count = struct.unpack_from("<H", body, 0)[0]
        q, rows = (2, [])
        for _ in range(count):
            character = struct.unpack_from("<H", body, q)[0]
            q += 2
            end = body.index(b"\x00", q)
            rows.append((character, body[q:end].decode("latin-1")))
            q = end + 1
        if q != len(body):
            raise SystemExit("the source ExportAssets map does not parse exactly")
        if (137, "list_item2") in rows:
            export_hits.append((t, body, count, rows))
    if len(export_hits) != 1:
        raise SystemExit("the native list_item2 ExportAssets entry is not unique")
    export_tag, export_body, export_count, exports = export_hits[0]
    if any((name == KIND_ROW_SYMBOL for _, name in exports)):
        raise SystemExit("the private kind-row ExportAssets name already exists")
    new_export_body = (
        struct.pack("<H", export_count + 1)
        + export_body[2:]
        + struct.pack("<H", KIND_ROW_CHAR)
        + KIND_ROW_SYMBOL.encode("latin-1")
        + b"\x00"
    )
    if len(new_export_body) >= 63:
        raise SystemExit("the private kind-row ExportAssets tag no longer fits its native short form")
    export_tag_bytes = struct.pack("<H", 56 << 6 | len(new_export_body)) + new_export_body
    glyph_em_px = (
        KIND_ROW_LABEL_FONT_HEIGHT_TWIPS / 20.0 * SLOT_CONTROL_SCALE_Y / 65536.0 * LEVEL_LABEL_CAPTURE_SCALE
    )
    facts = {
        "row_symbol": KIND_ROW_SYMBOL,
        "row_character": KIND_ROW_CHAR,
        "source_row_character": 137,
        "source_row_tag_off": f"0x{row.off:06X}",
        "export_tag_off": f"0x{export_tag.off:06X}",
        "export_source_count": export_count,
        "export_count": export_count + 1,
        "labels": label_facts,
        "states": state_facts,
        "outer_control_y_scale_16_16": SLOT_CONTROL_SCALE_Y,
        "rendered_em_px_at_capture": glyph_em_px,
        "estimated_cap_height_px_at_capture": glyph_em_px * 0.5,
        "item_row_capture_height_px": LEVEL_POPUP_ITEM_HEIGHT_PX
        * SLOT_CONTROL_SCALE_Y
        / 65536.0
        * LEVEL_LABEL_CAPTURE_SCALE,
    }
    return (additions, export_tag.off, export_tag_bytes, facts)


def drawn_rect_px(tx: int, ty: int) -> tuple[float, float, float, float]:
    x0, x1, y0, y1 = DROP_RECT_TWIPS
    return ((tx + x0) / 20.0, (ty + y0) / 20.0, (tx + x1) / 20.0, (ty + y1) / 20.0)


def drawn_rect_scaled_px(
    tx: int, ty: int, scale: int, scale_y: int | None = None
) -> tuple[float, float, float, float]:
    factor_x = scale / 65536.0
    factor_y = (scale if scale_y is None else scale_y) / 65536.0
    x0, x1, y0, y1 = DROP_RECT_TWIPS
    return (
        (tx + factor_x * x0) / 20.0,
        (ty + factor_y * y0) / 20.0,
        (tx + factor_x * x1) / 20.0,
        (ty + factor_y * y1) / 20.0,
    )


def rects_intersect(a: tuple[float, float, float, float], b: tuple[float, float, float, float]) -> bool:
    return not (a[2] <= b[0] or a[0] >= b[2] or a[3] <= b[1] or (a[1] >= b[3]))


def preview_drawn_rect_px(matrix: dict | None = None) -> tuple[float, float, float, float]:
    m = matrix if matrix is not None else PREVIEW_SHIPPED_MATRIX_DECODED
    x0, x1, y0, y1 = PREVIEW_OWN_TWIPS
    sx, sy = (m["scale_x"] / 65536.0, m["scale_y"] / 65536.0)
    return (
        (m["tx"] + sx * x0) / 20.0,
        (m["ty"] + sy * y0) / 20.0,
        (m["tx"] + sx * x1) / 20.0,
        (m["ty"] + sy * y1) / 20.0,
    )


def decode_shipped_preview_matrix() -> dict:
    m = _matrix_decode_full(PREVIEW_SHIPPED_MATRIX, 0)
    if encode_matrix(m) != PREVIEW_SHIPPED_MATRIX:
        raise SystemExit(
            f"the preview matrix does not round-trip through the encoder: the shipped {PREVIEW_SHIPPED_MATRIX.hex(' ')} comes back as {encode_matrix(m).hex(' ')}"
        )
    return m


PREVIEW_SHIPPED_MATRIX_DECODED = decode_shipped_preview_matrix()


def preview_reflow() -> dict:
    x0, x1, y0, _ = PREVIEW_OWN_TWIPS
    mode_rect = drawn_rect_px(MODE_PLACE_TX, MODE_PLACE_TY)
    map_rect = drawn_rect_px(MAP_PLACE_TX, MAP_PLACE_TY)
    shipped = preview_drawn_rect_px()
    top = max(mode_rect[3], map_rect[3])
    bottom = PANEL_CONTENT_BOTTOM_PX
    height = bottom - top
    own_w = (x1 - x0) / 20.0
    scale = height / own_w
    centre = PREVIEW_CENTRE_X_PX
    drawn_x0 = centre - height / 2.0
    tx_px = drawn_x0 - scale * (x0 / 20.0)
    ty_px = top - scale * (y0 / 20.0)
    matrix = {
        "scale_x": int(round(scale * 65536)),
        "scale_y": int(round(scale * 65536)),
        "rot0": 0,
        "rot1": 0,
        "tx": int(round(tx_px * 20)),
        "ty": int(round(ty_px * 20)),
    }
    pinned = {
        "tx": PREVIEW_MATRIX_TX,
        "ty": PREVIEW_MATRIX_TY,
        "scale_x": PREVIEW_MATRIX_SCALE,
        "scale_y": PREVIEW_MATRIX_SCALE,
        "rot0": 0,
        "rot1": 0,
    }
    return {
        "matrix": matrix,
        "pinned": pinned,
        "mode_rect_px": mode_rect,
        "map_rect_px": map_rect,
        "shipped_rect_px": shipped,
        "top_px": top,
        "bottom_px": bottom,
        "height_px": height,
        "scale": scale,
        "centre_px": centre,
    }


def preview_patch(old_body: bytes, matrix: dict) -> bytes:
    if len(old_body) != PREVIEW_PLACE_BODY_LEN:
        raise SystemExit(f"the preview placement body is {len(old_body)} B, not {PREVIEW_PLACE_BODY_LEN}")
    if (
        old_body[PREVIEW_MATRIX_BODY_OFF : PREVIEW_MATRIX_BODY_OFF + len(PREVIEW_SHIPPED_MATRIX)]
        != PREVIEW_SHIPPED_MATRIX
    ):
        raise SystemExit("the preview placement matrix is not the pinned shipped one")
    if old_body[PREVIEW_NAME_INDEX : PREVIEW_NAME_INDEX + len(PREVIEW_NAME)] != PREVIEW_NAME.encode():
        raise SystemExit("the preview placement instance name moved")
    m = encode_matrix(matrix)
    return (
        old_body[:PREVIEW_MATRIX_BODY_OFF]
        + m
        + old_body[PREVIEW_MATRIX_BODY_OFF + len(PREVIEW_SHIPPED_MATRIX) :]
    )


def dropdown_callback_body(callback: str, movie_loader: bytes) -> bytes:
    return (
        enc_push([reg(2), number(1), literal("String")])
        + bytes([CALLFUNC])
        + enc_push([literal(callback)])
        + enc_push([reg(1)])
        + enc_push([number(3), movie_loader])
        + bytes([GETVAR])
        + enc_push([literal("ExecuteCallback")])
        + bytes([CALLMETHOD, POP])
    )


def registration_block(pool: list[str], controls: list[dict]) -> bytes:

    def P(name: str) -> bytes:
        return const(pool.index(name))

    flags = (
        enc_push([P("GenericDropDownBox")])
        + bytes([GETVAR])
        + enc_push([P("NO_FLAG")])
        + bytes([GETMEMBER])
        + enc_push([P("GenericDropDownBox")])
        + bytes([GETVAR])
        + enc_push([P("FLAG_HIDE_UP_WHEN_OVER")])
        + bytes([GETMEMBER])
        + bytes([ADD2])
    )
    body = b""
    for control in controls:
        callback = control["callback"]
        function = control["function"]
        name = control["name"]
        cb_body = dropdown_callback_body(callback, P("FEMovieLoader"))
        if function == REG_CALLBACK or function in ("SelAi1KindCB", "SelAi2KindCB"):
            cb_body += global_mode_callback_body()
        cb_func = enc_define_function2(function, 2, 3, 42, [(1, "obj"), (2, "index")], cb_body)
        clip = (
            enc_push([P("last_stand_info_mc")])
            + bytes([GETVAR])
            + enc_push([literal(name)])
            + bytes([GETMEMBER])
        )
        label = clip + enc_push([P("label_txt")]) + bytes([GETMEMBER])
        control_flags = flags
        if control.get("scrollbox"):
            control_flags += (
                enc_push([P("GenericDropDownBox")])
                + bytes([GETVAR])
                + enc_push([literal("FLAG_HAS_SCROLLBOX")])
                + bytes([GETMEMBER])
                + bytes([ADD2])
            )
        row_symbol = control.get("row_symbol", ROW_SYMBOL)
        one = (
            control_flags
            + enc_push([NULL])
            + cb_func
            + enc_push([P(row_symbol)])
            + label
            + clip
            + enc_push([number(6), literal("GenericDropDownBox")])
            + bytes([NEWOBJ])
            + enc_push([number(1), P("g_dropDownBoxes")])
            + bytes([GETVAR])
            + enc_push([literal("push")])
            + bytes([CALLMETHOD, POP])
        )
        body += one
        if function in ("SelAi1KindCB", "SelAi2KindCB"):
            body += call_function("Receive_SetStartButtonText", [literal("")]) + bytes([POP])
    body += call_function("Receive_SetStartButtonText", [literal("")]) + bytes([POP])
    guard = (
        enc_push([P("g_dropDownBoxes")])
        + bytes([GETVAR])
        + enc_push([P("length")])
        + bytes([GETMEMBER])
        + enc_push([number(2)])
        + bytes([LESS2, NOT])
        + bytes([IF])
        + struct.pack("<H", 2)
        + struct.pack("<h", len(body))
    )
    return guard + body


def inject_registration(stream: bytes, pool: list[str], controls: list[dict]) -> tuple[bytes, list[dict]]:
    block = registration_block(pool, controls)
    hits = find_function_actions(stream, POPULATE_RECEIVERS)
    found = [h["name"] for h in hits]
    missing = [n for n in POPULATE_RECEIVERS if n not in found]
    if missing:
        raise SystemExit(
            "the action stream has no "
            + ", ".join(missing)
            + ": the populate receivers moved, so the registration has nowhere to run"
        )
    out = stream
    records = []
    for h in sorted(hits, key=lambda a: a["code_off"], reverse=True):
        before = len(out)
        out = inject_at_code_start(out, h, block)
        if len(out) - before != len(block):
            raise SystemExit("the injection did not insert exactly the registration block")
        records.append(
            {
                "receiver": h["name"],
                "fn_off": h["off"],
                "code_off": h["code_off"],
                "code_len_before": h["code_len"],
                "code_len_after": h["code_len"] + len(block),
                "injected": len(block),
            }
        )
    records.sort(key=lambda r: POPULATE_RECEIVERS.index(r["receiver"]))
    return (out, records)


PRESENTATION_REFRESH_RECEIVERS = (*POPULATE_RECEIVERS, "Receive_SetDropDownSelection")


def inject_presentation_refresh(stream: bytes) -> tuple[bytes, list[dict]]:
    hits = find_function_actions(stream, PRESENTATION_REFRESH_RECEIVERS)
    found = [h["name"] for h in hits]
    missing = [name for name in PRESENTATION_REFRESH_RECEIVERS if name not in found]
    if missing:
        raise SystemExit(
            "the action stream has no "
            + ", ".join(missing)
            + ": the initial presentation refresh has no reachable receiver"
        )
    if len(found) != len(PRESENTATION_REFRESH_RECEIVERS):
        raise SystemExit("the initial presentation receivers are ambiguous in the action stream")
    block = global_mode_callback_body()
    out = stream
    records = []
    for hit in sorted(hits, key=lambda action: action["code_off"], reverse=True):
        body = out[hit["code_off"] : hit["code_off"] + hit["code_len"]]
        actions = iter_actions(body)
        if not actions or actions[-1]["nxt"] != len(body):
            raise SystemExit(f"{hit['name']} does not parse through its full function body")
        terminal = [action for action in actions if action["op"] in (0, 62)]
        if terminal:
            raise SystemExit(
                f"{hit['name']} has an explicit End/Return; the function-end refresh would be unreachable or incomplete"
            )
        boundaries = {action["off"] for action in actions} | {len(body)}
        branch_targets_to_end = 0
        for action in actions:
            if action["op"] not in (153, 157):
                continue
            displacement = struct.unpack_from("<h", body, action["payload"])[0]
            target = action["nxt"] + displacement
            if target not in boundaries:
                raise SystemExit(f"{hit['name']} has an unbounded branch target 0x{target:X}")
            if target == len(body):
                branch_targets_to_end += 1
        insert_at = hit["code_off"] + hit["code_len"]
        new_len = hit["code_len"] + len(block)
        if new_len > 65535:
            raise SystemExit(f"{hit['name']} would exceed its UI16 function codeLen")
        mutable = bytearray(out)
        mutable[insert_at:insert_at] = block
        struct.pack_into("<H", mutable, hit["code_len_off"], new_len)
        out = bytes(mutable)
        records.append(
            {
                "receiver": hit["name"],
                "fn_off": hit["off"],
                "code_off": hit["code_off"],
                "code_len_before": hit["code_len"],
                "refresh_offset": hit["code_len"],
                "refresh_bytes": len(block),
                "code_len_after": new_len,
                "branch_targets_to_refresh": branch_targets_to_end,
                "last_original_action": actions[-1]["op"],
            }
        )
    records.sort(key=lambda record: PRESENTATION_REFRESH_RECEIVERS.index(record["receiver"]))
    return (out, records)


def build(
    src: bytes, *, depth: int, callback: str, verbose: bool = True, place: bool = True, script: bool = True
) -> tuple[bytes, dict]:
    d = src
    mv = Movie(d, "source")
    facts: dict = {}
    if len(d) != SOURCE_SIZE:
        raise SystemExit(f"SOURCE SIZE MISMATCH: {len(d)} != {SOURCE_SIZE}")
    if mv.file_length != len(d) or mv.sig != b"GFX":
        raise SystemExit("the source header does not agree with the pinned movie")
    owner = None
    for sp in mv.sprites():
        if struct.unpack_from("<H", d, sp.body)[0] == INFO_SPRITE_ID:
            owner = sp
    if owner is None:
        raise SystemExit(f"no DefineSprite with id {INFO_SPRITE_ID}")
    if (owner.off, owner.body, owner.len) != (INFO_SPRITE_TAG_OFF, INFO_SPRITE_BODY_OFF, INFO_SPRITE_LEN):
        raise SystemExit(
            f"sprite {INFO_SPRITE_ID} moved: tag=0x{owner.off:06X} body=0x{owner.body:06X} len={owner.len}"
        )
    map_tag = d[MAP_PLACE_OFF : MAP_PLACE_OFF + 6 + MAP_PLACE_BODY_LEN]
    if (
        map_tag[:2] != struct.pack("<H", 26 << 6 | 63)
        or struct.unpack_from("<I", map_tag, 2)[0] != MAP_PLACE_BODY_LEN
    ):
        raise SystemExit("the map placement is not the measured long-form tag")
    body = map_tag[6:]
    if body[0] != MAP_PLACE_FLAGS:
        raise SystemExit(f"the map placement flags moved: 0x{body[0]:02X}")
    if struct.unpack_from("<H", body, 1)[0] != MAP_PLACE_DEPTH:
        raise SystemExit("the map placement depth moved")
    if struct.unpack_from("<H", body, 3)[0] != MAP_PLACE_CHAR:
        raise SystemExit("the map placement character moved")
    if body[5:MAP_NAME_INDEX] != MAP_MATRIX_BYTES:
        raise SystemExit(f"the map placement matrix moved: {body[5:MAP_NAME_INDEX].hex(' ')}")
    if d[MAP_NAME_OFF : MAP_NAME_OFF + len(MAP_NAME)] != MAP_NAME.encode():
        raise SystemExit(f"the instance name is not at 0x{MAP_NAME_OFF:06X}")
    rt = patch_place(
        map_tag, 6, depth=MAP_PLACE_DEPTH, name=MAP_NAME, name_index=MAP_NAME_INDEX, name_len=len(MAP_NAME)
    )
    if rt != map_tag:
        raise SystemExit(
            f"the placement patcher is not byte-exact for the map tag:\n  built {rt.hex(' ')}\n  file  {map_tag.hex(' ')}"
        )
    moved_map_matrix = reencode_translation(MAP_MATRIX_BYTES, MAP_PLACE_TX, MAP_PLACE_TY)
    if len(moved_map_matrix) != len(MAP_MATRIX_BYTES):
        raise SystemExit("moving the native map selector changed its matrix length")
    new_map = patch_place(
        map_tag,
        6,
        depth=MAP_PLACE_DEPTH,
        name=MAP_NAME,
        name_index=MAP_NAME_INDEX,
        name_len=len(MAP_NAME),
        matrix=moved_map_matrix,
    )
    if len(new_map) != len(map_tag) or new_map == map_tag:
        raise SystemExit("moving the native map selector did not produce a length-preserving patch")
    for child in DROP_CHILDREN:
        if d.find(child.encode() + b"\x00") < 0:
            raise SystemExit(f"the drop-down child {child!r} is absent from the movie")
    prev_tag_len = 6 + PREVIEW_PLACE_BODY_LEN
    prev_body = d[PREVIEW_PLACE_BODY_OFF : PREVIEW_PLACE_BODY_OFF + PREVIEW_PLACE_BODY_LEN]
    if (
        prev_body[PREVIEW_MATRIX_BODY_OFF : PREVIEW_MATRIX_BODY_OFF + len(PREVIEW_SHIPPED_MATRIX)]
        != PREVIEW_SHIPPED_MATRIX
    ):
        raise SystemExit(f"the map preview matrix moved: {prev_body[PREVIEW_MATRIX_BODY_OFF:][:10].hex(' ')}")
    if (
        struct.unpack_from("<H", prev_body, 1)[0] != PREVIEW_DEPTH
        or struct.unpack_from("<H", prev_body, 3)[0] != PREVIEW_CHAR
    ):
        raise SystemExit("the map preview placement is not depth 2 / char 162")
    if prev_body[PREVIEW_NAME_INDEX : PREVIEW_NAME_INDEX + len(PREVIEW_NAME)] != PREVIEW_NAME.encode():
        raise SystemExit(f"the map preview instance name is not at body+{PREVIEW_NAME_INDEX}")
    rt_prev = emit_long_tag(26, preview_patch(prev_body, PREVIEW_SHIPPED_MATRIX_DECODED))
    if rt_prev != d[PREVIEW_PLACE_OFF : PREVIEW_PLACE_OFF + prev_tag_len]:
        raise SystemExit(
            f"the preview patcher is not byte-exact for the shipped matrix:\n  built {rt_prev.hex(' ')}\n  file  {d[PREVIEW_PLACE_OFF:][:prev_tag_len].hex(' ')}"
        )
    info_tags = sprite_children(d, owner)
    used_depths = sorted(
        (struct.unpack_from("<H", d, t.body + 1)[0] for t in info_tags if t.code in (4, 26, 70))
    )
    added_depths = [depth] + [int(c["depth"]) for c in ALL_COMPANION_CONTROL_SPECS]
    if place and (
        len(set(added_depths)) != len(added_depths) or any((d in used_depths for d in added_depths))
    ):
        raise SystemExit(
            f"one of the control depths {added_depths} is already used in sprite {INFO_SPRITE_ID}; existing depths={used_depths}"
        )
    facts["map_place"] = {
        "tag_off": f"0x{MAP_PLACE_OFF:06X}",
        "body_off": f"0x{MAP_PLACE_BODY_OFF:06X}",
        "body_len": MAP_PLACE_BODY_LEN,
        "flags": f"0x{MAP_PLACE_FLAGS:02X}",
        "depth": MAP_PLACE_DEPTH,
        "char": MAP_PLACE_CHAR,
        "matrix_bytes": MAP_MATRIX_BYTES.hex(" "),
        "derived_matrix_bytes": reencode_translation(MAP_MATRIX_BYTES, MAP_PLACE_TX, MAP_PLACE_TY).hex(" "),
        "name": MAP_NAME,
        "name_off": f"0x{MAP_NAME_OFF:06X}",
        "raw": map_tag.hex(" "),
        "roundtrip": "byte-exact",
    }
    mode_matrix = reencode_translation(MAP_MATRIX_BYTES, MODE_PLACE_TX, MODE_PLACE_TY)
    if len(mode_matrix) != len(MAP_MATRIX_BYTES):
        raise SystemExit("the re-encoded mode matrix changed the placement tag length")
    map_rect = drawn_rect_px(MAP_PLACE_TX, MAP_PLACE_TY)
    mode_rect = drawn_rect_px(MODE_PLACE_TX, MODE_PLACE_TY)
    if map_rect != MAP_DRAWN_PX:
        raise SystemExit(f"the map selector draws at {map_rect}, not the measured {MAP_DRAWN_PX}")
    if rects_intersect(mode_rect, map_rect):
        refuse(
            "MODE_PLACE_OVERLAPS_MAP",
            f'a mode selector whose drawn rect is {mode_rect} px would be drawn over the map selector at {map_rect} px - the defect A4 records ("if a frame shows one selector covering another, the asset is repositioned").  Nothing was written.',
        )
    slot_rects = [
        drawn_rect_scaled_px(int(c["tx"]), int(c["ty"]), SLOT_CONTROL_SCALE, int(c["scale_y"]))
        for c in SLOT_CONTROL_SPECS
    ]
    level_rects = [
        drawn_rect_scaled_px(int(c["tx"]), int(c["ty"]), int(c["scale"]), int(c["scale_y"]))
        for c in SLOT_LEVEL_CONTROL_SPECS
    ]
    selector_bottom = max(mode_rect[3], map_rect[3])
    slot_capture_rects = [
        (
            PARTY_PANEL_CAPTURE_X_OFFSET_PX + LEVEL_LABEL_CAPTURE_SCALE * rect[0],
            INFO_PANEL_ROOT_TY_PX * LOBBY_CAPTURE_Y_SCALE + LEVEL_LABEL_CAPTURE_SCALE * rect[1],
            PARTY_PANEL_CAPTURE_X_OFFSET_PX + LEVEL_LABEL_CAPTURE_SCALE * rect[2],
            INFO_PANEL_ROOT_TY_PX * LOBBY_CAPTURE_Y_SCALE + LEVEL_LABEL_CAPTURE_SCALE * rect[3],
        )
        for rect in slot_rects
    ]
    for slot, rect in enumerate(slot_capture_rects):
        row_top, row_bottom = COMPANION_ROW_CAPTURE_BOUNDS_PX[slot]
        header_gear_top = PARTY_GEAR_TOP_CAPTURE_PX[slot]
        if (
            rect[0] < PARTY_KIND_HEADER_LEFT_CAPTURE_PX
            or rect[0] < PARTY_NAME_RIGHT_CAPTURE_PX + 1.0
            or rect[2] > PARTY_READY_LEFT_CAPTURE_PX
            or (rect[1] < row_top)
            or (rect[3] > min(row_bottom, header_gear_top))
        ):
            refuse(
                f"AI{slot + 1}_KIND_CONTROL_OUTSIDE_HEADER_FREE_AREA",
                f"AI{slot + 1} kind control {rect} px must fit the measured header free area x={PARTY_KIND_HEADER_LEFT_CAPTURE_PX:.2f}..{PARTY_READY_LEFT_CAPTURE_PX:.2f}, y={row_top:.2f}..{header_gear_top:.2f} px, clear of name/gear/Ready art. Nothing was written.",
            )
    if rects_intersect(slot_rects[0], slot_rects[1]):
        refuse(
            "SLOT_CONTROLS_OVERLAP",
            f"the companion controls intersect: {slot_rects[0]} and {slot_rects[1]} px. Nothing was written.",
        )
    if slot_rects[0][0] != slot_rects[1][0] or slot_rects[0][2] != slot_rects[1][2]:
        refuse(
            "SLOT_CONTROLS_NOT_IN_SHARED_COLUMN",
            f"the two companion controls do not share one measured panel column: {slot_rects[0]} and {slot_rects[1]} px. Nothing was written.",
        )
    if any((rects_intersect(slot_rects[i], level_rects[j]) for i in range(2) for j in range(2))):
        refuse(
            "KIND_LEVEL_CONTROL_OVERLAP",
            f"a kind control intersects a level control: kind={slot_rects} level={level_rects} px. Nothing was written.",
        )
    if any(
        (
            any((abs(actual - expected) > 0.05 for actual, expected in zip(rect, pin)))
            for rect, pin in zip(level_rects, SLOT_LEVEL_OVERLAY_RECT_PINS_PX)
        )
    ):
        refuse(
            "SLOT_LEVEL_ROW_OVERLAY_DRIFT",
            f"the level selectors no longer overlay the measured companion-row positions: {level_rects} px, expected {SLOT_LEVEL_OVERLAY_RECT_PINS_PX} px. Nothing was written.",
        )
    if any(
        (rects_intersect(level_rects[i], level_rects[j]) for i in range(2) for j in range(i + 1, 2))
    ) or any((rects_intersect(level_rects[i], slot_rects[j]) for i in range(2) for j in range(2))):
        refuse(
            "SLOT_LEVEL_CONTROLS_OVERLAP",
            f"a level control intersects another companion control: kind={slot_rects} level={level_rects} px. Nothing was written.",
        )
    if abs(level_rects[0][0] - level_rects[1][0]) > 0.01 or abs(level_rects[0][2] - level_rects[1][2]) > 0.01:
        refuse(
            "SLOT_LEVEL_ROW_EDGE_DRIFT",
            f"the two row level selectors no longer share their aligned right edge: {level_rects} px. Nothing was written.",
        )
    level_capture_rects = [
        (
            PARTY_PANEL_CAPTURE_X_OFFSET_PX + LEVEL_LABEL_CAPTURE_SCALE * rect[0],
            INFO_PANEL_ROOT_TY_PX * LOBBY_CAPTURE_Y_SCALE + LEVEL_LABEL_CAPTURE_SCALE * rect[1],
            PARTY_PANEL_CAPTURE_X_OFFSET_PX + LEVEL_LABEL_CAPTURE_SCALE * rect[2],
            INFO_PANEL_ROOT_TY_PX * LOBBY_CAPTURE_Y_SCALE + LEVEL_LABEL_CAPTURE_SCALE * rect[3],
        )
        for rect in level_rects
    ]
    for slot, rect in enumerate(level_capture_rects):
        row_top, row_bottom = COMPANION_ROW_CAPTURE_BOUNDS_PX[slot]
        if rect[1] < row_top or rect[3] > row_bottom:
            refuse(
                f"AI{slot + 1}_LEVEL_CONTROL_OUTSIDE_CAPTURE_ROW",
                f"AI{slot + 1} level control spans screen y={rect[1]:.2f}..{rect[3]:.2f}px, outside its measured row y={row_top:.2f}..{row_bottom:.2f}px. Nothing was written.",
            )
        if rect[0] < PARTY_GEAR_RIGHT_CAPTURE_PX or rect[2] > PARTY_READY_LEFT_CAPTURE_PX:
            refuse(
                f"AI{slot + 1}_LEVEL_CONTROL_OVERLAPS_SLOT_ART",
                f"AI{slot + 1} level control x={rect[0]:.2f}..{rect[2]:.2f}px must remain in the clear gap {PARTY_GEAR_RIGHT_CAPTURE_PX:.2f}..{PARTY_READY_LEFT_CAPTURE_PX:.2f}px. Nothing was written.",
            )
    slot_popup_bottoms = [
        int(c["ty"]) / 20.0 + SLOT_POPUP_EXTENT_PX * int(c["scale_y"]) / 65536.0 for c in SLOT_CONTROL_SPECS
    ]
    slot_popup_capture_rects = [
        (
            rect[0],
            rect[1],
            rect[2],
            INFO_PANEL_ROOT_TY_PX * LOBBY_CAPTURE_Y_SCALE + LEVEL_LABEL_CAPTURE_SCALE * bottom,
        )
        for rect, bottom in zip(slot_capture_rects, slot_popup_bottoms)
    ]
    if any(
        (
            rect[0] < 0
            or rect[2] > LOBBY_CAPTURE_WIDTH_PX
            or rect[1] < 0
            or (rect[3] > LOBBY_CAPTURE_HEIGHT_PX)
            for rect in slot_popup_capture_rects
        )
    ):
        refuse(
            "SLOT_POPUP_EXCEEDS_CAPTURE",
            f"kind popup bounds {slot_popup_capture_rects} px exceed the {LOBBY_CAPTURE_WIDTH_PX:.0f}x{LOBBY_CAPTURE_HEIGHT_PX:.0f} capture. Nothing was written.",
        )
    level_popup_bottoms = [
        int(c["ty"]) / 20.0 + LEVEL_POPUP_EXTENT_PX * int(c["scale_y"]) / 65536.0
        for c in SLOT_LEVEL_CONTROL_SPECS
    ]
    popup_bottoms = slot_popup_bottoms + level_popup_bottoms
    level_popup_capture_bottoms = [
        INFO_PANEL_ROOT_TY_PX * LOBBY_CAPTURE_Y_SCALE + LEVEL_LABEL_CAPTURE_SCALE * bottom
        for bottom in level_popup_bottoms
    ]
    if any((bottom > LOBBY_CAPTURE_HEIGHT_PX for bottom in level_popup_capture_bottoms)):
        refuse(
            "LEVEL_POPUP_EXCEEDS_CAPTURE",
            f"level popup bottoms {level_popup_capture_bottoms} px exceed the {LOBBY_CAPTURE_WIDTH_PX:.0f}x{LOBBY_CAPTURE_HEIGHT_PX:.0f} capture. Nothing was written.",
        )
    reflow = preview_reflow()
    if reflow["matrix"] != reflow["pinned"]:
        refuse(
            "PREVIEW_MATRIX_DRIFT",
            f"the re-flowed preview matrix computed from the panel's own anchors is {reflow['matrix']}, but the pinned constants say {reflow['pinned']}: the pins and the geometry have drifted apart.  Nothing was written.",
        )
    preview_rect = preview_drawn_rect_px(reflow["matrix"])
    if abs(preview_rect[1] - selector_bottom) > 0.01:
        refuse(
            "PREVIEW_REFLOW_NOT_AT_THE_CONTROL_ROW",
            f"the re-flowed preview starts at y {preview_rect[1]} px, not at the lower global/map selector drawn-rect bottom {selector_bottom} px.  Nothing was written.",
        )
    if abs(preview_rect[3] - reflow["shipped_rect_px"][3]) > 0.01:
        refuse(
            "PREVIEW_REFLOW_MOVES_THE_PANEL_CONTENT_BOTTOM",
            f"the re-flowed preview ends at y {preview_rect[3]} px, not at the panel's own content bottom {reflow['shipped_rect_px'][3]} px: the reflow may take the row the mode control needs, never the panel's bottom edge.  Nothing was written.",
        )
    if abs((preview_rect[0] + preview_rect[2]) / 2.0 - reflow["centre_px"]) > PREVIEW_MATRIX_CENTRE_TOL_PX:
        refuse(
            "PREVIEW_REFLOW_LEAVES_THE_SELECTOR_COLUMN",
            f"the re-flowed preview is centred at {(preview_rect[0] + preview_rect[2]) / 2.0} px, not on the reserved left preview centre {reflow['centre_px']} px. Nothing was written.",
        )
    if rects_intersect(preview_rect, map_rect):
        refuse(
            "PREVIEW_REFLOW_COVERS_THE_MAP_SELECTOR",
            f"the re-flowed preview at {preview_rect} px would be drawn over the map selector at {map_rect} px.  Nothing was written.",
        )
    if rects_intersect(mode_rect, preview_rect):
        refuse(
            "MODE_PLACE_OVERLAPS_PREVIEW",
            f"the mode selector at {mode_rect} px would be drawn over the panel's own map preview at {preview_rect} px.  Nothing was written.",
        )
    all_slot_rects = slot_rects + level_rects
    for control_number, rect in enumerate(all_slot_rects, start=1):
        if rects_intersect(rect, preview_rect):
            refuse(
                f"SLOT_CONTROL{control_number}_OVERLAPS_PREVIEW",
                f"companion control {control_number} at {rect} px covers the map preview at {preview_rect} px. Nothing was written.",
            )
    new_prev = emit_long_tag(26, preview_patch(prev_body, reflow["matrix"]))
    preview_delta = len(new_prev) - prev_tag_len
    if len(new_prev) != prev_tag_len:
        print(
            f"  note               : the re-flowed preview tag is {len(new_prev)} B, the shipped one {prev_tag_len} B ({preview_delta:+d} B)"
        )
    facts["preview_reflow"] = {
        "why": "the panel's own frame-1 script defines the preview BOX by this placement (DoAction.as:861-864 captures _x/_y/_width/_height; 799-807 re-centres the engine-loaded thumbnail into it); its measured 209 px square stays the same size and remains in the reserved left column below the selector row",
        "placement_tag_off_source": f"0x{PREVIEW_PLACE_OFF:06X}",
        "placement_body_off": f"0x{PREVIEW_PLACE_BODY_OFF:06X}",
        "body_len": PREVIEW_PLACE_BODY_LEN,
        "tag_len": prev_tag_len,
        "char": PREVIEW_CHAR,
        "depth": PREVIEW_DEPTH,
        "name": PREVIEW_NAME,
        "own_bounds_twips": list(PREVIEW_OWN_TWIPS),
        "shipped_matrix_bytes": PREVIEW_SHIPPED_MATRIX.hex(" "),
        "shipped_rect_px": list(reflow["shipped_rect_px"]),
        "new_matrix": {k: reflow["matrix"][k] for k in ("scale_x", "scale_y", "tx", "ty")},
        "new_matrix_bytes": encode_matrix(reflow["matrix"]).hex(" "),
        "new_rect_px": list(preview_rect),
        "anchors": {
            "top_px": "the maximum of the global and native map selector drawn-rect bottoms",
            "bottom_px": "the panel's own content bottom == the SHIPPED preview's bottom",
            "centre_px": "the reserved left-column centre, fixed at its measured native-panel anchor independently of party-row controls",
        },
        "top_px": reflow["top_px"],
        "bottom_px": reflow["bottom_px"],
        "height_px": reflow["height_px"],
        "scale": reflow["scale"],
        "centre_px": reflow["centre_px"],
        "applied": bool(place),
        "delta_bytes": preview_delta if place else 0,
        "patch": "the matrix field only; flags, depth, char and the NUL-terminated instance name are carried byte-for-byte",
    }
    new_place = b""
    new_slot_places: list[bytes] = []
    level_label_tag = level_sprite_tag = b""
    level_label_facts = {}
    kind_row_tags: list[bytes] = []
    kind_row_export_off = -1
    kind_row_export_tag = b""
    kind_row_facts = {}
    if place:
        new_place = patch_place(
            map_tag,
            6,
            depth=depth,
            name=MODE_NAME,
            name_index=MAP_NAME_INDEX,
            name_len=len(MAP_NAME),
            matrix=mode_matrix,
        )
        if len(new_place) != len(map_tag):
            raise SystemExit("the clone changed the tag length")
        for control in ALL_COMPANION_CONTROL_SPECS:
            new_slot_places.append(
                patch_scaled_place(
                    map_tag,
                    depth=int(control["depth"]),
                    name=str(control["name"]),
                    scale=int(control.get("scale", SLOT_CONTROL_SCALE)),
                    tx=int(control["tx"]),
                    ty=int(control["ty"]),
                    scale_y=int(control.get("scale_y", control.get("scale", SLOT_CONTROL_SCALE))),
                    character=int(control.get("character", NATIVE_DROPDOWN_SPRITE_CHAR)),
                )
            )
        level_label_tag, level_sprite_tag, level_label_facts = level_label_clone(d, mv)
        facts["level_label_clone"] = level_label_facts
        kind_row_tags, kind_row_export_off, kind_row_export_tag, kind_row_facts = kind_row_clones(d, mv)
        facts["kind_row_clone"] = kind_row_facts
        facts["mode_place"] = {
            "depth": depth,
            "char": MAP_PLACE_CHAR,
            "name": MODE_NAME,
            "matrix_bytes": mode_matrix.hex(" "),
            "tx": MODE_PLACE_TX,
            "ty": MODE_PLACE_TY,
            "x_px": MODE_PLACE_X_PX,
            "y_px": MODE_PLACE_Y_PX,
            "rect_px": list(mode_rect),
            "map_rect_px": list(map_rect),
            "preview_rect_px": list(preview_rect),
            "rect_intersects_map": False,
            "rect_intersects_preview": False,
            "row_gap_px": PANEL_ROW_GAP_PX,
            "row_gap_anchor": "the global selector is above the native map selector; the two full-size controls occupy consecutive rows",
            "tag_len": len(new_place),
            "used_depths_before": used_depths,
            "children": list(DROP_CHILDREN),
            "raw": new_place.hex(" "),
        }
        facts["slot_places"] = [
            {
                "slot": slot,
                "index": control["index"],
                "name": control["name"],
                "caption": f"AI Companion {slot}",
                "callback": control["callback"],
                "callback_function": control["function"],
                "depth": control["depth"],
                "char": control.get("character", NATIVE_DROPDOWN_SPRITE_CHAR),
                "scale_16_16": SLOT_CONTROL_SCALE,
                "scale_y_16_16": control["scale_y"],
                "matrix": {
                    "scale_x": SLOT_CONTROL_SCALE,
                    "scale_y": control["scale_y"],
                    "tx": control["tx"],
                    "ty": control["ty"],
                },
                "matrix_bytes": encode_matrix(
                    {
                        "scale_x": SLOT_CONTROL_SCALE,
                        "scale_y": control["scale_y"],
                        "rot0": 0,
                        "rot1": 0,
                        "tx": control["tx"],
                        "ty": control["ty"],
                    }
                ).hex(" "),
                "rect_px": list(slot_rects[slot - 1]),
                "capture_rect_px": list(slot_capture_rects[slot - 1]),
                "popup_bottom_px": popup_bottoms[slot - 1],
                "popup_capture_bounds_px": list(slot_popup_capture_rects[slot - 1]),
                "items": ["RANDOM", "CUSTOM", "OPEN"],
                "layout": "native dropdown in this AI row header; AI-only visibility retained",
                "tag_len": len(new_slot_places[slot - 1]),
                "raw": new_slot_places[slot - 1].hex(" "),
            }
            for slot, control in enumerate(SLOT_CONTROL_SPECS, start=1)
        ]
        facts["level_places"] = [
            {
                "slot": slot,
                "index": control["index"],
                "name": control["name"],
                "caption": f"AI Companion {slot} Level",
                "callback": control["callback"],
                "callback_function": control["function"],
                "depth": control["depth"],
                "char": control["character"],
                "scale_16_16": control["scale"],
                "scale_y_16_16": control["scale_y"],
                "scrollbox": True,
                "matrix": {
                    "scale_x": control["scale"],
                    "scale_y": control["scale_y"],
                    "tx": control["tx"],
                    "ty": control["ty"],
                },
                "rect_px": list(level_rects[slot - 1]),
                "capture_rect_px": list(level_capture_rects[slot - 1]),
                "popup_bottom_px": popup_bottoms[len(SLOT_CONTROL_SPECS) + slot - 1],
                "popup_capture_bottom_px": level_popup_capture_bottoms[slot - 1],
                "item_hit_height_capture_px": LEVEL_POPUP_ITEM_HEIGHT_PX
                * control["scale_y"]
                / 65536.0
                * LEVEL_LABEL_CAPTURE_SCALE,
                "items": [f"Level {n}" for n in range(1, 21)],
                "layout": "same-movie overlay on this AI party row native level display",
                "tag_len": len(new_slot_places[len(SLOT_CONTROL_SPECS) + slot - 1]),
                "raw": new_slot_places[len(SLOT_CONTROL_SPECS) + slot - 1].hex(" "),
            }
            for slot, control in enumerate(SLOT_LEVEL_CONTROL_SPECS, start=1)
        ]
    else:
        level_label_tag = level_sprite_tag = b""
        facts["mode_place"] = {
            "omitted": "EDIT A - no PlaceObject2 is inserted",
            "matrix_bytes": mode_matrix.hex(" "),
            "tx": MODE_PLACE_TX,
            "ty": MODE_PLACE_TY,
            "x_px": MODE_PLACE_X_PX,
            "y_px": MODE_PLACE_Y_PX,
            "rect_px": list(mode_rect),
            "map_rect_px": list(map_rect),
            "preview_rect_px": list(preview_rect),
            "rect_intersects_map": False,
            "rect_intersects_preview": False,
            "used_depths_before": used_depths,
            "tag_len": 0,
            "children": list(DROP_CHILDREN),
        }
        facts["slot_places"] = [
            {"omitted": "EDIT A - no PlaceObject2 is inserted", "slot": slot, "name": control["name"]}
            for slot, control in enumerate(SLOT_CONTROL_SPECS, start=1)
        ]
        facts["level_places"] = [
            {"omitted": "EDIT A - no PlaceObject2 is inserted", "slot": slot, "name": control["name"]}
            for slot, control in enumerate(SLOT_LEVEL_CONTROL_SPECS, start=1)
        ]
    stream_tag = next((t for t in mv.tags if t.off == STREAM_TAG_OFF), None)
    if (
        stream_tag is None
        or stream_tag.code != 12
        or stream_tag.body != STREAM_BODY_OFF
        or (stream_tag.len != STREAM_LEN)
    ):
        raise SystemExit(f"the action stream at 0x{STREAM_TAG_OFF:06X} moved")
    stream = d[stream_tag.body : stream_tag.body + stream_tag.len]
    injected = b""
    pool: list[str] = []
    registrations: list[dict] = []
    new_stream = stream
    frame1_identical = True
    start_text_patch = b""
    if script:
        source_pool = read_pool(stream)
        if len(source_pool) != POOL_STRING_COUNT:
            raise SystemExit(f"the constant pool has {len(source_pool)} strings, not {POOL_STRING_COUNT}")
        prepared_stream, pool = append_pool_name(stream, KIND_ROW_SYMBOL)
        for c in NEEDED_CONSTS:
            if c not in pool:
                raise SystemExit(f"the constant pool has no {c!r}: the movie changed")
        controls = [{"name": MODE_NAME, "callback": callback, "function": REG_CALLBACK}]
        controls.extend((dict(c) for c in ALL_COMPANION_CONTROL_SPECS))
        for control in controls:
            for field in ("callback", "function"):
                name = str(control[field])
                if name in pool:
                    raise SystemExit(
                        f"the {field} name {name!r} is ALREADY in the pool (index {pool.index(name)}); refusing an ambiguous registration"
                    )
        new_stream, registrations = inject_registration(prepared_stream, pool, controls)
        injected = registration_block(pool, controls)
        new_stream, presentation_refreshes = inject_presentation_refresh(new_stream)
        setter_hits = find_function_actions(new_stream, ("Receive_SetStartButtonText",))
        if len(setter_hits) != 1:
            raise SystemExit("the main-timeline Start text setter is absent or ambiguous")
        start_text_patch = start_button_text_override()
        new_stream = inject_at_code_start(new_stream, setter_hits[0], start_text_patch)
        editable_functions = (*PRESENTATION_REFRESH_RECEIVERS, "Receive_SetStartButtonText")
        new_pool_end = 3 + struct.unpack_from("<H", new_stream, 1)[0]
        normalized_new_stream = enc_constant_pool(source_pool) + new_stream[new_pool_end:]
        frame1_identical = strip_named_functions(stream, editable_functions) == strip_named_functions(
            normalized_new_stream, editable_functions
        )
        if not frame1_identical:
            raise SystemExit(
                "the injection changed the stream outside the edited receiver bodies or appended kind-row pool name"
            )
        facts["registration"] = {
            "where": "populate receiver heads for registration; reachable function ends after native population/programmatic selection; Start setter head for projection and labels",
            "receivers": [r["receiver"] for r in registrations],
            "injected_per_receiver": len(injected),
            "injected_total": len(new_stream) - len(stream),
            "registration_bytes_per_receiver": len(injected),
            "initial_projection": "the existing Start setter refreshes after native population and after the native programmatic selected item is applied",
            "selection_projection": "the global and both per-slot kind callbacks refresh the setter after native selection updates their boxes; Receive_SetDropDownSelection also refreshes after programmatic SelectItem, which has no callback",
            "post_native_refresh_bytes": len(global_mode_callback_body()),
            "post_native_refreshes": presentation_refreshes,
            "start_text_override_bytes": len(start_text_patch),
            "start_text_override_hex": start_text_patch.hex(" "),
            "start_text_override": "guarded global selector read; VANILLA=Start Searching; SOLO/AI=Start; caption or absent control falls through to native text",
            "block_sha256": sha256(injected),
            "block_hex": injected.hex(" "),
            "guard": "g_dropDownBoxes.length < 2 then push global index 1, kind indices 2/3, and level indices 4/5",
            "guard_var": "g_dropDownBoxes.length",
            "controls": [
                {
                    "name": c["name"],
                    "callback": c["callback"],
                    "function": c["function"],
                    "clip": f"last_stand_info_mc.{c['name']}",
                    "label": f"last_stand_info_mc.{c['name']}.label_txt",
                }
                for c in controls
            ],
            "row_symbol": ROW_SYMBOL,
            "kind_row_symbol": KIND_ROW_SYMBOL,
            "flags": "NO_FLAG + FLAG_HIDE_UP_WHEN_OVER; level controls also use the native GenericDropDownBox.FLAG_HAS_SCROLLBOX member (literal member name)",
            "frame1_stream_unchanged": frame1_identical,
            "frame1_top_level_identical": frame1_identical,
            "engine_call": "Receive_PopulateDropDownList (the method name the populate wrapper at 0x00462AE4 pushes, VA 0x01092B78) / ...WithImage",
            "why_not_adddropdownbox": "AddDropDownBox hard-wires OnSelectDropDownItem, which the engine parses as a MAP index; controls use only their own movie callbacks and Start reads the explicit slot indices",
            "per_receiver": registrations,
        }
    else:
        for c in NEEDED_CONSTS:
            if d.find(c.encode() + b"\x00") < 0:
                raise SystemExit(f"the movie has no {c!r}: the source changed")
        facts["registration"] = {
            "omitted": "EDIT B - the guarded registration",
            "receivers": [],
            "injected_per_receiver": 0,
            "injected_total": 0,
            "frame1_stream_unchanged": True,
            "frame1_top_level_identical": True,
        }
    if script:
        if new_stream[-1] != 0:
            raise SystemExit("the injected stream does not end with an End action")
        if new_stream[:-1].endswith(b"\x00"):
            raise SystemExit("the injected stream ends with two 0x00 bytes: the End is ambiguous")
        ends = sum((1 for a in iter_actions(new_stream) if a["op"] == 0))
        if ends != 1:
            raise SystemExit(f"the injected stream carries {ends} End actions, not exactly one")
        if injected not in new_stream:
            raise SystemExit("the registration block is not in the emitted stream")
        projection_patch = global_mode_presentation_projection()
        if start_text_patch[: len(projection_patch)] != projection_patch:
            raise SystemExit("the Start setter does not begin with the visibility projection")
        if new_stream.find(start_text_patch) < 0:
            raise SystemExit("the Start text override is not in the emitted stream")
    if verbose:
        print(f"  panel sprite       : id={INFO_SPRITE_ID} @0x{INFO_SPRITE_TAG_OFF:06X} depths={used_depths}")
        print(
            f"  map box            : char={MAP_PLACE_CHAR} depth={MAP_PLACE_DEPTH} name={MAP_NAME!r} rect={map_rect} px"
        )
        if place:
            print(
                f"  global mode box    : char={MAP_PLACE_CHAR} depth={depth} name={MODE_NAME!r} tx={MODE_PLACE_TX} ty={MODE_PLACE_TY} rect={mode_rect} px tag={len(new_place)}B  (above the native map selector, with the measured {PANEL_ROW_GAP_PX} px gap)"
            )
            for slot, control in enumerate(SLOT_CONTROL_SPECS, start=1):
                print(
                    f"  companion {slot}    : index={control['index']} AI Companion {slot} {control['name']!r} callback={control['callback']!r} x/y scale={SLOT_CONTROL_SCALE}/{control['scale_y']}/65536 capture_rect={slot_capture_rects[slot - 1]} px popup_capture={slot_popup_capture_rects[slot - 1]} px"
                )
            for slot, control in enumerate(SLOT_LEVEL_CONTROL_SPECS, start=1):
                print(
                    f"  level {slot}        : index={control['index']} AI Companion {slot} Level {control['name']!r} callback={control['callback']!r} x/y scale={control['scale']}/{control['scale_y']} rect={level_capture_rects[slot - 1]} capture px popup_bottom={level_popup_capture_bottoms[slot - 1]:.2f} capture px"
                )
            print(
                f"  level label        : 44 px font -> {level_label_facts['rendered_font_em_px_at_measured_capture_scale']:.2f} px projected em; native font/style retained"
            )
            print(
                f"  map preview        : re-flowed to {preview_rect} px (top = the lower selector bottom, bottom = the panel's own content bottom {PANEL_CONTENT_BOTTOM_PX} px, centred in the left preview column {reflow['centre_px']} px)"
            )
        else:
            print("  mode and companion boxes: OMITTED (EDIT A): no PlaceObject2, no registered boxes")
            print("  map preview        : OMITTED (EDIT C): the shipped box, byte-for-byte")
        print(
            f"  action stream      : 0x{STREAM_TAG_OFF:06X} len={len(stream)} pool={(len(pool) if script else 'n/a')}"
        )
        if script:
            print(
                f"  registration       : {len(injected)} B injected at the head of {len(registrations)} populate receiver(s): {', '.join((r['receiver'] for r in registrations))}"
            )
            print(
                "  frame 1            : the main-timeline stream runs NOTHING of ours (shipped code byte-for-byte)"
            )
        else:
            print("  registration       : OMITTED (EDIT B): the shipped stream, End included")
    out = bytearray(d[: mv.first_tag])
    derived_preview_off = None
    for t in mv.tags:
        if t.code == 56 and t.off == kind_row_export_off:
            if place:
                out += b"".join(kind_row_tags)
            out += kind_row_export_tag
            continue
        if t.code == 39 and t.off == INFO_SPRITE_TAG_OFF:
            if not place:
                out += t.raw
                continue
            out += level_label_tag + level_sprite_tag
            b = d[t.body : t.body + t.len]
            map_rel = MAP_PLACE_OFF - t.body
            rel = MAP_PLACE_OFF + 6 + MAP_PLACE_BODY_LEN - t.body
            prev_rel = PREVIEW_PLACE_OFF - t.body
            if not 0 <= prev_rel < map_rel < rel:
                raise SystemExit(
                    f"the preview placement is not before the map placement in sprite {INFO_SPRITE_ID}: preview {prev_rel}, insertion {rel}"
                )
            nb = (
                b[:prev_rel]
                + new_prev
                + b[prev_rel + prev_tag_len : map_rel]
                + new_map
                + new_place
                + b"".join(new_slot_places)
                + b[rel:]
            )
            if (
                struct.unpack_from("<H", nb, 0)[0] != INFO_SPRITE_ID
                or struct.unpack_from("<H", nb, 2)[0] != struct.unpack_from("<H", b, 2)[0]
            ):
                raise SystemExit("the panel sprite header changed")
            panel_tag = emit_long_tag(39, nb)
            derived_preview_off = len(out) + len(panel_tag) - len(nb) + prev_rel
            out += panel_tag
            continue
        if t.code == 12 and t.off == STREAM_TAG_OFF:
            out += emit_long_tag(12, new_stream) if script else t.raw
            continue
        if t.code == 0:
            out += t.raw
            break
        out += t.raw
    kind_row_export_delta = 0
    if place:
        source_kind_row_export = next((t for t in mv.tags if t.off == kind_row_export_off))
        kind_row_export_delta = len(kind_row_export_tag) - len(source_kind_row_export.raw)
    kept = (
        (len(new_place) + sum((len(p) for p in new_slot_places)) if place else 0)
        + (preview_delta if place else 0)
        + (len(level_label_tag) + len(level_sprite_tag) + sum(map(len, kind_row_tags)) if place else 0)
        + kind_row_export_delta
        + (len(new_stream) - len(stream) if script else 0)
    )
    if len(out) - len(d) != kept:
        raise SystemExit(f"the derived movie moved by {len(out) - len(d)} B, not the kept edits' {kept} B")
    struct.pack_into("<I", out, 4, len(out))
    if derived_preview_off is None:
        derived_preview_off = PREVIEW_PLACE_OFF + (len(new_stream) - len(stream) if script else 0)
    facts["preview_reflow"]["placement_tag_off_derived"] = f"0x{derived_preview_off:06X}"
    facts["output"] = {
        "size": len(out),
        "delta": len(out) - len(d),
        "file_length": struct.unpack_from("<I", out, 4)[0],
    }
    return (bytes(out), facts)


def strip_named_functions(stream: bytes, names) -> bytes:
    out = bytearray()
    pos = 0
    for a in iter_actions(stream):
        if a["op"] in ACTION_FUNCS and a.get("name") in set(names):
            out += stream[pos : a["off"]]
            pos = a["nxt"]
    out += stream[pos:]
    return bytes(out)


def sha256(b: bytes) -> str:
    return hashlib.sha256(b).hexdigest().upper()
