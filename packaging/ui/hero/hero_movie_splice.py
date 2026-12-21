"""Shared additive ActionScript splicing and donor verification for hero panels."""
from __future__ import annotations

import json
import re
import struct
from pathlib import Path

from movies.matchmaking_movie import movie_shape
from movies.lobby_base_stage import file_fact
from tables.last_stand_roster import first_reward_blueprint
from ui.codec import gfx_codec as codec
from ui.lobby import lobby_base_layout as emit
from ui.lobby import lobby_action_tails as actions
from ui.lobby import party_panel_interactions as avm
from ui.codec import toolchain


PUBLIC = toolchain.PUBLIC
ASSETS = PUBLIC / "assets/shared/ui/hero_selection"
LEVEL_ACTIONS = ASSETS / "hero_level.as"
REWARD_ACTIONS = ASSETS / "hero_rewards.as"
RANK_ACTIONS = ASSETS / "hero_rank.as"
STYLE_ACTIONS = ASSETS / "hero_level_style.as"

PUBLIC_RECEIVERS = (
    "Receive_SetLssHeroLevel",
    "Receive_ConfirmLssHeroLevel",
    "Receive_ClearLssHeroLevel",
    "Receive_SetLssHeroNextWargear",
    "Receive_BindLssCompanionHero",
    "Receive_UnbindLssCompanionHero",
)
STYLE_FUNCTIONS = (
    "LssAiStyleLevelButton",
    "LssAiStyleLevelDropdown",
    "LssFormatExperienceCaption",
    "LssApplyExperienceFields",
    "LssNativeRankArtControlsMatch",
    "LssAiLevelLayerDepth",
    "LssAiLevelLayerMatches",
    "LssAiPlaceLevelBelowHero",
)
RANK_HOOKS = ("LssCaptureNativeHeroRank", "LssRestoreHeroRankArt", "LssRenderHeroRankArt")
HIDE = "LssHideHeroSelect"
BEFORE_SHOW = "LssBeforeShowHeroSelect"
SELECT = "LssBeforeHeroSelection"
NATIVE_ACCEPT = "OnClickAccept"
NATIVE_CANCEL = "OnClickCancel"
READY = "LssOnHeroReady"
CANCEL = "LssOnHeroCancel"
COMPANION_BOUND = "LssOwnsCompanionHero"
PRESTIGE_BLOCKED = "LssHeroPrestigeBlocked"
HOST_PROFILE_ACTIONS = ("OnClickRandom", "OnRememberSelection", "OnResetProfile", "Receive_SetResetProfileVisible")
PRESTIGE_ACTIONS = (
    "OnClickPrestige",
    "OnAcceptPrestige",
    "OnConfirmPrestige",
    "OnCancelPrestige",
    "Receive_ShowPrestigeModePopup",
    "OnPrestigeRewardRollOver",
    "OnPrestigeRewardRollOut",
)
HERO_INFO = "Receive_PopulateHeroInfo"
AFTER_HERO_INFO = "LssAfterHeroInfo"
PRESTIGE_VISIBILITY = "Receive_ShowPrestigeButton"
AFTER_PRESTIGE_VISIBILITY = "LssAfterPrestigeVisibility"
CAN_ACCESS = "Receive_CanAccessHero"
AFTER_CAN_ACCESS = "LssAfterCanAccessHero"
PORTRAIT_ACCESS = "LssSyncPortraitHeroAccess"
REWARD_HOVER = "LssRouteNextWargearHover"
SELECTION_RECEIVERS = {
    "OnSelectDropDownItem": ("obj", "dropDownIndex", "index"),
    "Receive_SetDropDownSelection": ("dropDownIndex", "itemIndex"),
}
HOST_VISIBILITY_HELPERS = (
    "LssCaptureHostProfileVisibility",
    "LssHideHostProfileControls",
    "LssRestoreHostProfileVisibility",
)
REQUIRED_PROJECT_FUNCTIONS = (
    *PUBLIC_RECEIVERS,
    *STYLE_FUNCTIONS,
    *RANK_HOOKS,
    *HOST_VISIBILITY_HELPERS,
    HIDE,
    BEFORE_SHOW,
    SELECT,
    AFTER_HERO_INFO,
    AFTER_PRESTIGE_VISIBILITY,
    AFTER_CAN_ACCESS,
    PORTRAIT_ACCESS,
    REWARD_HOVER,
    READY,
    CANCEL,
    COMPANION_BOUND,
    PRESTIGE_BLOCKED,
)
SINGLE_OBJ_HEADER = b"\1\0\2\x2a\0\1obj\0"
CONSUME = avm.push(b"\x03") + b"\x3e"


def source_facts() -> dict[str, tuple[dict, tuple]]:
    return {
        key: file_fact(path, key)
        for key, path in {
            "splice": Path(__file__),
            "level_actions": LEVEL_ACTIONS,
            "reward_actions": REWARD_ACTIONS,
            "rank_actions": RANK_ACTIONS,
            "style_actions": STYLE_ACTIONS,
        }.items()
    }


def _root_action(movie: codec.Movie, label: str) -> tuple[int, bytes]:
    tags = [tag for tag in movie.tags if tag.code == 12]
    toolchain.require(len(tags) == 1, label + "_ROOT_ACTION")
    tag = tags[0]
    return movie.tags.index(tag), movie.d[tag.body:tag.body + tag.len]


def assemble(movie: codec.Movie, tags: list[bytes]) -> bytes:
    result = bytearray(movie.d[:movie.first_tag] + b"".join(tags))
    struct.pack_into("<I", result, 4, len(result))
    return bytes(result)


def empty_root_template(donor: bytes, label: str) -> bytes:
    movie = movie_shape(donor, label + "_TEMPLATE_DONOR")
    frame, _ = _root_action(movie, label)
    tags = [tag.raw for tag in movie.tags]
    tags[frame] = codec.emit_long_tag(12, b"\0")
    return assemble(movie, tags)


def _pool_entry(pool: list[str], name: str) -> bytes:
    index = pool.index(name)
    return bytes((8, index)) if index < 256 else emit.const(index)


def _pool_symbol(pool: list[str], name: str) -> bytes:
    return avm.push(_pool_entry(pool, name))


def _param_registers(stream: bytes, hit: dict, expected_names: tuple[str, ...], label: str) -> dict[str, int]:
    name = hit["name"]
    toolchain.require(hit["op"] == 0x8E, label, name)
    start = hit["payload"] + len(name) + 1
    end = hit["code_len_off"]
    toolchain.require(start + 5 <= end, label, name)
    count, regs, flags = struct.unpack_from("<HBH", stream, start)
    toolchain.require(count == len(expected_names) and regs == count + 1 and flags == 0x002A, label, name)
    pos = start + 5
    mapping = {}
    for expected in expected_names:
        toolchain.require(pos < end, label, name)
        reg = stream[pos]
        pos += 1
        zero = stream.find(b"\0", pos, end)
        toolchain.require(zero >= 0, label, name)
        param = stream[pos:zero].decode("ascii")
        toolchain.require(param == expected and 1 <= reg < regs and param not in mapping, label, name)
        mapping[param] = reg
        pos = zero + 1
    toolchain.require(pos == end and len(set(mapping.values())) == count, label, name)
    return mapping


def _portrait_routes(stream: bytes, pool: list[str], label: str) -> dict[str, tuple[int, int]]:
    integer = rb"\x96\x05\x00\x07(.{4})"
    between = b"\x4B" + _pool_symbol(pool, ";") + b"\x47"
    callback = _pool_symbol(pool, "OnSelectDropDownItem")
    after = (
        b"\x4B\x47" + callback + avm.push(emit.reg(1)) + avm.number(3)
        + _pool_symbol(pool, "FEMovieLoader") + bytes([emit.GETVAR]) + _pool_symbol(pool, "ExecuteCallback")
        + bytes([emit.CALLMETHOD, emit.POP])
    )
    dispatch = re.compile(integer + re.escape(between) + integer + re.escape(after), re.DOTALL)
    routes = {}
    for hit in codec.iter_actions(stream):
        name = hit.get("name", "")
        if not name.startswith("Click"):
            continue
        body = stream[hit["code_off"]:hit["nxt"]]
        if callback not in body:
            continue
        matches = dispatch.findall(body)
        toolchain.require(len(matches) == 1, label + "_PORTRAIT_DISPATCH", name)
        dropdown, item = matches[0]
        routes[name] = (struct.unpack("<I", dropdown)[0], struct.unpack("<I", item)[0])
    toolchain.require(
        bool(routes) and len(set(routes.values())) == len(routes)
        and len({dropdown for dropdown, _ in routes.values()}) == 1,
        label + "_PORTRAIT_ROUTES",
    )
    return routes


def _verify_native_hero_dropdown_zero(stream: bytes, pool: list[str], label: str) -> None:
    pool_end = 3 + struct.unpack_from("<H", stream, 1)[0]
    add_entry = _pool_entry(pool, "AddDropDownBox")
    hero_entry = _pool_entry(pool, "hero_dropdown_mc")
    add_pos = stream.find(add_entry, pool_end)
    hero_pos = stream.rfind(hero_entry, pool_end, add_pos) if add_pos > pool_end else -1
    toolchain.require(
        add_pos >= pool_end
        and stream.count(add_entry, pool_end) == 1
        and hero_pos >= pool_end
        and 0 < add_pos - hero_pos <= 32,
        label + "_HERO_DROPDOWN_ORDER",
    )


def _native_terminal_prefix(stream: bytes, pool: list[str], name: str, router: str, label: str) -> bytes:
    hits = codec.find_function_actions(stream, (name,))
    toolchain.require(len(hits) == 1, label + "_TERMINAL_CALLBACK", name)
    hit = hits[0]
    start = hit["payload"] + len(name) + 1
    anchor = avm.push(emit.reg(1))
    unpacked = (
        _pool_symbol(pool, "") + _pool_symbol(pool, name) + anchor
        + avm.number(3) + _pool_symbol(pool, "FEMovieLoader") + bytes([emit.GETVAR])
        + _pool_symbol(pool, "ExecuteCallback") + bytes([emit.CALLMETHOD, emit.POP])
    )
    packed = (
        avm.push(_pool_entry(pool, "") + _pool_entry(pool, name) + emit.reg(1) + emit.number(3)
                 + _pool_entry(pool, "FEMovieLoader"))
        + bytes([emit.GETVAR]) + _pool_symbol(pool, "ExecuteCallback")
        + bytes([emit.CALLMETHOD, emit.POP])
    )
    body = stream[hit["code_off"]:hit["nxt"]]
    toolchain.require(
        hit["op"] == 0x8E and stream[start:hit["code_len_off"]] == SINGLE_OBJ_HEADER
        and body in (unpacked, packed),
        label + "_TERMINAL_BODY",
        name,
    )
    return avm.guarded(emit.call_function_actions(router, [anchor]), CONSUME)


def _selection_prefixes(stream: bytes, label: str, *, has_portrait_routes: bool) -> tuple[dict[str, bytes], dict[str, tuple[int, int]]]:
    pool = emit.read_pool(stream)
    if has_portrait_routes:
        routes = _portrait_routes(stream, pool, label)
        native_dropdown = next(iter(routes.values()))[0]
    else:
        routes = {}
        _verify_native_hero_dropdown_zero(stream, pool, label)
        native_dropdown = 0
    bound = emit.call_function_actions(COMPANION_BOUND, [])
    prestige_blocked = emit.call_function_actions(PRESTIGE_BLOCKED, [])
    expected_guards = set(HOST_PROFILE_ACTIONS) | set(PRESTIGE_ACTIONS)
    found_guards = {hit["name"] for hit in codec.find_function_actions(stream, expected_guards)}
    toolchain.require(found_guards == expected_guards, label + "_HOST_GUARD_SET")

    prefixes = dict.fromkeys(HOST_PROFILE_ACTIONS, avm.guarded(bound, CONSUME))
    prefixes.update(dict.fromkeys(PRESTIGE_ACTIONS, avm.guarded(prestige_blocked, CONSUME)))
    prefixes["Receive_HideHeroSelect"] = emit.call_function_actions(HIDE, []) + bytes([emit.POP])
    prefixes["Receive_ShowHeroSelect"] = emit.call_function_actions(BEFORE_SHOW, []) + bytes([emit.POP])
    prefixes[NATIVE_ACCEPT] = _native_terminal_prefix(stream, pool, NATIVE_ACCEPT, READY, label)
    prefixes[NATIVE_CANCEL] = _native_terminal_prefix(stream, pool, NATIVE_CANCEL, CANCEL, label)
    for name, (_, item) in routes.items():
        prefixes[name] = emit.call_function_actions(SELECT, [avm.number(item)]) + bytes([emit.POP])
    for hit in codec.find_function_actions(stream, SELECTION_RECEIVERS):
        name = hit["name"]
        regs = _param_registers(stream, hit, SELECTION_RECEIVERS[name], label + "_SELECTION_RECEIVER")
        dropdown_param = regs["dropDownIndex"]
        item_param = regs["index"] if "index" in regs else regs["itemIndex"]
        dropdown = avm.push(emit.reg(dropdown_param))
        item = avm.push(emit.reg(item_param))
        update = emit.call_function_actions(SELECT, [item]) + bytes([emit.POP])
        is_hero = avm.equal(dropdown, avm.number(native_dropdown))
        prefix = avm.guarded(is_hero, update)
        if name == "OnSelectDropDownItem":
            # The native hero choice previews the roster item. Other user
            # dropdown actions can reach the host's saved army palette.
            is_exact_hero = dropdown + avm.number(native_dropdown) + b"\x66"  # StrictEquals
            prefix = avm.guarded(avm.all_of(bound, is_exact_hero + bytes([emit.NOT])), CONSUME) + prefix
        prefixes[name] = prefix
    toolchain.require(SELECTION_RECEIVERS.keys() <= prefixes.keys(), label + "_SELECTION_RECEIVER_SET")
    reward_callbacks = {"OnRewardRollOver": True, "OnRewardRollOut": False}
    for hit in codec.find_function_actions(stream, reward_callbacks):
        name = hit["name"]
        start = hit["payload"] + len(name) + 1
        toolchain.require(
            hit["op"] == 0x8E and stream[start:hit["code_len_off"]] == SINGLE_OBJ_HEADER,
            label + "_REWARD_HOVER_CALLBACK",
            name,
        )
        handler = emit.call_function_actions(
            REWARD_HOVER, [avm.push(emit.reg(1)), avm.push(bytes((5, int(reward_callbacks[name]))))]
        )
        prefixes[name] = avm.guarded(handler, CONSUME)
    toolchain.require(reward_callbacks.keys() <= prefixes.keys(), label + "_REWARD_CALLBACK_SET")
    return prefixes, routes


def _native_presentation_tails(stream: bytes, label: str) -> dict[str, bytes]:
    hits = codec.find_function_actions(stream, (HERO_INFO,))
    toolchain.require(len(hits) == 1, label + "_INFO_RECEIVER")
    hit = hits[0]
    # DefineFunction2 preloads the native arguments object into register 1.
    start = hit["payload"] + len(HERO_INFO) + 1
    toolchain.require(
        hit["op"] == 0x8E and stream[start:hit["code_len_off"]] == b"\0\0\x0d\x26\0",
        label + "_INFO_ARGUMENTS",
    )
    tails = {
        HERO_INFO: emit.call_function_actions(AFTER_HERO_INFO, [avm.push(emit.reg(1))]) + bytes([emit.POP]),
        PRESTIGE_VISIBILITY: emit.call_function_actions(AFTER_PRESTIGE_VISIBILITY, []) + bytes([emit.POP]),
    }
    can_access = codec.find_function_actions(stream, (CAN_ACCESS,))
    toolchain.require(len(can_access) == 1, label + "_CAN_ACCESS_RECEIVER")
    if can_access[0]["nxt"] > can_access[0]["code_off"]:
        tails[CAN_ACCESS] = emit.call_function_actions(AFTER_CAN_ACCESS, []) + bytes([emit.POP])
    return tails


def _rank_texture(path: str, label: str) -> str:
    toolchain.require(
        path.isascii() and path.isprintable() and all(part not in ("", ".", "..") for part in path.split("/")),
        label + "_RANK_TEXTURE",
        path,
    )
    return "img://DATA:UI\\Textures\\" + path.replace("/", "\\")


def source(roster: bytes, label: str, *, ready_selector_items: tuple[int, ...] = ()) -> bytes:
    profile = json.loads(roster)
    experience = profile["required_xp_by_level"]
    declaration = "var g_lssExperienceThresholds = " + json.dumps(experience) + ";"
    if ready_selector_items:
        ready_items = ["var g_lssPortraitReadyItems = new Object();"]
        for item in ready_selector_items:
            toolchain.require(
                isinstance(item, int) and not isinstance(item, bool) and item >= 0,
                label + "_READY_SELECTOR_ITEM",
                str(item),
            )
            ready_items.append(f"g_lssPortraitReadyItems[{item}] = true;")
    else:
        ready_items = ["var g_lssPortraitReadyItems;"]
    reward_paths = ["var g_lssAuthoredRewardPaths = new Object();"]
    rank_art = ["var g_lssAuthoredRankArt = new Object();"]
    for row in profile["heroes"]:
        key = json.dumps(row["blueprint"].lower())
        levels = row["levels"]
        paths = [first_reward_blueprint(level) for level in levels]
        reward_paths.append(f"g_lssAuthoredRewardPaths[{key}] = {json.dumps(paths)};")
        art = [(_rank_texture(level["image"], label), _rank_texture(level["background"], label)) for level in levels]
        rank_art.append(f"g_lssAuthoredRankArt[{key}] = {json.dumps(art)};")
    authored = "\r\n".join([declaration, *ready_items, *reward_paths, *rank_art]).encode("ascii")
    fragments = [
        authored,
        LEVEL_ACTIONS.read_bytes(),
        REWARD_ACTIONS.read_bytes(),
        RANK_ACTIONS.read_bytes(),
        STYLE_ACTIONS.read_bytes(),
    ]
    return b"\r\n".join(fragments)


def derive_movie(
    donor: bytes,
    donor_pin: tuple[int, str],
    compiled: bytes,
    label: str,
    *,
    has_portrait_routes: bool,
    skin_tags: tuple[bytes, ...] | None = None,
) -> tuple[bytes, dict]:
    toolchain.require((len(donor), toolchain.sha(donor)) == donor_pin, label + "_DONOR_IDENTITY")
    native = movie_shape(donor, label + "_DONOR")
    compiled_movie = movie_shape(compiled, label + "_COMPILED")
    index, stream = _root_action(native, label)
    _, project = _root_action(compiled_movie, label + "_COMPILED")
    supplied = codec.find_function_actions(project, REQUIRED_PROJECT_FUNCTIONS)
    toolchain.require(
        len(supplied) == len(REQUIRED_PROJECT_FUNCTIONS)
        and {hit["name"] for hit in supplied} == set(REQUIRED_PROJECT_FUNCTIONS),
        label + "_PROJECT_FUNCTIONS",
    )
    native_names = {hit.get("name") for hit in codec.iter_actions(stream)}
    toolchain.require(
        all(hit.get("name") not in native_names for hit in codec.iter_actions(project) if hit.get("name")),
        label + "_FUNCTION_COLLISION",
    )
    prefixes, routes = _selection_prefixes(stream, label, has_portrait_routes=has_portrait_routes)
    tails = _native_presentation_tails(stream, label)
    patched = actions.splice_function_tails(actions.splice_function_prefixes(stream, prefixes), tails)
    without_tails = actions.splice_function_tails(patched, tails, inverse=True)
    toolchain.require(
        actions.splice_function_prefixes(without_tails, prefixes, inverse=True) == stream,
        label + "_ACTION_INVERSE",
    )
    frame = next(i for i, tag in enumerate(native.tags) if tag.code == 1)
    toolchain.require(index < frame, label + "_ROOT_FRAME")
    tags = [tag.raw for tag in native.tags]
    tags[index] = codec.emit_long_tag(12, patched)
    if skin_tags is not None:
        tags[frame:frame] = skin_tags
    tags.insert(index, codec.emit_long_tag(12, project))
    result = assemble(native, tags)
    after = movie_shape(result, label + "_RESULT")
    restored = [tag.raw for tag in after.tags]
    toolchain.require(restored.pop(index) == codec.emit_long_tag(12, project), label + "_PROJECT_READBACK")
    if skin_tags is not None:
        toolchain.require(tuple(restored[frame:frame + len(skin_tags)]) == skin_tags, label + "_SKIN_READBACK")
        del restored[frame:frame + len(skin_tags)]
    toolchain.require(restored[index] == codec.emit_long_tag(12, patched), label + "_ROUTING_READBACK")
    restored[index] = native.tags[index].raw
    toolchain.require(assemble(native, restored) == donor, label + "_EXACT_INVERSE")
    structure = {
        "native_hero_choices": routes,
        "prefixed_native_functions": list(prefixes),
        "native_presentation_tails": list(tails),
        "shared_level_style": ["LssAiStyleLevelButton", "LssAiStyleLevelDropdown"],
        "native_movie_exactly_recoverable": True,
    }
    if skin_tags is not None:
        structure["level_skin_tags"] = len(skin_tags)
    return result, structure
