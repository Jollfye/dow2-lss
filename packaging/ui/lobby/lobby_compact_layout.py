"""Bound compact-scroll operations; game-derived closure is an explicit input."""

from __future__ import annotations

from fractions import Fraction as F
import hashlib
import struct
import sys

from ui.codec import gfx_codec as g
from .lobby_base_layout import (
    enc_push as _push_action, number as _number_payload, read_pool as _read_pool,
)


PAYLOAD_SHA256 = "C6B13D9B47D6A1C053275DFA3B933AFD27178802E6B4C99398B5A55B3FCBBA8D"


BOUND_BASE_SHA256 = "E31271D8D160ACC8682B84BE40A719C6A2C83C9EFF8585D1995B23DD28EB57D0"


BOUND_ROOT_SHA256 = "77FFAB324E885277B58D1D22EFD22A875654886BB51F84B2221B4876A4BFFC90"


BOUND_NORMALIZED_SHA256 = (
    "C05C2C4EBDAC9D55D16F4AB71F8EA195068E26AD1D5306BA81EC522FC3BB4E15"
)


PANEL_SHA = "1D27F02BDE0346F5ADC32FE0A13B59C3D956D30FB5DA264EAF011F2521D43AD4"


RECEIVERS = {
    "Receive_PopulateDropDownListWithImage": "708C30AD14DC3E671AECA3DD4B7F9C90ADABDBA87722AD97967A3689D1DCA04C",
    "Receive_PopulateDropDownList": "E74AC89297E405BB6F069DC17E5AFAC6C486F2978564E7D7A3A2190B3BCF826F",
}


CLONE_ID = 1082


DELTA = 3457


HIT_SCALE = 18683


HIT_X = 216


MASK_SCALE = 6373


ARROW_LEFT = 2523


CLEARANCE = 80


ROW_RIGHT_LIMIT = ARROW_LEFT - CLEARANCE


CAPTION_RECT = (-40, 2314, -40, 576)


CALLBACK_SHA256 = {
    1: "BD1DDC0F8F439696300713A553A77E1ED1F41865DC574DCC04B6A5CE257A9B1A",
    2: "F179AA4B1515BEB62D356A1EA54C9938BF8B58C689E81202DD3B1FE72BCC2564",
}


def sha(data):
    return hashlib.sha256(data).hexdigest().upper()


def need(ok, why):
    if not ok:
        raise SystemExit(why)


def literal(value):
    payload = b"\x00" + value.encode("ascii") + b"\x00"
    return b"\x96" + struct.pack("<H", len(payload)) + payload


def number(value):
    return _push_action([_number_payload(value)])


def parse_actions(g, data):
    actions = g.iter_actions(data)
    need(
        bool(actions) and actions[-1]["nxt"] == len(data), "ACTION_STREAM_NOT_CONSUMED"
    )
    bounds = {a["off"] for a in actions} | {len(data)}
    for a in actions:
        if a["op"] in (0x99, 0x9D):
            dest = a["nxt"] + struct.unpack_from("<h", data, a["payload"])[0]
            need(dest in bounds, "BRANCH_TARGET_NOT_ACTION_BOUNDARY")
    return actions, bounds


def unique_root(g, movie_bytes):
    movie = g.Movie(movie_bytes)
    roots = [
        t
        for t in movie.tags
        if t.code == 12 and b"SelAi1LevelCB" in movie_bytes[t.body : t.body + t.len]
    ]
    need(len(roots) == 1, "ROOT_IDENTITY")
    return movie, roots[0]


def cp_factory(pool):
    def cp(name):
        need(pool.count(name) == 1, "CONSTANT_POOL_NAME_" + name)
        n = pool.index(name)
        payload = b"\x08" + bytes([n]) if n < 256 else b"\x09" + struct.pack("<H", n)
        return b"\x96" + struct.pack("<H", len(payload)) + payload

    return cp


def constructor_suffix(cp, slot):
    dropdown = "ai%dlev_dropdown" % slot
    symbol = "lss_options_scroll_item" if slot == 1 else "list_item2_random_level"
    label = (
        cp("last_stand_info_mc")
        + b"\x1c"
        + cp(dropdown)
        + b"\x4e"
        + cp("label_txt")
        + b"\x4e"
    )
    clip = cp("last_stand_info_mc") + b"\x1c" + cp(dropdown) + b"\x4e"
    return literal(symbol), label, clip, number(6) + cp("GenericDropDownBox") + b"\x40"


def rect(g, body, offset=2):
    bits = g.BitReader(body, offset)
    n = bits.u(5)
    values = tuple(bits.s(n) for _ in range(4))
    bits.align()
    return values, bits.byte


def tag_of(movie, data, code, char_id):
    hits = [
        t
        for t in movie.tags
        if t.code == code
        and t.len >= 2
        and struct.unpack_from("<H", data, t.body)[0] == char_id
    ]
    need(len(hits) == 1, "TAG_ID_" + str(char_id))
    return hits[0]


def raw_tag(g, original, body):
    if original.body - original.off == 6:
        return g.emit_long_tag(original.code, body)
    return g.make_tag(original.code, body)


def place_body(g, movie, data, child, expected_char, expected_matrix, updates):
    need(child.code == 26, "PLACE2_REQUIRED")
    q = g.decode_place(movie, child)
    need(
        q["char"] == expected_char and q["matrix"] == expected_matrix,
        "PLACEMENT_PREIMAGE",
    )
    body = data[child.body : child.body + child.len]
    need(body[0] & 0x02 and body[0] & 0x04, "PLACEMENT_CHAR_AND_MATRIX")
    matrix, used = g.decode_matrix(body, 5)
    new_matrix = dict(matrix)
    new_matrix.update(updates)
    return raw_tag(
        g, child, body[:5] + g.encode_matrix(new_matrix) + body[5 + used :]
    ), new_matrix


def rewrite_sprite(g, sprite, data, edits, new_id=None):
    children = g.sprite_children(data, sprite)
    need(set(edits) <= {c.off for c in children}, "SPRITE_EDIT_OFFSETS")
    prefix = bytearray(data[sprite.body : sprite.body + 4])
    if new_id is not None:
        struct.pack_into("<H", prefix, 0, new_id)
    return raw_tag(
        g, sprite, bytes(prefix) + b"".join(edits.get(c.off, c.raw) for c in children)
    )


def only_place(g, movie, data, sprite, name=None, char=None):
    found = []
    for child in g.sprite_children(data, sprite):
        if child.code != 26:
            continue
        q = g.decode_place(movie, child)
        if (name is None or q.get("name") == name) and (
            char is None or q.get("char") == char
        ):
            found.append((child, q))
    need(len(found) == 1, "CHILD_ID_" + str(name) + "_" + str(char))
    return found[0]


def frame_guard(builder, slot):
    selector = builder._as_member(builder._as_global("g_dropDownBoxes"), 4 + slot)
    frame = builder._as_member(selector, "m_frame")
    test = (
        builder._as_member(frame, "Update")
        + bytes([0x44])
        + builder.enc_push([builder.literal("function")])
        + bytes([0x49])
    )
    return builder._as_if_true(
        test, builder._as_call_method(frame, "Update") + bytes([0x17])
    )


def padding(length):
    need(length >= 6, "PADDING_LENGTH")
    payload = b"\x00" + b"p" * (length - 6) + b"\x00"
    return b"\x96" + struct.pack("<H", len(payload)) + payload + b"\x17"


def check_both_abi(g, lib, body, pool, corrected):
    """Exact, bounded constructor expression checks, not a general AVM1 VM."""
    actions, _ = lib.parse_actions(g, body)
    cp = lib.cp_factory(pool)
    getclass = cp("GenericDropDownBox") + b"\x1c"
    has = getclass + cp("FLAG_HAS_SCROLLBOX") + b"\x4e"
    old_flag2 = (
        getclass
        + cp("NO_FLAG")
        + b"\x4e"
        + getclass
        + cp("FLAG_HIDE_UP_WHEN_OVER")
        + b"\x4e\x47"
        + has
        + b"\x47"
    )
    null = b"\x96\x01\x00\x02"
    out = {}
    for slot in (1, 2):
        name = "SelAi%dLevelCB" % slot
        functions = [a for a in actions if a.get("name") == name]
        need(len(functions) == 1, "CALLBACK_ACTION_AI" + str(slot))
        definition = body[functions[0]["off"] : functions[0]["nxt"]]
        need(
            len(definition) == 73 and lib.sha(definition) == lib.CALLBACK_SHA256[slot],
            "CALLBACK_IDENTITY_AI" + str(slot),
        )
        operand = lib.literal(name) + b"\x1c" if slot == 1 or corrected else b""
        default_row, label, clip, call = lib.constructor_suffix(cp, slot)
        row = (
            lib.literal("lss_options_scroll_item")
            if slot == 1 or corrected
            else default_row
        )
        flag = has if slot == 1 or corrected else old_flag2
        sequence = flag + null + definition + operand + row + label + clip + call
        need(body.count(sequence) == 1, "CONSTRUCTOR_EXPRESSION_AI" + str(slot))
        need(
            len(functions) == 1
            and body[functions[0]["off"] : functions[0]["nxt"]] == definition
            and body[
                functions[0]["nxt"] : functions[0]["nxt"] + len(operand) + len(row)
            ]
            == operand + row,
            "CALLBACK_ACTION_AI" + str(slot),
        )
        # flag/null/row/label/clip contribute five; a named definition adds
        # zero, explicit literal/GetVariable adds one. Generic declares six.
        count = 5 + (1 if slot == 1 or corrected else 0)
        need(count == (6 if slot == 1 or corrected else 5), "ABI_COUNT_AI" + str(slot))
        out["AI" + str(slot)] = {
            "preCallValues": count,
            "declaredArguments": 6,
            "definitionOffset": functions[0]["off"],
            "insertBoundary": functions[0]["nxt"],
            "flagMember": "FLAG_HAS_SCROLLBOX" if slot == 1 or corrected else "legacy",
            "rowSymbol": "lss_options_scroll_item" if slot == 1 or corrected else "list_item2_random_level",
        }
    return out


def projector_style_guard(g, builder, projection):
    """Bound the existing row styling sequence; no runtime rendering is inferred."""
    need(builder.CAPTION_WIDTH == F(2354, 20), "PROJECTOR_ROW_WIDTH_CONSTANT")
    funcs = g.find_function_actions(
        projection, ("LssStyleCompanionLevelButton", "LssStyleCompanionLevelItems")
    )
    need(
        len(funcs) == 2
        and {x["name"] for x in funcs}
        == {"LssStyleCompanionLevelButton", "LssStyleCompanionLevelItems"},
        "STYLE_HELPER_IDENTITIES",
    )
    byname = {x["name"]: projection[x["code_off"] : x["nxt"]] for x in funcs}
    button_body = byname["LssStyleCompanionLevelButton"]
    button = builder.enc_push([builder.reg(1)])
    for state in ("", "up", "over", "down", "toggled_on", "disabled"):
        clip = builder._as_member(button, state) if state else button
        caption = builder._as_member(clip, "caption")
        ops = builder._as_set_member(
            caption, "_xscale", builder.enc_push([builder.number(100)])
        )
        ops += builder._as_set_member(
            caption, "_width", builder.enc_push([builder.reg(3)])
        )
        for field, value in (("_height", 44), ("_yscale", 100), ("_y", 3)):
            ops += builder._as_set_member(
                caption, field, builder.enc_push([builder.number(value)])
            )
        ops += builder._as_set_member(
            caption, "_xscale", builder.enc_push([builder.reg(2)])
        )
        fmt = builder._as_call_method(caption, "getTextFormat")
        for field, value in (("size", 1600), ("letterSpacing", 100)):
            fmt += (
                bytes([0x4C])
                + builder.enc_push(
                    [builder.literal(field), builder.number(value), builder.number(70)]
                )
                + bytes([0x0D, 0x4F])
            )
        fmt += (
            bytes([0x4C])
            + builder.enc_push([builder.literal("align"), builder.literal("left")])
            + bytes([0x4F])
        )
        ops += builder._as_call_method(caption, "setTextFormat", (fmt,)) + bytes([0x17])
        present = caption + builder.enc_push([b"\x03"]) + bytes([0x49, 0x12])
        guard = builder._as_if_true(present, ops)
        need(
            builder._as_companion_level_caption(
                caption,
                builder.enc_push([builder.reg(2)]),
                builder.enc_push([builder.reg(3)]),
            )
            == guard
            and button_body.count(guard) == 1,
            "ROW_STYLE_ORDER_" + (state or "direct"),
        )
    native_origin = builder.enc_push([builder.reg(4), builder.number(1)]) + bytes(
        [0x49]
    )
    restore_origin = builder.enc_push([builder.reg(4), builder.number(2)]) + bytes(
        [0x49]
    )
    need(
        button_body.count(native_origin) == 2
        and button_body.count(restore_origin) == 2,
        "ROW_ORIGIN_BRANCHES",
    )
    box = builder.enc_push([builder.reg(1)])
    counter = builder.enc_push([builder.reg(2)])
    item = builder._as_call_method(
        builder._as_member(box, "m_listBox"), "GetItem", (counter,)
    )
    item_clip = builder._as_call_method(
        builder._as_member(item, "btn"), "GetButtonMovieClip"
    )
    call = builder.call_function_actions(
        "LssStyleCompanionLevelButton",
        (
            item_clip,
            builder.enc_push([builder.number(100)]),
            builder.enc_push(
                [
                    builder.number(builder.CAPTION_WIDTH.numerator),
                    builder.number(builder.CAPTION_WIDTH.denominator),
                ]
            )
            + bytes([0x0D]),
            builder.enc_push([builder.number(0)]),
        ),
    ) + bytes([0x17])
    condition = (
        counter + builder._as_call_method(box, "GetItemCount") + bytes([0x48, 0x12])
    )
    need(
        byname["LssStyleCompanionLevelItems"].count(call) == 1
        and byname["LssStyleCompanionLevelItems"].count(condition) == 1,
        "ROW_STYLE_LOOP_AND_ARGUMENTS",
    )
    return {
        "captionStatesPresent": ["up", "over", "toggled_on"],
        "captionStatesAbsent": ["direct", "down", "disabled"],
        "originAction": 0,
        "assignmentsInOrder": [
            "xscale=100",
            "width=117.7",
            "height=44",
            "yscale=100",
            "y=3",
            "xscale=100",
            "TextFormat(size=1600/70, letterSpacing=100/70, align=left)",
        ],
        "staticCaptionXTwips": 425,
        "staticCaptionFieldWidthTwips": 2354,
        "xNote": "formatter performs no X write for originAction 0",
        "runtimeLimit": "effective final TextField width/height, filters, row bounds and glyph clipping require GFx observation",
    }


def projection_delta(g, lib, builder, stream):
    original = builder.companion_level_layout_projection()
    style_model = projector_style_guard(g, builder, original)
    need(
        all(original.count(builder._as_companion_level_style_enabled(slot)) == 2
            for slot in (0, 1)),
        "PROJECTOR_PREDICATES",
    )
    before = original
    need(stream.count(before) == 1, "PROJECTOR_PINNED_PREIMAGE")
    after = original
    guards = [frame_guard(builder, slot) for slot in (0, 1)]
    for block in guards:
        need(after.count(block) == 1, "FRAME_GUARD_PREIMAGE")
        after = after.replace(block, padding(len(block)), 1)
    need(len(before) == len(after), "PROJECTOR_SIZE")
    need(
        projector_style_guard(g, builder, after) == style_model,
        "PROJECTOR_STYLE_UNCHANGED",
    )
    old_setter = g.find_function_actions(stream, ("Receive_SetStartButtonText",))
    need(len(old_setter) == 1, "SETTER_IDENTITY")
    setter = old_setter[0]
    body = stream[setter["code_off"] : setter["nxt"]]
    actions, bounds = lib.parse_actions(g, body)
    spans = []
    for block in guards:
        need(body.count(block) == 1, "SETTER_FRAME_GUARD")
        start = body.index(block)
        end = start + len(block)
        need(start in bounds and end in bounds, "FRAME_GUARD_BOUNDARIES")
        spans.append((start, end))
    for action in actions:
        if action["op"] not in (0x99, 0x9D):
            continue
        dest = action["nxt"] + struct.unpack_from("<h", body, action["payload"])[0]
        for start, end in spans:
            if start <= action["off"] < end:
                need(dest == end, "FRAME_GUARD_INTERNAL_BRANCH")
            else:
                need(not start < dest < end, "BRANCH_ENTERS_FRAME_GUARD")
    changed = stream.replace(before, after, 1)
    newsetter = g.find_function_actions(changed, ("Receive_SetStartButtonText",))[0]
    newbody = changed[newsetter["code_off"] : newsetter["nxt"]]
    newactions, _ = lib.parse_actions(g, newbody)
    before_branches = [
        (a["off"], body[a["off"] : a["nxt"]])
        for a in actions
        if a["op"] in (0x99, 0x9D) and not any(s <= a["off"] < e for s, e in spans)
    ]
    after_branches = [
        (a["off"], newbody[a["off"] : a["nxt"]])
        for a in newactions
        if a["op"] in (0x99, 0x9D)
    ]
    need(before_branches == after_branches, "PROJECTOR_BRANCHES_UNCHANGED")
    need(
        changed.count(after) == 1 and changed.replace(after, before, 1) == stream,
        "PROJECTOR_EXACT_INVERSE",
    )
    return changed, before, after, style_model


def shape1047(g, movie, data):
    tag = tag_of(movie, data, 22, 1047)
    body = data[tag.body : tag.body + tag.len]
    bounds, _ = rect(g, body)
    need(bounds == (462, 6897, -2304, 5414), "SCROLL_BACKGROUND_BOUNDS")
    reference = {
        1021: dict(scale_x=88475080, scale_y=1310720, rot0=0, rot1=0, tx=462, ty=4374),
        1020: dict(scale_x=1310720, scale_y=1310720, rot0=0, rot1=0, tx=5857, ty=4373),
        1018: dict(
            scale_x=88470816, scale_y=109407680, rot0=0, rot1=0, tx=462, ty=-2304
        ),
        1017: dict(
            scale_x=1310720, scale_y=109424384, rot0=0, rot1=0, tx=5857, ty=-2304
        ),
    }
    fills = []
    for bitmap in (1021, 1020, 1018, 1017):
        marker = b"\x43" + struct.pack("<H", bitmap)
        need(body.count(marker) == 1, "BACKGROUND_BITMAP_" + str(bitmap))
        at = body.index(marker)
        matrix, _ = g.decode_matrix(body, at + 3)
        need(matrix == reference[bitmap], "BACKGROUND_MATRIX_" + str(bitmap))
        if bitmap in (1021, 1018):
            matrix["scale_x"] = (matrix["scale_x"] * 1943 + 2700) // 5400
        else:
            matrix["tx"] -= DELTA
        fills.append(marker + g.encode_matrix(matrix))
    # Four native bitmap bands: shrink only the middle; translate the complete
    # right cap with both corner and edge fills unchanged in size.
    rectangles = [
        (462, 2405, 4374, 5414),
        (2400, 3440, 4373, 5413),
        (462, 2405, -2304, 4374),
        (2400, 3440, -2304, 4375),
    ]
    writer = g.BitWriter()
    writer.u(3, 4)
    writer.u(0, 4)
    for style, (x0, x1, y0, y1) in enumerate(rectangles, 1):
        writer.u(0, 1)
        writer.u(5, 5)
        n = max(1, abs(x0).bit_length() + 1, abs(y0).bit_length() + 1)
        writer.u(n, 5)
        writer.s(x0, n)
        writer.s(y0, n)
        writer.u(style, 3)
        for dx, dy in ((x1 - x0, 0), (0, y1 - y0), (x0 - x1, 0), (0, y0 - y1)):
            value = dx or dy
            nedge = max(2, abs(value).bit_length() + 1)
            need(nedge <= 17, "BACKGROUND_EDGE_BITS")
            writer.u(1, 1)
            writer.u(1, 1)
            writer.u(nedge - 2, 4)
            writer.u(0, 1)
            writer.u(1 if dy else 0, 1)
            writer.s(value, nedge)
    writer.u(0, 1)
    writer.u(0, 5)
    changed = (
        struct.pack("<H", 1047)
        + g.encode_rect(462, 3440, -2304, 5414)
        + bytes([4])
        + b"".join(fills)
        + b"\x00"
        + writer.bytes()
    )
    return tag, raw_tag(g, tag, changed)


def popup_changes(g, movie, data):
    panel_bg = tag_of(movie, data, 22, 1049)
    bgrect, _ = rect(g, data[panel_bg.body : panel_bg.body + panel_bg.len])
    need(bgrect == (-570, 470, -2304, 5413), "LEFT_CAP_PREIMAGE")
    need(6897 - DELTA == 3440 and 3440 - (-570) == 4010, "POPUP_WIDTH_GEOMETRY")
    for code, cid, expected in (
        (22, 1051, (6019, 6499, 233, 7170)),
        (2, 1055, (-560, 0, -560, 0)),
        (2, 1056, (-560, 0, 0, 560)),
        (2, 1057, (-560, 0, 0, 560)),
        (2, 1059, (-560, 0, 0, 560)),
        (2, 1074, (-2, 27258, 0, 15601)),
        (2, 1076, (0, 5460, 0, 5120)),
    ):
        shape = tag_of(movie, data, code, cid)
        bounds, _ = rect(g, data[shape.body : shape.body + shape.len])
        need(bounds == expected, "SCROLL_COMPONENT_RECT_" + str(cid))
    need(
        6540 - DELTA - 560 == 2523
        and 6540 - DELTA == 3083
        and 6440 - DELTA == 2983
        and 6060 - DELTA == 2603,
        "SCROLL_RAIL_TRANSLATION",
    )
    mask_left = -208 + F(-2 * MASK_SCALE, 65536)
    mask_right = -208 + F(27258 * MASK_SCALE, 65536)
    hit_left = -481 + HIT_X + F(200 * HIT_SCALE, 65536)
    hit_right = -481 + HIT_X + F(9499 * HIT_SCALE, 65536)
    need(
        abs(mask_left - hit_left) < 1
        and hit_right <= ROW_RIGHT_LIMIT
        and mask_right <= ROW_RIGHT_LIMIT
        and ROW_RIGHT_LIMIT + CLEARANCE == ARROW_LEFT,
        "SCROLL_MASK_HIT_RAIL_CLEARANCE",
    )
    sb = tag_of(movie, data, 39, 1078)
    specs = [
        (
            "scroll_bar",
            1053,
            dict(scale_x=54613, scale_y=30178, rot0=0, rot1=0, tx=6060, ty=708),
            {"tx": 2603},
        ),
        (
            "btn_down",
            1058,
            dict(scale_x=65536, scale_y=65536, rot0=0, rot1=0, tx=6540, ty=7217),
            {"tx": 3083},
        ),
        (
            "btn_up",
            1060,
            dict(scale_x=65536, scale_y=65536, rot0=0, rot1=0, tx=6540, ty=234),
            {"tx": 3083},
        ),
        (
            "btn_thumb",
            1073,
            dict(scale_x=65536, scale_y=65536, rot0=0, rot1=0, tx=6440, ty=708),
            {"tx": 2983},
        ),
        (
            "content_mask",
            1075,
            dict(scale_x=15004, scale_y=29432, rot0=0, rot1=0, tx=-208, ty=234),
            {"scale_x": MASK_SCALE},
        ),
        (
            "mouse_wheel_mask",
            1077,
            dict(scale_x=80424, scale_y=89671, rot0=0, rot1=0, tx=-206, ty=234),
            {"scale_x": 38930},
        ),
        (
            None,
            1051,
            dict(scale_x=65536, scale_y=65536, rot0=0, rot1=0, tx=0, ty=0),
            {"tx": -3457},
        ),
    ]
    edits = {}
    for name, cid, original, change in specs:
        child, _ = only_place(g, movie, data, sb, name, cid)
        edits[child.off], _ = place_body(g, movie, data, child, cid, original, change)
    _, q = only_place(g, movie, data, sb, "content", 1054)
    need(
        q["matrix"]
        == dict(scale_x=65536, scale_y=65536, rot0=0, rot1=0, tx=-481, ty=18),
        "SCROLL_CONTENT_ORIGIN",
    )
    out = {sb.off: rewrite_sprite(g, sb, data, edits)}
    wrap = tag_of(movie, data, 39, 1079)
    scroll, q = only_place(g, movie, data, wrap, "scrollbox_mc", 1078)
    identity = dict(scale_x=65536, scale_y=65536, rot0=0, rot1=0, tx=0, ty=0)
    replacement, _ = place_body(
        g, movie, data, scroll, 1078, identity, {"tx": 570, "ty": 182}
    )
    out[wrap.off] = rewrite_sprite(g, wrap, data, {scroll.off: replacement})
    bg, reshaped = shape1047(g, movie, data)
    out[bg.off] = reshaped
    return out


def rounded(value):
    value = F(value) + F(1, 2)
    return value.numerator // value.denominator


def compact_rows(g, movie, data):
    row = tag_of(movie, data, 39, 1036)
    children = g.sprite_children(data, row)
    need(
        all(c.code in (0, 1, 26) for c in children)
        and sum(c.code == 26 for c in children) == 6,
        "WHOLE_ROW_CHILD_CENSUS",
    )
    hit, _ = only_place(g, movie, data, row, char=1023)
    old_hit = dict(scale_x=47910, scale_y=65536, rot0=0, rot1=0, tx=-118, ty=0)
    hit_raw, _ = place_body(
        g, movie, data, hit, 1023, old_hit, {"scale_x": HIT_SCALE, "tx": HIT_X}
    )
    hit_shape = tag_of(movie, data, 32, 1023)
    hit_rect, _ = rect(g, data[hit_shape.body : hit_shape.body + hit_shape.len])
    need(hit_rect == (200, 9499, 181, 1017), "ROW_HIT_RECT")
    hit_left = -481 + HIT_X + F(200 * HIT_SCALE, 65536)
    hit_right = -481 + HIT_X + F(9499 * HIT_SCALE, 65536)
    mask_left = -208 + F(-2 * MASK_SCALE, 65536)
    mask_right = -208 + F(27258 * MASK_SCALE, 65536)
    caption_left = -481 + 425 + CAPTION_RECT[0]
    # Projector requests width 117.7px and leaves X alone for row originAction 0.
    caption_right = caption_left + 2354
    need(
        abs(mask_left - hit_left) < 1
        and max(hit_right, mask_right, caption_right) <= ROW_RIGHT_LIMIT
        and ROW_RIGHT_LIMIT + CLEARANCE == ARROW_LEFT,
        "ROW_NOMINAL_TEXT_HIT_MASK_CLEARANCE",
    )
    states = {}
    for child in children:
        if child.code == 26:
            q = g.decode_place(movie, child)
            if q.get("name") in ("up", "over", "toggled_on", "down", "disabled"):
                need(q["name"] not in states, "DUPLICATE_ROW_STATE")
                states[q["name"]] = q
    need(
        {k: v["char"] for k, v in states.items()}
        == {
            "up": 1028,
            "over": 1031,
            "toggled_on": 1033,
            "down": 1034,
            "disabled": 1035,
        },
        "ALL_ROW_STATES",
    )
    parent_matrices = {
        "up": dict(scale_x=65536, scale_y=65536, rot0=0, rot1=0, tx=0, ty=1),
        "over": dict(scale_x=65536, scale_y=65536, rot0=0, rot1=0, tx=0, ty=1),
        "toggled_on": dict(scale_x=65536, scale_y=65536, rot0=0, rot1=0, tx=0, ty=1),
        "down": dict(scale_x=65536, scale_y=65536, rot0=0, rot1=0, tx=-1, ty=1),
        "disabled": dict(scale_x=73177, scale_y=59301, rot0=0, rot1=0, tx=3499, ty=567),
    }
    for name, matrix in parent_matrices.items():
        need(states[name]["matrix"] == matrix, "ROW_STATE_PARENT_" + name)
    # All row states are accounted for; direct/down/disabled have no caption.
    for name, state_id, field_id, art_count in (
        ("up", 1028, 1027, 0),
        ("over", 1031, 1030, 1),
        ("toggled_on", 1033, 1032, 1),
        ("down", 1034, None, 1),
        ("disabled", 1035, None, 1),
    ):
        state = tag_of(movie, data, 39, state_id)
        parts = g.sprite_children(data, state)
        need(
            all(c.code in (0, 1, 26, 70) for c in parts)
            and sum(c.code == 26 for c in parts) == art_count
            and sum(c.code == 70 for c in parts) == (1 if field_id is not None else 0),
            "ROW_STATE_CHILD_CENSUS_" + name,
        )
        if field_id is not None:
            field = next(c for c in parts if c.code == 70)
            need(
                struct.unpack_from("<H", data, field.body + 4)[0] == field_id,
                "ROW_CAPTION_STATE_" + name,
            )
            raw = data[field.body : field.body + field.len]
            mat, size = g.decode_matrix(raw, 6)
            need(
                mat
                == dict(scale_x=65536, scale_y=65536, rot0=0, rot1=0, tx=425, ty=341)
                and raw[6 + size :].startswith(b"caption\x00"),
                "ROW_CAPTION_MATRIX_" + name,
            )
    for code, cid, expected, digest in (
        (
            2,
            1025,
            (-2980, 5353, -487, 552),
            "9A08104F1F7A309ACBAFA40C05364356B669B755BE046AB6E5F9003E1BDED5ED",
        ),
        (
            32,
            1026,
            (217, 9328, 144, 1044),
            "9B52BA9DFB0DF2FCA136F978C4C59DB5B7D3C61CD6B10EB745983E05CC0E9010",
        ),
    ):
        tag = tag_of(movie, data, code, cid)
        need(sha(tag.raw) == digest, "ROW_STATE_SHAPE_RAW_" + str(cid))
        bounds, _ = rect(g, data[tag.body : tag.body + tag.len])
        need(bounds == expected, "ROW_STATE_SHAPE_" + str(cid))
    nested = tag_of(movie, data, 39, 1029)
    nested_parts = g.sprite_children(data, nested)
    need(
        all(c.code in (0, 1, 26) for c in nested_parts)
        and sum(c.code == 26 for c in nested_parts) == 1,
        "ROW_OVER_ART_CHILD_CENSUS",
    )
    _, nested_q = only_place(g, movie, data, nested, char=1025)
    nested_matrix = dict(scale_x=53480, scale_y=56768, rot0=0, rot1=0, tx=-752, ty=-40)
    need(nested_q["matrix"] == nested_matrix, "ROW_OVER_ART_NESTING")
    originals = {
        "over": dict(scale_x=65536, scale_y=65571, rot0=0, rot1=0, tx=3400, ty=605),
        "toggled_on": dict(
            scale_x=65536, scale_y=65571, rot0=0, rot1=0, tx=3400, ty=605
        ),
        "down": dict(scale_x=48920, scale_y=65536, rot0=0, rot1=0, tx=55, ty=0),
        "disabled": dict(scale_x=48344, scale_y=65536, rot0=0, rot1=0, tx=-782, ty=0),
    }
    state_rows = []
    for name, state_id, shape_id in (
        ("over", 1031, 1029),
        ("toggled_on", 1033, 1029),
        ("down", 1034, 1026),
        ("disabled", 1035, 1025),
    ):
        state = tag_of(movie, data, 39, state_id)
        child, q = only_place(g, movie, data, state, char=shape_id)
        old = q["matrix"]
        parent = states[name]["matrix"]
        need(
            old == originals[name] and parent == parent_matrices[name],
            "ROW_STATE_MATRIX_" + name,
        )
        if shape_id == 1029:
            ends = [
                F(nested_matrix["tx"]) + F(nested_matrix["scale_x"] * x, 65536)
                for x in (-2980, 5353)
            ]
        elif shape_id == 1026:
            ends = [F(217), F(9328)]
        else:
            ends = [F(-2980), F(5353)]
        ps, pt = F(parent["scale_x"], 65536), F(parent["tx"])
        original_ends = [
            pt + ps * (old["tx"] + F(old["scale_x"], 65536) * x) for x in ends
        ]
        state_rows.append(
            (name, state, child, shape_id, old, ps, pt, ends, original_ends)
        )
    old_left = F(-118) + F(200 * 47910, 65536)
    new_left = F(HIT_X) + F(200 * HIT_SCALE, 65536)
    old_max = max(x for row_state in state_rows for x in row_state[-1])
    # Each transformed art extent must fit before the rail even if the entire
    # row MovieClip is the event target. Reserve 8 extra twips for rounding.
    art_target = F(ROW_RIGHT_LIMIT + 481 - 8)
    ratio = (art_target - new_left) / (old_max - old_left)
    need(0 < ratio < 1, "ROW_ART_AFFINE_RATIO")
    out = {row.off: rewrite_sprite(g, row, data, {hit.off: hit_raw})}
    art_rights = {}
    for name, state, child, shape_id, old, ps, pt, ends, original_ends in state_rows:
        new_scale = rounded(F(old["scale_x"]) * ratio)
        new_tx = rounded(
            (new_left + ratio * (pt + ps * old["tx"] - old_left) - pt) / ps
        )
        actual_ends = []
        for x, original in zip(ends, original_ends):
            intended = new_left + ratio * (original - old_left)
            actual = pt + ps * (new_tx + F(new_scale, 65536) * x)
            need(
                abs(actual - intended) < 2 and -481 + actual <= ROW_RIGHT_LIMIT,
                "ROW_STATE_AFFINE_AND_CLEARANCE_" + name,
            )
            actual_ends.append(-481 + actual)
        art_rights[name] = float(max(actual_ends))
        changed, _ = place_body(
            g, movie, data, child, shape_id, old, {"scale_x": new_scale, "tx": new_tx}
        )
        out[state.off] = rewrite_sprite(g, state, data, {child.off: changed})
    for cid in (1027, 1030, 1032):
        field = tag_of(movie, data, 37, cid)
        body = data[field.body : field.body + field.len]
        old_rect, end = rect(g, body)
        need(old_rect == (-40, 5531, -40, 576), "CAPTION_RECT_" + str(cid))
        need(
            struct.unpack_from("<HHH", body, end) == (0x338D, 1024, 400),
            "CAPTION_FONT_" + str(cid),
        )
        replacement = body[:2] + g.encode_rect(*CAPTION_RECT) + body[end:]
        need(
            replacement[-(len(body) - end) :] == body[end:],
            "CAPTION_FONT_SUFFIX_UNCHANGED",
        )
        out[field.off] = raw_tag(g, field, replacement)
    return out, {
        "railLeftTwips": ARROW_LEFT,
        "requiredClearanceTwips": CLEARANCE,
        "contentMaskRightTwips": float(mask_right),
        "hitRightTwips": float(hit_right),
        "nominalCaptionRightTwips": float(caption_right),
        "artRightTwips": art_rights,
        "eventTarget": "whole 1036 MovieClip; bounds reflect enumerated static children",
        "runtimeLimit": "GFx text/filter/visibility extents and actual whole-clip hit remain unproven",
    }


def replace_function(stream, fn, new_body):
    start, end = fn["code_off"], fn["nxt"]
    old = stream[start:end]
    delta = len(new_body) - len(old)
    need(len(new_body) <= 65535, "FUNCTION_CODE_LENGTH")
    out = bytearray(stream[:start] + new_body + stream[end:])
    struct.pack_into("<H", out, fn["code_len_off"], len(new_body))
    branches = []
    for action in g.iter_actions(stream):
        if action["op"] not in (0x99, 0x9D):
            continue
        target = action["nxt"] + struct.unpack_from("<h", stream, action["payload"])[0]
        need(not start <= target < end, "OUTER_BRANCH_ENTERS_FUNCTION")
        source_shift = delta if action["off"] >= end else 0
        target_shift = delta if target >= end else 0
        displacement = target + target_shift - (action["nxt"] + source_shift)
        need(-32768 <= displacement <= 32767, "OUTER_BRANCH_RANGE")
        struct.pack_into("<h", out, action["payload"] + source_shift, displacement)
        branches.append(action)
    projection = bytearray(out[:start] + old + out[start + len(new_body) :])
    struct.pack_into("<H", projection, fn["code_len_off"], len(old))
    for action in branches:
        projection[action["payload"] : action["payload"] + 2] = stream[
            action["payload"] : action["payload"] + 2
        ]
    need(bytes(projection) == stream, "FUNCTION_EXACT_INVERSE")
    parse_actions(g, bytes(out))
    return bytes(out)


def patch_receiver_direct(body, pool):
    actions, bounds = parse_actions(g, body)
    cp = cp_factory(pool)
    cls = cp("GenericDropDownBox") + b"\x1c"
    has = cls + cp("FLAG_HAS_SCROLLBOX") + b"\x4e"
    old_flag = (
        cls
        + cp("NO_FLAG")
        + b"\x4e"
        + cls
        + cp("FLAG_HIDE_UP_WHEN_OVER")
        + b"\x4e\x47"
        + has
        + b"\x47"
    )
    new_flag = padding(len(old_flag) - len(has)) + has
    old_row = literal("list_item2_random_level")
    new_row = literal("lss_options_scroll_item")
    need(
        len(old_flag) == len(new_flag)
        and len(old_row) == len(new_row)
        and body.count(old_flag) == 2,
        "CONSTRUCTOR_FLAG_PREIMAGES",
    )
    substitutions = []
    insertions = []
    for slot in (1, 2):
        name = "SelAi%dLevelCB" % slot
        funcs = [a for a in actions if a.get("name") == name]
        need(len(funcs) == 1, "CONSTRUCTOR_FUNCTION_" + name)
        cb = funcs[0]
        definition = body[cb["off"] : cb["nxt"]]
        need(
            len(definition) == 73 and sha(definition) == CALLBACK_SHA256[slot],
            "CONSTRUCTOR_BODY_" + name,
        )
        flag_at = cb["off"] - 4 - len(old_flag)
        pos = cb["nxt"]
        need(
            body[flag_at : cb["off"]] == old_flag + b"\x96\x01\x00\x02"
            and body[pos : pos + len(old_row)] == old_row
            and flag_at in bounds
            and flag_at + len(old_flag) in bounds
            and pos in bounds
            and pos + len(old_row) in bounds,
            "CONSTRUCTOR_BOUNDARIES_" + name,
        )
        substitutions.extend(((flag_at, old_flag, new_flag), (pos, old_row, new_row)))
        insertions.append((pos, literal(name) + b"\x1c"))
    work = bytearray(body)
    for at, before, after in substitutions:
        need(work[at : at + len(before)] == before, "CONSTRUCTOR_SUBSTITUTION_PREIMAGE")
        work[at : at + len(before)] = after
    for at, operand in sorted(insertions, reverse=True):
        work[at:at] = operand
    for action in actions:
        if action["op"] not in (0x99, 0x9D):
            continue
        dest = action["nxt"] + struct.unpack_from("<h", body, action["payload"])[0]
        need(
            all(dest != pos for pos, _ in insertions)
            and all(
                not at < dest < at + len(before) for at, before, _ in substitutions
            ),
            "BRANCH_ENTERS_CONSTRUCTOR_EDIT",
        )
        src_shift = sum(len(op) for pos, op in insertions if action["off"] >= pos)
        dst_shift = sum(len(op) for pos, op in insertions if dest > pos)
        disp = dest + dst_shift - (action["nxt"] + src_shift)
        need(-32768 <= disp <= 32767, "CONSTRUCTOR_BRANCH_RANGE")
        struct.pack_into("<h", work, action["payload"] + src_shift, disp)
    result = bytes(work)
    parse_actions(g, result)
    back = bytearray(result)
    for pos, operand in sorted(insertions, reverse=True):
        at = pos + sum(len(op) for previous, op in insertions if previous < pos)
        need(back[at : at + len(operand)] == operand, "CONSTRUCTOR_OPERAND_INVERSE")
        del back[at : at + len(operand)]
    for action in actions:
        if action["op"] in (0x99, 0x9D):
            back[action["payload"] : action["payload"] + 2] = body[
                action["payload"] : action["payload"] + 2
            ]
    for at, before, after in substitutions:
        need(back[at : at + len(after)] == after, "CONSTRUCTOR_EQUAL_LENGTH_INVERSE")
        back[at : at + len(before)] = before
    need(bytes(back) == body, "CONSTRUCTOR_EXACT_INVERSE")
    return result


def compact_clone_and_panel(movie, data):
    need(
        not [
            t
            for t in movie.tags
            if t.len >= 2 and struct.unpack_from("<H", data, t.body)[0] == CLONE_ID
        ],
        "CLONE_ID_USED",
    )
    outer = tag_of(movie, data, 39, 622)
    child, q = only_place(g, movie, data, outer, "dropdown_list_mc", 167)
    need(
        q["matrix"]
        == dict(scale_x=65536, scale_y=65536, rot0=0, rot1=0, tx=-580, ty=940),
        "COMPACT_OUTER_POPUP_PLACEMENT",
    )
    raw = bytearray(child.raw)
    struct.pack_into("<H", raw, child.body - child.off + 3, 1079)
    clone = rewrite_sprite(g, outer, data, {child.off: bytes(raw)}, new_id=CLONE_ID)
    children = g.sprite_children(data, outer)
    label = [c for c in children if c.code == 70 and b"label_txt\x00" in c.raw]
    need(
        len(label) == 1 and struct.unpack_from("<H", data, label[0].body + 4)[0] == 290,
        "COMPACT_CUSTOM_LABEL_290",
    )
    need(
        only_place(g, movie, data, outer, "background_mc", 620)[1]["depth"] == 5
        and only_place(g, movie, data, outer, "selected_item_mc", 137)[1]["depth"] == 7
        and only_place(g, movie, data, outer, "dropdown_button_mc", 621)[1]["depth"]
        == 22,
        "COMPACT_NATIVE_SKIN",
    )
    need(len(clone) == len(outer.raw), "OUTER_CLONE_LENGTH")
    reverse = bytearray(clone)
    struct.pack_into("<H", reverse, outer.body - outer.off, 622)
    struct.pack_into("<H", reverse, child.body - outer.off + 3, 167)
    need(bytes(reverse) == outer.raw, "OUTER_CLONE_EXACT_INVERSE")
    panel = tag_of(movie, data, 39, 180)
    need(sha(panel.raw) == PANEL_SHA, "PANEL_PIN")
    edits = {}
    for slot, depth, ty in ((1, 42, 4415), (2, 41, 7100)):
        place, q = only_place(g, movie, data, panel, "ai%dlev_dropdown" % slot, 622)
        need(
            q["depth"] == depth
            and q["matrix"]
            == dict(scale_x=20972, scale_y=38011, rot0=0, rot1=0, tx=25880, ty=ty),
            "COMPACT_PANEL_AI" + str(slot),
        )
        replacement = bytearray(place.raw)
        struct.pack_into("<H", replacement, place.body - place.off + 3, CLONE_ID)
        edits[place.off] = bytes(replacement)
    return panel, rewrite_sprite(g, panel, data, edits), clone


def patch(base, builder, payload, *, profile="bound"):
    """Return product bytes and evidence; never read work or diagnostic receipts."""
    need(profile == "bound", "UNKNOWN_COMPACT_PROFILE")
    base_size, base_pin, root_pin, result_size, result_pin = (
        131744,
        BOUND_BASE_SHA256,
        BOUND_ROOT_SHA256,
        138556,
        BOUND_NORMALIZED_SHA256,
    )
    need(len(base) == base_size and sha(base) == base_pin, "ACCEPTED_BASE_PIN")
    need(len(payload) == 6588 and sha(payload) == PAYLOAD_SHA256, "CLOSURE_PAYLOAD_PIN")
    base_movie = g.Movie(base)
    base_panel = tag_of(base_movie, base, 39, 180)
    stage_parts = []
    for tag in base_movie.tags:
        if tag.off == base_panel.off:
            stage_parts.append(payload)
        stage_parts.append(tag.raw)
    stage = bytearray(base[: base_movie.first_tag] + b"".join(stage_parts))
    struct.pack_into("<I", stage, 4, len(stage))
    stage = bytes(stage)
    movie, root = unique_root(g, stage)
    panel = tag_of(movie, stage, 39, 180)
    index = movie.tags.index(panel)
    imported = movie.tags[index - 84 : index]
    need(
        len(imported) == 84
        and b"".join(t.raw for t in imported) == payload
        and all(t.code not in (12, 56, 59) for t in imported[:-1])
        and imported[-1].code == 56
        and imported[-1].raw
        == g.make_tag(56, struct.pack("<HH", 1, 1036) + b"lss_options_scroll_item\x00"),
        "CLOSURE_TAG_BOUNDARY",
    )
    stream = stage[root.body : root.body + root.len]
    need(
        sha(stream) == root_pin and b"LssAfterPopResult27\x00" not in stream,
        "BASE_ROOT_PIN",
    )
    pools = [action for action in g.iter_actions(stream) if action["op"] == 0x88]
    need(len(pools) == 1 and pools[0]["off"] == 0, "BOUND_SINGLE_POOL_REQUIRED")
    pool = _read_pool(stream)
    lib = sys.modules[__name__]
    changed, old_projection, new_projection, style = projection_delta(
        g, lib, builder, stream
    )
    history = []
    abi = {}
    for name, digest in RECEIVERS.items():
        found = g.find_function_actions(changed, (name,))
        need(len(found) == 1, "RECEIVER_ID_" + name)
        fn = found[0]
        body = changed[fn["code_off"] : fn["nxt"]]
        need(sha(body) == digest, "RECEIVER_PIN_" + name)
        newbody = patch_receiver_direct(body, pool)
        abi[name] = check_both_abi(g, lib, newbody, pool, True)
        previous = changed
        changed = replace_function(changed, fn, newbody)
        history.append((name, previous, body))
    inverse = changed
    for name, previous, body in reversed(history):
        fn = g.find_function_actions(inverse, (name,))[0]
        inverse = replace_function(inverse, fn, body)
        need(inverse == previous, "RECEIVER_EXACT_INVERSE_" + name)
    need(
        inverse.count(new_projection) == 1
        and inverse.replace(new_projection, old_projection, 1) == stream,
        "ROOT_EXACT_INVERSE",
    )
    replacements = popup_changes(g, movie, stage)
    row_edits, geometry = compact_rows(g, movie, stage)
    need(not (set(replacements) & set(row_edits)), "OVERLAPPING_GRAPH_EDITS")
    replacements.update(row_edits)
    panel, panel_raw, clone = compact_clone_and_panel(movie, stage)
    need(
        root.off not in replacements and panel.off not in replacements,
        "ROOT_PANEL_EDIT_OVERLAP",
    )
    replacements[root.off] = g.emit_long_tag(12, changed)
    replacements[panel.off] = panel_raw
    expected = []
    parts = []
    for tag in movie.tags:
        if tag.off == panel.off:
            parts.append(clone)
            expected.append(("clone", clone, None))
        new = replacements.get(tag.off, tag.raw)
        parts.append(new)
        expected.append(("tag", new, tag.raw))
    out = bytearray(stage[: movie.first_tag] + b"".join(parts))
    struct.pack_into("<I", out, 4, len(out))
    out = bytes(out)
    emitted = g.Movie(out)
    need(len(emitted.tags) == len(expected), "OUTPUT_TAG_COUNT")
    reverse_parts = []
    for tag, (kind, want, old) in zip(emitted.tags, expected):
        need(tag.raw == want, "OUTPUT_TAG_BYTES")
        if kind == "tag":
            reverse_parts.append(old)
    reconstructed = bytearray(out[: emitted.first_tag] + b"".join(reverse_parts))
    struct.pack_into("<I", reconstructed, 4, len(reconstructed))
    need(bytes(reconstructed) == stage, "WHOLE_MOVIE_INVERSE_WITH_CLOSURE")
    imported_offsets = {t.off for t in imported}
    reconstructed = bytearray(
        stage[: movie.first_tag]
        + b"".join(t.raw for t in movie.tags if t.off not in imported_offsets)
    )
    struct.pack_into("<I", reconstructed, 4, len(reconstructed))
    need(bytes(reconstructed) == base, "WHOLE_MOVIE_INVERSE_BOUND_BASE")
    need(len(out) == result_size and sha(out) == result_pin, "NORMALIZED_REFERENCE_PIN")
    return out, {
        "baseSha256": base_pin,
        "payloadSha256": PAYLOAD_SHA256,
        "normalizedReferenceSha256": result_pin,
        "referenceByteEqualityChecked": False,
        "wholeMovieExactInverseCandidateBase": True,
        "rootExactInverse": True,
        "constructorABI": abi,
        "popupTemplate": {"outer": CLONE_ID, "popup": 1079, "scrollbox": 1078},
        "frameUpdatesPreserved": False,
        "rowGeometry": geometry,
        "rowProjector": style,
        "changedTagCount": len(replacements),
        "addedCloneId": CLONE_ID,
        "limits": "GFx text/filter/visibility/whole-clip hit bounds and interactions require live evidence",
    }
