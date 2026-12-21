"""Build the Final Stand lobby controls from the owned native movies."""
from __future__ import annotations

import argparse
import json
from pathlib import Path
import struct
import sys

sys.dont_write_bytecode = True
_PACKAGING_ROOT = Path(__file__).resolve().parents[1]
if str(_PACKAGING_ROOT) not in sys.path:
    sys.path.insert(0, str(_PACKAGING_ROOT))
from movies.matchmaking_movie import movie_shape, root_definition  # noqa: E402
from game_input_profile import FS_MATCHMAKING_MOVIE, FS_MATCHMAKING_OUTPUT  # noqa: E402
from movies.last_stand_ui_identity import MATCHMAKING_MOVIE_PIN  # noqa: E402
from movies.lobby_base_stage import file_fact  # noqa: E402
import stage_helpers  # noqa: E402
from ui.codec import gfx_codec as codec  # noqa: E402
from ui.final_stand import final_stand_lobby_layout as layout  # noqa: E402
from ui.lobby import lobby_mode_and_start_rules as widgets  # noqa: E402
from ui.lobby import lobby_base_layout as enc  # noqa: E402
from ui.codec import toolchain  # noqa: E402
from ui.lobby import (  # noqa: E402
    lobby_action_tails as safety,
    lobby_copy_link_button as copy_link,
    party_panel_interactions as avm,
)


DONOR = FS_MATCHMAKING_MOVIE.pin
LOBBY_MOVIE = FS_MATCHMAKING_OUTPUT
INSTALL_CONTROLS = "LssFsInstallLobbyControls"
FIND_CONTROL = "LssFsFindLobbyControl"
CONTROL_NAMES = "lssFsLobbyControlNames"
MODE_INDEX = 1
MODE_LABELS = ("FINAL STAND", "SOLO", "AI")
CONFIRMED_MODE = "lssFsConfirmedMode"
SEED_MODE = "LssFsSeedLobbyMode"
START_BUTTON = "OnClickStart"
LOCAL_START_CALLBACK = "OnLssFsStartLocalMatch"
NATIVE_MAP_SELECTED_CALLBACK = "OnLssFsNativeMapSelected"
LOCAL_START_RECEIVER = "Receive_SetLssFsLocalStartEnabled"
LOCAL_START_ENABLED = "lssFsLocalStartEnabled"
NATIVE_PRESENTATION = "lssFsNativeStartPresentation"
NATIVE_MAP_PROMPT = "lssFsNativeMapPrompt"
APPLY_MODE = "LssFsApplyLobbyMode"
UPDATE_MAP_PROMPT = "LssFsUpdateMapPrompt"
PROJECT_KIND = "LssFsProjectCompanionKind"
PROJECT_LEVEL = "LssFsProjectCompanionLevel"
APPLY_LEVEL_FMT = "LssApplyCompanionLevelFmt"
FIT_LEVEL_BOX = "LssFitCompanionLevelBox"
APPLY_SLOT_LAYOUT = "LssFsApplyPartySlotLayout"
REFRESH_START_ENABLED = "LssFsRefreshStartEnabled"
GUEST_RO_RECEIVER = "Receive_SetLssGuestReadOnly"
AI_BLOCKED_RECEIVER = "Receive_SetLssAiCompositionBlocked"
TOOLTIP_OVERRIDE_RECEIVER = "Receive_SetLssStartTooltipOverride"
SLOT_LAYOUT_RECEIVER = "Receive_SetLssPartySlotLayout"
GUEST_READ_ONLY = "g_lssGuestReadOnly"
AI_BLOCKED = "g_lssAiCompositionBlocked"
TOOLTIP_OVERRIDE = "g_lssStartTooltipOverride"
HIDE_ROW_1 = "g_lssHideRow1"
SWAP_SLOT_ROWS = "g_lssSwapSlotRows"
LOCK_BOTH_OPEN = "g_lssLockBothOpen"
START_TEXT_RECEIVER = "Receive_SetStartButtonText"
START_ENABLED_RECEIVER = "Receive_SetStartButtonEnabled"
LOCAL_TEXT_RECEIVER = "Receive_SetLssFsLocalLobbyText"
LOCAL_MAP_TEXT = "lssFsLocalMapText"
LOCAL_START_TEXT = "lssFsLocalStartText"
LOCAL_START_TOOLTIP = "lssFsLocalStartTooltip"
LOCALE_CATALOG = stage_helpers.module(stage_helpers.ROOT / "scripts/lss_locale_catalogs.py", "lssfs_lobby_locale")
# Tail of the pinned root call to AddDropDownBox with map_dropdown_mc.
NATIVE_MAP_REGISTRATION = bytes.fromhex("96020008ae1c96020008b04e96050007040000009603000923013d17")
CONTROLS = ((enc.MODE_NAME, enc.MODE_CALLBACK, False),) + tuple(
    (spec["name"], spec["callback"], spec.get("scrollbox", False))
    for spec in enc.ALL_COMPANION_CONTROL_SPECS
)
SETTERS = {
    "Receive_SetDropDownSelection": ("itemIndex", "SelectItem"),
    "Receive_SetDropDownEnabled": ("enabled", "SetEnabled"),
    "Receive_SetDropDownVisible": ("visible", "SetVisible"),
}
PRESENTATION_ARGUMENTS = {
    START_TEXT_RECEIVER: ("txt",),
    START_ENABLED_RECEIVER: ("enabled",),
    "Receive_SetText": ("name", "text"),
}


def _boolean(value: bool) -> bytes:
    return avm.push(bytes((5, int(value))))


def _return(value: bytes) -> bytes:
    return value + b"\x3E"


def _clip(name: str) -> bytes:
    return avm.member(avm.variable("last_stand_info_mc"), name)


def _assign(name: str, value: bytes) -> bytes:
    return avm.literal(name) + value + b"\x1D"


def _local_mode(mode: bytes) -> bytes:
    return mode + avm.number(0) + b"\x66" + bytes([enc.NOT])


def _start_clip() -> bytes:
    return avm.member(avm.variable("last_stand_btns"), "start_search")


def _start_text() -> bytes:
    return avm.member(_start_clip(), "text_txt")


def _start_presentation(text: bytes, tooltip: bytes) -> bytes:
    return (avm.set_member(_start_text(), "text", text)
            + avm.set_member(_start_clip(), "tooltip_description", tooltip))


def _local_start_presentation() -> bytes:
    return _start_presentation(avm.variable(LOCAL_START_TEXT), avm.variable(LOCAL_START_TOOLTIP))


def _start_visible() -> bytes:
    return avm.member(_start_clip(), "_visible")


def _map_prompt() -> bytes:
    return avm.member(avm.member(avm.variable("party_panel_mc"), "party_mc"), "team_name1_txt")


def _update_map_prompt(mode: bytes) -> bytes:
    return enc.call_function_actions(UPDATE_MAP_PROMPT, [mode]) + bytes([enc.POP])


def _set_start_enabled(value: bytes) -> bytes:
    return avm.call_method(avm.variable("g_startButton"), "SetEnabled", (value,)) + bytes([enc.POP])


def _object(fields: tuple[tuple[str, bytes], ...]) -> bytes:
    return (b"".join(avm.literal(name) + field for name, field in fields)
            + avm.number(len(fields)) + b"\x43")  # InitObject


def _map_prompt_definition() -> bytes:
    missing = avm.push(b"\x03")
    mode = avm.push(enc.reg(1))
    prompt = avm.variable("lssFsMapPrompt")
    saved = avm.variable(NATIVE_MAP_PROMPT)
    same_field = avm.equal(avm.member(saved, "field"), prompt)
    capture = _object((("field", prompt), ("text", avm.member(prompt, "text"))))
    local = (avm.guarded(same_field + bytes([enc.NOT]), _assign(NATIVE_MAP_PROMPT, capture))
             + avm.set_member(prompt, "text", avm.variable(LOCAL_MAP_TEXT))
             + _return(missing))
    restore = avm.set_member(prompt, "text", avm.member(saved, "text"))
    body = (avm.local("lssFsMapPrompt", _map_prompt())
            + avm.guarded(avm.defined(prompt) + bytes([enc.NOT]), _return(missing))
            + avm.guarded(_local_mode(mode), local)
            + avm.guarded(same_field, restore) + _assign(NATIVE_MAP_PROMPT, missing))
    return (avm.local(NATIVE_MAP_PROMPT, missing)
            + enc.enc_define_function2(UPDATE_MAP_PROMPT, 1, 2, 0x2A, [(1, "mode")], body))


def _local_text_definition(english_prompt: str, english_tooltip: str) -> bytes:
    mode = avm.variable(CONFIRMED_MODE)
    prompt = avm.push(enc.reg(1))
    start = avm.push(enc.reg(2))
    tooltip = avm.push(enc.reg(3))
    body = (avm.guarded(widgets._as_nonempty_string(prompt), _assign(LOCAL_MAP_TEXT, prompt))
            + avm.guarded(widgets._as_nonempty_string(start), _assign(LOCAL_START_TEXT, start))
            + avm.guarded(widgets._as_nonempty_string(tooltip), _assign(LOCAL_START_TOOLTIP, tooltip)))
    params = [(1, "prompt"), (2, "start"), (3, "tooltip")]
    for register, field in enumerate(avm.COMPANION_HINT_FIELDS, start=4):
        params.append((register, field))
        body += avm.set_member(avm.variable("last_stand_info_mc"), field, avm.push(enc.reg(register)))
    body += avm.guarded(_local_mode(mode), _update_map_prompt(mode) + _local_start_presentation())
    return (avm.local(LOCAL_MAP_TEXT, avm.literal(english_prompt))
            + avm.local(LOCAL_START_TEXT, avm.literal("Start"))
            + avm.local(LOCAL_START_TOOLTIP, avm.literal(english_tooltip))
            + enc.enc_define_function2(LOCAL_TEXT_RECEIVER, len(params), len(params) + 1, 0x2A, params, body))


def _set_visible(control: bytes, visible: bytes) -> bytes:
    clip = avm.call_method(control, "GetMC")
    close = avm.set_member(avm.member(clip, "dropdown_list_mc"), "_visible", _boolean(False))
    return (avm.call_method(control, "SetVisible", (visible,)) + bytes([enc.POP])
            + avm.guarded(visible + bytes([enc.NOT]), close)
            + avm.set_member(clip, "_visible", visible))


def _project_companions() -> bytes:
    return b"".join(enc.call_function_actions(name, []) + bytes([enc.POP]) for name in (PROJECT_KIND, PROJECT_LEVEL))


def _companion_slot_layout_definitions(matrices: dict) -> bytes:
    bool_false = _boolean(False)
    bool_true = _boolean(True)
    undefined = avm.push(b"\x03")
    done = _return(undefined)
    boxes = avm.variable("g_dropDownBoxes")
    panel = avm.variable("last_stand_info_mc")
    pp = avm.variable("party_panel_mc")
    pp_arr = avm.member(pp, "g_partyMCArray")
    pp_ready = avm.all_of(avm.defined(pp), avm.defined(pp_arr))
    box0 = avm.variable("box0")
    lev0 = avm.variable("lev0")
    box1_idx = avm.number(1)
    box_check = avm.all_of(
        avm.defined(boxes),
        avm.member(boxes, "length") + avm.number(6) + b"\x48\x12",
        avm.defined(panel),
    )

    kind0_mat = matrices[enc.SLOT_CONTROL_SPECS[0]["name"]]
    kind1_mat = matrices[enc.SLOT_CONTROL_SPECS[1]["name"]]
    lev0_mat = matrices[enc.SLOT_LEVEL_CONTROL_SPECS[0]["name"]]
    lev1_mat = matrices[enc.SLOT_LEVEL_CONTROL_SPECS[1]["name"]]
    box0_x = widgets._as_twips(kind0_mat["tx"])
    box0_y = widgets._as_twips(kind0_mat["ty"])
    box1_x = widgets._as_twips(kind1_mat["tx"])
    box1_y = widgets._as_twips(kind1_mat["ty"])
    lev0_x = widgets._as_twips(lev0_mat["tx"])
    lev0_y = widgets._as_twips(lev0_mat["ty"])
    lev1_x = widgets._as_twips(lev1_mat["tx"])
    lev1_y = widgets._as_twips(lev1_mat["ty"])

    def _set_native_rank(row_index: int, extra_cond: bytes | None = None, allow_row_level: bool = False) -> bytes:
        row = pp_arr + avm.number(row_index) + b"\x4E"
        native_vis = avm.member(row, "lssNativeRankVisible")
        rank_txt = avm.member(row, "rank_txt")
        if allow_row_level:
            row_level = avm.member(row, "lssFsPartyRowLevelLabel")
            has_row_level = avm.all_of(
                avm.equal(row_level + b"\x44", avm.literal("string")),
                avm.equal(row_level, avm.literal("")) + b"\x12",
            )
            vis_src = native_vis + has_row_level + b"\x11"
        else:
            vis_src = native_vis
        vis_val = vis_src if extra_cond is None else (vis_src + extra_cond + b"\x10")
        cond = avm.all_of(
            pp_ready, avm.defined(row),
            avm.equal(native_vis + b"\x44", avm.literal("boolean")),
            avm.defined(rank_txt),
        )
        return avm.guarded(cond, avm.set_member(rank_txt, "_visible", vis_val))

    def _hide_slot_controls(slot: int) -> bytes:
        kind_box = boxes + avm.number(2 + slot) + b"\x4E"
        lev_box = boxes + avm.number(4 + slot) + b"\x4E"
        prefix = f"ai{slot + 1}kind"
        out = (
            _set_visible(kind_box, bool_false)
            + _set_visible(lev_box, bool_false)
            + avm.call_method(avm.member(lev_box, "m_dropDownBox"), "UpdateVisibility") + b"\x17"
        )
        for suffix in ("prev", "next"):
            clip = avm.member(panel, prefix + suffix)
            out += avm.set_member(clip, "_visible", bool_false)
            out += avm.set_member(avm.member(clip, "arrow_btn"), "enabled", bool_false)
        return out

    cur_mode = avm.variable(CONFIRMED_MODE)
    in_ai = avm.equal(cur_mode, avm.number(2))
    in_2h_ai = avm.all_of(in_ai, avm.equal(avm.variable(HIDE_ROW_1), bool_true))
    in_3h_ai = avm.all_of(in_ai, avm.equal(avm.variable(LOCK_BOTH_OPEN), bool_true))
    guest_ai_ro = avm.all_of(in_ai, avm.equal(avm.variable(GUEST_READ_ONLY), bool_true))

    restore_all = (
        avm.guarded(
            avm.defined(box0),
            avm.set_member(box0, "_x", box0_x) + avm.set_member(box0, "_y", box0_y),
        )
        + avm.guarded(
            avm.defined(lev0),
            avm.set_member(lev0, "_x", lev0_x) + avm.set_member(lev0, "_y", lev0_y),
        )
    )
    sync_kind_vis = (
        _set_visible(boxes + avm.number(2) + b"\x4E", in_ai)
        + _set_visible(boxes + avm.number(3) + b"\x4E", in_ai)
    )

    lev0_visible = avm.all_of(avm.defined(lev0), avm.equal(avm.member(lev0, "_visible"), bool_true))
    swap_body = (
        avm.local("cap0x", avm.member(avm.member(panel, "ai1kindcaption"), "_x"))
        + avm.local("cap0y", avm.member(avm.member(panel, "ai1kindcaption"), "_y"))
        + avm.guarded(
            avm.defined(box0),
            avm.set_member(box0, "_x", box1_x) + avm.set_member(box0, "_y", box1_y),
        )
        + b"".join(
            avm.set_member(
                avm.member(panel, "ai1kind" + suffix), "_x",
                avm.member(avm.member(panel, "ai2kind" + suffix), "_x"),
            )
            + avm.set_member(
                avm.member(panel, "ai1kind" + suffix), "_y",
                avm.member(avm.member(panel, "ai2kind" + suffix), "_y"),
            )
            for suffix in ("prev", "caption", "next")
        )
        + avm.set_member(avm.member(panel, "ai2kindcaption"), "_x", avm.variable("cap0x"))
        + avm.set_member(avm.member(panel, "ai2kindcaption"), "_y", avm.variable("cap0y"))
        + avm.guarded(
            lev0_visible,
            avm.set_member(lev0, "_x", lev1_x) + avm.set_member(lev0, "_y", lev1_y),
        )
        + _hide_slot_controls(1)
        + _set_native_rank(1)
        + _set_native_rank(2, lev0_visible + b"\x12")
    )
    o2_body = _hide_slot_controls(0) + _set_native_rank(1)
    both_open_body = _hide_slot_controls(0) + _hide_slot_controls(1) + _set_native_rank(1) + _set_native_rank(2)

    guest_hide_arrows = b"".join(
        avm.set_member(avm.member(panel, f"ai{slot + 1}kind{suffix}"), "_visible", bool_false)
        + avm.set_member(
            avm.member(avm.member(panel, f"ai{slot + 1}kind{suffix}"), "arrow_btn"),
            "enabled",
            bool_false,
        )
        for slot in (0, 1)
        for suffix in ("prev", "next")
    )
    guest_ro_levels = (
        _set_visible(boxes + avm.number(4) + b"\x4E", bool_false)
        + avm.call_method(avm.member(boxes + avm.number(4) + b"\x4E", "m_dropDownBox"), "UpdateVisibility") + b"\x17"
        + _set_visible(boxes + avm.number(5) + b"\x4E", bool_false)
        + avm.call_method(avm.member(boxes + avm.number(5) + b"\x4E", "m_dropDownBox"), "UpdateVisibility") + b"\x17"
        + _set_native_rank(1, allow_row_level=True)
        + _set_native_rank(2, allow_row_level=True)
    )
    tip_active = avm.all_of(
        _local_mode(cur_mode) + avm.equal(avm.variable(GUEST_READ_ONLY), bool_true) + b"\x11",
        avm.defined(_start_clip()),
    )
    has_override = widgets._as_nonempty_string(avm.variable(TOOLTIP_OVERRIDE))
    apply_tip = avm.guarded(
        tip_active,
        avm.choose(
            has_override,
            avm.set_member(_start_clip(), "tooltip_description", avm.variable(TOOLTIP_OVERRIDE)),
            avm.guarded(_local_mode(cur_mode),
                        avm.set_member(_start_clip(), "tooltip_description", avm.variable(LOCAL_START_TOOLTIP))),
        ),
    )
    project_hints = avm.guarded(
        avm.all_of(
            avm.defined(pp),
            avm.equal(avm.member(pp, "LssProjectCompanionHints") + b"\x44", avm.literal("function")),
        ),
        avm.call_method(pp, "LssProjectCompanionHints", (box1_idx,)) + b"\x17"
        + avm.call_method(pp, "LssProjectCompanionHints", (avm.number(2),)) + b"\x17",
    )
    inner = (
        avm.local("box0", avm.call_method(boxes + avm.number(2) + b"\x4E", "GetMC"))
        + avm.local("box1", avm.call_method(boxes + avm.number(3) + b"\x4E", "GetMC"))
        + avm.local("lev0", avm.call_method(boxes + avm.number(4) + b"\x4E", "GetMC"))
        + restore_all
        + sync_kind_vis
        + _project_companions()
        + avm.choose(
            in_3h_ai,
            both_open_body,
            avm.choose(
                in_2h_ai,
                avm.choose(avm.equal(avm.variable(SWAP_SLOT_ROWS), bool_true), swap_body, o2_body),
                b"",
            ),
        )
        + avm.guarded(guest_ai_ro, guest_hide_arrows + guest_ro_levels)
        + apply_tip
        + project_hints
    )
    layout_body = avm.guarded(box_check, inner) + done
    widgets._callback_no_pool_references(layout_body)
    layout_def = enc.enc_define_function2(APPLY_SLOT_LAYOUT, 0, 2, 0x002A, [], layout_body)

    refresh_start = (
        avm.local("effectiveEnabled", avm.all_of(
            avm.equal(avm.variable(LOCAL_START_ENABLED), bool_true),
            avm.equal(avm.variable(AI_BLOCKED), bool_true) + bytes([enc.NOT]),
            avm.equal(avm.variable(GUEST_READ_ONLY), bool_true) + bytes([enc.NOT]),
        ))
        + _set_start_enabled(avm.variable("effectiveEnabled"))
    )
    refresh_body = avm.guarded(_local_mode(cur_mode), refresh_start) + done
    widgets._callback_no_pool_references(refresh_body)
    refresh_def = enc.enc_define_function2(REFRESH_START_ENABLED, 0, 1, 0x002A, [], refresh_body)

    guest_ro_body = (
        _assign(GUEST_READ_ONLY, avm.equal(avm.push(enc.reg(1)), bool_true))
        + enc.call_function_actions(REFRESH_START_ENABLED, []) + b"\x17"
        + enc.call_function_actions(START_TEXT_RECEIVER, [avm.literal("")]) + b"\x17"
        + done
    )
    ai_blocked_body = (
        _assign(AI_BLOCKED, avm.equal(avm.push(enc.reg(1)), bool_true))
        + enc.call_function_actions(REFRESH_START_ENABLED, []) + b"\x17"
        + done
    )
    tip_override_body = (
        _assign(TOOLTIP_OVERRIDE, avm.push(enc.reg(1)))
        + enc.call_function_actions(START_TEXT_RECEIVER, [avm.literal("")]) + b"\x17"
        + done
    )
    slot_layout_body = (
        _assign(HIDE_ROW_1, avm.equal(avm.push(enc.reg(1)), bool_true))
        + _assign(SWAP_SLOT_ROWS, avm.equal(avm.push(enc.reg(2)), bool_true))
        + _assign(LOCK_BOTH_OPEN, avm.equal(avm.push(enc.reg(3)), bool_true))
        + enc.call_function_actions(START_TEXT_RECEIVER, [avm.literal("")]) + b"\x17"
        + done
    )
    for b in (guest_ro_body, ai_blocked_body, tip_override_body, slot_layout_body):
        widgets._callback_no_pool_references(b)

    return (
        avm.local(GUEST_READ_ONLY, bool_false)
        + avm.local(AI_BLOCKED, bool_false)
        + avm.local(TOOLTIP_OVERRIDE, avm.literal(""))
        + avm.local(HIDE_ROW_1, bool_false)
        + avm.local(SWAP_SLOT_ROWS, bool_false)
        + avm.local(LOCK_BOTH_OPEN, bool_false)
        + refresh_def
        + layout_def
        + enc.enc_define_function2(GUEST_RO_RECEIVER, 1, 2, 0x002A, [(1, "guestReadOnly")], guest_ro_body)
        + enc.enc_define_function2(AI_BLOCKED_RECEIVER, 1, 2, 0x002A, [(1, "blocked")], ai_blocked_body)
        + enc.enc_define_function2(TOOLTIP_OVERRIDE_RECEIVER, 1, 2, 0x002A, [(1, "tooltipText")], tip_override_body)
        + enc.enc_define_function2(
            SLOT_LAYOUT_RECEIVER, 3, 4, 0x002A,
            [(1, "hideRow1"), (2, "swapRows"), (3, "lockBothOpen")], slot_layout_body,
        )
    )


def _start_presentation_definitions(matrices: dict) -> bytes:
    current_mode = avm.variable(CONFIRMED_MODE)
    value = avm.push(enc.reg(1))
    saved = avm.variable(NATIVE_PRESENTATION)
    capture = _object((
        ("text", avm.member(_start_text(), "text")),
        ("tooltip", avm.member(_start_clip(), "tooltip_description")),
        ("enabled", avm.member(avm.variable("g_startButton"), "m_enabled")),
    ))
    refresh_enabled = enc.call_function_actions(REFRESH_START_ENABLED, []) + bytes([enc.POP])
    apply_layout = enc.call_function_actions(APPLY_SLOT_LAYOUT, []) + bytes([enc.POP])
    local = (avm.guarded(_local_mode(current_mode) + bytes([enc.NOT]), _assign(NATIVE_PRESENTATION, capture))
             + _local_start_presentation()
             + _set_start_enabled(_boolean(False)))
    restore = (_start_presentation(avm.member(saved, "text"), avm.member(saved, "tooltip"))
               + _set_start_enabled(avm.member(saved, "enabled"))
               + _assign(NATIVE_PRESENTATION, avm.push(b"\x03")))
    done = _return(avm.push(b"\x03"))
    apply = (avm.guarded(current_mode + value + b"\x66", _update_map_prompt(value) + apply_layout + done)
             + avm.choose(_local_mode(value), local, restore)
             + _assign(LOCAL_START_ENABLED, _boolean(False))
             + _assign(CONFIRMED_MODE, value) + _update_map_prompt(value)
             + apply_layout + refresh_enabled)
    ready = avm.all_of(_local_mode(current_mode), avm.equal(value + b"\x44", avm.literal("boolean")))
    set_ready = avm.guarded(ready, _assign(LOCAL_START_ENABLED, value) + refresh_enabled)
    return (avm.local(LOCAL_START_ENABLED, _boolean(False))
            + avm.local(NATIVE_PRESENTATION, avm.push(b"\x03"))
            + _companion_slot_layout_definitions(matrices)
            + _map_prompt_definition()
            + enc.enc_define_function2(APPLY_MODE, 1, 2, 0x2A, [(1, "mode")], apply)
            + enc.enc_define_function2(LOCAL_START_RECEIVER, 1, 2, 0x2A, [(1, "enabled")], set_ready))


def _start_presentation_prefixes(first: bytes, second: bytes, done: bytes) -> dict[str, bytes]:
    local = _local_mode(avm.variable(CONFIRMED_MODE))
    saved = avm.variable(NATIVE_PRESENTATION)

    def remember(field: str, value: bytes) -> bytes:
        return avm.set_member(saved, field, value) + done

    # The path-based setters resolve the same target as the native receiver.
    target = avm.variable("lssFsNativeStartTarget")
    resolve = avm.local("lssFsNativeStartTarget", first + bytes([enc.GETVAR]))
    apply_layout = enc.call_function_actions(APPLY_SLOT_LAYOUT, []) + bytes([enc.POP])
    refresh_enabled = enc.call_function_actions(REFRESH_START_ENABLED, []) + bytes([enc.POP])
    return {
        START_TEXT_RECEIVER: (
            apply_layout
            + avm.guarded(local, refresh_enabled + remember("text", first))
            + avm.guarded(avm.equal(first, avm.literal("")), done)
        ),
        START_ENABLED_RECEIVER: avm.guarded(
            local, avm.set_member(saved, "enabled", first) + refresh_enabled + done
        ),
        "Receive_SetText": avm.guarded(
            local, resolve + avm.guarded(target + _start_text() + b"\x66", remember("text", second))),
    }


def _indexed(target: bytes, index: bytes) -> bytes:
    return target + index + bytes([enc.GETMEMBER])


def _is_addon_index(index: bytes) -> bytes:
    return avm.all_of(index + avm.number(0) + b"\x67",
                      index + avm.number(len(CONTROLS) + 1) + bytes([enc.LESS2]))


def _matches_clip(box: bytes, clip: bytes, success: bytes, failure: bytes) -> bytes:
    has_getter = avm.equal(avm.member(box, "GetMC") + b"\x44", avm.literal("function"))
    return (
        avm.guarded(avm.all_of(avm.defined(box), avm.defined(clip), has_getter) + b"\x12", failure)
        + avm.guarded(avm.equal(avm.call_method(box, "GetMC"), clip) + b"\x12", failure)
        + success
    )


def _companion_projections(matrices: dict, centers: tuple) -> bytes:
    levels = tuple((matrices[spec["name"]]["tx"], matrices[spec["name"]]["ty"])
                   for spec in enc.SLOT_LEVEL_CONTROL_SPECS)
    kind = widgets.slot_kind_arrow_projection(four_choices=True, centers=centers)
    level = widgets.companion_level_layout_projection(positions=levels)
    boxes = avm.variable("g_dropDownBoxes")
    fit_boxes = avm.guarded(
        avm.number(5) + avm.member(boxes, "length") + bytes([enc.LESS2]),
        enc.call_function_actions(FIT_LEVEL_BOX, [boxes + avm.number(4) + bytes([enc.GETMEMBER])])
        + bytes([enc.POP])
        + enc.call_function_actions(FIT_LEVEL_BOX, [boxes + avm.number(5) + bytes([enc.GETMEMBER])])
        + bytes([enc.POP]),
    )
    level = level + fit_boxes
    apply_fmt_body = widgets._companion_level_fmt_body()
    fit_box_body = widgets._companion_level_fit_body()
    for projection in (kind, level, apply_fmt_body, fit_box_body):
        widgets._callback_no_pool_references(projection)
    apply_fmt_def = enc.enc_define_function2(
        APPLY_LEVEL_FMT, 5, 6, 0x002A,
        [(1, "button"), (2, "selected"), (3, "sizeVal"), (4, "lsVal"), (5, "yVal")],
        apply_fmt_body,
    )
    fit_box_def = enc.enc_define_function2(FIT_LEVEL_BOX, 1, 2, 0x002A, [(1, "box")], fit_box_body)
    return (apply_fmt_def
            + fit_box_def
            + enc.enc_define_function2(PROJECT_KIND, 0, 1, 0x2A, [], kind)
            + enc.enc_define_function2(PROJECT_LEVEL, 0, 1, 0x2A, [], level))


def _mode_initialization() -> bytes:
    mode = avm.variable("mode")
    mode_index = avm.number(MODE_INDEX)
    body = avm.guarded(enc.call_function_actions(INSTALL_CONTROLS, [mode_index]) + b"\x12",
                       _return(_boolean(False)))
    body += avm.local("mode", enc.call_function_actions(FIND_CONTROL, [mode_index]))
    body += avm.guarded(avm.equal(avm.call_method(mode, "GetItemCount"), avm.number(0)) + b"\x12",
                        _return(_boolean(False)))
    # The native Start adapter enables its local choices after it registers.
    for position, name in enumerate(MODE_LABELS):
        body += avm.call_method(mode, "AddItem", (avm.literal(name), _boolean(position == 0))) + bytes([enc.POP])
    body += avm.call_method(mode, "SelectItem", (avm.number(0),)) + bytes([enc.POP])
    return enc.enc_define_function2(SEED_MODE, 0, 1, 0x2A, [], body + _return(_boolean(True)))


def _mode_selection_callback(event: str) -> bytes:
    mode = avm.variable("mode")
    body = avm.local("mode", enc.call_function_actions(FIND_CONTROL, [avm.number(MODE_INDEX)]))
    # Selection stays on the last mode confirmed by the native controller.
    restore = avm.call_method(mode, "SelectItem", (avm.variable(CONFIRMED_MODE),)) + bytes([enc.POP])
    callback = enc.dropdown_callback_body(event, enc.literal("FEMovieLoader"))
    return body + avm.guarded(avm.defined(mode), restore + callback)


def _valid_index(index: bytes, count: bytes) -> bytes:
    integral = index + index + b"\x18\x66"  # ToInteger, StrictEquals
    return avm.all_of(integral, index + avm.number(-1) + b"\x67", index + count + bytes([enc.LESS2]))


def _local_start_prefix() -> bytes:
    mode = avm.variable(CONFIRMED_MODE)
    done = _return(avm.push(b"\x03"))
    map_box = avm.variable("mapControl")
    selected = avm.variable("selectedMapIndex")
    button = avm.push(enc.reg(1))
    open_blocked = avm.equal(avm.variable(AI_BLOCKED), _boolean(True))
    open_ro = avm.equal(avm.variable(GUEST_READ_ONLY), _boolean(True))
    ready = avm.all_of(_valid_index(mode, avm.number(len(MODE_LABELS))),
                       avm.variable(LOCAL_START_ENABLED), _start_visible())
    start = avm.guarded(open_blocked, done)
    start += avm.guarded(open_ro, done)
    start += avm.guarded(ready + bytes([enc.NOT]), done)
    start += avm.local("mapControl", _indexed(avm.variable("g_dropDownBoxes"), avm.number(0)))
    start += _matches_clip(map_box, _clip(enc.MAP_NAME), b"", done)
    start += avm.local("selectedMapIndex", avm.selected(map_box))
    start += avm.guarded(_valid_index(selected, avm.call_method(map_box, "GetItemCount")) + bytes([enc.NOT]), done)
    payload = avm.concat(mode + b"\x4B", avm.literal(";"), selected + b"\x4B")
    send = avm.call_method(avm.variable("FEMovieLoader"), "ExecuteCallback",
                           (button, avm.literal(LOCAL_START_CALLBACK), payload))
    local_flow = start + send + bytes([enc.POP]) + done
    return avm.guarded(_local_mode(mode), local_flow)


def _control_definitions(matrices: dict) -> bytes:
    missing = _return(avm.push(b"\x03"))
    no, yes = _return(_boolean(False)), _return(_boolean(True))
    index = avm.push(enc.reg(1))
    boxes = avm.variable("g_dropDownBoxes")
    length = avm.member(boxes, "length")
    control = avm.variable("control")
    names = (enc.MAP_NAME,) + tuple(name for name, _, _ in CONTROLS)
    expected_name = _indexed(avm.variable(CONTROL_NAMES), index)
    expected_clip = _indexed(avm.variable("last_stand_info_mc"), expected_name)
    find = avm.guarded(avm.all_of(_is_addon_index(index), avm.equal(length, avm.number(len(names)))) + b"\x12",
                       missing)
    find += avm.local("control", _indexed(boxes, index))
    find += _matches_clip(control, expected_clip, _return(control), missing)
    install = avm.guarded(_is_addon_index(index) + b"\x12", no)
    install += avm.guarded(avm.defined(enc.call_function_actions(FIND_CONTROL, [index])), yes)
    install += avm.guarded(avm.equal(length, avm.number(1)) + b"\x12", no)
    install += _matches_clip(_indexed(boxes, avm.number(0)), _clip(enc.MAP_NAME), b"", no)
    install += avm.guarded(avm.all_of(*(avm.defined(_clip(name)) for name, _, _ in CONTROLS)) + b"\x12", no)
    klass = avm.variable("GenericDropDownBox")
    flags = avm.member(klass, "NO_FLAG") + avm.member(klass, "FLAG_HIDE_UP_WHEN_OVER") + bytes([enc.ADD2])
    built = []
    for name, event, scroll in CONTROLS:
        clip = _clip(name)
        mode = name == enc.MODE_NAME
        row = enc.ROW_SYMBOL if mode else enc.KIND_ROW_SYMBOL
        label = avm.number(0) + b"\x43" if mode else avm.member(clip, "label_txt")
        control_flags = flags
        if scroll:
            row = layout.LEVEL_ROW_SYMBOL
            control_flags = avm.member(klass, "FLAG_HAS_SCROLLBOX")
        callback_body = (_mode_selection_callback(event) if mode else
                         enc.dropdown_callback_body(event, enc.literal("FEMovieLoader"))
                         + enc.call_function_actions(APPLY_SLOT_LAYOUT, []) + bytes([enc.POP]))
        callback = enc.enc_define_function2("", 2, 3, 0x2A, [(1, "obj"), (2, "index")], callback_body)
        arguments = (clip, label, avm.literal(row), callback, avm.push(enc.NULL), control_flags)
        constructor = b"".join(reversed(arguments)) + avm.number(len(arguments)) + avm.literal("GenericDropDownBox")
        variable = name + "Control"
        install += avm.local(variable, constructor + bytes([enc.NEWOBJ]))
        control = avm.variable(variable)
        install += _matches_clip(control, clip, b"", no)
        built.append(control)
    install += avm.call_method(boxes, "push", tuple(built)) + bytes([enc.POP])
    for offset, control in enumerate(built):
        install += _set_visible(control, _boolean(offset == 0))
    install += yes

    name_array = b"".join(avm.literal(name) for name in reversed(names)) + avm.number(len(names)) + b"\x42"
    hide = b"".join(avm.guarded(avm.defined(_clip(name)), avm.set_member(_clip(name), "_visible", _boolean(False)))
                    for name, _, _ in CONTROLS)
    parameter = [(1, "dropDownIndex")]
    return (avm.local(CONTROL_NAMES, name_array)
            + avm.local(CONFIRMED_MODE, avm.number(0))
            + _start_presentation_definitions(matrices)
            + enc.enc_define_function2(FIND_CONTROL, 1, 2, 0x2A, parameter, find)
            + enc.enc_define_function2(INSTALL_CONTROLS, 1, 2, 0x2A, parameter, install)
            + _mode_initialization() + hide)


def _receiver_prefixes() -> dict[str, bytes]:
    empty_return = _return(avm.push(b"\x03"))
    first, second = (avm.push(enc.reg(i)) for i in (1, 2))
    index = first + avm.number(0) + bytes([enc.GETMEMBER])
    populate_local = avm.guarded(enc.call_function_actions(INSTALL_CONTROLS, [index]) + b"\x12", empty_return)
    populate = avm.guarded(avm.equal(index, avm.number(0)) + b"\x12", populate_local)
    prefixes = dict.fromkeys((*enc.POPULATE_RECEIVERS, "Receive_PopulateDropDownListEx"), populate)
    prefixes[START_BUTTON] = _local_start_prefix()
    prefixes.update(_start_presentation_prefixes(first, second, empty_return))
    control = avm.variable("control")
    for name, (_, method) in SETTERS.items():
        local_command = avm.local("control", enc.call_function_actions(FIND_CONTROL, [first]))
        setter = (_set_visible(control, second) if method == "SetVisible"
                  else avm.call_method(control, method, (second,)) + bytes([enc.POP]))
        if method == "SetVisible":
            # Restore the native disabled-caption rule after GenericDropDownBox
            # toggles the aliased label_txt used by the LSS level widget.
            level = first + avm.number(enc.SLOT_LEVEL_CONTROL_SPECS[0]["index"] - 1) + b"\x67"
            update = avm.call_method(avm.member(control, "m_dropDownBox"), "UpdateVisibility") + bytes([enc.POP])
            setter += avm.guarded(level, update)
        if method == "SelectItem":
            mode = avm.equal(first, avm.number(MODE_INDEX))
            mode_item = _valid_index(second, avm.number(len(MODE_LABELS)))
            update_mode = enc.call_function_actions(APPLY_MODE, [second]) + bytes([enc.POP])
            setter = (avm.guarded(avm.all_of(mode, mode_item + bytes([enc.NOT])), empty_return)
                      + avm.guarded(mode, update_mode) + setter)
        setter += avm.guarded(
            first + avm.number(MODE_INDEX) + b"\x67",
            enc.call_function_actions(APPLY_SLOT_LAYOUT, []) + bytes([enc.POP]),
        )
        local_command += avm.guarded(avm.defined(control), setter) + empty_return
        prefixes[name] = avm.guarded(avm.equal(first, avm.number(0)) + b"\x12", local_command)
        if method == "SelectItem":
            map_clip = _clip(enc.MAP_NAME)
            notify_native_map = avm.guarded(
                avm.defined(map_clip),
                avm.call_method(
                    avm.variable("FEMovieLoader"),
                    "ExecuteCallback",
                    (map_clip, avm.literal(NATIVE_MAP_SELECTED_CALLBACK), second + b"\x4B"),
                )
                + bytes([enc.POP]),
            )
            prefixes[name] = prefixes[name] + notify_native_map
    return prefixes


def _check_receiver(stream: bytes, hit: dict) -> None:
    name = hit["name"]
    header = hit["payload"] + len(name) + 1
    parameters, registers, flags = struct.unpack_from("<HBH", stream, header)
    toolchain.require(hit["op"] == 0x8E, "FS_RECEIVER_KIND", name)
    if name in SETTERS:
        arguments = b"\x01dropDownIndex\0\x02" + SETTERS[name][0].encode("ascii") + b"\0"
        valid = ((parameters, registers, flags) == (2, 3, 0x2A)
                 and stream[header + 5:hit["code_off"] - 2] == arguments)
    elif name in PRESENTATION_ARGUMENTS:
        names = PRESENTATION_ARGUMENTS[name]
        arguments = b"".join(bytes([i]) + arg.encode("ascii") + b"\0" for i, arg in enumerate(names, 1))
        valid = ((parameters, registers, flags) == (len(names), len(names) + 1, 0x2A)
                 and stream[header + 5:hit["code_off"] - 2] == arguments)
    elif name == START_BUTTON:
        valid = ((parameters, registers, flags) == (1, 2, 0x2A)
                 and stream[header + 5:hit["code_off"] - 2] == b"\x01obj\0")
    else:
        valid = parameters == 0 and registers >= 2 and flags == 0x26
    toolchain.require(valid, "FS_RECEIVER_ARGUMENTS", name)


def _route_receivers(stream: bytes, prefixes: dict[str, bytes], *, inverse: bool = False) -> bytes:
    for hit in codec.find_function_actions(stream, prefixes):
        _check_receiver(stream, hit)
    return safety.splice_function_prefixes(stream, prefixes, inverse=inverse)


def derive_lobby_movie(raw: bytes, party: bytes, lss_matchmaking: bytes) -> tuple[bytes, dict]:
    toolchain.require((len(raw), toolchain.sha(raw)) == DONOR, "FS_DONOR_IDENTITY_MISMATCH")
    toolchain.require((len(lss_matchmaking), toolchain.sha(lss_matchmaking)) == MATCHMAKING_MOVIE_PIN,
                      "LSS_COMPANION_DONOR_IDENTITY_MISMATCH")
    movie = movie_shape(raw, "FS_DONOR")
    source = movie_shape(lss_matchmaking, "LSS_COMPANION_DONOR")
    assets = layout.companion_assets(source, movie)
    placements, matrices, centers = layout.place_controls(movie, party)
    roots = [tag for tag in movie.tags if tag.code == 12]
    toolchain.require(len(roots) == 1, "FS_ROOT_ACTION_NOT_UNIQUE")
    root = roots[0]
    stream = raw[root.body:root.body + root.len]
    first = codec.iter_actions(stream)[0]
    toolchain.require(first["op"] == 0x88, "FS_ROOT_CONSTANT_POOL")
    insert = first["nxt"]
    toolchain.require(all((source >= insert) == (target >= insert)
                          for source, target, _ in safety._branches(stream)), "FS_ROOT_BRANCH_CROSSES_INSERT")
    prefixes = _receiver_prefixes()
    changed = _route_receivers(stream, prefixes)
    english, _ = LOCALE_CATALOG.source_catalogs("lssfs")
    english_prompt = english[LOCALE_CATALOG.LSSFS_MAP_PROMPT_ID]
    english_tooltip = english[LOCALE_CATALOG.LSSFS_START_TOOLTIP_ID]
    local_text = _local_text_definition(english_prompt, english_tooltip)
    added = _companion_projections(matrices, centers) + local_text + _control_definitions(matrices)
    changed = changed[:insert] + added + changed[insert:]
    toolchain.require(changed.count(NATIVE_MAP_REGISTRATION) == 1, "FS_NATIVE_MAP_REGISTRATION")
    seed_offset = changed.index(NATIVE_MAP_REGISTRATION) + len(NATIVE_MAP_REGISTRATION)
    toolchain.require(all((source >= seed_offset) == (target >= seed_offset)
                          for source, target, _ in safety._branches(changed)), "FS_MAP_INIT_BRANCH_CROSSES_INSERT")
    seed = enc.call_function_actions(SEED_MODE, []) + bytes([enc.POP])
    changed = changed[:seed_offset] + seed + changed[seed_offset:]
    safety._branches(changed)
    info_index = next(index for index in placements if movie.tags[index].code == 39)
    root_index = movie.tags.index(root)
    tags = [tag.raw for tag in movie.tags]
    tags[root_index] = codec.emit_long_tag(12, changed)
    for index, placement in placements.items():
        tags[index] = placement
    tags[info_index:info_index] = assets
    output = bytearray(raw[:movie.first_tag] + b"".join(tags))
    struct.pack_into("<I", output, 4, len(output))
    result = bytes(output)

    after = movie_shape(result, "FS_RESULT")
    asset_end = info_index + len(assets)
    toolchain.require(tuple(tag.raw for tag in after.tags[info_index:asset_end]) == assets,
                      "FS_COMPANION_ASSET_READBACK")
    after_native_tags = after.tags[:info_index] + after.tags[asset_end:]
    toolchain.require(all(after_native_tags[index].raw == placement for index, placement in placements.items()),
                      "FS_CONTROL_PLACE_READBACK")
    toolchain.require(all(tag.raw == old.raw for i, (old, tag) in enumerate(zip(movie.tags, after_native_tags, strict=True))
                          if i != root_index and i not in placements), "FS_ORIGINAL_TAG_CHANGED")
    root_after = after_native_tags[root_index]
    actions = result[root_after.body:root_after.body + root_after.len]
    toolchain.require(actions[insert:insert + len(added)] == added, "FS_CONTROL_DEFINITION_READBACK")
    toolchain.require(actions[seed_offset:seed_offset + len(seed)] == seed, "FS_MODE_INIT_READBACK")
    actions = actions[:seed_offset] + actions[seed_offset + len(seed):]
    restored = actions[:insert] + actions[insert + len(added):]
    toolchain.require(_route_receivers(restored, prefixes, inverse=True) == stream, "FS_ACTION_INVERSE")
    initial = codec.sprite_children(movie.d, movie.tags[info_index])
    patched = codec.sprite_children(after.d, after_native_tags[info_index])
    control_end = 2 + len(matrices)
    toolchain.require([tag.raw for tag in patched[:2] + patched[control_end:]] == [tag.raw for tag in initial],
                      "FS_NATIVE_INFO_CLIP_CHANGED")
    placed = [codec.decode_place(after, tag) for tag in patched[2:control_end]]
    toolchain.require({place["name"]: place["matrix"] for place in placed} == matrices, "FS_CONTROL_MATRIX_READBACK")
    for name in ("AddDropDownBox", "DestroyDropDownBoxes", "Receive_SetVisible", "Receive_ShowSearchingAnimation",
                 "Receive_SetMatchMakingInfoVisible",
                 "Receive_GetDropDownSelection", "OnSelectDropDownItem"):
        toolchain.require(root_definition(movie, name) == root_definition(after, name),
                          "FS_NATIVE_DEFINITION_CHANGED", name)
    final_movie, copy_link_facts = copy_link.derive_copy_link_button(
        result, variant=copy_link.VARIANT_LSSFS, kind_centers_twips=centers,
    )
    toolchain.require(
        copy_link_facts["duplicate_char_ids"] == 0
        and copy_link_facts["fs_sprite_142_dedup"]["deduplicated"],
        "FS_SPRITE_142_DEDUP_REQUIRED",
    )
    return final_movie, {"control_indices": {name: index for index, (name, _, _) in enumerate(CONTROLS, 1)},
                         "control_matrices_twips": matrices, "companion_asset_tags": len(assets),
                         "companion_kind_centers_twips": centers, "remapped_companion_ids": layout.REMAPPED_IDS,
                         "routed_receivers": list(prefixes), "native_map_index": 0,
                         "mode_labels": list(MODE_LABELS), "mode_default_index": 0,
                         "local_choices_require_native_start": True,
                         "local_start_uses_native_map_confirmation": True,
                         "local_map_prompt": english_prompt,
                         "local_start_tooltip": english_tooltip,
                         "local_text_receiver": LOCAL_TEXT_RECEIVER,
                         "local_start_enabled_receiver": LOCAL_START_RECEIVER,
                         "local_start_callback": LOCAL_START_CALLBACK,
                         "native_map_selected_callback": NATIVE_MAP_SELECTED_CALLBACK,
                         "copy_link_button": copy_link_facts,
                         "native_action_inverse": True, "native_info_children_preserved": True}


def main(argv=None) -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--donor", type=Path, required=True)
    parser.add_argument("--party-donor", type=Path, required=True)
    parser.add_argument("--lss-matchmaking", type=Path, required=True)
    parser.add_argument("--output-dir", type=Path, required=True)
    args = parser.parse_args(argv)
    try:
        toolchain.require(sys.platform == "win32", "WINDOWS_REQUIRED")
        output = toolchain.preflight_output(args.output_dir)
        inputs = (("matchmaking", args.donor, DONOR), ("party", args.party_donor, layout.PARTY_DONOR),
                  ("lss_matchmaking", args.lss_matchmaking, MATCHMAKING_MOVIE_PIN))
        original = {name: toolchain.read_pinned(path, *pin, name, pin[0]) for name, path, pin in inputs}
        source_fact = file_fact(Path(__file__), "SOURCE")
        result, structure = derive_lobby_movie(*(value[0] for value in original.values()))
        toolchain.require((len(result), toolchain.sha(result)) == LOBBY_MOVIE, "FS_LOBBY_MOVIE_IDENTITY")
        for name, _, pin in inputs:
            path = original[name][1]["path"]
            current = toolchain.read_pinned(path, *pin, name + "_after", pin[0])
            toolchain.require(current == original[name], "DONOR_CHANGED_DURING_BUILD", name)
        toolchain.require(file_fact(Path(__file__), "SOURCE_AFTER") == source_fact, "SOURCE_CHANGED_DURING_BUILD")
        output = toolchain.create_output(output)
        movie = output / "last_stand_matchmaking.gfx"
        toolchain.write_new(movie, result)
        _, movie_fact, _ = toolchain.read_pinned(movie, *LOBBY_MOVIE, "WRITTEN_MOVIE", LOBBY_MOVIE[0])
        receipt = {"status": "PASS_SCOPED", "variant": "lssfs",
                   "donors": {name: value[1] for name, value in original.items()}, "movie": movie_fact,
                   "source": source_fact[0], "structure": structure,
                   "scope": {"mode_control": True, "companion_controls": True, "game_launched": False}}
        path = output / "matchmaking_receipt.json"
        toolchain.write_new(path, (json.dumps(receipt, indent=2) + "\n").encode("utf-8"))
        print(json.dumps({"status": receipt["status"], "movie": movie_fact, "receipt": str(path)}))
        return 0
    except (toolchain.Refusal, OSError, ValueError, struct.error) as exc:
        reason = exc.reason if isinstance(exc, toolchain.Refusal) else "BUILD_FAILED"
        print(json.dumps({"status": "REFUSED", "reason": reason, "detail": str(exc)}), file=sys.stderr)
        return 2


if __name__ == "__main__":
    raise SystemExit(main())
