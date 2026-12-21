"""Verify Final Stand lobby SWF emits OnLssFsNativeMapSelected on native map dropdown selection."""
from __future__ import annotations

import hashlib
import struct
import sys
from pathlib import Path

import pytest

_TESTS_ROOT = Path(__file__).resolve().parents[1]
_PACKAGING_ROOT = Path(__file__).resolve().parents[2] / "packaging"
for _extra in (_TESTS_ROOT, _PACKAGING_ROOT):
    if str(_extra) not in sys.path:
        sys.path.insert(0, str(_extra))

from allure_helpers import (  # noqa: E402
    allure,
    attach_json,
    check_eq,
    check_false,
    check_in,
    check_true,
)
from final_stand import final_stand_lobby as fs_lobby  # noqa: E402
from game_input_profile import FS_MATCHMAKING_MOVIE, FS_PARTY_MOVIE, MATCHMAKING_MOVIE  # noqa: E402
from tables.sga_index import read_index  # noqa: E402
from ui.codec import gfx_codec as codec  # noqa: E402

GAME = Path(r"C:\Program Files (x86)\Steam\steamapps\common\Dawn of War II - Retribution")


def _decode_pushes(stream: bytes, actions: list[dict]) -> tuple[list[str], list[int]]:
    strings: list[str] = []
    pool_refs: list[int] = []
    for action in actions:
        if action["op"] != 0x96:
            continue
        payload = stream[action["payload"]:action["nxt"]]
        pos = 0
        while pos < len(payload):
            kind = payload[pos]
            pos += 1
            if kind == 0:
                end = payload.index(0, pos)
                strings.append(payload[pos:end].decode("latin1"))
                pos = end + 1
            elif kind in (1, 7):
                pos += 4
            elif kind in (2, 3):
                pass
            elif kind in (4, 5):
                pos += 1
            elif kind == 6:
                pos += 8
            elif kind == 8:
                pool_refs.append(payload[pos])
                pos += 1
            elif kind == 9:
                pool_refs.append(struct.unpack_from("<H", payload, pos)[0])
                pos += 2
            else:
                raise AssertionError(f"Unsupported Push kind {kind}")
    return strings, pool_refs


def _read_sga_member(archive_path: Path, member_path: str) -> bytes:
    index = read_index(archive_path, "DATA")
    matches = [item for item in index.members(directory_prefix=member_path.rpartition("/")[0]) if item.path == member_path]
    assert len(matches) == 1, f"Expected unique archive member for {member_path}, got {len(matches)}"
    item = matches[0]
    return index.read_payload(item, item.size)


@allure.epic("Final Stand Compatibility")
@allure.feature("Native Final Stand Map Staging")
@allure.story("Lobby SWF Receive_SetDropDownSelection Callback Prefix")
@allure.label("layer", "unit")
@allure.label("owner", "lss-packaging")
@allure.severity(allure.severity_level.BLOCKER)
@allure.tag("python", "final-stand", "swf")
@allure.title("Receive_SetDropDownSelection prefix fires OnLssFsNativeMapSelected only for dropDownIndex == 0")
@allure.description(
    "To stage raw Final Stand .pak maps synchronously on both Host and Guest without timing races, "
    "`last_stand_matchmaking.gfx` must invoke `FEMovieLoader.ExecuteCallback(last_stand_info_mc.map_dropdown_mc, "
    "\"OnLssFsNativeMapSelected\", String(itemIndex))` inside `Receive_SetDropDownSelection` whenever "
    "`dropDownIndex == 0`, while addon controls (`dropDownIndex != 0`) return early before reaching the callback.\n\n"
    "This test verifies the emitted AVM1 bytecode structure, early-return ordering, live clip target, and zero "
    "constant-pool references."
)
def test_receive_set_dropdown_selection_prefix_emits_native_map_callback_for_index_zero_only() -> None:
    prefixes = fs_lobby._receiver_prefixes()
    selection_prefix = prefixes["Receive_SetDropDownSelection"]
    actions = codec.iter_actions(selection_prefix)
    strings, pool_refs = _decode_pushes(selection_prefix, actions)

    return_offsets = [i for i, a in enumerate(actions) if a["op"] == 0x3E]
    callback_offsets = [
        i for i, a in enumerate(actions)
        if a["op"] == 0x96
        and fs_lobby.NATIVE_MAP_SELECTED_CALLBACK.encode("ascii")
        in selection_prefix[a["payload"]:a["nxt"]]
    ]

    attach_json(
        "Receive_SetDropDownSelection prefix bytecode summary",
        {
            "byte_length": len(selection_prefix),
            "action_count": len(actions),
            "pool_ref_count": len(pool_refs),
            "return_action_indices": return_offsets,
            "callback_action_indices": callback_offsets,
            "callback_name": fs_lobby.NATIVE_MAP_SELECTED_CALLBACK,
        },
    )

    with allure.step("Verify zero constant-pool references and exact callback target/payload"):
        check_eq("Injected prefix contains zero constant-pool references", len(pool_refs), 0)
        check_eq("Exactly one OnLssFsNativeMapSelected emission", len(callback_offsets), 1)
        check_in("Callback name pushed as inline string", fs_lobby.NATIVE_MAP_SELECTED_CALLBACK, strings)
        check_in("FEMovieLoader target pushed", "FEMovieLoader", strings)
        check_in("ExecuteCallback method pushed", "ExecuteCallback", strings)
        check_in("Live map_dropdown_mc clip passed as sender", "map_dropdown_mc", strings)

    with allure.step("Verify addon dropdowns (dropDownIndex != 0) return early before OnLssFsNativeMapSelected"):
        check_true("At least one early Return precedes the native map callback", len(return_offsets) >= 1)
        check_true(
            "OnLssFsNativeMapSelected runs strictly after all addon early-return branches",
            callback_offsets[0] > max(return_offsets),
        )

    with allure.step("Verify non-selection dropdown setters do not emit OnLssFsNativeMapSelected"):
        for other in ("Receive_SetDropDownEnabled", "Receive_SetDropDownVisible"):
            other_stream = prefixes[other]
            other_strings, _ = _decode_pushes(other_stream, codec.iter_actions(other_stream))
            check_false(
                f"{other} does not emit {fs_lobby.NATIVE_MAP_SELECTED_CALLBACK}",
                fs_lobby.NATIVE_MAP_SELECTED_CALLBACK in other_strings,
            )


@allure.epic("Final Stand Compatibility")
@allure.feature("Native Final Stand Map Staging")
@allure.story("End-to-End Final Stand Lobby Movie Derivation")
@allure.label("layer", "integration")
@allure.label("owner", "lss-packaging")
@allure.severity(allure.severity_level.CRITICAL)
@allure.tag("python", "final-stand", "swf")
@allure.title("derive_lobby_movie builds valid Final Stand 0.81 matchmaking movie with OnLssFsNativeMapSelected")
@allure.description(
    "Runs `final_stand_lobby.derive_lobby_movie` against the pinned Final Stand 0.81 donor archives and verifies "
    "that all structural/inverse checks pass and `Receive_SetDropDownSelection` invokes `OnLssFsNativeMapSelected` "
    "before native FS 0.81 map panel loading."
)
def test_derive_lobby_movie_embeds_native_map_selected_callback() -> None:
    fs_data = GAME / "finalstand/Archives" / FS_MATCHMAKING_MOVIE.archive
    fs_party = GAME / "finalstand/Archives" / FS_PARTY_MOVIE.archive
    lss_archive = GAME / "LSS/Archives/LSS.sga"
    if not lss_archive.is_file():
        lss_archive = _PACKAGING_ROOT.parent / "out/lss-ui/LSS.sga"
    if not fs_data.is_file() or not fs_party.is_file() or not lss_archive.is_file():
        pytest.skip("Final Stand 0.81 or LSS companion donor archives unavailable")

    with allure.step("Load pinned Final Stand 0.81 and LSS companion lobby donor movies"):
        donor = _read_sga_member(fs_data, FS_MATCHMAKING_MOVIE.member)
        party = _read_sga_member(fs_party, FS_PARTY_MOVIE.member)
        lss_matchmaking = _read_sga_member(lss_archive, MATCHMAKING_MOVIE.member)

    with allure.step("Derive Final Stand lobby movie and verify inverse/structure invariants"):
        movie_bytes, structure = fs_lobby.derive_lobby_movie(donor, party, lss_matchmaking)
        movie_sha = hashlib.sha256(movie_bytes).hexdigest().upper()
        attach_json(
            "Derived Final Stand lobby movie summary",
            {
                "size": len(movie_bytes),
                "sha256": movie_sha,
                "native_map_selected_callback": structure.get("native_map_selected_callback"),
                "native_action_inverse": structure.get("native_action_inverse"),
            },
        )
        check_eq(
            "Metadata records OnLssFsNativeMapSelected callback",
            structure.get("native_map_selected_callback"),
            fs_lobby.NATIVE_MAP_SELECTED_CALLBACK,
        )
        check_true("Action inverse check passed", bool(structure.get("native_action_inverse")))

    with allure.step("Verify Receive_SetDropDownSelection body invokes OnLssFsNativeMapSelected before menu_survive_"):
        derived = fs_lobby.movie_shape(movie_bytes, "DERIVED_FS_LOBBY")
        fn_bytes = fs_lobby.root_definition(derived, "Receive_SetDropDownSelection")
        check_in(
            "OnLssFsNativeMapSelected present in Receive_SetDropDownSelection",
            fs_lobby.NATIVE_MAP_SELECTED_CALLBACK.encode("ascii"),
            fn_bytes,
        )
        cb_pos = fn_bytes.index(fs_lobby.NATIVE_MAP_SELECTED_CALLBACK.encode("ascii"))
        # Native FS 0.81 body begins right after our prefix; ensure callback is near the start of the function.
        check_true(
            "OnLssFsNativeMapSelected executes before the native Receive_SetDropDownSelection body",
            cb_pos < len(fn_bytes) // 2,
        )
