"""Guarded intermediate operations for the current matchmaking movie."""
from __future__ import annotations

import contextlib
import io
import struct
import sys
from pathlib import Path

sys.dont_write_bytecode = True
_PACKAGING_ROOT = Path(__file__).resolve().parents[1]
if str(_PACKAGING_ROOT) not in sys.path:
    sys.path.insert(0, str(_PACKAGING_ROOT))
from game_input_profile import MATCHMAKING_MOVIE  # noqa: E402
from movies import lobby_base_stage as base_cli  # noqa: E402
from ui.codec import gfx_codec, toolchain  # noqa: E402
from ui.lobby import lobby_base_layout  # noqa: E402

DONOR_BYTES, DONOR_SHA256 = MATCHMAKING_MOVIE.pin
BASE_BYTES = 80589
BASE_SHA256 = "25690F192B1D2935443318CD08D19B999912FF2A85AFDDF6B6111A5A8FB164C0"
BASE_FWS_SHA256 = "E1063DCAA3AE92BE7CF768330D0DEC6D9745F73E35EB3B1E35CF7A6077A7E557"
EXPORTED_BYTES = 32288
EXPORTED_SHA256 = "7D54DECCC88F291250B163FD26AFDBBCCB45F6BEA088F84D9F63A59691D10E58"
EDITED_BYTES = 32483
EDITED_SHA256 = "4FC1AD2BBDF37EC343CD62450CF7939F2AFF9A2C1B0DBDE77B3F1C8A67C95897"
IMPORTED_BYTES = 80754
IMPORTED_FWS_SHA256 = "0A650E8ADCE74200D9CBBDBE4ABC1EDDAE1D3CFDCC139C46E3DE2FE6E38750B7"
MOVIE_SHA256 = "E86E66B664D21DCD52E1E4EC4AB8A02E4C680FC73808636D1E07815ED7CEF52A"

# The only published ActionScript is this project-authored insertion. The
# exported input and the resulting mixed script are derived locally.
ANCHOR = (b"      Receive_SetDropDownVisible(5,g_dropDownBoxes[1].GetSelectedItem() == 3 "
          b"and g_dropDownBoxes[3].GetSelectedItem() != 3);\r\n")
INSERTION = (b'      if(typeof party_panel_mc.LssProjectCompanionRank == "function")\r\n'
             b"      {\r\n"
             b"         party_panel_mc.LssProjectCompanionRank(1);\r\n"
             b"         party_panel_mc.LssProjectCompanionRank(2);\r\n"
             b"      }\r\n")


def edit_exported(source: bytes) -> tuple[bytes, dict]:
    toolchain.require(len(source) == EXPORTED_BYTES and toolchain.sha(source) == EXPORTED_SHA256,
                      "EXPORTED_SCRIPT_IDENTITY_MISMATCH")
    toolchain.require(source.count(ANCHOR) == 1, "VISIBILITY_ANCHOR_NOT_UNIQUE")
    toolchain.require(source.count(INSERTION) == 0, "INSERTION_ALREADY_PRESENT")
    edited = source.replace(ANCHOR, ANCHOR + INSERTION, 1)
    toolchain.require(len(edited) == EDITED_BYTES and toolchain.sha(edited) == EDITED_SHA256,
                      "EDITED_SCRIPT_IDENTITY_MISMATCH")
    toolchain.require(edited.count(INSERTION) == 1 and edited.replace(INSERTION, b"", 1) == source,
                      "SCRIPT_EDIT_INVERSE_MISMATCH")
    return edited, {"exported_bytes": len(source), "exported_sha256": toolchain.sha(source),
                    "edited_bytes": len(edited), "edited_sha256": toolchain.sha(edited),
                    "unique_anchor": True, "exact_inverse": True}


def build_base(donor: bytes) -> bytes:
    try:
        source_shape = base_cli.movie_shape(donor, "donor", 454)
        with contextlib.redirect_stdout(io.StringIO()):
            base, _ = lobby_base_layout.build(donor, depth=5, callback=lobby_base_layout.MODE_CALLBACK,
                                             place=True, script=True, verbose=False)
        toolchain.require(isinstance(base, bytes) and len(base) == BASE_BYTES
                          and toolchain.sha(base) == BASE_SHA256, "BASE_IDENTITY_MISMATCH")
        output_shape = base_cli.movie_shape(base, "base", 463)
        first = source_shape["first_tag"]
        toolchain.require(first == output_shape["first_tag"] and donor[:4] == base[:4]
                          and donor[8:first] == base[8:first], "BASE_HEADER_CHANGED")
        return base
    except (base_cli.Refusal, ValueError, KeyError, IndexError, struct.error,
            AssertionError, SystemExit) as exc:
        raise toolchain.Refusal("BASE_TRANSFORM_REFUSED", str(exc)) from exc


def validate_result(base: bytes, imported: bytes) -> tuple[bytes, dict]:
    toolchain.require(len(imported) == IMPORTED_BYTES and imported[:4] == b"FWS\x08"
                      and struct.unpack_from("<I", imported, 4)[0] == len(imported)
                      and toolchain.sha(imported) == IMPORTED_FWS_SHA256,
                      "IMPORTED_MOVIE_IDENTITY_MISMATCH")
    movie = b"GFX" + imported[3:]
    toolchain.require(toolchain.sha(movie) == MOVIE_SHA256, "MOVIE_IDENTITY_MISMATCH")
    try:
        shape = base_cli.movie_shape(movie, "movie", 463)
        old = gfx_codec.Movie(base, "base")
        new = gfx_codec.Movie(movie, "movie")
        changed = [i for i, (left, right) in enumerate(zip(old.tags, new.tags))
                   if left.raw != right.raw]
        toolchain.require(len(changed) == 1 and old.tags[changed[0]].code == 12
                          and new.tags[changed[0]].code == 12, "ROOT_ACTION_CHANGE_MISMATCH")
        index = changed[0]
        toolchain.require(old.first_tag == new.first_tag and base[:4] == movie[:4]
                          and base[8:old.first_tag] == movie[8:new.first_tag], "MOVIE_HEADER_CHANGED")
        return movie, {"shape": shape, "root_action_index": index,
                       "unchanged_other_top_level_tags": len(old.tags) - 1}
    except (base_cli.Refusal, ValueError, IndexError, struct.error, SystemExit) as exc:
        raise toolchain.Refusal("MOVIE_SHAPE_REFUSED", str(exc)) from exc
