"""Derive the supported PARTY movie from its owned original, without I/O."""
from __future__ import annotations

import struct
from typing import NamedTuple

from game_input_profile import FS_PARTY_MOVIE, FS_PARTY_OUTPUT, PARTY_MOVIE

from ui.codec import gfx_codec as codec
from ui.codec import toolchain

from . import lobby_action_tails as safety
from . import lobby_base_layout as enc
from . import party_panel_interactions as authored

PINS = {
    "donor": PARTY_MOVIE.pin,
    "rank": (65205, "3DED041A9DF8CC9020302CF30E3B1A2BC5AB979121653174E493797F5FEAB9F5"),
    "party": (81255, "03B34EA43531AD3CD86E817BBB385F43E69C450665B7C9638DE4BEE37B9F3446"),
    "open": (81276, "01F00B2DD209E24BCDAF76F11E620C4C6B600BC75AE2D7CEACCE5ECDFF2D0196"),
    "callbacks": (83683, "8A772186B6D336700D9996B0162D440F78672C19619F5B9E179B2D11123B2EEB"),
}
POOL_SHA256 = "DDB3117528B865D28601E47414427D5E2E17D5BE96EFC5DAAAF271D883687E7D"
RANK_HELPER_SHA256 = "3D048FC2A9AF7F8004807033422F6059910093B4070E0BEB2F75E6DA5E87D04A"
RANK_TAIL_SHA256 = "F898EABCB96F7865D16EEFCBD71528BF745E1E3ABCEC5267CE36FB9D3AF125D8"
ROLLOVER_SHA256 = "AE0677AD83BE36205BC812110007B9E784156F232229196749CD2B64F9B9E5DF"
FS_ROLLOUT_SHA256 = "5261C97A801D39D88E5933033FDE3F302D968531A74B1989C89D1D9DE29307F5"
RANK = "LssProjectCompanionRank"
INIT = "InitPlayer"
DUPLICATE = "Receive_DuplicateMovieClip"


class PartyProfile(NamedTuple):
    pins: dict[str, tuple[int, str]]
    pool: tuple[int, str]
    init_layout: tuple[int, ...]
    init_return: bytes
    init_index_register: int | None
    preserve_native: bool
    rollover_sha256: str
    rank_tail: tuple[int, str]
    rank_helper: tuple[int, str]
    duplicate_before_copy: int | None


STANDALONE = PartyProfile(
    pins=PINS,
    pool=(298, POOL_SHA256),
    init_layout=(0x2D6F, 0x2D75, 17978, 0x6572, 0x6598, 0x659A, 1096),
    init_return=b"\x96\x02\x00\x08\x9b\x1c\x3e",
    init_index_register=None,
    preserve_native=False,
    rollover_sha256=ROLLOVER_SHA256,
    rank_tail=(157, RANK_TAIL_SHA256),
    rank_helper=(1552, RANK_HELPER_SHA256),
    duplicate_before_copy=None,
)
FINAL_STAND = PartyProfile(
    pins={
        "donor": FS_PARTY_MOVIE.pin,
        "rank": (67262, "6881F827114C101DAF20090B149223052CCC317338456A868961409B3D0B4206"),
        "party": FS_PARTY_OUTPUT,
    },
    pool=(282, "4BE4F5D2B9E3E2543EA86B9B313DF102194E1C29CF1BCC9878C0C09565F9A02A"),
    init_layout=(11631, 11637, 20043, 27086, 27130, 27132, 1736),
    init_return=b"\x96\x02\x00\x04\x02\x3e",
    init_index_register=1,
    preserve_native=True,
    rollover_sha256="F7908A21EC000A4F84509D78CC6CDDA143D70B52F893EC0A1EEE251AD7F11038",
    rank_tail=(219, "2C79201AA69BC76B4830C3B32DFA0283D50760618258F6F3416C27D298436904"),
    rank_helper=(1434, "C17A8696BD6B3C2B45D1311C29AD1D62FF7FED372E03F99F59EF60D8CEBD0D6A"),
    duplicate_before_copy=30,
)


def _require(condition: bool, reason: str) -> None:
    toolchain.require(condition, "PARTY_" + reason)


def _pin(data: bytes, name: str, profile: PartyProfile = STANDALONE) -> None:
    size, digest = profile.pins[name]
    _require(len(data) == size and toolchain.sha(data) == digest, name.upper() + "_IDENTITY_MISMATCH")


def _function(stream: bytes, name: str) -> dict:
    matches = codec.find_function_actions(stream, (name,))
    _require(len(matches) == 1 and matches[0]["nxt"] <= len(stream), "FUNCTION_NOT_UNIQUE_" + name)
    return matches[0]


def _view(data: bytes, profile: PartyProfile = STANDALONE):
    try:
        _require(len(data) >= 8 and data[:4] == b"GFX\x08"
                 and struct.unpack_from("<I", data, 4)[0] == len(data), "MOVIE_HEADER")
        movie = codec.Movie(data)
        _require(len(movie.tags) == 273 and movie.tags[-1].code == 0, "TAG_CENSUS")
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
        root_branches = safety._branches(stream)
        actions = codec.iter_actions(stream)
        pools = [action for action in actions if action["op"] == 0x88]
        _require(len(pools) == 1 and pools[0]["off"] == 0, "POOL_NOT_UNIQUE")
        pool_bytes = stream[pools[0]["off"]:pools[0]["nxt"]]
        pool = enc.read_pool(stream)
        _require((len(pool), toolchain.sha(pool_bytes)) == profile.pool
                 and enc.enc_constant_pool(pool) == pool_bytes, "POOL_IDENTITY_MISMATCH")
        return movie, tag, stream, root_branches
    except (ValueError, IndexError, struct.error, SystemExit) as exc:
        raise toolchain.Refusal("PARTY_PARSE_REFUSED", str(exc)) from exc


def _other_tags(before: bytes, after: bytes, profile: PartyProfile = STANDALONE) -> None:
    old, old_tag, _, _ = _view(before, profile)
    new, new_tag, _, _ = _view(after, profile)
    _require(old.first_tag == new.first_tag and before[:4] == after[:4]
             and before[8:old.first_tag] == after[8:new.first_tag], "HEADER_CHANGED")
    index = old.tags.index(old_tag)
    _require(index == new.tags.index(new_tag) and len(old.tags) == len(new.tags)
             and all(a.raw == b.raw for i, (a, b) in enumerate(zip(old.tags, new.tags)) if i != index),
             "OTHER_TAG_CHANGED")


def _no_pool_references(body: bytes) -> None:
    """Validate generated Push operands and reject pool operations/references."""
    safety._branches(body)
    for action in codec.iter_actions(body):
        _require(action["op"] != 0x88, "GENERATED_CONSTANT_POOL")
        if action["op"] != 0x96:
            continue
        pos, end = action["payload"], action["nxt"]
        while pos < end:
            kind = body[pos]
            pos += 1
            _require(kind not in (8, 9), "GENERATED_POOL_REFERENCE")
            if kind == 0:
                terminator = body.find(b"\0", pos, end)
                _require(terminator >= pos, "GENERATED_PUSH_STRING")
                pos = terminator + 1
            else:
                sizes = {1: 4, 2: 0, 3: 0, 4: 1, 5: 1, 6: 8, 7: 4}
                _require(kind in sizes, "GENERATED_PUSH_KIND")
                pos += sizes[kind]
            _require(pos <= end, "GENERATED_PUSH_BOUNDS")
        _require(pos == end, "GENERATED_PUSH_TRAILING")


def _row_index(profile: PartyProfile) -> bytes:
    if profile.init_index_register is None:
        return authored.variable("arrayIndex")
    return authored.push(enc.reg(profile.init_index_register))


def _rank_tail(profile: PartyProfile = STANDALONE) -> bytes:
    index = _row_index(profile)
    is_companion = (index + authored.number(1) + b"\x49"
                    + index + authored.number(2) + b"\x49\x11")
    row = authored.variable("mc")
    rank_visible = authored.variable("isInvite") + bytes([enc.NOT])
    if profile.preserve_native:
        row = authored.variable("g_partyMCArray") + index + bytes([enc.GETMEMBER])
        rank_visible = authored.member(authored.member(row, "rank_txt"), "_visible")
    capture = (row + authored.literal("lssNativeRankVisible")
               + rank_visible + b"\x4F"
               + enc.call_function_actions(RANK, [index]) + bytes([enc.POP]))
    if profile.preserve_native:
        capture = authored.guarded(authored.defined(row), capture)
    tail = authored.guarded(is_companion, capture)
    _require((len(tail), toolchain.sha(tail)) == profile.rank_tail, "RANK_TAIL_IDENTITY")
    _no_pool_references(tail)
    return tail


def _rank_helper(profile: PartyProfile = STANDALONE) -> bytes:
    variable, member, equal = authored.variable, authored.member, authored.equal
    defined, local, guarded = authored.defined, authored.local, authored.guarded

    def set_local(name: str, value: bytes) -> bytes:
        return authored.literal(name) + value + b"\x1d"

    def same_type(value: bytes, expected: str) -> bytes:
        return equal(value + b"\x44", authored.literal(expected))

    index, one, two = authored.push(enc.reg(1)), authored.number(1), authored.number(2)
    done = authored.push(b"\x03") + b"\x3e"
    mc, owner, control, clip = (variable(name) for name in ("mc", "owner", "control", "levelClip"))
    info, boxes = member(owner, "last_stand_info_mc"), member(owner, "g_dropDownBoxes")
    label_visible = member(member(clip, "label_txt"), "_visible")
    selected_visible = member(member(clip, "selected_item_mc"), "_visible")
    visible = (label_visible + selected_visible + b"\x11" + member(clip, "_visible") + b"\x10"
               + member(info, "_visible") + b"\x10")
    project_rank = (member(mc, "rank_txt") + authored.literal("_visible") + member(mc, "lssNativeRankVisible")
                    + variable("levelVisible") + bytes([enc.NOT, 0x10, 0x4F]))
    clip_body = set_local("levelVisible", visible)
    if profile.preserve_native:
        clip_body += project_rank
    for condition in reversed((defined(clip), equal(clip, variable("expectedClip")),
                               same_type(label_visible, "boolean"), same_type(selected_visible, "boolean"))):
        clip_body = guarded(condition, clip_body)
    get_mc = authored.number(0) + control + authored.literal("GetMC") + bytes([enc.CALLMETHOD])
    control_row = index if profile.preserve_native else variable("controlRow")
    expected = authored.choose(equal(control_row, one), member(info, "ai1lev_dropdown"),
                               member(info, "ai2lev_dropdown"))
    control_body = local("levelClip", get_mc) + local("expectedClip", expected) + clip_body
    control_body = guarded(same_type(member(control, "GetMC"), "function"), control_body)
    control_body = guarded(defined(control), control_body)
    box_index = control_row + authored.number(3) + b"\x47"
    owner_body = local("control", boxes + box_index + bytes([enc.GETMEMBER])) + control_body
    parent = member(mc, "_parent")
    parent2 = member(parent, "_parent")
    for condition in reversed((defined(owner), equal(member(owner, "party_panel_mc"), parent2),
                               equal(member(member(owner, "party_panel_mc"), "party_mc"), parent),
                               defined(info), defined(boxes), member(boxes, "length") + box_index + b"\x67")):
        owner_body = guarded(condition, owner_body)
    is_companion = equal(index, one) + equal(index, two) + b"\x11"
    body = guarded(is_companion + bytes([enc.NOT]), done)
    body += local("mc", variable("g_partyMCArray") + index + bytes([enc.GETMEMBER]))
    body += guarded(defined(mc) + bytes([enc.NOT]), done)
    body += guarded(same_type(member(mc, "lssNativeRankVisible"), "boolean") + bytes([enc.NOT]), done)
    body += local("levelVisible", authored.push(b"\x05\x00"))
    body += local("owner", member(parent2, "_parent"))
    if not profile.preserve_native:
        body += local("controlRow", authored.companion_control_row(owner, index))
    body += owner_body
    if not profile.preserve_native:
        body += project_rank
    body += done
    _no_pool_references(body)
    helper = enc.enc_define_function2(RANK, 1, 2, 0x2A, [(1, "arrayIndex")], body)
    _require((len(helper), toolchain.sha(helper)) == profile.rank_helper, "RANK_HELPER_IDENTITY")
    return helper


def _definition(stream: bytes, name: str) -> bytes:
    hit = _function(stream, name)
    return stream[hit["off"]:hit["nxt"]]


def rank_edge(original: bytes, profile: PartyProfile = STANDALONE) -> tuple[bytes, dict]:
    _pin(original, "donor", profile)
    movie, tag, stream, root_branches = _view(original, profile)
    _require(RANK.encode("ascii") not in original, "RANK_ALREADY_PRESENT")
    init = _function(stream, INIT)
    _require((tag.off, tag.body, tag.len, tag.body + init["off"],
              tag.body + init["code_len_off"], tag.body + init["code_off"], init["code_len"]) == profile.init_layout,
             "INIT_LAYOUT")
    body = stream[init["code_off"]:init["nxt"]]
    return_at = len(body) - len(profile.init_return)
    init_actions = codec.iter_actions(body)
    if profile.init_index_register is not None:
        first_argument = init["payload"] + len(INIT) + 1 + 5
        register = profile.init_index_register
        _require(init["op"] == 0x8E
                 and stream[first_argument:init["code_off"]].startswith(bytes([register]) + b"arrayIndex\0")
                 and all(action["op"] != 0x87 or body[action["payload"]] != register
                         for action in init_actions), "INIT_ROW_REGISTER")
    native_branches = safety._branches(body)
    _require(sum(action["op"] == 0x3E for action in init_actions) == 1
             and body[return_at:] == profile.init_return
             and all(source < return_at and target < return_at for source, target, _ in native_branches),
             "INIT_RETURN_OR_BRANCH")
    insertion = init["code_off"] + return_at
    for point in (init["off"], insertion):
        _require(all((source >= point) == (target >= point) for source, target, _ in root_branches),
                 "ROOT_BRANCH_CROSSES_INSERTION")
    native_getter = _definition(stream, authored.GETTER)
    rollover = _definition(stream, "OnWargearRollOver")
    _require(toolchain.sha(rollover) == profile.rollover_sha256, "NATIVE_ROLLOVER_IDENTITY")
    tail, helper = _rank_tail(profile), _rank_helper(profile)
    changed = bytearray(stream[:insertion] + tail + stream[insertion:])
    struct.pack_into("<H", changed, init["code_len_off"], len(body) + len(tail))
    changed = bytes(changed[:init["off"]]) + helper + bytes(changed[init["off"]:])
    result = safety._emit_stream(original, tag, changed)
    _pin(result, "rank", profile)
    new_movie, new_tag, new_stream, new_root = _view(result, profile)
    _other_tags(original, result, profile)
    _require(new_tag.len == tag.len + len(tail) + len(helper)
             and len(new_movie.tags) == len(movie.tags), "RANK_TAG_LENGTH")
    delta = len(helper) + len(tail)
    _require([(source - delta, target - delta, op) for source, target, op in new_root] == root_branches,
             "RANK_ROOT_BRANCH_SHIFT")
    new_init = _function(new_stream, INIT)
    new_body = new_stream[new_init["code_off"]:new_init["nxt"]]
    safety._branches(new_body)
    _require(new_body == body[:return_at] + tail + body[return_at:]
             and _definition(new_stream, authored.GETTER) == native_getter
             and _definition(new_stream, "OnWargearRollOver") == rollover, "RANK_NATIVE_CHANGED")
    normalized = bytearray(new_stream[:init["off"]] + new_stream[init["off"] + len(helper):])
    normalized = normalized[:insertion] + normalized[insertion + len(tail):]
    struct.pack_into("<H", normalized, init["code_len_off"], len(body))
    _require(bytes(normalized) == stream and safety._emit_stream(result, new_tag, bytes(normalized)) == original,
             "RANK_INVERSE")
    return result, {"bytes": len(result), "sha256": toolchain.sha(result), "tail_bytes": len(tail),
                    "tail_sha256": toolchain.sha(tail), "helper_bytes": len(helper),
                    "helper_sha256": toolchain.sha(helper), "pool_independent": True,
                    "other_tags_identical": 272, "native_getter_unchanged": True,
                    "inverse_matches_input": True, "branch_bounds_checked": True}


def _insert_function(stream: bytes, name: str, at: int, addition: bytes) -> bytes:
    hit = _function(stream, name)
    body = stream[hit["code_off"]:hit["nxt"]]
    old_branches = safety._branches(body)
    actions = codec.iter_actions(body)
    _require(at in {action["off"] for action in actions} and len(body) + len(addition) <= 65535,
             "FUNCTION_INSERTION_BOUNDARY")
    changed = bytearray(body[:at] + addition + body[at:])
    for action in actions:
        if action["op"] in (0x99, 0x9D):
            target = action["nxt"] + struct.unpack_from("<h", body, action["payload"])[0]
            source_shift = len(addition) if action["off"] >= at else 0
            target_shift = len(addition) if target > at else 0
            displacement = target + target_shift - action["nxt"] - source_shift
            struct.pack_into("<h", changed, action["payload"] + source_shift, displacement)
    safety._branches(bytes(changed))
    for source, target, _ in safety._branches(stream):
        _require((source >= hit["nxt"]) == (target >= hit["nxt"]), "ROOT_BRANCH_CROSSES_FUNCTION")
    _require(len(old_branches) <= len(safety._branches(bytes(changed))), "FUNCTION_BRANCH_LOST")
    result = bytearray(stream[:hit["code_off"]] + changed + stream[hit["nxt"]:])
    struct.pack_into("<H", result, hit["code_len_off"], len(changed))
    return bytes(result)


def _host_ready_tooltip_tail(profile: PartyProfile) -> bytes:
    """Restore the host skull ready_mc tooltip after InitPlayer (pool-free)."""
    tooltip_id = "$65002029" if profile.preserve_native else "$65001027"
    party = authored.variable("party_mc")
    host_row = authored.member(party, "party_member_01_mc")
    ready = authored.member(host_row, "ready_mc")
    generic = authored.member(authored.variable("TooltipType"), "TypeGeneric")
    body = (
        authored.set_member(ready, "tooltip_type", generic)
        + authored.set_member(ready, "tooltip_description", authored.literal(tooltip_id))
    )
    return authored.guarded(
        authored.defined(party),
        authored.guarded(
            authored.defined(host_row),
            authored.guarded(authored.defined(ready), body),
        ),
    )


def interaction_edge(original: bytes, profile: PartyProfile = STANDALONE) -> tuple[bytes, dict]:
    _pin(original, "rank", profile)
    _, tag, stream, _ = _view(original, profile)
    names = (authored.PASSIVE_HANDLER, authored.PASSIVE_HERO_HELPER, authored.HELPER)
    callback_edges = {}
    if profile.preserve_native:
        from ui.final_stand import final_stand_local_party as fs_party
        from ui.final_stand import final_stand_party_wargear as fs_wargear

        names += (authored.SAVE_HINT_FIELD, authored.RESTORE_HINTS, fs_wargear.RENDER,
                  fs_wargear.RECEIVE, fs_wargear.RECEIVE_LOCAL, fs_wargear.ROUTE_HOVER, *fs_party.FUNCTIONS)
        callback_edges = {name: fs_party.callback_edge(name) for name in fs_party.CALLBACKS}
        callback_edges["OnWargearRollOver"] += fs_wargear.rollover_edge()
        callback_edges["OnWargearRollOut"] = fs_wargear.rollout_edge()
        callback_edges[authored.GETTER] = fs_wargear.tooltip_edge()
    callbacks = {name: _definition(stream, name) for name in callback_edges}
    if profile.preserve_native:
        _require(toolchain.sha(callbacks["OnWargearRollOut"]) == FS_ROLLOUT_SHA256, "NATIVE_ROLLOUT_IDENTITY")
    _require(all(name.encode("ascii") not in original for name in names), "HELPER_ALREADY_PRESENT")
    native_getter = _definition(stream, authored.GETTER)
    rollover = _definition(stream, "OnWargearRollOver")
    init_definition, duplicate_definition = _definition(stream, INIT), _definition(stream, DUPLICATE)
    passive = enc.enc_define_function2(authored.PASSIVE_HANDLER, 0, 1, 0x2A, [], b"\x96\x01\x00\x03\x3e")
    helper = passive + authored.passive_hero_definition(profile.preserve_native)
    helper += authored.helper_definition(profile.preserve_native)
    if profile.preserve_native:
        helper += authored.reversible_hint_definitions() + fs_wargear.definitions() + fs_party.definitions()
    for name in names:
        function = _function(helper, name)
        _no_pool_references(helper[function["code_off"]:function["nxt"]])
    init = _function(stream, INIT)
    init_body = stream[init["code_off"]:init["nxt"]]
    return_at = len(init_body) - len(profile.init_return)
    _require(init_body[return_at:] == profile.init_return, "INIT_RETURN_CHANGED")
    index = _row_index(profile)
    tail = enc.call_function_actions(authored.HELPER, [index]) + bytes([enc.POP])
    if profile.preserve_native:
        tail += fs_wargear.refresh_host_row(index)
        tail += fs_party.refresh_host_level(index)
        tail += fs_party.refresh_peer_row(index)
    tail += _host_ready_tooltip_tail(profile)
    _no_pool_references(tail)
    changed = _insert_function(stream, INIT, return_at, tail)
    rows = authored.variable("g_partyMCArray")
    if profile.preserve_native:
        local_party = fs_party.init_player_edge(index)
        _no_pool_references(local_party)
        changed = _insert_function(changed, INIT, fs_party.INIT_VISUALS, local_party)
        is_companion = authored.equal(index, authored.number(1)) + authored.equal(index, authored.number(2)) + b"\x11"
        restore = authored.guarded(
            authored.all_of(is_companion, authored.defined(rows)),
            authored.restore_hints(rows + index + bytes([enc.GETMEMBER])))
        _no_pool_references(restore)
        changed = _insert_function(changed, INIT, 0, restore)
        for name, edge in callback_edges.items():
            _no_pool_references(edge)
            changed = _insert_function(changed, name, 0, edge)
    duplicate = _function(changed, DUPLICATE)
    dup_body = changed[duplicate["code_off"]:duplicate["nxt"]]
    dup_actions = codec.iter_actions(dup_body)
    return_indices = [i for i, action in enumerate(dup_actions) if action["op"] == 0x3E]
    _require(bool(return_indices) and return_indices[0] > 0, "DUPLICATE_RETURN_MISSING")
    success = dup_actions[return_indices[0] - 1]
    _require(dup_body[success["off"]:success["nxt"]] == b"\x96\x02\x00\x05\x01",
             "DUPLICATE_SUCCESS_CHANGED")
    refresh, restore = b"", b""
    for row in (1, 2):
        row_clip = rows + authored.number(row) + bytes([enc.GETMEMBER])
        owns_row = authored.equal(authored.member(authored.variable("source_mc"), "_parent"), row_clip)
        if profile.preserve_native:
            owns_row = authored.all_of(authored.defined(row_clip), owns_row)
            restore += authored.guarded(owns_row, authored.restore_hints(row_clip))
        refresh += authored.guarded(owns_row, enc.call_function(authored.HELPER, [enc.number(row)])
                                    + bytes([enc.POP]))
    _no_pool_references(refresh)
    if profile.preserve_native:
        _require(len(return_indices) == 2 and return_indices[-1] > 0, "DUPLICATE_FAILURE_MISSING")
        failure = dup_actions[return_indices[-1] - 1]
        _require(dup_body[failure["off"]:failure["nxt"]] == b"\x96\x02\x00\x05\x00", "DUPLICATE_FAILURE_CHANGED")
        _require(profile.duplicate_before_copy is not None
                 and any(action["op"] == 0x9D and action["nxt"] == profile.duplicate_before_copy
                         for action in dup_actions), "DUPLICATE_SOURCE_GUARD_CHANGED")
        _no_pool_references(restore)
        changed = _insert_function(changed, DUPLICATE, failure["off"], refresh)
    changed = _insert_function(changed, DUPLICATE, success["off"], refresh)
    if profile.preserve_native:
        changed = _insert_function(changed, DUPLICATE, profile.duplicate_before_copy, restore)
    helper_at = _function(changed, INIT)["off"]
    changed = changed[:helper_at] + helper + changed[helper_at:]
    safety._branches(changed)
    _require((authored.GETTER in callbacks or _definition(changed, authored.GETTER) == native_getter)
             and ("OnWargearRollOver" in callbacks or _definition(changed, "OnWargearRollOver") == rollover)
             and _definition(changed, RANK) == _definition(stream, RANK), "NATIVE_OR_RANK_CHANGED")
    normalized = changed
    originals = {INIT: init_definition, DUPLICATE: duplicate_definition, **callbacks}
    for name in (*names, *originals):
        hit = _function(normalized, name)
        old = originals.get(name, b"")
        normalized = normalized[:hit["off"]] + old + normalized[hit["nxt"]:]
    _require(normalized == stream, "INTERACTION_STREAM_INVERSE")
    result = safety._emit_stream(original, tag, changed)
    _pin(result, "party", profile)
    _, result_tag, _, _ = _view(result, profile)
    _other_tags(original, result, profile)
    _require(safety._emit_stream(result, result_tag, normalized) == original, "INTERACTION_MOVIE_INVERSE")
    return result, {"bytes": len(result), "sha256": toolchain.sha(result), "pool_independent": True,
                    "other_tags_identical": 272, "native_getter_unchanged": authored.GETTER not in callbacks,
                    "native_rollover_unchanged": "OnWargearRollOver" not in callbacks, "rank_helper_unchanged": True,
                    "inverse_matches_input": True, "branch_bounds_checked": True}


def derive(donor: bytes, profile: PartyProfile = STANDALONE) -> tuple[bytes, list[dict]]:
    rank, rank_facts = rank_edge(donor, profile)
    party, party_facts = interaction_edge(rank, profile)
    stages = [{"name": "rank", **rank_facts}, {"name": "party", **party_facts}]
    if profile.preserve_native:
        return party, stages
    open_movie, open_facts = derive_open_slots(party)
    movie, callback_facts = derive_lobby_click_callbacks(open_movie)
    return movie, [*stages, {"name": "open", **open_facts}, {"name": "callbacks", **callback_facts}]


OPEN_HINT_BODY_PIN = (10493, "C5BC6D49F7084EF730B50F4B4645C11B609445166B1D129F77273F8CF2FBDFEF")
OPEN_IS_AI = bytes.fromhex(
    "96 06 00 00 69 73 41 69 00 96 06 00 00 6D 6F 64 65 00 "
    "1C 96 05 00 07 02 00 00 00 49 3C")
OPEN_KIND_EXCLUSION = bytes.fromhex(
    "96 06 00 00 6B 69 6E 64 00 1C 96 05 00 07 04 00 00 00 49 12 10")


def _open_no_outer_crossing(stream: bytes, start: int, end: int) -> None:
    actions = codec.iter_actions(stream)
    safety._branches(stream)
    boundaries = {action["off"] for action in actions} | {len(stream)}
    _require(start in boundaries and end in boundaries, "OPEN_HELPER_BOUNDARIES")
    for action in actions:
        if action["op"] not in (0x99, 0x9D) or start <= action["off"] < end:
            continue
        target = action["nxt"] + struct.unpack_from("<h", stream, action["payload"])[0]
        _require(not start < target < end, "OPEN_OUTER_BRANCH_ENTERS_HELPER")
        _require(not ((action["off"] < start and target >= end) or
                      (action["off"] >= end and target <= start)), "OPEN_OUTER_BRANCH_CROSSES_HELPER")


def _open_insert(body: bytes, at: int) -> bytes:
    actions = codec.iter_actions(body)
    safety._branches(body)
    _require(at in {a["off"] for a in actions} and body[at:at + 1] == b"\x3c",
             "OPEN_INSERT_BOUNDARY")
    size = len(OPEN_KIND_EXCLUSION)
    changed = bytearray(body[:at] + OPEN_KIND_EXCLUSION + body[at:])
    for action in actions:
        if action["op"] not in (0x99, 0x9D):
            continue
        target = action["nxt"] + struct.unpack_from("<h", body, action["payload"])[0]
        _require(target != at, "OPEN_BRANCH_TARGETS_INSERTION")
        new_off = action["off"] + (size if action["off"] >= at else 0)
        new_target = target + (size if target > at else 0)
        new_next = new_off + action["nxt"] - action["off"]
        displacement = new_target - new_next
        _require(-32768 <= displacement <= 32767, "OPEN_BRANCH_RANGE")
        struct.pack_into("<h", changed, new_off + action["payload"] - action["off"], displacement)
    safety._branches(bytes(changed))
    return bytes(changed)


def _open_inverse_body(changed: bytes, at: int) -> bytes:
    size = len(OPEN_KIND_EXCLUSION)
    _require(changed[at:at + size] == OPEN_KIND_EXCLUSION, "OPEN_INVERSE_INSERTION")
    actions = codec.iter_actions(changed)
    safety._branches(changed)
    original = bytearray(changed[:at] + changed[at + size:])
    for action in actions:
        if action["op"] not in (0x99, 0x9D):
            continue
        _require(not at <= action["off"] < at + size, "OPEN_INVERSE_INSERTED_BRANCH")
        target = action["nxt"] + struct.unpack_from("<h", changed, action["payload"])[0]
        _require(not at <= target <= at + size, "OPEN_INVERSE_BRANCH_TARGET")
        old_off = action["off"] - (size if action["off"] >= at + size else 0)
        old_target = target - (size if target > at + size else 0)
        old_next = old_off + action["nxt"] - action["off"]
        displacement = old_target - old_next
        _require(-32768 <= displacement <= 32767, "OPEN_INVERSE_BRANCH_RANGE")
        struct.pack_into("<h", original, old_off + action["payload"] - action["off"], displacement)
    safety._branches(bytes(original))
    return bytes(original)


def _open_replace_helper(data: bytes, body: bytes) -> bytes:
    _, tag, stream, _ = _view(data)
    hit = _function(stream, authored.HELPER)
    _open_no_outer_crossing(stream, hit["off"], hit["nxt"])
    _require(len(body) <= 0xFFFF, "OPEN_HELPER_LENGTH")
    changed = bytearray(stream[:hit["code_off"]] + body + stream[hit["nxt"]:])
    struct.pack_into("<H", changed, hit["code_len_off"], len(body))
    return safety._emit_stream(data, tag, bytes(changed))


def derive_open_slots(data: bytes) -> tuple[bytes, dict]:
    """Route item 4 through native hint fallback and existing owned cleanup."""
    _pin(data, "party")
    movie, tag, stream, _ = _view(data)
    hit = _function(stream, authored.HELPER)
    body = stream[hit["code_off"]:hit["nxt"]]
    _require((len(body), toolchain.sha(body)) == OPEN_HINT_BODY_PIN, "OPEN_HELPER_IDENTITY")
    _require(body.count(OPEN_IS_AI) == 1, "OPEN_CLASSIFIER_UNIQUE")
    at = body.index(OPEN_IS_AI) + len(OPEN_IS_AI) - 1
    _open_no_outer_crossing(stream, hit["off"], hit["nxt"])
    changed_body = _open_insert(body, at)
    output = _open_replace_helper(data, changed_body)
    new_movie, new_tag, new_stream, _ = _view(output)
    new_hit = _function(new_stream, authored.HELPER)
    actual = new_stream[new_hit["code_off"]:new_hit["nxt"]]
    _require(actual == changed_body, "OPEN_HELPER_READBACK")
    _require(movie.tags.index(tag) == new_movie.tags.index(new_tag), "OPEN_ROOT_MOVED")
    _other_tags(data, output)
    restored = _open_inverse_body(actual, at)
    _require(restored == body and _open_replace_helper(output, restored) == data, "OPEN_MOVIE_INVERSE")
    _pin(output, "open")
    return output, {"baseline_sha256": PINS["party"][1], "bytes": len(output),
                    "sha256": toolchain.sha(output), "helper_inverse": True, "movie_inverse": True}


ALLOW_INVITE_RECEIVER = "Receive_SetLssAllowNativeOpenInvite"
RESOLVE_ROW_HELPER = "LssResolveLocalLobbyRow"
RESOLVE_SLOT_HELPER = "LssResolveLocalSlotKind"
ON_ITEM_CLICK_BODY_PIN = (36, "5FA7C18D0581FA1D68896941F1F47E1D875E63EF2D309C293A7099BC84AF1A3C")
ON_HERO_CLICK_BODY_PIN = (123, "D41ED1981DE96F503634F8C3EF03E43AA45192BC9C5EE5ADFACBCC63D839D411")
ON_HERO_CLICK_INSERT_AT = 74


def _remove_inserted(stream: bytes, name: str, at: int, expected: bytes) -> bytes:
    hit = _function(stream, name)
    changed = stream[hit["code_off"]:hit["nxt"]]
    size = len(expected)
    _require(changed[at:at + size] == expected, "CALLBACK_INVERSE_SLICE_" + name)
    actions = codec.iter_actions(changed)
    safety._branches(changed)
    original = bytearray(changed[:at] + changed[at + size:])
    for action in actions:
        if action["op"] not in (0x99, 0x9D):
            continue
        target = action["nxt"] + struct.unpack_from("<h", changed, action["payload"])[0]
        if at <= action["off"] < at + size:
            _require(at <= target <= at + size, "CALLBACK_INVERSE_INNER_TARGET_" + name)
            continue
        _require(not at <= target <= at + size, "CALLBACK_INVERSE_TARGET_" + name)
        old_off = action["off"] - (size if action["off"] >= at + size else 0)
        old_target = target - (size if target > at + size else 0)
        old_next = old_off + action["nxt"] - action["off"]
        disp = old_target - old_next
        _require(-32768 <= disp <= 32767, "CALLBACK_INVERSE_RANGE_" + name)
        struct.pack_into("<h", original, old_off + action["payload"] - action["off"], disp)
    safety._branches(bytes(original))
    restored = bytearray(stream[:hit["code_off"]] + original + stream[hit["nxt"]:])
    struct.pack_into("<H", restored, hit["code_len_off"], len(original))
    return bytes(restored)


def derive_lobby_click_callbacks(data: bytes) -> tuple[bytes, dict]:
    """Route companion hero edits and local party item clicks through C++ delegates."""
    _pin(data, "open")
    movie, tag, stream, _ = _view(data)
    _require(all(name.encode("ascii") not in data for name in (
        ALLOW_INVITE_RECEIVER, RESOLVE_ROW_HELPER, RESOLVE_SLOT_HELPER,
        "OnLssEditCompanion", "OnLssPartyItemClick")),
        "CALLBACKS_ALREADY_PRESENT")

    item_hit = _function(stream, "OnItemClick")
    hero_hit = _function(stream, "OnHeroClick")
    _require((item_hit["code_len"], toolchain.sha(stream[item_hit["code_off"]:item_hit["nxt"]])) == ON_ITEM_CLICK_BODY_PIN,
             "ON_ITEM_CLICK_IDENTITY")
    _require((hero_hit["code_len"], toolchain.sha(stream[hero_hit["code_off"]:hero_hit["nxt"]])) == ON_HERO_CLICK_BODY_PIN,
             "ON_HERO_CLICK_IDENTITY")
    _require(all((s >= item_hit["off"]) == (t >= item_hit["off"]) for s, t, _ in safety._branches(stream)),
             "ROOT_BRANCH_CROSSES_INSERT")

    bool_true = authored.push(b"\x05\x01")
    undef = authored.push(b"\x03")
    ret_undef = undef + b"\x3E"

    def _exec_cb(target: bytes, name: str, arg: bytes) -> bytes:
        return authored.call_method(authored.variable("FEMovieLoader"), "ExecuteCallback",
                                    (target, authored.literal(name), arg)) + bytes([enc.POP])

    # 1. Native open invite gate set by C++ after party callback binding.
    allow_body = authored.literal("g_lssAllowNativeOpenInvite") + authored.push(enc.reg(1)) + bool_true + b"\x66\x1D"
    _no_pool_references(allow_body)
    allow_def = enc.enc_define_function2(ALLOW_INVITE_RECEIVER, 1, 2, 0x2A, [(1, "allowed")], allow_body)

    # 2. Helpers resolving current matchmaking mode (0/1/2) and per-row slot kind (1..4).
    row_arg = authored.push(enc.reg(1))
    row_parent = authored.variable("lssRowParent")
    panel = authored.variable("lssPanel")
    owner = authored.variable("lssOwner")
    boxes = authored.variable("lssBoxes")
    mode_box = boxes + authored.number(1) + bytes([enc.GETMEMBER])
    parent_chain_guard = (
        authored.guarded(authored.defined(row_arg) + b"\x12", ret_undef)
        + authored.local("lssRowParent", authored.member(row_arg, "_parent"))
        + authored.local("lssPanel", authored.member(row_parent, "_parent"))
        + authored.local("lssOwner", authored.member(panel, "_parent"))
        + authored.guarded(authored.all_of(
            authored.defined(owner),
            authored.equal(authored.member(owner, "party_panel_mc"), panel),
            authored.equal(authored.member(panel, "party_mc"), row_parent),
        ) + b"\x12", ret_undef)
        + authored.local("lssBoxes", authored.member(owner, "g_dropDownBoxes"))
    )
    resolve_body = (
        parent_chain_guard
        + authored.guarded(authored.all_of(
            authored.defined(boxes),
            authored.number(1) + authored.member(boxes, "length") + b"\x48",
            authored.defined(mode_box),
        ) + b"\x12", ret_undef)
        + authored.call_method(mode_box, "GetSelectedItem") + b"\x3E"
    )
    _no_pool_references(resolve_body)
    resolve_def = enc.enc_define_function2(RESOLVE_ROW_HELPER, 1, 2, 0x2A, [(1, "row")], resolve_body)

    slot_row_idx = authored.push(enc.reg(2))
    is_slot_idx = (slot_row_idx + authored.number(1) + b"\x66"
                   + slot_row_idx + authored.number(2) + b"\x66\x11")
    slot_box_idx = authored.variable("lssSlotBoxIdx")
    slot_box = boxes + slot_box_idx + bytes([enc.GETMEMBER])
    slot_body = (
        authored.guarded(is_slot_idx + b"\x12", ret_undef)
        + parent_chain_guard
        + authored.local("lssSlotBoxIdx", authored.companion_control_row(owner, slot_row_idx)
                         + authored.number(1) + b"\x47")
        + authored.guarded(authored.all_of(
            authored.defined(boxes),
            slot_box_idx + authored.member(boxes, "length") + b"\x48",
            authored.defined(slot_box),
        ) + b"\x12", ret_undef)
        + authored.call_method(slot_box, "GetSelectedItem") + b"\x3E"
    )
    _no_pool_references(slot_body)
    slot_def = enc.enc_define_function2(
        RESOLVE_SLOT_HELPER, 2, 3, 0x2A, [(1, "row"), (2, "rowIdx")], slot_body)
    defs = allow_def + resolve_def + slot_def

    # 3. Prefix OnItemClick(mc): allow native invite only in authorized VANILLA or OPEN(4) AI row.
    mc = authored.push(enc.reg(1))
    idx_var = authored.variable("lssIdx")
    mode_var = authored.variable("lssMode")
    slot_var = authored.variable("lssSlot")
    allow_gate = authored.variable("g_lssAllowNativeOpenInvite") + bool_true + b"\x66"
    is_item_comp = (idx_var + authored.number(1) + b"\x66"
                    + idx_var + authored.number(2) + b"\x66\x11")
    allow_ai_open_item = authored.all_of(
        mode_var + authored.number(2) + b"\x66",
        is_item_comp,
        slot_var + authored.number(4) + b"\x66",
        allow_gate,
    )
    intercept_item = (
        mode_var + authored.number(1) + b"\x66"
        + authored.all_of(mode_var + authored.number(2) + b"\x66", allow_ai_open_item + b"\x12") + b"\x11"
        + allow_gate + b"\x12\x11"
    )
    fire_item = _exec_cb(mc, "OnLssPartyItemClick", idx_var + b"\x4B")
    item_prefix = (
        authored.local("lssIdx", enc.call_function_actions("GetItemIndex", [mc]))
        + authored.local("lssMode", enc.call_function_actions(RESOLVE_ROW_HELPER, [authored.member(mc, "_parent")]))
        + authored.local("lssSlot", undef)
        + authored.guarded(
            authored.all_of(mode_var + authored.number(2) + b"\x66", is_item_comp),
            authored.literal("lssSlot")
            + enc.call_function_actions(RESOLVE_SLOT_HELPER, [authored.member(mc, "_parent"), idx_var])
            + b"\x1D",
        )
        + authored.guarded(intercept_item,
                           authored.guarded(idx_var + authored.number(0) + b"\x48\x12", fire_item) + ret_undef)
    )
    _no_pool_references(item_prefix)

    # 4. Splice OnHeroClick(obj) at offset 74 (reg(1)=matched row index, reg(2)=obj).
    row_reg = authored.push(enc.reg(1))
    obj_reg = authored.push(enc.reg(2))
    is_companion_row = (row_reg + authored.number(1) + b"\x66"
                        + row_reg + authored.number(2) + b"\x66\x11")
    fire_edit = _exec_cb(obj_reg, "OnLssEditCompanion", row_reg + b"\x4B") + ret_undef
    allow_vanilla_hero = authored.all_of(mode_var + authored.number(0) + b"\x66", allow_gate)
    ai_hero_branch = (
        authored.local("lssSlot", enc.call_function_actions(
            RESOLVE_SLOT_HELPER, [authored.member(obj_reg, "_parent"), row_reg]))
        + authored.guarded(slot_var + authored.number(2) + b"\x66", fire_edit)
        + authored.guarded(
            authored.all_of(slot_var + authored.number(4) + b"\x66", allow_gate) + b"\x12",
            ret_undef,
        )
    )
    hero_splice = authored.guarded(
        is_companion_row,
        authored.local("lssMode", enc.call_function_actions(RESOLVE_ROW_HELPER, [authored.member(obj_reg, "_parent")]))
        + authored.guarded(mode_var + authored.number(2) + b"\x66", ai_hero_branch)
        + authored.guarded((mode_var + authored.number(2) + b"\x66" + allow_vanilla_hero + b"\x11") + b"\x12",
                           ret_undef),
    )
    _no_pool_references(hero_splice)

    changed = stream[:item_hit["off"]] + defs + stream[item_hit["off"]:]
    changed = _insert_function(changed, "OnItemClick", 0, item_prefix)
    changed = _insert_function(changed, "OnHeroClick", ON_HERO_CLICK_INSERT_AT, hero_splice)
    output = safety._emit_stream(data, tag, changed)

    new_movie, new_tag, new_stream, _ = _view(output)
    _require(movie.tags.index(tag) == new_movie.tags.index(new_tag), "CALLBACKS_ROOT_MOVED")
    _other_tags(data, output)
    _require(_definition(new_stream, ALLOW_INVITE_RECEIVER) == allow_def
             and _definition(new_stream, RESOLVE_ROW_HELPER) == resolve_def
             and _definition(new_stream, RESOLVE_SLOT_HELPER) == slot_def, "CALLBACK_DEFS_READBACK")

    inv = _remove_inserted(new_stream, "OnHeroClick", ON_HERO_CLICK_INSERT_AT, hero_splice)
    inv = _remove_inserted(inv, "OnItemClick", 0, item_prefix)
    a_hit = _function(inv, ALLOW_INVITE_RECEIVER)
    _require(a_hit["off"] == item_hit["off"] and inv[a_hit["off"]:a_hit["off"] + len(defs)] == defs,
             "CALLBACK_DEFS_INVERSE")
    inv = inv[:a_hit["off"]] + inv[a_hit["off"] + len(defs):]
    _require(inv == stream and safety._emit_stream(output, new_tag, inv) == data, "CALLBACKS_MOVIE_INVERSE")
    _pin(output, "callbacks")
    return output, {"baseline_sha256": PINS["open"][1], "bytes": len(output),
                    "sha256": toolchain.sha(output), "stream_inverse": True, "movie_inverse": True,
                    "callbacks_added": (ALLOW_INVITE_RECEIVER, RESOLVE_ROW_HELPER,
                                        RESOLVE_SLOT_HELPER, "OnLssEditCompanion",
                                        "OnLssPartyItemClick")}
