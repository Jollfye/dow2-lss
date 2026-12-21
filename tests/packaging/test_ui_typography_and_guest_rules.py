#!/usr/bin/env python3
"""Verify 10-locale level typography auto-fit, Guest rank visibility, and Guest custom hint suppression."""

from __future__ import annotations

import ctypes
import ctypes.wintypes as wt
import importlib
import json
import re
import sys
from pathlib import Path

import pytest

PUBLIC = Path(__file__).resolve().parents[2]
try:
    from allure_helpers import (
        allure,
        attach_json,
        check_eq,
        check_false,
        check_in,
        check_true,
    )
    from final_stand import final_stand_mission as fsm
    from game_input_profile import FS_PARTY_MOVIE, FS_PARTY_OUTPUT
    from movies import ui_archive
    from tables.sga_index import read_index
    from ui.codec import gfx_codec, toolchain
    from ui.final_stand import final_stand_local_party as fs_party
    from ui.lobby import (
        lobby_action_tails as safety,
        lobby_base_layout as enc,
        lobby_mode_and_start_rules as mrules,
        party_panel_interactions as ppi,
        party_panel_transform as ppt,
    )
except ImportError:  # pragma: no cover - direct script execution without pytest.ini
    for _extra in (PUBLIC / "tests", PUBLIC / "packaging", PUBLIC / "scripts"):
        if str(_extra) not in sys.path:
            sys.path.insert(0, str(_extra))
    _allure_helpers = importlib.import_module("allure_helpers")
    allure = _allure_helpers.allure
    attach_json = _allure_helpers.attach_json
    check_eq = _allure_helpers.check_eq
    check_false = _allure_helpers.check_false
    check_in = _allure_helpers.check_in
    check_true = _allure_helpers.check_true
    fsm = importlib.import_module("final_stand.final_stand_mission")
    _gip = importlib.import_module("game_input_profile")
    FS_PARTY_MOVIE = _gip.FS_PARTY_MOVIE
    FS_PARTY_OUTPUT = _gip.FS_PARTY_OUTPUT
    ui_archive = importlib.import_module("movies.ui_archive")
    read_index = importlib.import_module("tables.sga_index").read_index
    _gfx = importlib.import_module("ui.codec")
    gfx_codec = _gfx.gfx_codec
    toolchain = _gfx.toolchain
    fs_party = importlib.import_module("ui.final_stand.final_stand_local_party")
    safety = importlib.import_module("ui.lobby.lobby_action_tails")
    enc = importlib.import_module("ui.lobby.lobby_base_layout")
    mrules = importlib.import_module("ui.lobby.lobby_mode_and_start_rules")
    ppi = importlib.import_module("ui.lobby.party_panel_interactions")
    ppt = importlib.import_module("ui.lobby.party_panel_transform")

TEN_LOCALE_LEVEL_20: tuple[tuple[str, str], ...] = (
    ("en", "Level 20"),
    ("fr", "Niveau 20"),
    ("de", "Stufe 20"),
    ("ru", "\u0423\u0440\u043e\u0432\u0435\u043d\u044c 20"),
    ("es", "Nivel 20"),
    ("it", "Livello 20"),
    ("cs", "\u00darove\u0148 20"),
    ("zh-tw", "\u7b49\u7d1a 20"),
    ("pl", "Poziom 20"),
    ("hu", "20. szint"),
)

_GDI_FONTS = ("Trebuchet MS", "Calibri", "Arial", "Georgia")


class _GdiSize(ctypes.Structure):
    _fields_ = [("cx", wt.LONG), ("cy", wt.LONG)]


@allure.epic("Storage, Launcher & Localization")
@allure.feature("UI Typography & Guest Presentation")
@allure.story("Hero editor level dropdown auto-fit and item restyling")
@allure.label("layer", "integration")
@allure.label("owner", "lss-packaging")
@allure.severity(allure.severity_level.NORMAL)
@allure.tag("python", "ui", "typography")
@allure.title("Hero editor level dropdown includes auto-fit tiers and SelectItem restyling")
@allure.description(
    """In the hero selection editor, the companion level dropdown must shrink wide localized `"Level 20"` captions cleanly inside the 120 px label box and keep the selected item styled immediately after selection.

This test verifies that:

1. `hero_level_style.as` defines `LssAiChooseLevelTypography`, all five tiered font scales (`1600/70` down to `1300/70`), width measurement (`textWidth`), and vertical offset `-16253`;
2. `hero_level.as` invokes `LssAiStyleLevelButton(..., true)` immediately after both `SelectItem(level - 1)` and `SelectItem(current.level - 1)`.

**Technical terms:**

1. `LssAiChooseLevelTypography` — ActionScript 2 helper computing scaled font and letter spacing tiers.
2. `LssAiStyleLevelButton` — ActionScript 2 helper applying auto-fit formatting to a dropdown button movieclip.
3. `g_lssAiLevelDropdown` — companion level dropdown component in `hero_level.as`."""
)
def test_hero_level_autofit_and_selectitem_restyling() -> None:
    required_style_tokens = (
        "function LssAiChooseLevelTypography(",
        "1600 / 70",
        "100 / 70",
        "1500 / 70",
        "1400 / 70",
        "1300 / 70",
        "caption._width = 120;",
        "cap.textWidth",
        "widestCap.textWidth",
        "caption.setNewTextFormat(format);",
        "return -16253;",
    )
    with allure.step("Check hero_level_style.as typography tiers and width measurement"):
        style_text = (PUBLIC / "assets/shared/ui/hero_selection/hero_level_style.as").read_text(
            encoding="utf-8"
        )
        missing_tokens = [tok for tok in required_style_tokens if tok not in style_text]
        attach_json(
            "Checked hero_level_style.as typography tokens",
            {"required_tokens": list(required_style_tokens), "missing_tokens": missing_tokens},
        )
        check_eq("All 11 required typography tokens are present in hero_level_style.as", missing_tokens, [])

    with allure.step("Check hero_level.as restyles selected_item_mc after SelectItem calls"):
        hero_level_text = (PUBLIC / "assets/shared/ui/hero_selection/hero_level.as").read_text(
            encoding="utf-8"
        )
        check_in(
            "Direct SelectItem(level - 1) restyles selected_item_mc",
            "g_lssAiLevelDropdown.SelectItem(level - 1);\n"
            "   LssAiStyleLevelButton(g_lssAiLevelDropdown.GetMC().selected_item_mc,true);",
            hero_level_text,
        )
        check_in(
            "Guarded SelectItem(current.level - 1) restyles selected_item_mc",
            "if(current != undefined) g_lssAiLevelDropdown.SelectItem(current.level - 1);\n"
            "   if(current != undefined) LssAiStyleLevelButton(g_lssAiLevelDropdown.GetMC().selected_item_mc,true);",
            hero_level_text,
        )


@allure.epic("Storage, Launcher & Localization")
@allure.feature("UI Typography & Guest Presentation")
@allure.story("Lobby companion level box bytecode auto-fit")
@allure.label("layer", "integration")
@allure.label("owner", "lss-packaging")
@allure.severity(allure.severity_level.NORMAL)
@allure.tag("python", "ui", "avm1", "typography")
@allure.title("Lobby companion level auto-fit emits pool-free AVM1 bytecode")
@allure.description(
    """Inside the lobby companion level display, ActionScript bytecode adjusts caption font tiers dynamically without referencing movie-specific constant pools.

This test verifies that:

1. `lobby_mode_and_start_rules.py` declares `LssApplyCompanionLevelFmt`, `LssFitCompanionLevelBox`, `setNewTextFormat`, and `textWidth`;
2. both generated AVM1 callback bodies contain no constant-pool references and embed the expected null-terminated method/helper symbols.

**Technical terms:**

1. `LssApplyCompanionLevelFmt` — AVM1 callback applying text format parameters to the companion level field.
2. `LssFitCompanionLevelBox` — AVM1 callback measuring `textWidth` against tiered thresholds.
3. `_callback_no_pool_references` — bytecode verifier proving injected AVM1 functions remain self-contained."""
)
def test_lobby_companion_level_autofit_bytecode_and_tiers() -> None:
    tokens = (
        "LssApplyCompanionLevelFmt",
        "LssFitCompanionLevelBox",
        "setNewTextFormat",
        "textWidth",
    )
    with allure.step("Check lobby_mode_and_start_rules.py source tokens"):
        rules_text = (PUBLIC / "packaging/ui/lobby/lobby_mode_and_start_rules.py").read_text(
            encoding="utf-8"
        )
        missing = [tok for tok in tokens if tok not in rules_text]
        attach_json("Checked source tokens", {"tokens": list(tokens), "missing": missing})
        check_eq("All 4 lobby level auto-fit symbols are present in source", missing, [])

    with allure.step("Generate and validate pool-free AVM1 callback bodies"):
        fmt_body = mrules._companion_level_fmt_body()
        fit_body = mrules._companion_level_fit_body()
        mrules._callback_no_pool_references(fmt_body)
        mrules._callback_no_pool_references(fit_body)
        attach_json(
            "Generated AVM1 callback byte lengths",
            {"fmt_body_bytes": len(fmt_body), "fit_body_bytes": len(fit_body)},
        )
        check_in("fmt_body embeds setNewTextFormat\\0", b"setNewTextFormat\x00", fmt_body)
        check_in("fit_body embeds textWidth\\0", b"textWidth\x00", fit_body)
        check_in("fit_body invokes LssApplyCompanionLevelFmt\\0", b"LssApplyCompanionLevelFmt\x00", fit_body)


@allure.epic("Storage, Launcher & Localization")
@allure.feature("UI Typography & Guest Presentation")
@allure.story("10-locale Level 20 width auto-fit verification")
@allure.label("layer", "integration")
@allure.label("owner", "lss-packaging")
@allure.severity(allure.severity_level.CRITICAL)
@allure.tag("python", "ui", "typography", "win32")
@allure.title("Level 20 labels across 10 locales fit within 114 px across 4 UI fonts")
@allure.description(
    """In the lobby companion slot, `"Level 20"` translations in all 10 languages must fit inside the 114 px caption box without clipping, keeping English at full size (`tier 0`) while scaling Russian smoothly into tiers `1..3`.

This test verifies that:

1. for every `(locale, font)` pair across 10 locales and 4 Windows GDI fonts (`40` combinations), a valid typography tier (`0..4`) fits within `<= 114.0` px;
2. English `"Level 20"` always selects `tier 0` (full unscaled size);
3. Russian `"Level 20"` selects an intermediate tier in `{1, 2, 3}`.

**Technical terms:**

1. `LEVEL_TYPOGRAPHY_TIERS` — ordered `(font_size, letter_spacing, ...)` fallback tiers in `lobby_mode_and_start_rules.py`.
2. `GetTextExtentPoint32W` — Windows GDI text width measurement API used to validate pixel bounds.
3. `114.0 px` — maximum usable caption width inside the companion level box."""
)
def test_ten_locale_level_20_autofit_selects_full_en_and_fits_ru() -> None:
    if sys.platform != "win32":
        pytest.skip("Windows GDI typography measurement requires win32")

    user32 = ctypes.windll.user32
    gdi32 = ctypes.windll.gdi32
    hdc = user32.GetDC(0)
    tiers = mrules.LEVEL_TYPOGRAPHY_TIERS
    tier_metrics = tuple(
        (sz[0] / sz[1], (ls[0] / ls[1]) if isinstance(ls, tuple) else float(ls))
        for sz, ls, _, _ in tiers
    )

    matrix_rows: list[dict[str, object]] = []
    try:
        with allure.step("Measure 10-locale Level 20 strings across 4 Windows GDI fonts"):
            check_true("Acquired desktop GDI device context (hdc != 0)", bool(hdc))
            for locale_code, text in TEN_LOCALE_LEVEL_20:
                with allure.step(f"Verify auto-fit for locale '{locale_code}' across 4 UI fonts"):
                    for font_name in _GDI_FONTS:
                        chosen_idx: int | None = None
                        chosen_width: float | None = None
                        for idx, (px_float, ls_float) in enumerate(tier_metrics):
                            px = -round(px_float)
                            hfont = gdi32.CreateFontW(
                                px, 0, 0, 0, 400, 0, 0, 0, 1, 0, 0, 0, 0, font_name
                            )
                            assert hfont, f"CreateFontW failed for {font_name} ({px} px)"
                            old = gdi32.SelectObject(hdc, hfont)
                            try:
                                sz = _GdiSize()
                                ok = gdi32.GetTextExtentPoint32W(
                                    hdc, text, len(text), ctypes.byref(sz)
                                )
                                assert ok, f"GetTextExtentPoint32W failed for {font_name} / {locale_code}"
                                width = sz.cx + max(0, len(text) - 1) * ls_float
                                if chosen_idx is None and width <= 114.0:
                                    chosen_idx = idx
                                    chosen_width = width
                            finally:
                                gdi32.SelectObject(hdc, old)
                                gdi32.DeleteObject(hfont)

                        matrix_rows.append(
                            {
                                "locale": locale_code,
                                "font": font_name,
                                "chosen_tier": chosen_idx,
                                "measured_width_px": round(chosen_width, 2)
                                if chosen_width is not None
                                else None,
                            }
                        )
                        assert chosen_idx is not None, f"{locale_code} / {font_name}: no tier fit <= 114.0 px"
                        assert chosen_idx <= 4, f"{locale_code} / {font_name}: tier {chosen_idx} > 4"
                        assert chosen_width is not None and chosen_width <= 114.0
                        if locale_code == "en":
                            check_eq(f"EN ({font_name}) selects full-size tier 0", chosen_idx, 0)
                        elif locale_code == "ru":
                            check_in(f"RU ({font_name}) selects tier in (1, 2, 3)", chosen_idx, (1, 2, 3))

                    locale_entries = [r for r in matrix_rows if r["locale"] == locale_code]
                    check_true(
                        f"All 4 fonts fit locale '{locale_code}' in tier <= 4 and width <= 114.0 px",
                        len(locale_entries) == 4
                        and all(
                            e["chosen_tier"] is not None
                            and int(e["chosen_tier"]) <= 4
                            and float(e["measured_width_px"]) <= 114.0
                            for e in locale_entries
                        ),
                    )
            attach_json("10-locale x 4-font Level 20 auto-fit matrix (40 cells)", matrix_rows)
    finally:
        if hdc:
            user32.ReleaseDC(0, hdc)


@allure.epic("Storage, Launcher & Localization")
@allure.feature("UI Typography & Guest Presentation")
@allure.story("Guest read-only controls and custom hint suppression")
@allure.label("layer", "integration")
@allure.label("owner", "lss-packaging")
@allure.severity(allure.severity_level.CRITICAL)
@allure.tag("python", "ui", "guest")
@allure.title("Guest read-only mode hides companion level dropdowns and suppresses custom hint")
@allure.description(
    """When a guest joins a lobby, companion level dropdowns must remain hidden and custom hero hints must not leak to read-only guest panels.

This test verifies that:

1. both LSS and LSSFS `party_panel_interactions` helper bytecode payloads reference `g_lssGuestReadOnly` and `hintCustomHero`;
2. `lobby_mode_and_start_rules.py` implements `guest_ro_levels` calling `Receive_SetDropDownVisible` with `false` for dropdown slots `4` and `5`;
3. exactly one helper function action is emitted inside `lss_helper`.

**Technical terms:**

1. `g_lssGuestReadOnly` — ActionScript global flag marking guest read-only party state.
2. `hintCustomHero` — custom hero hint movieclip suppressed for guests.
3. `Receive_SetDropDownVisible` — native/Flash callback toggling dropdown slot visibility."""
)
def test_guest_read_only_hides_level_dropdowns_and_suppresses_custom_hint() -> None:
    with allure.step("Inspect party_panel_interactions helper bytecode for LSS and LSSFS"):
        lss_helper = ppi.helper_definition(preserve_native=False)
        fs_helper = ppi.helper_definition(preserve_native=True)
        funcs = gfx_codec.find_function_actions(lss_helper, (ppi.HELPER,))
        attach_json(
            "Guest helper bytecode sizes",
            {
                "lss_helper_bytes": len(lss_helper),
                "fs_helper_bytes": len(fs_helper),
                "lss_helper_fn_count": len(funcs),
            },
        )
        check_in("LSS helper embeds g_lssGuestReadOnly\\0", b"g_lssGuestReadOnly\x00", lss_helper)
        check_in("LSS helper embeds hintCustomHero\\0", b"hintCustomHero\x00", lss_helper)
        check_in("LSSFS helper embeds g_lssGuestReadOnly\\0", b"g_lssGuestReadOnly\x00", fs_helper)
        check_in("LSSFS helper embeds hintCustomHero\\0", b"hintCustomHero\x00", fs_helper)
        check_eq("LSS helper defines exactly 1 function action", len(funcs), 1)

    with allure.step("Check lobby_mode_and_start_rules.py hides dropdowns 4 and 5 for guests"):
        body = (PUBLIC / "packaging/ui/lobby/lobby_mode_and_start_rules.py").read_text(encoding="utf-8")
        check_in("Source contains guest_ro_levels rule", "guest_ro_levels", body)
        check_in(
            "Dropdown 4 hidden for guest read-only mode",
            "call_function_actions('Receive_SetDropDownVisible', (avm.number(4), bool_false))",
            body,
        )
        check_in(
            "Dropdown 5 hidden for guest read-only mode",
            "call_function_actions('Receive_SetDropDownVisible', (avm.number(5), bool_false))",
            body,
        )


@allure.epic("Storage, Launcher & Localization")
@allure.feature("Final Stand Packaging & SCAR Isolation")
@allure.story("Dynamic mission overlay and zero SCAR archive overrides")
@allure.label("layer", "integration")
@allure.label("owner", "lss-packaging")
@allure.severity(allure.severity_level.CRITICAL)
@allure.tag("python", "lssfs", "scar")
@allure.title("LSSFS injects mission behavior dynamically without overriding stock survive SCAR files")
@allure.description(
    """Final Stand (`LSSFS`) injects host/companion loadout and experience logic dynamically at runtime so its SGA archive never overwrites stock `simulation/scar/survive/` scripts.

This test verifies that:

1. `final_stand_mission` exposes callable `build_overlay_lua` and `emit_overlay_header` hooks and contains paint, loadout, and XP grant integration tokens;
2. neither `lssfs` nor `lssfs-local` UI archive profiles contain any `simulation/scar/survive/` member override.

**Technical terms:**

1. `build_overlay_lua` / `emit_overlay_header` — generators for the runtime SCAR mission overlay.
2. `ui_archive.PROFILES` — archive packaging profile declarations for `lssfs` and `lssfs-local`."""
)
def test_final_stand_dynamic_overlay_and_zero_scar_archive() -> None:
    with allure.step("Verify final_stand_mission overlay hooks and integration tokens"):
        check_true("build_overlay_lua is callable", callable(fsm.build_overlay_lua))
        check_true("emit_overlay_header is callable", callable(fsm.emit_overlay_header))
        mission_py = (PUBLIC / "packaging/final_stand/final_stand_mission.py").read_text(encoding="utf-8")
        required = ("RecordLocalPlayerPaintChapter", "humanLoadouts", "LastStand_GrantExperience")
        missing = [tok for tok in required if tok not in mission_py]
        attach_json("Checked final_stand_mission.py tokens", {"required": list(required), "missing": missing})
        check_eq("All required mission overlay tokens are present", missing, [])

    with allure.step("Verify lssfs and lssfs-local archive profiles contain zero survive/ SCAR overrides"):
        violations: list[dict[str, str]] = []
        profile_counts: dict[str, int] = {}
        for name in ("lssfs", "lssfs-local"):
            members = list(ui_archive.PROFILES[name].members.values())
            profile_counts[name] = len(members)
            for spec in members:
                if spec["path"].lower().startswith("simulation/scar/survive/"):
                    violations.append({"profile": name, "path": spec["path"]})
        attach_json(
            "LSSFS UI archive profile audit",
            {"profile_member_counts": profile_counts, "survive_scar_violations": violations},
        )
        check_eq("Zero simulation/scar/survive/ overrides exist in LSSFS archive profiles", violations, [])


@allure.epic("Storage, Launcher & Localization")
@allure.feature("UI Typography & Guest Presentation")
@allure.story("Four-kind slot arrow cycling and OPEN+OPEN allowance")
@allure.label("layer", "integration")
@allure.label("owner", "lss-packaging")
@allure.severity(allure.severity_level.NORMAL)
@allure.tag("python", "ui", "lobby")
@allure.title("Four-kind companion slot arrow permits OPEN+OPEN and skips duplicate EMPTY only")
@allure.description(
    """When cycling companion slot modes (`AI` / `CUSTOM` / `RANDOM` / `EMPTY`), the four-kind arrow logic must permit `OPEN+OPEN` parties while skipping duplicate `EMPTY` (`3`) selections.

This test verifies that:

1. `lobby_mode_and_start_rules.py` checks `target == 3` rather than `target in (3, 4)` and compares `candidate` to `3`;
2. both LSS and LSSFS four-kind arrow handlers pass `_open_check_projection`, and LSSFS loop mode never compares `> 2` (`avm.number(2) + 0x67`).

**Technical terms:**

1. `target == 3` — slot kind value representing `EMPTY` in the 4-kind cycle.
2. `_as_four_kind_arrow_handler` — AVM1 generator for companion slot arrow clicks.
3. `0x67` — ActionScript AVM1 `ActionGreater` opcode."""
)
def test_four_kind_arrow_allows_open_open_and_skips_duplicate_empty() -> None:
    with allure.step("Verify lobby_mode_and_start_rules.py checks EMPTY (3) without blocking 4"):
        rules_text = (PUBLIC / "packaging/ui/lobby/lobby_mode_and_start_rules.py").read_text(
            encoding="utf-8"
        )
        check_in("Source contains 'if target == 3:'", "if target == 3:", rules_text)
        check_false("Source omits 'if target in (3, 4):'", "if target in (3, 4):" in rules_text)
        check_in("Source checks candidate == 3", "avm.equal(candidate, avm.number(3))", rules_text)

    with allure.step("Verify generated LSS and LSSFS arrow handler bytecode"):
        lss_handler = mrules._as_four_kind_arrow_handler(0, 1, None)
        fs_handler = mrules._as_four_kind_arrow_handler(0, 1, mrules.avm.push(b"\x05\x01"))
        mrules._open_check_projection(lss_handler)
        mrules._open_check_projection(fs_handler)
        attach_json(
            "Four-kind arrow bytecode sizes",
            {"lss_handler_bytes": len(lss_handler), "fs_handler_bytes": len(fs_handler)},
        )
        check_false(
            "LSSFS loop handler never emits '>' comparison against kind 2",
            (mrules.avm.number(2) + b"\x67") in fs_handler,
        )


@allure.epic("Storage, Launcher & Localization")
@allure.feature("Final Stand Lobby Layout")
@allure.story("Companion slot layout swaps XY without offstage capture")
@allure.label("layer", "integration")
@allure.label("owner", "lss-packaging")
@allure.severity(allure.severity_level.NORMAL)
@allure.tag("python", "lssfs", "ui")
@allure.title("LSSFS companion slot layout avoids offstage capture and uses horizontal X coordinates")
@allure.description(
    """In `LSSFS`, companion rows are arranged horizontally rather than stacked vertically like standalone `LSS`.

This test verifies that `final_stand_lobby.py`:

1. contains no `_lss_native_y` vertical capture helper;
2. defines `_companion_slot_layout_definitions` using `_project_companions()`, `_x` assignments (`box1_x`, `lev1_x`), and `cap0x` without calling `Receive_SetDropDownVisible`.

**Technical terms:**

1. `_companion_slot_layout_definitions` — section of `final_stand_lobby.py` wiring companion slot geometry.
2. `_project_companions()` — runtime layout projection helper for horizontal companion cards."""
)
def test_final_stand_layout_avoids_offstage_capture_and_swaps_xy() -> None:
    with allure.step("Inspect _companion_slot_layout_definitions in final_stand_lobby.py"):
        fs_text = (PUBLIC / "packaging/final_stand/final_stand_lobby.py").read_text(encoding="utf-8")
        check_false("final_stand_lobby.py omits _lss_native_y", "_lss_native_y" in fs_text)
        start = fs_text.index("def _companion_slot_layout_definitions(")
        end = fs_text.index("def _start_presentation_definitions(", start)
        layout_fn = fs_text[start:end]
        attach_json("Extracted layout function span", {"start_char": start, "end_char": end})
        check_in("Layout calls _project_companions()", "_project_companions()", layout_fn)
        check_false(
            "Layout does not call Receive_SetDropDownVisible",
            "Receive_SetDropDownVisible" in layout_fn,
        )
        check_in("Layout assigns box1_x to _x", '"_x", box1_x', layout_fn)
        check_in("Layout assigns lev1_x to _x", '"_x", lev1_x', layout_fn)
        check_in("Layout allocates cap0x local variable", 'avm.local("cap0x"', layout_fn)


@allure.epic("Storage, Launcher & Localization")
@allure.feature("Final Stand Party Panel Integration")
@allure.story("Local party row callbacks, peer wargear, and rank projection")
@allure.label("layer", "integration")
@allure.label("owner", "lss-packaging")
@allure.severity(allure.severity_level.CRITICAL)
@allure.tag("python", "lssfs", "avm1")
@allure.title("LSSFS party row edge allows open rows, updates peer wargear/ranks, and keeps AVM1 pool-free")
@allure.description(
    """In the Final Stand party panel, open rows must initialize cleanly while peer rows refresh level labels, rank gems/badges, custom hero markers, and wargear hover tooltips without AVM1 constant-pool collisions.

This test verifies that:

1. `init_player_edge` calls `LOCAL` without prematurely invoking `APPLY_PEER_WARGEAR` or `NATIVE_ROW_LEVEL`;
2. `refresh_peer_row`, `_apply_peer_wargear`, receiver functions (`_receive_row_level`, `_receive_row_rank`, `_receive_peer_wargear`, `_receive_custom`), `_apply_row_rank`, `_project`, and `OnWargearRollOver` produce pool-free bytecode free of unsafe `ActionStrictEquals` (`0x66`) or `gotoAndStop` calls;
3. `final_stand_lobby.py` wires `lssFsPartyRowLevelLabel` and `_set_native_rank(..., allow_row_level=True)`;
4. `_host_ready_tooltip_tail` emits pool-free, branch-valid bytecode setting `ready_mc.tooltip_description` to `$65001027` (`LSS`) and `$65002029` (`LSSFS`).

**Technical terms:**

1. `init_player_edge` / `refresh_peer_row` — AVM1 hooks wrapping Final Stand party row initialization and peer updates.
2. `0x66` (`ActionStrictEquals`) — AVM1 opcode avoided in receiver numeric coercions (`Number(...)`).
3. `rank_image._visible` — ActionScript property cleared during party row projection."""
)
def test_final_stand_init_player_edge_allows_open_rows_and_refreshes_peer_tail() -> None:
    index_arg = mrules.avm.push(enc.reg(1))

    with allure.step("Verify init_player_edge and refresh_peer_row bytecode hooks"):
        edge = fs_party.init_player_edge(index_arg)
        ppt._no_pool_references(edge)
        check_in("init_player_edge embeds LOCAL\\0", fs_party.LOCAL.encode("ascii") + b"\x00", edge)
        check_false(
            "init_player_edge excludes APPLY_PEER_WARGEAR\\0",
            (fs_party.APPLY_PEER_WARGEAR.encode("ascii") + b"\x00") in edge,
        )
        check_false(
            "init_player_edge excludes NATIVE_ROW_LEVEL\\0",
            (fs_party.NATIVE_ROW_LEVEL.encode("ascii") + b"\x00") in edge,
        )

        tail = fs_party.refresh_peer_row(index_arg)
        ppt._no_pool_references(tail)
        for attr in (
            "NATIVE_ROW_LEVEL",
            "ROW_LEVEL",
            "PEER_WARGEAR",
            "APPLY_PEER_WARGEAR",
            "NATIVE_ROW_RANK",
            "APPLY_ROW_RANK",
        ):
            symbol = getattr(fs_party, attr)
            check_in(f"refresh_peer_row embeds {attr}\\0", symbol.encode("ascii") + b"\x00", tail)

    with allure.step("Verify _apply_peer_wargear and receiver function bytecode"):
        apply_fn = fs_party._apply_peer_wargear()
        ppt._no_pool_references(apply_fn)
        check_in("_apply_peer_wargear embeds forceReload\\0", b"forceReload\x00", apply_fn)
        check_in(
            "_apply_peer_wargear embeds PEER_WARGEAR_TEXTURE\\0",
            fs_party.PEER_WARGEAR_TEXTURE.encode("ascii") + b"\x00",
            apply_fn,
        )

        receiver_summary: dict[str, list[int]] = {}
        for fn_name in (
            "_receive_row_level",
            "_receive_row_rank",
            "_receive_peer_wargear",
            "_receive_custom",
        ):
            body = getattr(fs_party, fn_name)()
            ppt._no_pool_references(body)
            fn_act = gfx_codec.iter_actions(body)[0]
            ops = [
                act["op"]
                for act in gfx_codec.iter_actions(
                    body[fn_act["code_off"] : fn_act["code_off"] + fn_act["code_len"]]
                )
            ]
            receiver_summary[fn_name] = ops
            check_in(f"{fn_name} coerces via number\\0", b"number\x00", body)
            check_false(f"{fn_name} omits opcode 0x66", 0x66 in ops)
        attach_json("Receiver function opcodes", receiver_summary)

    with allure.step("Verify rank rendering, projection visibility, and custom payload exclusions"):
        apply_rank = fs_party._apply_row_rank()
        ppt._no_pool_references(apply_rank)
        check_in("_apply_row_rank embeds ROW_RANK\\0", fs_party.ROW_RANK.encode("ascii") + b"\x00", apply_rank)
        check_in("_apply_row_rank references gem_mc\\0", b"gem_mc\x00", apply_rank)
        check_in("_apply_row_rank references badge_mc\\0", b"badge_mc\x00", apply_rank)
        check_false("_apply_row_rank omits gotoAndStop\\0", b"gotoAndStop\x00" in apply_rank)

        receive_rank = fs_party._receive_row_rank()
        check_in(
            "_receive_row_rank embeds NATIVE_ROW_RANK\\0",
            fs_party.NATIVE_ROW_RANK.encode("ascii") + b"\x00",
            receive_rank,
        )
        check_in(
            "_receive_row_rank embeds APPLY_ROW_RANK\\0",
            fs_party.APPLY_ROW_RANK.encode("ascii") + b"\x00",
            receive_rank,
        )
        check_false("_receive_row_rank omits gotoAndStop\\0", b"gotoAndStop\x00" in receive_rank)

        project_fn = fs_party._project()
        ppt._no_pool_references(project_fn)
        rank_image = fs_party.avm.member(fs_party.avm.variable("row"), "rank_image")
        check_in(
            "_project sets row.rank_image._visible = false",
            fs_party.avm.set_member(rank_image, "_visible", fs_party.FALSE),
            project_fn,
        )
        check_false(
            "_project never sets row.rank_image._visible = true",
            fs_party.avm.set_member(rank_image, "_visible", fs_party.TRUE) in project_fn,
        )

        receive_custom = fs_party._receive_custom()
        for field in (b"rankGem", b"rankBadge"):
            check_false(f"_receive_custom excludes {field.decode('ascii')}\\0", (field + b"\x00") in receive_custom)

    with allure.step("Verify final_stand_lobby.py wiring and OnWargearRollOver edge"):
        lobby_src = (PUBLIC / "packaging/final_stand/final_stand_lobby.py").read_text(encoding="utf-8")
        check_in("final_stand_lobby.py defines lssFsPartyRowLevelLabel", "lssFsPartyRowLevelLabel", lobby_src)
        check_in(
            "final_stand_lobby.py calls _set_native_rank(1, allow_row_level=True)",
            "_set_native_rank(1, allow_row_level=True)",
            lobby_src,
        )
        check_in(
            "final_stand_lobby.py calls _set_native_rank(2, allow_row_level=True)",
            "_set_native_rank(2, allow_row_level=True)",
            lobby_src,
        )

        rollover = fs_party.callback_edge("OnWargearRollOver")
        ppt._no_pool_references(rollover)
        check_in("OnWargearRollOver embeds LOCAL\\0", fs_party.LOCAL.encode("ascii") + b"\x00", rollover)
        check_in(
            "OnWargearRollOver embeds CUSTOM_DATA\\0",
            fs_party.CUSTOM_DATA.encode("ascii") + b"\x00",
            rollover,
        )

    with allure.step("Verify _host_ready_tooltip_tail emits pool-free host tooltip tails for LSS and LSSFS"):
        host_tip_summary: dict[str, dict[str, object]] = {}
        for variant_name, profile, expected_id in (
            ("lss", ppt.STANDALONE, "$65001027"),
            ("lssfs", ppt.FINAL_STAND, "$65002029"),
        ):
            host_tail = ppt._host_ready_tooltip_tail(profile)
            ppt._no_pool_references(host_tail)
            host_branches = safety._branches(host_tail)
            for sym in ("party_mc", "party_member_01_mc", "ready_mc", "TooltipType", "TypeGeneric", "tooltip_type", "tooltip_description", expected_id):
                check_in(f"{variant_name} _host_ready_tooltip_tail embeds {sym}\\0", sym.encode("ascii") + b"\x00", host_tail)
            host_tip_summary[variant_name] = {
                "bytes": len(host_tail),
                "branch_count": len(host_branches),
                "tooltip_id": expected_id,
            }
        attach_json("Host skull tooltip tail AVM1 summary", host_tip_summary)


@allure.epic("Storage, Launcher & Localization")
@allure.feature("Hero Rank Art & Party Movie Inverse")
@allure.story("Hero rank art header parity with authored rosters and FS donor movie")
@allure.label("layer", "integration")
@allure.label("owner", "lss-packaging")
@allure.severity(allure.severity_level.NORMAL)
@allure.tag("python", "lssfs", "rank-art")
@allure.title("Hero rank art C++ suffixes match authored rosters and optional Final Stand party movie inverse")
@allure.description(
    """Hero rank gems and level badges in the lobby must match the C++ `hero_rank_art.h` race suffix table across both 8-hero and 12-hero rosters, and when a local Steam Final Stand archive is present, the derived party SWF must match the pinned output digest.

This test verifies that:

1. `hero_rank_art.h` declares all 12 hero gem suffixes;
2. every generated `public/out/*/last_stand_roster.json` file (if `public/out` exists) assigns `t{tier}_{suffix}` gems and `{level}` badge paths (preserving the legacy 8-hero slot-5 level-13 `t3_eldar` image case);
3. if the local Steam Final Stand donor archive exists, `ppt.derive(donor, ppt.FINAL_STAND)` reproduces `FS_PARTY_OUTPUT`.

**Technical terms:**

1. `hero_rank_art.h` — C++ header mapping hero indices `0..11` to rank gem texture suffixes.
2. `last_stand_roster.json` — generated hero level/badge catalog under `public/out/<variant>/`.
3. `FS_PARTY_MOVIE` / `FS_PARTY_OUTPUT` — pinned donor input and derived Final Stand party SWF digests."""
)
def test_hero_rank_art_header_matches_authored_rosters_and_fs_party_inverse() -> None:
    with allure.step("Parse 12 hero rank suffixes from hero_rank_art.h"):
        header = (PUBLIC / "src/core/model/heroes/hero_rank_art.h").read_text(encoding="utf-8")
        suffixes = re.findall(r'"([a-z]+)",\s*//\s*\d+:', header)
        attach_json("Parsed hero_rank_art.h suffixes", {"count": len(suffixes), "suffixes": suffixes})
        check_eq("hero_rank_art.h declares 12 hero gem suffixes", len(suffixes), 12)

    out_dir = PUBLIC / "out"
    checked_rosters: list[dict[str, object]] = []
    if out_dir.is_dir():
        with allure.step("Verify authored last_stand_roster.json gem and background paths under public/out"):
            for roster_file in sorted(out_dir.glob("*/last_stand_roster.json")):
                heroes = json.loads(roster_file.read_text(encoding="utf-8"))["heroes"]
                rel_name = roster_file.relative_to(PUBLIC).as_posix()
                checked_rosters.append({"file": rel_name, "hero_count": len(heroes)})
                if len(heroes) == 12:
                    for idx, hero in enumerate(heroes):
                        for entry in hero["levels"]:
                            lvl = entry["level"]
                            tier = (lvl - 1) // 5 + 1
                            assert (
                                entry["image"]
                                == f"generic/last_stand_badges/gems/t{tier}_{suffixes[idx]}"
                            )
                            assert entry["background"] == f"generic/last_stand_badges/{lvl}"
                elif len(heroes) == 8:
                    for idx, hero in enumerate(heroes):
                        for entry in hero["levels"]:
                            lvl = entry["level"]
                            tier = (lvl - 1) // 5 + 1
                            expected_img = f"generic/last_stand_badges/gems/t{tier}_{suffixes[idx]}"
                            if (
                                idx == 5
                                and lvl == 13
                                and entry["image"] == "generic/last_stand_badges/gems/t3_eldar"
                            ):
                                continue
                            assert entry["image"] == expected_img
                            assert entry["background"] == f"generic/last_stand_badges/{lvl}"
            attach_json("Verified roster catalogs", checked_rosters)
            check_true("Authored roster sweep completed cleanly", True)
    else:
        with allure.step("No public/out directory present; skip optional authored roster sweep"):
            attach_json("Authored roster sweep status", {"status": "skipped", "reason": "public/out absent"})

    fs_sga = (
        Path(r"C:\Program Files (x86)\Steam\steamapps\common\Dawn of War II - Retribution\FinalStand\Archives")
        / FS_PARTY_MOVIE.archive
    )
    if fs_sga.is_file():
        with allure.step("Verify derived Final Stand party movie matches FS_PARTY_OUTPUT pin"):
            idx = read_index(fs_sga, "DATA")
            members = {m.path: m for m in idx.members()}
            donor = idx.read_payload(members[FS_PARTY_MOVIE.member], FS_PARTY_MOVIE.pin[0] + 4096)
            donor_sig = (len(donor), toolchain.sha(donor))
            if donor_sig == FS_PARTY_MOVIE.pin:
                party, _ = ppt.derive(donor, ppt.FINAL_STAND)
                derived_sig = (len(party), toolchain.sha(party))
                attach_json(
                    "Final Stand party movie inverse verification",
                    {"donor": donor_sig, "derived": derived_sig, "expected": FS_PARTY_OUTPUT},
                )
                check_eq("Derived Final Stand party SWF matches FS_PARTY_OUTPUT", derived_sig, FS_PARTY_OUTPUT)
            else:
                attach_json(
                    "Local Final Stand donor pin mismatch; skipped inverse check",
                    {"observed_donor": donor_sig, "expected_pin": FS_PARTY_MOVIE.pin},
                )
    else:
        with allure.step("Local Steam Final Stand archive absent; skip donor party movie inverse check"):
            attach_json(
                "Local Steam archive status",
                {"archive_path": str(fs_sga), "status": "skipped_absent"},
            )


if __name__ == "__main__":
    raise SystemExit(pytest.main([__file__, "-v"]))
