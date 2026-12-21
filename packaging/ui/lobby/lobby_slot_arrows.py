"""Derive the release slot-arrow primitives from a caller-owned HERO original.

This bounded component is not a complete matchmaking movie producer. It holds
only identities and remapping rules; native artwork is read from the supplied
game movie and is never embedded in source.
"""
from __future__ import annotations

import struct

from game_input_profile import HERO_MOVIE
from ui.codec import gfx_codec as codec
from ui.codec import toolchain


HERO_PIN = HERO_MOVIE.pin
SHAPES = {
    281: {"target": 600, "source_bitmap": 100, "target_bitmap": 55,
          "source_sha256": "164CBECEE96B114E94DD4F455D45F0375E8EB7C156931838D957EB5B7FF7E35F",
          "target_sha256": "D4D3E3D91B76830EE9D8C2F46FC117E9A75DECE14A7EA5E554AE5EC6DC9D49AA"},
    278: {"target": 601, "source_bitmap": 102, "target_bitmap": 57,
          "source_sha256": "D3D193BDCB72A7D28DA85338C4666A3716A810844D7827FA1224CF764E00DCCF",
          "target_sha256": "E3553B4022110DC8C5C34CEB847C9B4945BCA0D28061A0E9280B608530BEF1D7"},
    279: {"target": 602, "source_bitmap": 103, "target_bitmap": 58,
          "source_sha256": "09674FD9527820CBD91F206114F54FD612727FB8800EAFE01D618BA73B6808E0",
          "target_sha256": "E7C6353EADC6623D6DF73341933BC0F9F0B89FD809E5EC575C037A9481B65707"},
}
BUTTON_SOURCE_SHA256 = "BCF0FC795227878CE12C3EC24E4ABB343AF84C2E1D2B9762E7C106CBB71906BC"
BUTTON_TARGET_SHA256 = "C2BA2D9A1E7B6A6FFFDB42E00ADA499E569621AE3CC72105A0E16397E5AFC917"
SOURCE_ORDER = (281, 278, 279)


def _require(condition: bool, reason: str) -> None:
    toolchain.require(condition, "FINAL_ARROW_" + reason)


def _movie(data: bytes):
    try:
        _require(len(data) == HERO_PIN[0] and toolchain.sha(data) == HERO_PIN[1], "HERO_IDENTITY")
        _require(data[:4] == b"GFX\x08" and struct.unpack_from("<I", data, 4)[0] == len(data),
                 "HERO_HEADER")
        movie = codec.Movie(data)
        _require(len(movie.tags) == 606 and movie.tags[-1].code == 0, "HERO_TAG_CENSUS")
        cursor = movie.first_tag
        for index, tag in enumerate(movie.tags):
            _require(tag.off == cursor and tag.body in (tag.off + 2, tag.off + 6)
                     and tag.body + tag.len <= len(data) and tag.raw == data[tag.off:tag.body + tag.len]
                     and (tag.code != 0 or (index == len(movie.tags) - 1 and tag.len == 0)), "HERO_TAG_BOUNDS")
            cursor = tag.body + tag.len
        _require(cursor == len(data), "HERO_TAG_END")
        return movie
    except (ValueError, IndexError, struct.error, SystemExit) as exc:
        raise toolchain.Refusal("FINAL_ARROW_HERO_PARSE", str(exc)) from exc


def _one(movie, code: int, character: int):
    tags = [tag for tag in movie.tags if tag.code == code and tag.len >= 2
            and struct.unpack_from("<H", movie.d, tag.body)[0] == character]
    _require(len(tags) == 1, "SOURCE_TAG_NOT_UNIQUE_" + str(character))
    tag = tags[0]
    return movie.d[tag.body:tag.body + tag.len]


def _shape(source_id: int, body: bytes) -> tuple[bytes, dict]:
    spec = SHAPES[source_id]
    _require(len(body) == 50 and toolchain.sha(body) == spec["source_sha256"],
             "SOURCE_SHAPE_IDENTITY_" + str(source_id))
    _require(struct.unpack_from("<H", body, 0)[0] == source_id
             and struct.unpack_from("<H", body, 11)[0] == 0xFFFF
             and struct.unpack_from("<H", body, 21)[0] == spec["source_bitmap"],
             "SOURCE_SHAPE_LAYOUT_" + str(source_id))
    changed = bytearray(body)
    struct.pack_into("<H", changed, 0, spec["target"])
    struct.pack_into("<H", changed, 21, spec["target_bitmap"])
    _require(toolchain.sha(changed) == spec["target_sha256"], "TARGET_SHAPE_IDENTITY_" + str(source_id))
    inverse = bytearray(changed)
    struct.pack_into("<H", inverse, 0, source_id)
    struct.pack_into("<H", inverse, 21, spec["source_bitmap"])
    _require(bytes(inverse) == body, "SHAPE_INVERSE_" + str(source_id))
    return codec.emit_long_tag(2, bytes(changed)), {"source_id": source_id, "target_id": spec["target"],
                                                   "source_sha256": spec["source_sha256"],
                                                   "target_sha256": toolchain.sha(changed),
                                                   "inverse_matches_source": True}


def _button(body: bytes) -> tuple[bytes, dict]:
    _require(len(body) == 27 and toolchain.sha(body) == BUTTON_SOURCE_SHA256, "SOURCE_BUTTON_IDENTITY")
    _require(struct.unpack_from("<H", body, 0)[0] == 282
             and tuple(struct.unpack_from("<H", body, off)[0] for off in (6, 13, 20)) == SOURCE_ORDER,
             "SOURCE_BUTTON_LAYOUT")
    changed = bytearray(body)
    struct.pack_into("<H", changed, 0, 603)
    for off, character in zip((6, 13, 20), (600, 601, 602)):
        struct.pack_into("<H", changed, off, character)
    _require(toolchain.sha(changed) == BUTTON_TARGET_SHA256, "TARGET_BUTTON_IDENTITY")
    inverse = bytearray(changed)
    struct.pack_into("<H", inverse, 0, 282)
    for off, character in zip((6, 13, 20), SOURCE_ORDER):
        struct.pack_into("<H", inverse, off, character)
    _require(bytes(inverse) == body, "BUTTON_INVERSE")
    return codec.emit_long_tag(34, bytes(changed)), {"source_id": 282, "target_id": 603,
                                                   "source_sha256": BUTTON_SOURCE_SHA256,
                                                   "target_sha256": toolchain.sha(changed),
                                                   "inverse_matches_source": True}


def derive_from_owned_hero(data: bytes) -> tuple[list[bytes], dict]:
    """Return three remapped shape tags and one button tag, entirely in memory."""
    movie = _movie(data)
    tags, sources = [], []
    for character in SOURCE_ORDER:
        tag, facts = _shape(character, _one(movie, 2, character))
        tags.append(tag)
        sources.append(facts)
    button, facts = _button(_one(movie, 34, 282))
    tags.append(button)
    sources.append(facts)
    return tags, {"donor_sha256": toolchain.sha(data), "source_tag_count": 606,
                  "definitions": sources, "source_bytes_unchanged": True,
                  "scope": "four native-derived arrow tags only; no matchmaking movie generated"}
