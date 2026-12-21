"""Source-derived native level skin operations for the release-base candidate."""

from __future__ import annotations

from fractions import Fraction as F
import hashlib
import struct

from ui.codec import gfx_codec as g
from .lobby_base_layout import read_pool as _read_pool


LEVEL_ROW_SYMBOL = "list_item2_random_level"


ARROW_IDS = set(range(623, 629))


ROW_LABELS = {128: 629, 131: 630, 133: 631}


ROW_STATES = {129: 632, 132: 633, 134: 634, 135: 635, 136: 636}


LEVEL_ROW_ID = 637


ROW_IDS = set(range(629, 638))


NATIVE_HIT_MATRIX = dict(scale_x=89647, scale_y=65536, rot0=0, rot1=0, tx=162, ty=0)


HIT_LEFT = (F(162) + F(28 * 89647, 65536)) / 20


HIT_WIDTH = F(6798 * 89647, 65536 * 20)


CLOSED_WIDTH = F(484 * 29, 70)


FRAME_PADDING = F(2728 * 8438, 20 * 65536)


CONTENT_WIDTH = CLOSED_WIDTH - F(6) - FRAME_PADDING


CAPTION_WIDTH_TWIPS = ((CONTENT_WIDTH - HIT_WIDTH + F(4057, 10)) * 20).__floor__()


CAPTION_WIDTH = F(CAPTION_WIDTH_TWIPS, 20)


DEF_CODES = {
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


ARROW_STATES = (
    ("up", 170, 171, 32, 623, 624),
    ("over", 172, 173, 33, 625, 626),
    ("down", 174, 175, 34, 627, 628),
)


def need(ok, reason):
    if not ok:
        raise SystemExit(reason)


def sha(raw):
    return hashlib.sha256(raw).hexdigest().upper()


def rounded(value):
    q = F(value) + F(1, 2)
    return q.numerator // q.denominator


def rect(data, off):
    br = g.BitReader(data, off)
    n = br.u(5)
    values = tuple(br.s(n) for _ in range(4))
    br.align()
    return values, br.byte


def definitions(movie):
    rows = [
        (struct.unpack_from("<H", movie.d, t.body)[0], t)
        for t in movie.tags
        if t.code in DEF_CODES and t.len >= 2
    ]
    need(len(rows) == len({cid for cid, _ in rows}), "LEVEL_SKIN_UNIQUE_IDS")
    return dict(rows)


def roots(data, movie, replacements, insertions):
    parts = []
    for tag in movie.tags:
        parts.extend(insertions.get(tag.off, ()))
        if tag.off in replacements:
            parts.append(replacements[tag.off])
        else:
            parts.append(tag.raw)
    out = bytearray(data[: movie.first_tag] + b"".join(parts))
    struct.pack_into("<I", out, 4, len(out))
    return bytes(out)


def geometry():
    s, parent = F(29, 70), F(7, 10)
    end_fixed = rounded(F(20, 1) / s * 65536)
    end_k = F(end_fixed, 65536)
    right_tx = (F(9680) - end_k * 484).__floor__()
    left_edge = (end_k * 16).__ceil__()
    right_edge = (F(right_tx) + end_k * 420).__floor__()
    center_fixed = rounded(F(right_edge - left_edge, 404) * 65536)
    center_k = F(center_fixed, 65536)
    center_tx = rounded(F(left_edge) - center_k * 16)
    bands = ((0, left_edge), (left_edge, right_edge), (right_edge, 9680))
    matrices = [
        dict(scale_x=k, scale_y=1310720, rot0=0, rot1=0, tx=x, ty=0)
        for k, x in ((end_fixed, 0), (center_fixed, center_tx), (end_fixed, right_tx))
    ]
    need(0 < left_edge < right_edge < 9680, "POSITIVE_CONTIGUOUS_BANDS")
    need(F(left_edge) / end_k >= 16, "FULL_LEFT_CAP_SAMPLED")
    need(
        (F(right_edge) - right_tx) / end_k <= 420
        and (F(9680) - right_tx) / end_k >= 484,
        "FULL_RIGHT_CAP_AND_GLYPH_SAMPLED",
    )
    need(abs(end_k * s / 20 - 1) < F(1, 1000000), "NO_INTENTIONAL_ENDCAP_STRETCH")
    ideal_l, ideal_r = F(320) / s, F(9680) - F(1280) / s
    errors = [
        abs(F(left_edge) - ideal_l),
        abs(F(right_edge) - ideal_r),
        abs(end_k * 16 - ideal_l),
        abs(center_tx + center_k * 16 - ideal_l),
        abs(center_tx + center_k * 420 - ideal_r),
        abs(right_tx + end_k * 420 - ideal_r),
        abs(right_tx + end_k * 484 - 9680),
    ]
    max_error = max(errors) * s * parent / 20
    need(max_error < F(1, 50), "UNDER_POINT02_PANEL_PIXEL_ENCODING_ERROR")
    # The whole source interval420..484, including the independently viewed
    # right square/corners and complete chevron, lies in ONE uncompressed cap.
    need(
        right_edge <= right_tx + end_k * 420 < right_tx + end_k * 484 <= 9680,
        "WHOLE_RIGHT_TEXTURE_BAND_CONTAINED",
    )
    return (
        bands,
        matrices,
        dict(
            nativeBandsPx=[[0, 16], [16, 420], [420, 484]],
            bakedEdgesTwips=[0, left_edge, right_edge, 9680],
            fillMatrices=matrices,
            childXScale="29/70",
            parentScale="7/10",
            endcapRelativeScaleError=str(abs(end_k * s / 20 - 1)),
            maxPanelPixelEncodingError=str(max_error),
            preservedRightSourceIntervalPx=[420, 484],
            nativeCenterPatchRetained=True,
            originalEnvelopeTwips=[-5976, 3704, 0, 1200],
            unchangedPanelRightEdgePx="124.96",
        ),
    )


def shape(g, cid, bitmap, bands, matrices):
    styles = (
        b"\x03"
        + b"".join(
            b"\x43" + struct.pack("<H", bitmap) + g.encode_matrix(m) for m in matrices
        )
        + b"\x00"
    )
    bw = g.BitWriter()
    bw.u(2, 4)
    bw.u(0, 4)  # three bitmap fills, no line style
    for index, (x0, x1) in enumerate(bands, 1):
        bw.u(0, 1)
        bw.u(5, 5)  # MoveTo and FillStyle1; FillStyle0 remains zero
        n = max(1, x0.bit_length() + 1)
        bw.u(n, 5)
        bw.s(x0, n)
        bw.s(0, n)
        bw.u(index, 2)
        for dx, dy in ((x1 - x0, 0), (0, 1200), (x0 - x1, 0), (0, -1200)):
            v = dx or dy
            bits = max(2, abs(v).bit_length() + 1)
            need(bits <= 17, "STRAIGHT_EDGE_ENCODING_RANGE")
            bw.u(1, 1)
            bw.u(1, 1)
            bw.u(bits - 2, 4)
            bw.u(0, 1)
            bw.u(1 if dy else 0, 1)
            bw.s(v, bits)
    bw.u(0, 1)
    bw.u(0, 5)
    return g.emit_long_tag(
        2,
        struct.pack("<H", cid) + g.encode_rect(0, 9680, 0, 1200) + styles + bw.bytes(),
    )


def bake_accepted_arrow(data):
    movie = g.Movie(data)
    defs = definitions(movie)
    need(not ARROW_IDS.intersection(defs), "ACCEPTED_ARROW_IDS_UNUSED")
    arrow = defs[621]
    need(
        sha(arrow.raw)
        == "C7852FF4D177035D9F81A197F25C4BAADABB8B541E2A92FD0E57F8E4FEA074E8",
        "ACCEPTED_ARROW_EXACT_PREIMAGE",
    )
    grids = [
        t
        for t in movie.tags
        if t.code == 78 and struct.unpack_from("<H", data, t.body)[0] == 621
    ]
    need(
        len(grids) == 1 and rect(data, grids[0].body + 2)[0] == (-5656, 2424, 320, 880),
        "ACCEPTED_ARROW_GRID",
    )
    bands, matrices, math = geometry()
    body = bytearray(data[arrow.body : arrow.body + arrow.len])
    added = []
    places = [c for c in g.sprite_children(data, arrow) if c.code == 26]
    need(len(places) == 3, "ACCEPTED_ARROW_THREE_STATES")
    for row, place in zip(ARROW_STATES, places):
        name, old_shape, old_state, bitmap, new_shape, new_state = row
        p = g.decode_place(movie, place)
        need(
            p["name"] == name and p["char"] == old_state,
            "ACCEPTED_ARROW_STATE_REFERENCE",
        )
        added.append(shape(g, new_shape, bitmap, bands, matrices))
        state = defs[old_state]
        sb = bytearray(data[state.body : state.body + state.len])
        children = [c for c in g.sprite_children(data, state) if c.code == 26]
        need(
            len(children) == 1
            and g.decode_place(movie, children[0])["char"] == old_shape,
            "ACCEPTED_ARROW_PLAIN_STATE",
        )
        struct.pack_into("<H", sb, 0, new_state)
        struct.pack_into("<H", sb, children[0].body - state.body + 3, new_shape)
        added.append(g.emit_long_tag(39, bytes(sb)))
        struct.pack_into("<H", body, place.body - arrow.body + 3, new_state)
    output = roots(
        data,
        movie,
        {arrow.off: g.emit_long_tag(39, bytes(body)), grids[0].off: b""},
        {arrow.off: added},
    )
    parsed = g.Movie(output)
    nd = definitions(parsed)
    before = [t.raw for t in movie.tags if t.off not in (arrow.off, grids[0].off)]
    after = [
        t.raw
        for t in parsed.tags
        if not (
            t.code in DEF_CODES
            and t.len >= 2
            and struct.unpack_from("<H", output, t.body)[0] in ARROW_IDS | {621}
        )
    ]
    need(before == after, "ACCEPTED_ARROW_OUTSIDE_BYTES_EXACT")
    need(set(nd) == set(defs) | ARROW_IDS, "ACCEPTED_ARROW_ONLY_SIX_IDS")
    return output, dict(
        accepted_source="C62F8E2D7C0540871266D8F7310B29E925D32BBF6713A920FFE61C658D240817",
        private_ids=sorted(ARROW_IDS),
        geometry=math,
        native_bitmaps_and_map_unchanged=True,
    )


def _compact_art(movie, child, parent):
    body = movie.d[child.body : child.body + child.len]
    p = g.decode_place(movie, child)
    old = p["matrix"]
    need(
        child.code == 26 and old is not None and old["rot0"] == old["rot1"] == 0,
        "COMPACT_ROW_NATIVE_ART_MATRIX",
    )
    ps = F(parent["scale_x"], 65536)
    pt = F(parent["tx"])
    pivot = HIT_LEFT * 20
    ratio = CONTENT_WIDTH / HIT_WIDTH
    updated = dict(old)
    updated["scale_x"] = rounded(F(old["scale_x"]) * ratio)
    updated["tx"] = rounded((pivot + ratio * (pt + ps * old["tx"] - pivot) - pt) / ps)
    at = 3 + (2 if p["flags"] & 2 else 0)
    _, length = g.decode_matrix(body, at)
    return g.emit_long_tag(
        26, body[:at] + g.encode_matrix(updated) + body[at + length :]
    )


def compact_level_rows(data):
    movie = g.Movie(data)
    defs = definitions(movie)
    need(not ROW_IDS.intersection(defs), "COMPACT_LEVEL_ROW_IDS_UNUSED")
    row = defs[137]
    children = g.sprite_children(data, row)
    hit = [
        c for c in children if c.code == 26 and g.decode_place(movie, c)["char"] == 96
    ]
    need(
        len(hit) == 1 and g.decode_place(movie, hit[0])["matrix"] == NATIVE_HIT_MATRIX,
        "COMPACT_LEVEL_ROW_HIT_PREIMAGE",
    )
    need(rect(data, defs[96].body + 2)[0] == (28, 6826, 181, 1017), "NATIVE_HIT_RECT")
    added = []
    for old, new in ROW_LABELS.items():
        tag = defs[old]
        b = data[tag.body : tag.body + tag.len]
        bounds, end = rect(b, 2)
        need(
            bounds == (-40, 8074, -40, 683)
            and struct.unpack_from("<HHH", b, end) == (0x338D, 97, 480),
            "COMPACT_ROW_NATIVE_FONT_STYLE",
        )
        label = bytearray(
            b[:2] + g.encode_rect(-40, CAPTION_WIDTH_TWIPS - 40, -40, 683) + b[end:]
        )
        struct.pack_into("<H", label, 0, new)
        added.append(g.emit_long_tag(37, bytes(label)))
    state_parents = {}
    for c in children:
        if c.code == 26:
            p = g.decode_place(movie, c)
            if p["char"] in ROW_STATES:
                state_parents[p["char"]] = p["matrix"]
    for old, new in ROW_STATES.items():
        tag = defs[old]
        sb = bytearray(data[tag.body : tag.body + 4])
        struct.pack_into("<H", sb, 0, new)
        for c in g.sprite_children(data, tag):
            if c.code == 70:
                raw = bytearray(data[c.body : c.body + c.len])
                field = struct.unpack_from("<H", raw, 4)[0]
                need(field in ROW_LABELS, "COMPACT_ROW_CAPTION_REFERENCE")
                mat, length = g.decode_matrix(raw, 6)
                need(
                    mat["tx"] in (425, 426)
                    and mat["ty"] == 268
                    and raw[6 + length : 6 + length + 8] == b"caption\0",
                    "COMPACT_ROW_CAPTION_ORIGIN",
                )
                struct.pack_into("<H", raw, 4, ROW_LABELS[field])
                sb += g.emit_long_tag(70, bytes(raw))
            elif c.code == 26:
                sb += _compact_art(movie, c, state_parents[old])
            else:
                sb += c.raw
        added.append(g.emit_long_tag(39, bytes(sb)))
    rb = bytearray(data[row.body : row.body + 4])
    struct.pack_into("<H", rb, 0, LEVEL_ROW_ID)
    identity = dict(scale_x=65536, scale_y=65536, rot0=0, rot1=0, tx=0, ty=0)
    for c in children:
        if c is hit[0]:
            rb += _compact_art(movie, c, identity)
        elif c.code == 26:
            raw = bytearray(c.raw)
            cid = struct.unpack_from("<H", data, c.body + 3)[0]
            if cid in ROW_STATES:
                struct.pack_into("<H", raw, c.body - c.off + 3, ROW_STATES[cid])
            rb += raw
        else:
            rb += c.raw
    added.append(g.emit_long_tag(39, bytes(rb)))
    exports = []
    for t in movie.tags:
        if t.code != 56:
            continue
        b = data[t.body : t.body + t.len]
        count = struct.unpack_from("<H", b)[0]
        pos = 2
        names = []
        for _ in range(count):
            cid = struct.unpack_from("<H", b, pos)[0]
            end = b.index(0, pos + 2)
            names.append((cid, b[pos + 2 : end].decode("latin1")))
            pos = end + 1
        need(pos == len(b), "EXPORT_EXACT_CONSUMPTION")
        if (137, "list_item2") in names:
            exports.append((t, b, count, names))
    need(len(exports) == 1, "NATIVE_ROW_EXPORT_UNIQUE")
    tag, b, count, names = exports[0]
    need(not any(name == LEVEL_ROW_SYMBOL for _, name in names), "COMPACT_ALIAS_UNUSED")
    export = g.emit_long_tag(
        56,
        struct.pack("<H", count + 1)
        + b[2:]
        + struct.pack("<H", LEVEL_ROW_ID)
        + LEVEL_ROW_SYMBOL.encode()
        + b"\0",
    )
    output = roots(data, movie, {tag.off: export}, {tag.off: added})
    return output, dict(
        row_symbol=LEVEL_ROW_SYMBOL,
        row_character=LEVEL_ROW_ID,
        private_ids=sorted(ROW_IDS),
        content_width_px=float(CONTENT_WIDTH),
        caption_width_twips=CAPTION_WIDTH_TWIPS,
        frame_padding_right_px=float(FRAME_PADDING),
        source_row_character=137,
        native_map_global_row_unchanged=True,
        font_metrics_unchanged=True,
    )


def _push_string(value):
    raw = b"\0" + value.encode("ascii") + b"\0"
    return b"\x96" + struct.pack("<H", len(raw)) + raw


def _replace_action_spans(body, spans):
    spans = sorted(spans)
    need(
        all(a[1] <= b[0] for a, b in zip(spans, spans[1:])),
        "ROW_ALIAS_PATCHES_DISJOINT",
    )
    actions = g.iter_actions(body)
    boundaries = {a["off"] for a in actions} | {len(body)}
    need(
        all(a in boundaries and b in boundaries for a, b, _ in spans),
        "ROW_ALIAS_ACTION_BOUNDARIES",
    )

    def mapped(pos):
        shift = 0
        for start, end, new in spans:
            if start < pos < end:
                raise SystemExit("branch enters changed row literal")
            if end <= pos:
                shift += len(new) - (end - start)
        return pos + shift

    out = bytearray()
    cursor = 0
    for start, end, new in spans:
        out += body[cursor:start] + new
        cursor = end
    out += body[cursor:]
    for a in actions:
        if a["op"] in (0x99, 0x9D):
            target = a["nxt"] + struct.unpack_from("<h", body, a["payload"])[0]
            need(target in boundaries, "ROW_ALIAS_OLD_BRANCH_BOUNDARY")
            jump = mapped(target) - mapped(a["nxt"])
            need(-32768 <= jump <= 32767, "ROW_ALIAS_S16_BRANCH")
            struct.pack_into("<h", out, mapped(a["payload"]), jump)
    return bytes(out)


def route_private_level_rows(data):
    """Change only two AI row-symbol arguments in each existing native receiver.

    Existing flags, instance paths, callback bodies and argument order remain.
    The source pool is not changed; the private alias is a literal string push.
    """
    movie = g.Movie(data)
    changes = {}
    counts = {}
    for tag in movie.tags:
        if tag.code != 12:
            continue
        stream = data[tag.body : tag.body + tag.len]
        pools = [action for action in g.iter_actions(stream) if action["op"] == 0x88]
        need(len(pools) == 1 and pools[0]["off"] == 0, "LEVEL_ROW_SINGLE_POOL_REQUIRED")
        pool = _read_pool(stream)

        def cp(name):
            idx = pool.index(name)
            raw = (
                b"\x08" + bytes([idx])
                if idx < 256
                else b"\x09" + struct.pack("<H", idx)
            )
            return b"\x96" + struct.pack("<H", len(raw)) + raw

        hits = g.find_function_actions(
            stream,
            ("Receive_PopulateDropDownList", "Receive_PopulateDropDownListWithImage"),
        )
        for hit in sorted(hits, key=lambda a: a["code_off"], reverse=True):
            body = stream[hit["code_off"] : hit["code_off"] + hit["code_len"]]
            spans = []
            for slot in (1, 2):
                label = (
                    cp("last_stand_info_mc")
                    + b"\x1c"
                    + cp(f"ai{slot}lev_dropdown")
                    + b"\x4e"
                    + cp("label_txt")
                    + b"\x4e"
                )
                old = cp("list_item2")
                pattern = old + label
                need(body.count(pattern) == 1, "EXACT_AI_LEVEL_ROW_ARGUMENT")
                pos = body.index(pattern)
                spans.append((pos, pos + len(old), _push_string(LEVEL_ROW_SYMBOL)))
            new = _replace_action_spans(body, spans)
            need(len(new) <= 65535, "ROW_ALIAS_FUNCTION_LENGTH")
            end = hit["code_off"] + hit["code_len"]
            for a in g.iter_actions(stream):
                if a["op"] in (0x99, 0x9D):
                    target = (
                        a["nxt"] + struct.unpack_from("<h", stream, a["payload"])[0]
                    )
                    need(
                        (a["nxt"] >= end) == (target >= end),
                        "ROW_ALIAS_NO_FRAME_BRANCH_CROSSING",
                    )
            patched = bytearray(stream[: hit["code_off"]] + new + stream[end:])
            struct.pack_into("<H", patched, hit["code_len_off"], len(new))
            stream = bytes(patched)
            counts[hit["name"]] = len(spans)
        if hits:
            changes[tag.off] = g.emit_long_tag(12, stream)
    need(
        counts
        == {
            "Receive_PopulateDropDownList": 2,
            "Receive_PopulateDropDownListWithImage": 2,
        },
        "ONLY_FOUR_PRIVATE_ROW_ARGUMENTS",
    )
    return roots(data, movie, changes, {}), dict(
        row_symbol=LEVEL_ROW_SYMBOL,
        receivers=counts,
        native_flags_callbacks_pool_and_map_arguments_unchanged=True,
    )
