"""Guarded AVM1 transformations from the compiled E86E intermediate to 5F.

Every operation uses a movie produced in the current pipeline, validates its
complete identity, and proves an in-memory inverse. It performs no file I/O.
"""
from __future__ import annotations

import struct

from ui.codec import gfx_codec as codec
from . import lobby_base_layout as emit
from ui.codec import toolchain


PINS = {
    "e86e": (80754, "E86E66B664D21DCD52E1E4EC4AB8A02E4C680FC73808636D1E07815ED7CEF52A"),
    "700598": (80866, "700598E2FBF1B561B87D24437F3B2F2B3075BB5B79745C5208351B474FEE0D61"),
    "e620": (80860, "3BAE80B10767A0FCAF45D4459EACB23B5C437222CA8D50A167CB0617C5654003"),
    "5f": (80860, "CBA61F969AC7A7B47AC440604525EFE1675B1049943A0A6CDDC67A7633E2ECE7"),
}
VISIBLE = "Receive_SetDropDownVisible"
START = "Receive_SetStartButtonText"
NATIVE_VISIBLE_SHA = "14917F23161ABA40656EE4919609A418A2D79954D9B767C458B934427371A8F9"
START_BEFORE_SHA = "B2FB7224FD560A9D98CB1DE0B89A60CF933143CAC7BD49D6766172EC47E0C446"
START_AFTER_SHA = "258422D7BFB7F0671EE79A8D9DB2A3A1E9F8511CCF147C10E12A2BC6D78A2ABE"


def _require(condition: bool, reason: str) -> None:
    toolchain.require(condition, "TAIL_" + reason)


def _pin(data: bytes, name: str) -> None:
    size, digest = PINS[name]
    _require(len(data) == size and toolchain.sha(data) == digest, name.upper() + "_IDENTITY_MISMATCH")


def _view(data: bytes, name: str):
    """Find the unique root action and named function using the shared codec."""
    try:
        _require(len(data) >= 8 and data[:4] == b"GFX\x08"
                 and struct.unpack_from("<I", data, 4)[0] == len(data), "MOVIE_HEADER")
        movie = codec.Movie(data)
        _require(len(movie.tags) == 463 and movie.tags[-1].code == 0, "TAG_CENSUS")
        cursor = movie.first_tag
        for index, tag in enumerate(movie.tags):
            _require(tag.off == cursor and tag.body in (tag.off + 2, tag.off + 6)
                     and tag.body + tag.len <= len(data) and tag.raw == data[tag.off:tag.body + tag.len]
                     and (tag.code != 0 or (index == len(movie.tags) - 1 and tag.len == 0)), "TAG_BOUNDS")
            cursor = tag.body + tag.len
        _require(cursor == len(data), "TAG_END")
        roots = [tag for tag in movie.tags if tag.code == 12]
        _require(len(roots) == 1 and roots[0].body == roots[0].off + 6, "ROOT_ACTION_TAG")
        tag = roots[0]
        stream = data[tag.body:tag.body + tag.len]
        functions = codec.find_function_actions(stream, (name,))
        _require(len(functions) == 1, "FUNCTION_NOT_UNIQUE")
        function = functions[0]
        _require(function["nxt"] <= len(stream) and function["code_off"] <= function["nxt"], "FUNCTION_BOUNDS")
        body = stream[function["code_off"]:function["nxt"]]
        if name == VISIBLE:
            end = stream.index(b"\0", function["payload"]) + 1
            _require(function["op"] == 0x8E and struct.unpack_from("<H", stream, end)[0] == 2
                     and stream[end + 2] == 3 and struct.unpack_from("<H", stream, end + 3)[0] == 0x2A
                     and stream[end + 5:function["code_len_off"]] == b"\x01dropDownIndex\0\x02visible\0",
                     "VISIBLE_FUNCTION_HEADER")
        return movie, tag, stream, function, body
    except (ValueError, IndexError, struct.error, SystemExit) as exc:
        raise toolchain.Refusal("TAIL_PARSE_REFUSED", str(exc)) from exc


def _branches(body: bytes) -> list[tuple[int, int, int]]:
    try:
        actions = codec.iter_actions(body)
        _require(bool(actions) and actions[-1]["nxt"] == len(body), "ACTION_BOUNDARIES")
        boundaries = {action["off"] for action in actions} | {len(body)}
        result = []
        for action in actions:
            if action["op"] in (0x99, 0x9D):
                _require(action["size"] == 2, "BRANCH_LENGTH")
                target = action["nxt"] + struct.unpack_from("<h", body, action["payload"])[0]
                _require(target in boundaries, "BRANCH_TARGET")
                result.append((action["off"], target, action["op"]))
        return result
    except (ValueError, IndexError, struct.error, SystemExit) as exc:
        raise toolchain.Refusal("TAIL_ACTION_PARSE_REFUSED", str(exc)) from exc


def _splice_function_edges(stream: bytes, insertions: dict[str, bytes], *, tail: bool, inverse: bool) -> bytes:
    hits = codec.find_function_actions(stream, insertions)
    edge = "TAIL" if tail else "PREFIX"
    _require(len(hits) == len(insertions) and {hit["name"] for hit in hits} == insertions.keys(),
             "FUNCTION_" + edge + "_SET")
    branches = _branches(stream)
    for hit in sorted(hits, key=lambda row: row["off"], reverse=True):
        start, end = hit["code_off"], hit["nxt"]
        _require(all((source >= end) == (target >= end) for source, target, _ in branches),
                 "BRANCH_CROSSES_FUNCTION_" + edge)
        inserted = insertions[hit["name"]]
        body = stream[start:end]
        if inverse:
            _require(body.endswith(inserted) if tail else body.startswith(inserted), "FUNCTION_" + edge + "_READBACK")
            body = body[:len(body) - len(inserted)] if tail else body[len(inserted):]
        else:
            if tail:
                _require(all(action["op"] not in (0, 0x3E) for action in codec.iter_actions(body)),
                         "FUNCTION_TAIL_EARLY_EXIT")
            body = body + inserted if tail else inserted + body
        _require(len(body) <= 65535, "FUNCTION_TOO_LARGE")
        updated = bytearray(stream[:start] + body + stream[end:])
        struct.pack_into("<H", updated, hit["code_len_off"], len(body))
        stream = bytes(updated)
    _branches(stream)
    return stream


def splice_function_prefixes(stream: bytes, prefixes: dict[str, bytes], *, inverse: bool = False) -> bytes:
    """Add or remove entry actions without changing native branch targets."""
    return _splice_function_edges(stream, prefixes, tail=False, inverse=inverse)


def splice_function_tails(stream: bytes, tails: dict[str, bytes], *, inverse: bool = False) -> bytes:
    """Append actions reached on native fall-through."""
    return _splice_function_edges(stream, tails, tail=True, inverse=inverse)


def _emit_stream(data: bytes, tag, stream: bytes) -> bytes:
    result = bytearray(data[:tag.off] + codec.emit_long_tag(12, stream) + data[tag.body + tag.len:])
    struct.pack_into("<I", result, 4, len(result))
    return bytes(result)


def _emit_body(data: bytes, name: str, body: bytes) -> bytes:
    _, tag, stream, function, _ = _view(data, name)
    _require(len(body) <= 65535, "FUNCTION_TOO_LARGE")
    header = bytearray(stream[:function["code_off"]])
    struct.pack_into("<H", header, function["code_len_off"], len(body))
    return _emit_stream(data, tag, bytes(header) + body + stream[function["nxt"]:])


def _other_tags_unchanged(before: bytes, after: bytes, name: str) -> None:
    left, old_tag, _, _, _ = _view(before, name)
    right, new_tag, _, _, _ = _view(after, name)
    _require(left.first_tag == right.first_tag and before[:4] == after[:4]
             and before[8:left.first_tag] == after[8:right.first_tag], "HEADER_CHANGED")
    _require(len(left.tags) == len(right.tags) and left.tags.index(old_tag) == right.tags.index(new_tag),
             "ROOT_ACTION_POSITION")
    index = left.tags.index(old_tag)
    _require(all(a.raw == b.raw for i, (a, b) in enumerate(zip(left.tags, right.tags)) if i != index),
             "OTHER_TAG_CHANGED")


def _push(value) -> bytes:
    if isinstance(value, tuple):
        return emit.enc_push([emit.reg(value[1])])
    if isinstance(value, bool):
        return emit.enc_push([bytes((5, int(value)))])
    if isinstance(value, int):
        return emit.enc_push([emit.number(value)])
    return emit.enc_push([emit.literal(value)])


def _if_true(condition: bytes, body: bytes) -> bytes:
    return condition + b"\x12\x9d\x02\x00" + struct.pack("<h", len(body)) + body


def _levels_predicate() -> bytes:
    index = _push(("register", 1))
    return index + _push(4) + b"\x49" + index + _push(5) + b"\x49\x11"


def _range_predicate() -> bytes:
    index = _push(("register", 1))
    return index + _push(1) + b"\x67" + index + _push(6) + b"\x48\x10"


def _caption_tail() -> bytes:
    index = _push(("register", 1))
    call = (_push(0) + _push("g_dropDownBoxes") + b"\x1c" + index + b"\x4e"
            + _push("m_dropDownBox") + b"\x4e" + _push("UpdateVisibility") + b"\x52\x17")
    return _if_true(_levels_predicate(), call)


def _body_edge(before: bytes, old_name: str, new_name: str, old_body: bytes, new_body: bytes) -> bytes:
    _pin(before, old_name)
    _, _, _, _, actual = _view(before, VISIBLE)
    _require(actual == old_body, "VISIBLE_PREIMAGE")
    _branches(old_body)
    _branches(new_body)
    result = _emit_body(before, VISIBLE, new_body)
    _pin(result, new_name)
    _other_tags_unchanged(before, result, VISIBLE)
    _require(_emit_body(result, VISIBLE, old_body) == before, "VISIBLE_INVERSE")
    return result


def caption_edge(before: bytes) -> bytes:
    _pin(before, "e86e")
    _, _, _, _, body = _view(before, VISIBLE)
    _require(len(body) == 32 and toolchain.sha(body) == NATIVE_VISIBLE_SHA
             and not _branches(body), "NATIVE_VISIBLE_PREIMAGE")
    tail = _caption_tail()
    _require(len(tail) == 112 and _branches(tail) == [(30, 112, 0x9D)], "CAPTION_TAIL_BRANCH")
    return _body_edge(before, "e86e", "700598", body, body + tail)


def _constant(index: int) -> bytes:
    return bytes((8, index)) if index < 256 else b"\x09" + struct.pack("<H", index)


def _physical_rewrite(data: bytes, forward: bool) -> bytes:
    _, tag, stream, function, body = _view(data, START)
    old_sha, new_sha = (START_BEFORE_SHA, START_AFTER_SHA) if forward else (START_AFTER_SHA, START_BEFORE_SHA)
    _require(len(body) == (762 if forward else 768) and toolchain.sha(body) == old_sha, "START_BODY_IDENTITY")
    branches = _branches(body)
    expected_targets = [547, 547, 733, 733, 699]
    if not forward:
        expected_targets = [target + 6 for target in expected_targets]
    _require([target for _, target, op in branches if op == 0x9D] == expected_targets, "START_BRANCH_TARGETS")
    actions = codec.iter_actions(stream)
    _require(bool(actions) and actions[0]["op"] == 0x88, "POOL_NOT_FIRST")
    pool_end = actions[0]["nxt"]
    pool = emit.read_pool(stream)
    _require(emit.enc_constant_pool(pool) == stream[:pool_end], "POOL_ROUNDTRIP")
    updated_pool = list(pool)
    for row, index in ((2, 221), (3, 223)):
        old = f"_root.party_panel_mc.party_mc.party_member_0{row}_mc"
        new = old.removeprefix("_root.")
        source, target = (old, new) if forward else (new, old)
        _require(index < len(pool) and pool[index] == source and (not forward or pool.count(source) == 1),
                 "ROW_POOL_NOT_UNIQUE")
        _require(stream[pool_end:].count(emit.enc_push([_constant(index)])) == 1, "ROW_POOL_USER_COUNT")
        updated_pool[index] = target
    changed = body
    for index in (2, 3):
        path = f"_root.last_stand_info_mc.ai{index - 1}kinddropdown"
        _require(pool.count(path) == 1 and pool.index(path) == 222 + index
                 and "Receive_SetVisible" in pool and pool.index("Receive_SetVisible") == 222
                 and VISIBLE in pool and pool.index(VISIBLE) == 226, "KIND_POOL_NOT_UNIQUE")
        old_call = (emit.enc_push([_constant(pool.index(path))]) + _push(2)
                    + emit.enc_push([_constant(pool.index("Receive_SetVisible"))]) + b"\x3d\x17")
        new_call = (_push(index) + _push(2) + emit.enc_push([_constant(pool.index(VISIBLE))]) + b"\x3d\x17")
        source, target = (old_call, new_call) if forward else (new_call, old_call)
        _require(changed.count(source) == 1, "KIND_CALL_NOT_UNIQUE")
        changed = changed.replace(source, target, 1)
    delta = len(changed) - len(body)
    _require(delta == (6 if forward else -6), "START_DELTA")
    first_if = next(action for action in codec.iter_actions(body) if action["op"] == 0x9D)
    changed_if = next(action for action in codec.iter_actions(changed) if action["op"] == 0x9D)
    _require(first_if["payload"] == changed_if["payload"], "START_FIRST_BRANCH_MOVED")
    revised = bytearray(changed)
    displacement = struct.unpack_from("<h", body, first_if["payload"])[0]
    struct.pack_into("<h", revised, first_if["payload"], displacement + delta)
    revised = bytes(revised)
    _require(toolchain.sha(revised) == new_sha, "START_BODY_RESULT")
    new_branches = _branches(revised)
    _require([target for _, target, op in new_branches if op == 0x9D]
             == [target + delta for target in expected_targets], "START_NEW_BRANCH_TARGETS")
    rank_start = 464 if forward else 470
    labels_start = 547 if forward else 553
    _require(revised[rank_start + delta:labels_start + delta] == body[rank_start:labels_start]
             and revised[labels_start + delta:] == body[labels_start:], "START_SUFFIX_CHANGED")
    header = bytearray(stream[:function["code_off"]])
    struct.pack_into("<H", header, function["code_len_off"], len(revised))
    new_stream = (emit.enc_constant_pool(updated_pool) + bytes(header)[pool_end:]
                  + revised + stream[function["nxt"]:])
    return _emit_stream(data, tag, new_stream)


def physical_edge(before: bytes) -> bytes:
    _pin(before, "700598")
    result = _physical_rewrite(before, True)
    _pin(result, "e620")
    _other_tags_unchanged(before, result, START)
    _require(_physical_rewrite(result, False) == before, "PHYSICAL_INVERSE")
    return result


def predicate_edge(before: bytes) -> bytes:
    _pin(before, "e620")
    _, _, _, _, body = _view(before, VISIBLE)
    tail = _caption_tail()
    _require(len(body) == 144 and toolchain.sha(body[:32]) == NATIVE_VISIBLE_SHA
             and body[32:] == tail, "PREDICATE_PREIMAGE")
    old = _levels_predicate()
    new = _range_predicate()
    at = 32
    _require(len(old) == len(new) and body[at:at + len(old)] == old, "PREDICATE_ANCHOR")
    revised = body[:at] + new + body[at + len(old):]
    _require(_branches(revised) == _branches(body), "PREDICATE_BRANCHES_CHANGED")
    result = _body_edge(before, "e620", "5f", body, revised)
    _require(revised[:at] + old + revised[at + len(new):] == body, "PREDICATE_INVERSE")
    return result


def derive_5f(e86e: bytes) -> tuple[bytes, list[dict]]:
    current = e86e
    facts = []
    for name, transform in (("700598", caption_edge), ("e620", physical_edge),
                            ("5f", predicate_edge)):
        current = transform(current)
        facts.append({"name": name, "bytes": len(current), "sha256": toolchain.sha(current),
                      "inverse_matches_input": True, "branch_and_tag_guards": True})
    return current, facts
