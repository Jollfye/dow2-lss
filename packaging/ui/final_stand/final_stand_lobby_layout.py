"""Place Last Stand controls against the native Final Stand party layout."""
from __future__ import annotations

import struct
from typing import NamedTuple

from ui.codec import gfx_codec as gfx, toolchain
from ui.hero import hero_level_skin
from ui.lobby import lobby_mode_and_start_rules as widgets, lobby_base_layout as controls
from ui.lobby.lobby_level_dropdown_skin import definitions, rect
from ui.lobby.party_panel_transform import FINAL_STAND


PARTY_DONOR = FINAL_STAND.pins["donor"]
DROPDOWN_BACKGROUND_LEFT = -440
DROPDOWN_BACKGROUND_WIDTH = 9680
DROPDOWN_BACKGROUND_HEIGHT = 1200
# The terminal's lip below the map monitor. The map buttons sit to either
# side and the lower indicator lights are beneath its bottom edge.
MODE_LEFT = 17575
MODE_TOP = 15050
MODE_WIDTH = 6500
MODE_HEIGHT = 920
# Insets measured against the accepted LSS companion group, with room for
# the sloped right end of the Final Stand card frame.
KIND_RIGHT_INSET = 2480
KIND_TOP_INSET = 610
LEVEL_GEAR_GAP = 120
# The accepted LSS level projector uses a 70% outer clip, a collapsed
# right edge of 124.96 px and an independently sized scrolling viewport.
LEVEL_SCALE = round(65536 * 0.70)
LEVEL_CLOSED_RIGHT_TWIPS = 2499
KIND_DROPDOWN_CHAR = controls.LEVEL_DROPDOWN_CHAR
LEVEL_DROPDOWN_CHAR = hero_level_skin.ROOTS[1]
LEVEL_ROW_SYMBOL = "lss_options_scroll_item"
KIND_ARROW_CHAR = widgets.PRODUCT_SLOT_ARROW_IDS["wrapper"]
KIND_CAPTION_CHAR = widgets.PRODUCT_SLOT_KIND_CAPTION_CHAR
# These nine authored LSS IDs are already used by unrelated native FS assets.
REMAPPED_IDS = dict(zip(range(290, 299), range(1100, 1109), strict=True))
KIND_NATIVE_IDS = frozenset((55, 57, 58, 163, 164, 165, 166, 167, 169, 170, 171, 172, 173, 174, 175, 176))
KIND_ARROW_IDS = frozenset(widgets.PRODUCT_SLOT_ARROW_IDS.values()) | {KIND_CAPTION_CHAR}
COMPANION_IDS = hero_level_skin.CLOSURE_IDS | KIND_NATIVE_IDS | KIND_ARROW_IDS | REMAPPED_IDS.keys()
NATIVE_CLASSES = (b"GenericDropDownBox", b"DropDownBox", b"ListBox", b"ScrollBox",
                  b"CustomButton", b"StretchableFrame")


def companion_assets(source: gfx.Movie, target: gfx.Movie) -> tuple[bytes, ...]:
    """Select the authored LSS widget closures and remap the FS collisions."""
    donor = definitions(source)
    installed = definitions(target)
    for char in hero_level_skin.FONT_IMPORTS:
        font = struct.pack("<H", char) + b"$NormalFont\0"
        imports = [tag for tag in source.tags if tag.code == 71 and tag.raw.endswith(font)]
        toolchain.require(len(imports) == 1 and
                          toolchain.sha(imports[0].raw) == hero_level_skin.FONT_IMPORTS[char],
                          "FS_COMPANION_FONT_IMPORT", str(char))
        donor[char] = imports[0]
        matches = [tag for tag in target.tags if tag.code == 71 and tag.raw.endswith(font)]
        if matches:
            toolchain.require(len(matches) == 1, "FS_COMPANION_FONT_COLLISION", str(char))
            installed[char] = matches[0]
    for name in NATIVE_CLASSES:
        matches = [[tag.raw for tag in movie.tags if tag.code == 59 and name + b"\0" in tag.raw]
                   for movie in (source, target)]
        toolchain.require(matches[0] and matches[0] == matches[1], "FS_COMPANION_NATIVE_CLASS", name.decode())
    toolchain.require(COMPANION_IDS <= donor.keys(), "FS_COMPANION_ASSET_CLOSURE")
    occupied = hero_level_skin._occupied(target.d, target, unique=False)
    private = (COMPANION_IDS - installed.keys()) | REMAPPED_IDS.keys()
    output_ids = {REMAPPED_IDS.get(char, char) for char in private}
    toolchain.require(len(output_ids) == len(private) and output_ids.isdisjoint(occupied),
                      "FS_COMPANION_CHARACTER_COLLISION")
    for char in COMPANION_IDS - private:
        toolchain.require(donor[char].raw == installed[char].raw, "FS_COMPANION_SHARED_ASSET", str(char))

    insertions = {}
    for char in private:
        tag = donor[char]
        body = bytearray(source.d[tag.body:tag.body + tag.len])
        if char in REMAPPED_IDS:
            toolchain.require(tag.code in (37, 39), "FS_COMPANION_REMAP_KIND", str(char))
            struct.pack_into("<H", body, 0, REMAPPED_IDS[char])
        if tag.code == 39:
            for child in gfx.sprite_children(source.d, tag):
                if child.code not in (26, 70):
                    continue
                toolchain.require(source.d[child.body] & 0x82 == 2
                                  and (child.code == 26 or source.d[child.body + 1] == 1),
                                  "FS_COMPANION_SPRITE_PLACE", str(char))
                offset = child.body - tag.body + (3 if child.code == 26 else 4)
                ref = struct.unpack_from("<H", body, offset)[0]
                toolchain.require(ref in COMPANION_IDS, "FS_COMPANION_SPRITE_DEPENDENCY", str(ref))
                if ref in REMAPPED_IDS:
                    struct.pack_into("<H", body, offset, REMAPPED_IDS[ref])
        raw_body = source.d[tag.body:tag.body + tag.len]
        insertions[tag.off] = tag.raw if body == raw_body else gfx.emit_long_tag(tag.code, bytes(body))
    for tag in source.tags:
        if tag.code == 78 and source.d[tag.body:tag.body + 2] == struct.pack("<H", 620):
            toolchain.require(toolchain.sha(tag.raw) == hero_level_skin.SCALING_GRID_PIN,
                              "FS_COMPANION_SCALING_GRID")
            insertions[tag.off] = tag.raw
    toolchain.require(len(insertions) == len(private) + 1, "FS_COMPANION_ASSET_INVENTORY")
    exports = ((controls.KIND_ROW_SYMBOL, controls.KIND_ROW_CHAR),
               (LEVEL_ROW_SYMBOL, hero_level_skin.ROOTS[0]),
               (widgets.PRODUCT_SLOT_ARROW_EXPORT, KIND_ARROW_CHAR))
    export_tags = []
    for name, char in exports:
        symbol = name.encode("ascii") + b"\0"
        toolchain.require(any(struct.pack("<H", char) + symbol in tag.raw for tag in source.tags if tag.code == 56)
                          and not any(symbol in tag.raw for tag in target.tags if tag.code == 56),
                          "FS_COMPANION_EXPORT", name)
        export_tags.append(gfx.emit_long_tag(56, struct.pack("<HH", 1, REMAPPED_IDS.get(char, char)) + symbol))
    return tuple(insertions[offset] for offset in sorted(insertions)) + tuple(export_tags)


def named_place(movie: gfx.Movie, placements: list[gfx.Tag], name: str) -> dict:
    places = [gfx.decode_place(movie, tag) for tag in placements if tag.code == 26]
    hits = [place for place in places if place["name"] == name]
    toolchain.require(len(hits) == 1, "FS_PLACE_NOT_UNIQUE", name)
    toolchain.require(hits[0]["flags"] == 0x26, "FS_UNEXPECTED_PLACE", name)
    return hits[0]


def _project(value: int, axis: str, *matrices: dict) -> int:
    for matrix in reversed(matrices):
        toolchain.require(matrix["rot0"] == matrix["rot1"] == 0, "FS_ROTATED_LAYOUT")
        value = matrix["t" + axis] + round(value * matrix["scale_" + axis] / 65536)
    return value


class CompanionCard(NamedTuple):
    frame: tuple[int, int, int, int]
    wargear: tuple[int, int, int, int]


def _companion_cards(lobby: gfx.Movie, raw_party: bytes) -> tuple[CompanionCard, ...]:
    toolchain.require((len(raw_party), toolchain.sha(raw_party)) == PARTY_DONOR, "FS_PARTY_DONOR_IDENTITY")
    party = gfx.Movie(raw_party, "native_final_stand_party")
    mount = named_place(lobby, lobby.places(None), "party_panel_mc")["matrix"]
    party_place = named_place(party, party.places(None), "party_mc")
    chars = definitions(party)
    rows = party.places(chars[party_place["char"]])
    cards = []
    for player in range(2, 4):
        row = named_place(party, rows, f"party_member_{player:02}_mc")
        placements = party.places(chars[row["char"]])
        row_places = [gfx.decode_place(party, tag) for tag in placements if tag.code == 26]
        frames = [place for place in row_places if place["depth"] == 2]
        toolchain.require(len(frames) == 1 and chars[frames[0]["char"]].code == 22, "FS_PARTY_CARD_FRAME")
        frame = frames[0]
        bounds, _ = rect(raw_party, chars[frame["char"]].body + 2)
        transform = (mount, party_place["matrix"], row["matrix"])
        frame_bounds = tuple(_project(edge, axis, *transform, frame["matrix"])
                             for edge, axis in zip(bounds, "xxyy", strict=True))

        # This is the rightmost slot in the authored gear strip.
        cell = named_place(party, placements, "wargear_04")
        image = named_place(party, party.places(chars[cell["char"]]), "image")
        image_tags = party.places(chars[image["char"]])
        toolchain.require(len(image_tags) == 1 and image_tags[0].code == 26, "FS_WARGEAR_ICON")
        icon = gfx.decode_place(party, image_tags[0])
        toolchain.require(chars[icon["char"]].code == 2, "FS_WARGEAR_ICON_SHAPE")
        bounds, _ = rect(raw_party, chars[icon["char"]].body + 2)
        wargear = tuple(_project(edge, axis, *transform, cell["matrix"], image["matrix"], icon["matrix"])
                        for edge, axis in zip(bounds, "xxyy", strict=True))
        cards.append(CompanionCard(frame_bounds, wargear))
    return tuple(cards)


def _companion_positions(lobby: gfx.Movie, raw_party: bytes) -> tuple[dict[str, dict], tuple]:
    companions = _companion_cards(lobby, raw_party)
    stage_left, stage_right, stage_top, stage_bottom = lobby.stage_bounds()
    placements = {}
    kind_centers = []
    for slot, card in enumerate(companions):
        card_left, card_right, card_top, card_bottom = card.frame
        _, gear_right, gear_top, gear_bottom = card.wargear
        right = card_right - KIND_RIGHT_INSET
        top = card_top + KIND_TOP_INSET
        kind_half_width = widgets.PRODUCT_SLOT_KIND_HALF_WIDTH_PX * 20
        kind_height = widgets.PRODUCT_SLOT_KIND_ARROW_SIZE_PX * 20
        kind_centers.append((right - kind_half_width, top + kind_height // 2))
        kind = controls.SLOT_CONTROL_SPECS[slot]
        kind_scale = controls.SLOT_CONTROL_SCALE
        placements[kind["name"]] = {"scale_x": kind_scale, "scale_y": kind["scale_y"], "rot0": 0, "rot1": 0,
                                    "tx": right - round(controls.DROP_RECT_TWIPS[1] * kind_scale / 65536),
                                    "ty": top}
        level = controls.SLOT_LEVEL_CONTROL_SPECS[slot]
        level_height = round(DROPDOWN_BACKGROUND_HEIGHT * LEVEL_SCALE / 65536)
        level_x = gear_right + LEVEL_GEAR_GAP - round(DROPDOWN_BACKGROUND_LEFT * LEVEL_SCALE / 65536)
        level_y = round((gear_top + gear_bottom - level_height) / 2)
        placements[level["name"]] = {"scale_x": LEVEL_SCALE, "scale_y": LEVEL_SCALE, "rot0": 0, "rot1": 0,
                                     "tx": level_x, "ty": level_y}
        left = min(right - 2 * kind_half_width, gear_right + LEVEL_GEAR_GAP)
        right = max(right, level_x + LEVEL_CLOSED_RIGHT_TWIPS)
        bottom = level_y + level_height
        toolchain.require(card_left < left < right < card_right
                          and card_top < top < top + kind_height <= level_y < bottom < card_bottom,
                          "FS_COMPANION_CONTROL_OUTSIDE_CARD", kind["name"])
        toolchain.require(stage_left <= left < right <= stage_right and stage_top <= top < bottom <= stage_bottom,
                          "FS_COMPANION_CONTROLS_OUTSIDE_STAGE", kind["name"])
    return placements, tuple(kind_centers)


def _place(name: str, depth: int, char: int, matrix: dict) -> bytes:
    body = struct.pack("<BHH", 0x26, depth, char) + gfx.encode_matrix(matrix) + name.encode("ascii") + b"\0"
    return gfx.emit_long_tag(26, body)


def place_controls(movie: gfx.Movie, raw_party: bytes) -> tuple[dict[int, bytes], dict, tuple]:
    root_places = movie.places(None)
    toolchain.require(all(tag.code == 26 for tag in root_places), "FS_ROOT_PLACE_LAYOUT")
    parent = named_place(movie, root_places, "last_stand_info_mc")
    hero = named_place(movie, root_places, "hero_selection_mc")
    parent_depth = hero["depth"] - 1
    toolchain.require(all(gfx.decode_place(movie, tag)["depth"] < parent_depth
                          for tag in root_places if tag.off != hero["off"]), "FS_MODE_LAYER")
    parent_tag = next(tag for tag in root_places if tag.off == parent["off"])
    depth_offset = parent_tag.body - parent_tag.off + 1
    above_terminal = (parent_tag.raw[:depth_offset] + struct.pack("<H", parent_depth)
                      + parent_tag.raw[depth_offset + 2:])

    sprite = definitions(movie)[parent["char"]]
    children = gfx.sprite_children(movie.d, sprite)
    toolchain.require([tag.code for tag in children] == [26, 26, 1, 0], "FS_INFO_FRAME_LAYOUT")
    native_map = named_place(movie, children, controls.MAP_NAME)
    toolchain.require(native_map["depth"] == 4
                      and parent["matrix"]["scale_x"] == parent["matrix"]["scale_y"] == 65536
                      and parent["matrix"]["rot0"] == parent["matrix"]["rot1"] == 0,
                      "FS_MAP_PLACE_LAYOUT")
    mode = dict(native_map["matrix"])
    mode["scale_x"] = round(MODE_WIDTH * 65536 / DROPDOWN_BACKGROUND_WIDTH)
    mode["scale_y"] = round(MODE_HEIGHT * 65536 / DROPDOWN_BACKGROUND_HEIGHT)
    mode["tx"] = (MODE_LEFT - parent["matrix"]["tx"]
                  - round(DROPDOWN_BACKGROUND_LEFT * mode["scale_x"] / 65536))
    mode["ty"] = MODE_TOP - parent["matrix"]["ty"]
    companion, centers = _companion_positions(movie, raw_party)
    for matrix in companion.values():
        matrix["tx"] -= parent["matrix"]["tx"]
        matrix["ty"] -= parent["matrix"]["ty"]

    tx, ty = parent["matrix"]["tx"], parent["matrix"]["ty"]
    centers = tuple((x - tx, y - ty) for x, y in centers)
    chars = {spec["name"]: REMAPPED_IDS[KIND_DROPDOWN_CHAR] for spec in controls.SLOT_CONTROL_SPECS}
    chars.update({spec["name"]: LEVEL_DROPDOWN_CHAR for spec in controls.SLOT_LEVEL_CONTROL_SPECS})
    matrices = {controls.MODE_NAME: mode, **companion}
    parts = [_place(name, depth, chars.get(name, native_map["char"]), matrix)
             for depth, (name, matrix) in enumerate(matrices.items(), start=native_map["depth"] + 1)]
    offstage = {"scale_x": 65536, "scale_y": 65536, "rot0": 0, "rot1": 0,
                "tx": widgets.PRODUCT_SLOT_ARROW_OFFSTAGE[0], "ty": widgets.PRODUCT_SLOT_ARROW_OFFSTAGE[1]}
    for name, depth, kind, _, _ in widgets.PRODUCT_SLOT_ARROW_PLACEMENTS:
        parts.append(widgets.product_slot_arrow_placement(name, depth,
                     KIND_ARROW_CHAR if kind == "arrow" else KIND_CAPTION_CHAR))
        matrices[name] = offstage
    body = movie.d[sprite.body:sprite.body + 4] + b"".join(
        [tag.raw for tag in children[:2]] + parts + [tag.raw for tag in children[2:]])
    return {movie.tags.index(sprite): gfx.emit_long_tag(39, body),
            movie.tags.index(parent_tag): above_terminal}, matrices, centers
