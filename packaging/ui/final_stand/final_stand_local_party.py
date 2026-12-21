"""Present the LSS local party in the Final Stand party movie."""
from ui.lobby import lobby_base_layout as enc
from ui.lobby import party_panel_interactions as avm
from .final_stand_party_wargear import LOCAL_OWNER


RECEIVE = "Receive_LssFsShowLocalParty"
RECEIVE_HOST_LEVEL = "Receive_LssFsShowLocalHostLevel"
RECEIVE_HOST_CARD_CURRENT = "Receive_LssFsLocalHostCardCurrent"
RECEIVE_CUSTOM = "Receive_LssFsShowCustomCompanion"
RECEIVE_ROW_LEVEL = "Receive_LssFsShowPartyRowLevel"
RECEIVE_ROW_RANK = "Receive_LssFsShowPartyRowRank"
RECEIVE_PEER_WARGEAR = "Receive_LssFsShowPeerWargear"
APPLY_PEER_WARGEAR = "LssFsApplyPeerWargear"
APPLY_ROW_RANK = "LssFsApplyPartyRowRank"
PROJECT = "LssFsProjectLocalPartyRow"
PROJECT_WARGEAR = "LssFsProjectCompanionWargear"
LOCAL = "LssFsIsLocalPartyRow"
FUNCTIONS = (LOCAL, PROJECT_WARGEAR, APPLY_PEER_WARGEAR, APPLY_ROW_RANK, PROJECT, RECEIVE,
             RECEIVE_HOST_LEVEL, RECEIVE_HOST_CARD_CURRENT, RECEIVE_CUSTOM, RECEIVE_ROW_LEVEL,
             RECEIVE_ROW_RANK, RECEIVE_PEER_WARGEAR)
INIT_VISUALS = 0x01B4  # InitPlayer has parsed all 17 fields and looked up mc.
CALLBACKS = ("OnItemClick", "OnHeroClick", "OnWargearRollOver")
EDIT_CALLBACK = "OnLssFsEditCompanion"

CONFIG = "lssFsLocalParty"
NATIVE_ARGS = "lssFsNativePartyArguments"
NATIVE_VISUALS = "lssFsNativePartyVisuals"
PORTRAIT_TEXTURE = "lssFsLocalPartyPortrait"
NATIVE_HOST_LEVEL = "lssFsNativeHostLevel"
HOST_LEVEL = "lssFsHostLevelLabel"
ROW_LEVEL = "lssFsPartyRowLevelLabel"
NATIVE_ROW_LEVEL = "lssFsNativeRowLevelText"
NATIVE_ROW_RANK = "lssFsNativeRowRankArt"
ROW_RANK = "lssFsPartyRowRankArt"
ROW_RANK_GEM_TEX = "lssFsRowRankGemTexture"
ROW_RANK_BADGE_TEX = "lssFsRowRankBadgeTexture"
PEER_WARGEAR = "lssFsPeerWargearPaths"
PEER_WARGEAR_TEXTURE = "lssFsPeerWargearTexture"
CUSTOM_DATA = "lssFsCommittedCompanion"
CUSTOM_BUTTON = "lssFsCustomPortraitEnabled"
WARGEAR_TEXTURE = "lssFsCompanionWargearTexture"
WARGEAR_CELLS = 7

STOCK, SOLO, AI = (avm.number(i) for i in (0, 1, 2))
RANDOM, CUSTOM, EMPTY, OPEN = (avm.number(i) for i in (1, 2, 3, 4))
UNDEFINED = avm.push(b"\x03")
FALSE, TRUE = (avm.push(bytes([5, i])) for i in (0, 1))
DONE = UNDEFINED + b"\x3E"
EMPTY_TEXT = avm.literal("")


def _at(obj, key):
    return obj + key + bytes([enc.GETMEMBER])


def _row(index):
    return _at(avm.variable("g_partyMCArray"), index)


def _hero_clip(row):
    return avm.member(row, "hero_s_mc")


def _hero_button(index):
    buttons = _at(avm.variable("g_partyButtonsArray"), index)
    return _at(buttons, avm.member(avm.variable("PartyButtonEntry"), "HERO_BUTTON"))


def _array(*values):
    return b"".join(reversed(values)) + avm.number(len(values)) + b"\x42"


def _call(name, *args):
    return enc.call_function_actions(name, list(args)) + bytes([enc.POP])


def _not(value):
    return value + bytes([enc.NOT])


def _or(*values):
    return values[0] + b"".join(value + b"\x11" for value in values[1:])


def _defined_function(name, args, body):
    return enc.enc_define_function2(name, len(args), 1, 0x2A, [(0, arg) for arg in args], body)


def _is_companion(index):
    return _or(*(avm.equal(index, avm.number(i)) for i in (1, 2)))


def _config():
    return avm.member(avm.variable("party_mc"), CONFIG)


def _is_custom(config, index):
    return avm.all_of(avm.equal(_at(config, avm.number(0)), AI), avm.equal(_at(config, index), CUSTOM))


def _type_is(value, name):
    return avm.equal(value + b"\x44", avm.literal(name))


def _guest_readonly(row):
    owner = avm.member(avm.member(avm.member(row, "_parent"), "_parent"), "_parent")
    return avm.all_of(avm.defined(owner), avm.equal(avm.member(owner, "g_lssGuestReadOnly"), TRUE))


def init_player_edge(index):
    """Keep the latest native row for restoring FINAL STAND after local mode."""
    row = avm.variable("mc")
    native_args = _array(avm.variable("currentIndex"), avm.push(enc.reg(3)))
    capture = avm.set_member(row, NATIVE_ARGS, native_args)
    project = _call(PROJECT, index) + avm.push(enc.reg(2)) + b"\x3E"
    local_row = enc.call_function_actions(LOCAL, [index])
    return avm.guarded(avm.all_of(avm.defined(row), _is_companion(index)),
                       capture + avm.guarded(local_row, project))


def refresh_peer_row(index):
    """Capture native row rank and reapply non-invite peer overlays after native drawing."""
    row = avm.variable("mc")
    rank_clip = _host_level_clip(row)
    row_level = avm.member(row, ROW_LEVEL)
    rank_file, rank_bg = (avm.variable(n) for n in ("rankFileName", "rankBgFileName"))
    clear_stale = (
        avm.set_member(row, ROW_LEVEL, UNDEFINED)
        + avm.set_member(row, PEER_WARGEAR, UNDEFINED)
        + avm.set_member(row, ROW_RANK, UNDEFINED)
    )
    apply_level = avm.guarded(
        avm.all_of(avm.defined(rank_clip), _type_is(row_level, "string"), _not(avm.equal(row_level, EMPTY_TEXT))),
        avm.set_member(rank_clip, "text", row_level) + avm.set_member(rank_clip, "_visible", TRUE),
    )
    reapply = apply_level + _call(APPLY_PEER_WARGEAR, index, TRUE) + _call(APPLY_ROW_RANK, index, TRUE)
    body = avm.guarded(avm.defined(rank_clip), avm.set_member(row, NATIVE_ROW_LEVEL, avm.member(rank_clip, "text")))
    body += avm.guarded(
        avm.all_of(_type_is(rank_file, "string"), _type_is(rank_bg, "string")),
        avm.set_member(row, NATIVE_ROW_RANK, _array(rank_file, rank_bg)),
    )
    body += avm.set_member(row, ROW_RANK_GEM_TEX, UNDEFINED) + avm.set_member(row, ROW_RANK_BADGE_TEX, UNDEFINED)
    body += avm.choose(avm.variable("isInvite"), clear_stale, reapply)
    return avm.guarded(avm.defined(row), body)


def _host_level_clip(row):
    return avm.member(row, "rank_txt")


def refresh_host_level(index):
    """Capture the stock host label after InitPlayer has drawn the native row."""
    row = avm.variable("mc")
    hero, portrait, rank = (avm.variable(name) for name in ("heroName", "heroFileName", "rank"))
    native = avm.member(row, NATIVE_HOST_LEVEL)
    selected = avm.member(row, HOST_LEVEL)
    owner = avm.all_of(avm.variable("canSelectHero"), _not(avm.variable("isInvite")),
                       _not(avm.equal(portrait, avm.literal(""))))
    keep = avm.all_of(owner, avm.defined(_config()), avm.defined(native),
                      avm.equal(_at(native, avm.number(0)), hero),
                      avm.equal(_at(native, avm.number(1)), portrait))
    body = avm.guarded(_not(keep), avm.set_member(row, HOST_LEVEL, UNDEFINED))
    body += avm.set_member(row, NATIVE_HOST_LEVEL,
                           avm.choose(owner, _array(hero, portrait, rank), UNDEFINED))
    body += avm.guarded(avm.defined(selected), avm.set_member(_host_level_clip(row), "text", selected))
    return avm.guarded(avm.all_of(avm.equal(index, avm.number(0)), avm.defined(row)), body)


def _clear_host_level(row):
    native = avm.member(row, NATIVE_HOST_LEVEL)
    selected = avm.member(row, HOST_LEVEL)
    clip = _host_level_clip(row)
    owns_text = avm.all_of(avm.defined(native), avm.equal(avm.member(clip, "text"), selected))
    body = avm.guarded(owns_text, avm.set_member(clip, "text", _at(native, avm.number(2))))
    body += avm.set_member(row, HOST_LEVEL, UNDEFINED)
    return avm.guarded(avm.defined(selected), body)


def _receive_host_level():
    row, label = avm.variable("row"), avm.variable("label")
    body = avm.local("row", _row(avm.number(0)))
    accepted = TRUE + b"\x3E"
    body += avm.guarded(avm.equal(label, avm.literal("")), _clear_host_level(row) + accepted)
    ready = avm.all_of(_type_is(label, "string"), avm.defined(_config()),
                       avm.defined(avm.member(row, NATIVE_HOST_LEVEL)), avm.defined(_host_level_clip(row)))
    body += avm.guarded(_not(ready), FALSE + b"\x3E")
    body += avm.set_member(row, HOST_LEVEL, label) + avm.set_member(_host_level_clip(row), "text", label)
    return _defined_function(RECEIVE_HOST_LEVEL, ("label",), body + accepted)


def _receive_host_card_current():
    row = avm.variable("row")
    projected = avm.member(row, HOST_LEVEL)
    current = avm.all_of(
        _type_is(projected, "string"),
        avm.equal(avm.member(_host_level_clip(row), "text"), projected),
        avm.equal(avm.member(avm.variable("_level0"), LOCAL_OWNER), avm.variable("owner")),
    )
    body = avm.local("row", _row(avm.number(0))) + current + b"\x3E"
    return _defined_function(RECEIVE_HOST_CARD_CURRENT, ("owner",), body)


def callback_edge(name):
    """Scope native click and native item-hover callbacks to their stock rows."""
    subject = avm.push(enc.reg(1))
    if name == "OnItemClick":
        index = enc.call_function_actions("GetItemIndex", [subject])
    else:
        parent = avm.member(subject, "_parent")
        index = avm.choose(avm.equal(parent, _row(avm.number(1))), avm.number(1),
                           avm.choose(avm.equal(parent, _row(avm.number(2))), avm.number(2),
                                      avm.number(0)))
    if name == "OnHeroClick":
        scoped_index = avm.variable("lssFsLocalRowIndex")
        row = _row(scoped_index)
        active = avm.all_of(_is_custom(_config(), scoped_index), _not(_guest_readonly(row)),
                            avm.member(row, "_visible"), avm.equal(subject, _hero_clip(row)))
        payload = avm.choose(avm.equal(scoped_index, avm.number(1)), avm.literal("0"), avm.literal("1"))
        dispatch = avm.call_method(avm.variable("FEMovieLoader"), "ExecuteCallback",
                                   (subject, avm.literal(EDIT_CALLBACK), payload)) + bytes([enc.POP])
        local_row = enc.call_function_actions(LOCAL, [scoped_index])
        return avm.local("lssFsLocalRowIndex", index) + avm.guarded(local_row, avm.guarded(active, dispatch) + DONE)
    if name == "OnWargearRollOver":
        scoped_index = avm.variable("lssFsLocalRowIndex")
        local_row = enc.call_function_actions(LOCAL, [scoped_index])
        has_custom = avm.defined(avm.member(_row(scoped_index), CUSTOM_DATA))
        return avm.local("lssFsLocalRowIndex", index) + avm.guarded(avm.all_of(local_row, _not(has_custom)), DONE)
    return avm.guarded(enc.call_function_actions(LOCAL, [index]), DONE)


def _native_visual_fields(row):
    # InitPlayer owns other fields. Preserve these independently since that
    # callback does not set them.
    return (
        (row, "_visible"),
        (avm.member(row, "rank_image"), "_visible"),
        (avm.member(row, "voice_mc"), "_visible"),
        (avm.member(row, "btn_mc"), "useHandCursor"),
        (_hero_clip(row), "useHandCursor"),
    )


def _project_image(clip, owner, texture_field, uri, visible):
    changed = _not(avm.equal(uri, avm.member(owner, texture_field)))
    load = avm.call_method(clip, "loadMovie", (uri,)) + bytes([enc.POP])
    return avm.guarded(avm.all_of(visible, changed), load + avm.set_member(owner, texture_field, uri))


def _project_wargear():
    args = ("index", "showRandom", "customData", "restoreNative")
    index, show_random, custom_data, restore_native = (avm.variable(arg) for arg in args)
    row, source, copy, name = (avm.variable(arg) for arg in ("row", "source", "copy", "name"))
    config = _config()
    frame, portrait = (_at(config, avm.number(i)) for i in (6, 5))
    inset, scale = (_at(config, avm.number(i)) for i in (7, 8))
    cell_index = avm.variable("cell")
    cells = _at(avm.variable("g_partyWargearArray"), index)
    body = avm.local("row", _row(index))
    cell = avm.local("source", _at(cells, cell_index))
    project_cell = b""
    for layer, (prefix, uri) in enumerate(zip(avm.WARGEAR_LAYER_PREFIXES, (frame, portrait), strict=True)):
        project_cell += avm.local("name", avm.concat(avm.literal(prefix), cell_index))
        project_cell += avm.local("copy", _at(row, name))
        add = avm.call_method(source, "duplicateMovieClip", (name, avm.call_method(row, "getNextHighestDepth")))
        add += bytes([enc.POP]) + avm.local("copy", _at(row, name))
        image = avm.member(copy, "image")
        setup = avm.call_method(image, "loadMovie", (uri,)) + bytes([enc.POP])
        if layer == 1:
            setup += b"".join(avm.set_member(image, prop, value)
                              for prop, value in (("_x", inset), ("_y", inset),
                                                  ("_xscale", scale), ("_yscale", scale)))
        setup += avm.set_member(copy, "_visible", TRUE)
        add += avm.guarded(avm.defined(copy), setup)
        remove = avm.call_method(copy, "removeMovieClip") + bytes([enc.POP])
        project_cell += avm.choose(show_random, avm.guarded(_not(avm.defined(copy)), add),
                                   avm.guarded(avm.defined(copy), remove))

    # Use the original cell and image for each committed item. Local InitPlayer
    # refreshes exit before applying native textures, so cache until restoration.
    path = avm.variable("displayPath")
    custom_path = _at(custom_data, avm.concat(cell_index, avm.number(1)))
    project_cell += avm.local("displayPath", avm.choose(avm.defined(custom_data), custom_path, EMPTY_TEXT))
    visible = _not(avm.equal(path, EMPTY_TEXT))
    project_cell += _project_image(avm.member(source, "image"), source, WARGEAR_TEXTURE, path, visible)
    project_cell += avm.set_member(source, "_visible", visible)
    project_cell += avm.guarded(restore_native, avm.set_member(source, WARGEAR_TEXTURE, UNDEFINED))
    cell += avm.guarded(avm.all_of(avm.defined(source), avm.equal(avm.member(source, "_parent"), row)),
                        project_cell)
    body += avm.local("cell", avm.number(0)) + avm.cell_loop(cell)
    return _defined_function(PROJECT_WARGEAR, args, body + DONE)


def _project_hero_button(index, row, enabled):
    # The donor constructs a CustomButton around hero_s_mc. Use its normal
    # enable path so the existing hit area and mouse handling stay together.
    button = avm.variable("heroButton")
    previous = avm.equal(avm.member(row, CUSTOM_BUTTON), TRUE)
    changed = _not(avm.equal(previous, enabled))
    body = avm.local("heroButton", _hero_button(index))
    update = avm.call_method(button, "SetEnabled", (enabled,)) + bytes([enc.POP])
    update += avm.set_member(row, CUSTOM_BUTTON, enabled)
    body += avm.guarded(avm.all_of(changed, _type_is(avm.member(button, "SetEnabled"), "function")), update)
    return body + avm.set_member(_hero_clip(row), "useHandCursor", enabled)


def _apply_peer_wargear():
    index, force_reload, row, paths = (avm.variable(n) for n in ("index", "forceReload", "row", "peerPaths"))
    cells, cell_index, source, path = (avm.variable(n) for n in ("cells", "cell", "source", "displayPath"))
    body = avm.local("row", _row(index)) + avm.guarded(_not(avm.defined(row)), DONE)
    body += avm.local("peerPaths", avm.member(row, PEER_WARGEAR))
    body += avm.local("cells", _at(avm.variable("g_partyWargearArray"), index))
    body += avm.guarded(_not(avm.all_of(avm.defined(paths), avm.defined(cells))), DONE)
    visible = _not(avm.equal(path, EMPTY_TEXT))
    per_cell = avm.local("source", _at(cells, cell_index))
    cell_step = avm.guarded(force_reload, avm.set_member(source, PEER_WARGEAR_TEXTURE, UNDEFINED))
    cell_step += avm.local("displayPath", _at(paths, cell_index))
    cell_step += _project_image(avm.member(source, "image"), source, PEER_WARGEAR_TEXTURE, path, visible)
    cell_step += avm.set_member(source, "_visible", visible)
    per_cell += avm.guarded(avm.all_of(avm.defined(source), avm.equal(avm.member(source, "_parent"), row)), cell_step)
    body += avm.local("cell", avm.number(0)) + avm.cell_loop(per_cell)
    return _defined_function(APPLY_PEER_WARGEAR, ("index", "forceReload"), body + DONE)


def _apply_row_rank():
    index, force_reload, row, rank_art = (
        avm.variable(n) for n in ("index", "forceReload", "row", "rowRankArt")
    )
    rank_clip = avm.member(row, "rank_image")
    gem_clip = avm.member(rank_clip, "gem_mc")
    badge_clip = avm.member(rank_clip, "badge_mc")
    body = avm.local("row", _row(index)) + avm.guarded(_not(avm.defined(row)), DONE)
    body += avm.guarded(enc.call_function_actions(LOCAL, [index]), DONE)
    body += avm.local("rowRankArt", avm.member(row, ROW_RANK))
    ready = avm.all_of(
        avm.defined(rank_art), avm.defined(rank_clip), avm.defined(gem_clip), avm.defined(badge_clip)
    )
    body += avm.guarded(_not(ready), DONE)
    body += avm.guarded(
        force_reload,
        avm.set_member(row, ROW_RANK_GEM_TEX, UNDEFINED) + avm.set_member(row, ROW_RANK_BADGE_TEX, UNDEFINED),
    )
    body += _project_image(gem_clip, row, ROW_RANK_GEM_TEX, _at(rank_art, avm.number(0)), TRUE)
    body += _project_image(badge_clip, row, ROW_RANK_BADGE_TEX, _at(rank_art, avm.number(1)), TRUE)
    return _defined_function(APPLY_ROW_RANK, ("index", "forceReload"), body + DONE)


def _receive_row_rank():
    row_idx, gem_uri, badge_uri = (avm.variable(n) for n in ("rowIndex", "gemUri", "badgeUri"))
    row, native_rank = avm.variable("row"), avm.variable("nativeRank")
    rank_clip = avm.member(row, "rank_image")
    gem_clip = avm.member(rank_clip, "gem_mc")
    badge_clip = avm.member(rank_clip, "badge_mc")
    reject, accept = FALSE + b"\x3E", TRUE + b"\x3E"
    valid_row = avm.all_of(
        _type_is(row_idx, "number"), _or(*(avm.equal(row_idx, avm.number(i)) for i in (0, 1, 2)))
    )
    body = avm.guarded(
        _not(avm.all_of(valid_row, _type_is(gem_uri, "string"), _type_is(badge_uri, "string"))), reject
    )
    body += avm.local("row", _row(row_idx))
    ready = avm.all_of(avm.defined(row), avm.defined(rank_clip), avm.defined(gem_clip), avm.defined(badge_clip))
    body += avm.guarded(_not(ready), reject)
    clear_flow = (
        avm.set_member(row, ROW_RANK, UNDEFINED)
        + avm.set_member(row, ROW_RANK_GEM_TEX, UNDEFINED)
        + avm.set_member(row, ROW_RANK_BADGE_TEX, UNDEFINED)
        + avm.local("nativeRank", avm.member(row, NATIVE_ROW_RANK))
        + avm.guarded(
            avm.all_of(avm.defined(native_rank), _not(enc.call_function_actions(LOCAL, [row_idx]))),
            avm.call_method(gem_clip, "loadMovie", (_at(native_rank, avm.number(0)),))
            + bytes([enc.POP])
            + avm.call_method(badge_clip, "loadMovie", (_at(native_rank, avm.number(1)),))
            + bytes([enc.POP]),
        )
        + accept
    )
    clear = avm.all_of(avm.equal(gem_uri, EMPTY_TEXT), avm.equal(badge_uri, EMPTY_TEXT))
    body += avm.guarded(clear, clear_flow)
    body += avm.guarded(_not(avm.all_of(_image_uri(gem_uri), _image_uri(badge_uri))), reject)
    body += avm.set_member(row, ROW_RANK, _array(gem_uri, badge_uri)) + _call(APPLY_ROW_RANK, row_idx, FALSE)
    return _defined_function(RECEIVE_ROW_RANK, ("rowIndex", "gemUri", "badgeUri"), body + accept)


def _receive_peer_wargear():
    fields = tuple(f"gear{i}" for i in range(WARGEAR_CELLS))
    args = ("rowIndex", "enabled", *fields)
    row_idx, enabled = (avm.variable(n) for n in ("rowIndex", "enabled"))
    gear_vars = tuple(avm.variable(n) for n in fields)
    row = avm.variable("row")
    reject, accept = FALSE + b"\x3E", TRUE + b"\x3E"
    valid_row = avm.all_of(_type_is(row_idx, "number"), _or(*(avm.equal(row_idx, avm.number(i)) for i in (0, 1, 2))))
    body = avm.guarded(_not(avm.all_of(valid_row, _type_is(enabled, "boolean"))), reject)
    body += avm.local("row", _row(row_idx))
    body += avm.guarded(_not(avm.defined(row)), reject)
    clear_cells = b""
    cells_v, cell_i, src_v = (avm.variable(n) for n in ("cells", "cell", "source"))
    reset_cell = avm.local("source", _at(cells_v, cell_i))
    reset_cell += avm.guarded(avm.defined(src_v), avm.set_member(src_v, PEER_WARGEAR_TEXTURE, UNDEFINED))
    clear_cells += avm.guarded(avm.defined(cells_v), avm.local("cell", avm.number(0)) + avm.cell_loop(reset_cell))
    restore_args = avm.member(row, NATIVE_ARGS)
    reinit_native = avm.choose(
        avm.equal(row_idx, avm.number(0)),
        _call("InitPlayer", avm.number(0), avm.number(0), avm.number(0)),
        avm.guarded(avm.defined(restore_args),
                    _call("InitPlayer", row_idx, _at(restore_args, avm.number(0)), _at(restore_args, avm.number(1)))),
    )
    clear_flow = (avm.guarded(avm.defined(avm.member(row, PEER_WARGEAR)),
                              avm.local("cells", _at(avm.variable("g_partyWargearArray"), row_idx))
                              + clear_cells + avm.set_member(row, PEER_WARGEAR, UNDEFINED) + reinit_native)
                  + accept)
    body += avm.guarded(_not(enabled), clear_flow)
    strings = avm.all_of(*(_type_is(val, "string") for val in gear_vars))
    valid_urls = avm.all_of(*(_or(avm.equal(val, EMPTY_TEXT), _image_uri(val)) for val in gear_vars))
    body += avm.guarded(_not(avm.all_of(strings, valid_urls)), reject)
    body += avm.set_member(row, PEER_WARGEAR, _array(*gear_vars)) + _call(APPLY_PEER_WARGEAR, row_idx, FALSE) + accept
    return _defined_function(RECEIVE_PEER_WARGEAR, args, body)


def _receive_row_level():
    row_idx, label, row = (avm.variable(n) for n in ("rowIndex", "label", "row"))
    rank_clip = _host_level_clip(row)
    reject, accept = FALSE + b"\x3E", TRUE + b"\x3E"
    valid_row = avm.all_of(_type_is(row_idx, "number"), _or(*(avm.equal(row_idx, avm.number(i)) for i in (0, 1, 2))))
    body = avm.guarded(_not(avm.all_of(valid_row, _type_is(label, "string"))), reject)
    body += avm.local("row", _row(row_idx))
    body += avm.guarded(_not(avm.all_of(avm.defined(row), avm.defined(rank_clip))), reject)
    native_txt = avm.member(row, NATIVE_ROW_LEVEL)
    clear_lbl = (avm.set_member(row, ROW_LEVEL, UNDEFINED)
                 + avm.guarded(avm.defined(native_txt), avm.set_member(rank_clip, "text", native_txt))
                 + avm.guarded(avm.all_of(_not(avm.equal(row_idx, avm.number(0))), avm.defined(_config())),
                               avm.set_member(rank_clip, "_visible", FALSE))
                 + accept)
    body += avm.guarded(avm.equal(label, EMPTY_TEXT), clear_lbl)
    body += avm.set_member(row, ROW_LEVEL, label)
    body += avm.set_member(rank_clip, "text", label)
    body += avm.set_member(rank_clip, "_visible", TRUE) + accept
    return _defined_function(RECEIVE_ROW_LEVEL, ("rowIndex", "label"), body)


def _project():
    index, row, config = (avm.variable(arg) for arg in ("index", "row", "config"))
    custom, custom_data = (avm.variable(arg) for arg in ("isCustom", "customData"))
    prior = avm.member(row, NATIVE_VISUALS)
    visuals = _native_visual_fields(row)
    body = avm.local("row", _row(index)) + avm.local("config", _config())
    body += avm.guarded(_not(avm.all_of(avm.defined(row), avm.defined(config))), DONE)
    is_open = avm.all_of(avm.equal(_at(config, avm.number(0)), AI), avm.equal(_at(config, index), OPEN))
    body += avm.guarded(is_open, DONE)
    body += avm.guarded(_not(avm.defined(prior)), avm.set_member(
        row, NATIVE_VISUALS, _array(*(avm.member(target, key) for target, key in visuals))))
    body += avm.local("isCustom", _is_custom(config, index))
    body += avm.guarded(_not(custom), avm.set_member(row, CUSTOM_DATA, UNDEFINED))
    body += _project_hero_button(index, row, avm.all_of(custom, _not(_guest_readonly(row))))
    body += avm.guarded(avm.equal(_at(config, avm.number(0)), SOLO),
                        _call(PROJECT_WARGEAR, index, FALSE, UNDEFINED, FALSE)
                        + avm.set_member(row, "_visible", FALSE) + DONE)

    # Configuration order follows the receive arguments. Party indices 1 and 2
    # map to the two kind entries, then the two names.
    kind = _at(config, index)
    name = _at(config, index + avm.number(2) + b"\x47")
    random = avm.equal(kind, RANDOM)
    occupied = _not(avm.equal(kind, EMPTY))
    body += avm.local("customData", avm.member(row, CUSTOM_DATA))
    configured = avm.defined(custom_data)
    name_clip = avm.member(row, "name_txt")
    body += avm.set_member(name_clip, "text", avm.choose(occupied, name, EMPTY_TEXT))
    body += avm.set_member(name_clip, "_visible", occupied)
    ready = avm.member(row, "ready_mc")
    body += avm.set_member(avm.member(ready, "host"), "_visible", FALSE)
    body += avm.set_member(avm.member(ready, "selected"), "_visible", TRUE)
    custom_ready = _at(custom_data, avm.number(1 + WARGEAR_CELLS))
    body += avm.set_member(ready, "_visible", _or(random, avm.all_of(configured, custom_ready)))
    # The lobby shows the configured level in the compact dropdown; guests show rank_txt.
    row_level = avm.member(row, ROW_LEVEL)
    rank_clip = _host_level_clip(row)
    for clip in ("rank_txt", "rank_image", "voice_mc", "player"):
        body += avm.set_member(avm.member(row, clip), "_visible", FALSE)
    body += avm.set_member(row, ROW_RANK_GEM_TEX, UNDEFINED)
    body += avm.set_member(row, ROW_RANK_BADGE_TEX, UNDEFINED)
    body += avm.guarded(avm.all_of(_type_is(row_level, "string"), _not(avm.equal(row_level, EMPTY_TEXT))),
                        avm.set_member(rank_clip, "text", row_level)
                        + avm.guarded(_guest_readonly(row), avm.set_member(rank_clip, "_visible", TRUE)))
    body += avm.set_member(avm.member(avm.member(row, "btn_mc"), "player"), "_visible", FALSE)
    body += avm.set_member(avm.member(row, "btn_mc"), "useHandCursor", FALSE)

    body += avm.local("portrait", avm.choose(configured, _at(custom_data, avm.number(0)), _at(config, avm.number(5))))
    portrait = avm.variable("portrait")
    portrait_image = avm.member(_hero_clip(row), "image")
    show_portrait = avm.all_of(occupied, _not(avm.equal(portrait, EMPTY_TEXT)))
    body += _project_image(portrait_image, row, PORTRAIT_TEXTURE, portrait, show_portrait)
    body += avm.set_member(portrait_image, "_visible", show_portrait)

    body += _call(PROJECT_WARGEAR, index, random, custom_data, FALSE)
    body += avm.set_member(row, "_visible", TRUE)
    return _defined_function(PROJECT, ("index",), body + _call(avm.HELPER, index) + DONE)


def _restore(index):
    row, prior, args = (avm.variable(arg) for arg in ("row", "prior", "nativeArgs"))
    body = avm.local("row", _row(index)) + avm.local("prior", avm.member(row, NATIVE_VISUALS))
    restore = _call(PROJECT_WARGEAR, index, FALSE, UNDEFINED, TRUE)
    restore += b"".join(avm.set_member(target, key, _at(prior, avm.number(i)))
                        for i, (target, key) in enumerate(_native_visual_fields(row)))
    restore += b"".join(avm.set_member(row, field, UNDEFINED)
                        for field in (NATIVE_VISUALS, PORTRAIT_TEXTURE, CUSTOM_DATA, CUSTOM_BUTTON,
                                      ROW_RANK_GEM_TEX, ROW_RANK_BADGE_TEX))
    restore += avm.local("nativeArgs", avm.member(row, NATIVE_ARGS))
    restore += _call("InitPlayer", index, _at(args, avm.number(0)), _at(args, avm.number(1)))
    return body + avm.guarded(avm.defined(prior), restore)


def _receive():
    args = ("mode", "kind1", "kind2", "name1", "name2", "portraitUri", "frameUri", "glyphInset", "glyphScale")
    values = tuple(avm.variable(arg) for arg in args)
    mode, kind1, kind2, name1, name2, portrait, frame, inset, scale = values
    stock, ai = avm.equal(mode, STOCK), avm.equal(mode, AI)
    valid_mode = _or(stock, avm.equal(mode, SOLO), ai)

    def valid_slot(kind, name):
        companion = _or(avm.equal(kind, RANDOM), avm.equal(kind, CUSTOM))
        return _or(avm.equal(kind, EMPTY), avm.equal(kind, OPEN),
                   avm.all_of(companion, _type_is(name, "string"), _not(avm.equal(name, EMPTY_TEXT))))

    reject = FALSE + b"\x3E"
    valid_ai = avm.all_of(valid_slot(kind1, name1), valid_slot(kind2, name2),
                          _type_is(portrait, "string"), _type_is(frame, "string"),
                          _type_is(inset, "number"), _type_is(scale, "number"))
    body = avm.guarded(_not(valid_mode), reject)
    body += avm.guarded(avm.all_of(ai, _not(valid_ai)), reject)
    indices = tuple(avm.number(i) for i in (1, 2))
    ready = avm.all_of(*(avm.defined(avm.member(_row(i), NATIVE_ARGS)) for i in indices))
    body += avm.guarded(_not(ready), reject)
    changed_mode = _not(avm.equal(mode, _at(_config(), avm.number(0))))
    body += avm.guarded(changed_mode,
                        _clear_host_level(_row(avm.number(0)))
                        + _call(RECEIVE_ROW_RANK, avm.number(0), EMPTY_TEXT, EMPTY_TEXT))
    party = avm.variable("party_mc")
    restore = avm.set_member(party, CONFIG, UNDEFINED) + b"".join(_restore(i) for i in indices)
    project = avm.set_member(party, CONFIG, _array(*values)) + b"".join(
        avm.choose(avm.all_of(ai, avm.equal(k, OPEN)), _restore(i), _call(PROJECT, i))
        for i, k in ((indices[0], kind1), (indices[1], kind2))
    )
    return _defined_function(RECEIVE, args, body + avm.choose(stock, restore, project) + TRUE + b"\x3E")


def _image_uri(value):
    prefix = avm.literal("img://")
    return avm.all_of(avm.equal(avm.call_method(value, "indexOf", (prefix,)), avm.number(0)),
                      avm.member(value, "length") + avm.number(6) + b"\x67")


def _receive_custom():
    args = ("slot", "customReady", "portraitUri", *(f"gear{cell}" for cell in range(WARGEAR_CELLS)))
    slot, custom_ready, portrait, *gear = (avm.variable(arg) for arg in args)
    index, row = (avm.variable(arg) for arg in ("index", "row"))
    reject, accept = FALSE + b"\x3E", TRUE + b"\x3E"
    valid_slot = avm.all_of(_type_is(slot, "number"), _or(*(avm.equal(slot, avm.number(i)) for i in (0, 1))))
    body = avm.guarded(_not(valid_slot), reject)
    body += avm.local("index", avm.concat(slot, avm.number(1))) + avm.local("row", _row(index))
    ready = avm.all_of(_is_custom(_config(), index), avm.defined(avm.member(row, NATIVE_ARGS)))
    values = (portrait, *gear)
    body += avm.guarded(_not(avm.all_of(ready, _type_is(custom_ready, "boolean"),
                                        *(_type_is(value, "string") for value in values))), reject)
    clear = avm.all_of(*(avm.equal(value, EMPTY_TEXT) for value in values))
    body += avm.guarded(clear, avm.set_member(row, CUSTOM_DATA, UNDEFINED) + _call(PROJECT, index) + accept)
    valid = avm.all_of(
        _image_uri(portrait),
        *(_or(avm.equal(value, EMPTY_TEXT), _image_uri(value)) for value in gear),
    )
    body += avm.guarded(_not(valid), reject)
    stored = (portrait, *gear, custom_ready)
    body += avm.set_member(row, CUSTOM_DATA, _array(*stored)) + _call(PROJECT, index)
    return _defined_function(RECEIVE_CUSTOM, args, body + accept)


def definitions():
    index = avm.variable("index")
    cfg = _config()
    is_open = avm.all_of(avm.equal(_at(cfg, avm.number(0)), AI), avm.equal(_at(cfg, index), OPEN))
    local = avm.all_of(_is_companion(index), avm.defined(cfg), _not(is_open)) + b"\x3E"
    return (_defined_function(LOCAL, ("index",), local) + _project_wargear() + _apply_peer_wargear()
            + _apply_row_rank() + _project() + _receive() + _receive_host_level()
            + _receive_host_card_current() + _receive_custom() + _receive_row_level()
            + _receive_row_rank() + _receive_peer_wargear())
