"""Copy the checked compact matchmaking dropdown closure into the hero movie.

The donor is the locally produced matchmaking movie, not a distributed game
asset. FFDec's existing isolated XML roundtrip remaps every selected definition;
the hero movie keeps its own classes and receives only definitions and exports.
"""
from __future__ import annotations

import io
import struct
import xml.etree.ElementTree as ET
from collections import Counter

from movies.last_stand_ui_identity import MATCHMAKING_MOVIE_PIN

from ui.codec import gfx_codec as g
from ui.codec import toolchain
from ui.lobby.lobby_level_dropdown_skin import DEF_CODES


# Supported matchmaking input for the compact level skin.
DONOR_PIN = MATCHMAKING_MOVIE_PIN
ROOTS = (1036, 1082)
ROOT_TAG_PINS = {
    1036: "9229BFDE74FAAA2B3D9BC551D9F9E8137D73F79FADB6B7BD7C9D9D6245E38442",
    1078: "28902DE5FDAA5A2266B3CF41EF3080A0A3FD76B4FD416BD2475D39498A383AA8",
    1079: "422B12D63FD5CA13E9BE1D540E4FCA66699B045BBEBE98D197DFA3549FD21E49",
    1082: "AEDAA872AEC4AE78BBE9C84B7951DE83B35060B7E591473738E038519E2E088C",
}
# Native Options thumb middle/top/bottom: each contains two `stop()` frames.
# Complete raw tags are pinned so no other action can ride along in those sprites.
THUMB_STOP_TAGS = {
    1064: "7739E0B622B3470E254432BA5C4D2382E20782E092329AA76287C587CE279C37",
    1068: "CF7E664684F3F76BDB3BF16E78EBEF6056046D87E5A06A0D4A2A38918586117B",
    1072: "3792EAF53FEED901220133DE90136674852078C8F9B363B90280ECF7DBFDE4AE",
}
THUMB_FRAME_CHARACTERS = {1064: (1061, 1063), 1068: (1065, 1067), 1072: (1069, 1071)}
STOP_ACTION_RAW = bytes.fromhex("3F03020000000700")
# The two native scroll buttons contain only these three up/over/down/hit
# records. Their empty action tables and full source tag bytes are checked.
SCROLL_BUTTONS = {
    1058: {"sha256": "9EAE6B0156533E6D9369DCDDD842A3F4FE76E21D35E4E4270DDC59242124EEFF",
           "states": ((1055, 1, True, True, 0), (1056, 3, False, True, -560),
                      (1057, 2, False, False, -560)), "offsets": (0, 6, 13, 23)},
    1060: {"sha256": "84FF0491CC8631E910243FEEC01FA0504BA688C53984E274FDA0CE12533724AB",
           "states": ((1059, 1, True, True, 0), (1056, 3, False, True, 0),
                      (1057, 2, False, False, 0)), "offsets": (0, 6, 13, 20)},
}
FONT_IMPORTS = {
    97: "D29CA52E2847B2158694C7E95E4204549F44171355E22BC536EFF9961A5949E2",
    1024: "DE81CB17EC500C8E57DF3CCBF7179E7F2D8A939761C523752C565D596EF43010",
}
SCALING_GRID_PIN = "3719E7AB6941E691491B5152D216ED81F2F0A63E27F225A03D98CCAE80CE9160"
# Audited reachable definitions in the pinned donor. This is an identity and
# completeness guard, not a source of independent game-derived asset bytes.
CLOSURE_IDS = frozenset((
    32, 33, 34, 35, 96, 97, 100, 106, 128, 129, 130, 131, 132, 133, 134, 135, 136, 137,
    168, 290, 620, 621, 623, 624, 625, 626, 627, 628, 1000, 1001, 1002, 1003, 1004,
    1005, 1006, 1007, 1008, 1013, 1014, 1015, 1016, 1017, 1018, 1019, 1020, 1021, 1022,
    1023, 1024, 1025, 1026, 1027, 1028, 1029, 1030, 1031, 1032, 1033, 1034, 1035,
    1036, 1047, 1048, 1049, 1050, 1051, 1052, 1053, 1054, 1055, 1056, 1057, 1058,
    1059, 1060, 1061, 1062, 1063, 1064, 1065, 1066, 1067, 1068, 1069, 1070, 1071,
    1072, 1073, 1074, 1075, 1076, 1077, 1078, 1079, 1082,
))
DEFINITION_TYPES = {"UnknownTag": 1001, "DefineShapeTag": 2, "DefineShape2Tag": 22,
                    "DefineShape3Tag": 32, "DefineButton2Tag": 34, "DefineEditTextTag": 37,
                    "DefineSpriteTag": 39, "ImportAssets2Tag": 71}
CLOSURE_TYPE_COUNTS = {"UnknownTag": 23, "DefineShapeTag": 19, "DefineShape2Tag": 3,
                       "DefineShape3Tag": 4, "DefineButton2Tag": 2, "DefineEditTextTag": 7,
                       "DefineSpriteTag": 35, "ImportAssets2Tag": 2}
# Bitmap fill types, character IDs and multiplicities, audited against both the
# source XML and the exact binary tag bodies (including NewStyles records).
BITMAP_STYLES = {
    168: ((0x43, 35, 1),), 623: ((0x43, 32, 3),), 625: ((0x43, 33, 3),),
    627: ((0x43, 34, 3),),
    1047: ((0x43, 1021, 1), (0x43, 1020, 1), (0x43, 1018, 1), (0x43, 1017, 1)),
    1049: ((0x43, 1022, 1), (0x43, 1019, 1)),
    1051: ((0x43, 1008, 1), (0x43, 1007, 1), (0x43, 1006, 1)),
    1055: ((0x41, 1014, 1),), 1056: ((0x41, 1015, 1),),
    1057: ((0x41, 1016, 1),), 1059: ((0x41, 1013, 1),),
    1061: ((0x41, 1003, 1),), 1062: ((0x41, 1002, 1),),
    1065: ((0x41, 1001, 1),), 1066: ((0x41, 1000, 1),),
    1069: ((0x41, 1005, 1),), 1070: ((0x41, 1004, 1),),
}
FIRST_PRIVATE_ID = 2000
ROW_SYMBOL = "lss_hero_level_row"
DROPDOWN_SYMBOL = "lss_hero_level_dropdown"
COMPACT_SKIN_PIN = (7766, "5A64BFD97723624FE9197B1381ECECA7A236BA790481F192BA65AEAC87108772")
REF_KEYS = frozenset(("characterId", "characterID", "bitmapId", "fontId"))
ID_KEYS = frozenset(("spriteId", "shapeId", "buttonId", "characterID", "characterId", "bitmapId", "fontId"))


def _occurrences(data: bytes, token: bytes) -> int:
    return sum(data[index:index + len(token)] == token for index in range(len(data) - len(token) + 1))


def _validate_scroll_button(ident: int, tag, raw_tag, data: bytes) -> None:
    """Check the two native visual/hit controls; neither has a button action."""
    toolchain.require(ident in SCROLL_BUTTONS, "HERO_LEVEL_BUTTON_ID_REFUSED", str(ident))
    spec = SCROLL_BUTTONS[ident]
    toolchain.require(raw_tag.code == 34 and toolchain.sha(raw_tag.raw) == spec["sha256"]
                      and raw_tag.len >= 5 and struct.unpack_from("<HBH", data, raw_tag.body) == (ident, 0, 0)
                      and tag.attrib == {"type": "DefineButton2Tag", "buttonId": str(ident),
                                         "forceWriteAsLong": "true", "reserved": "0", "trackAsMenu": "false"},
                      "HERO_LEVEL_BUTTON_IDENTITY_REFUSED", str(ident))
    toolchain.require([item.tag for item in tag] == ["characters", "actions"]
                      and not tag[0].attrib and not tag[1].attrib and len(tag[1]) == 0
                      and not (tag[1].text or "").strip(), "HERO_LEVEL_BUTTON_ACTION_REFUSED", str(ident))
    records = list(tag[0])
    toolchain.require(len(records) == len(spec["states"]), "HERO_LEVEL_BUTTON_STATE_REFUSED", str(ident))
    for record, (character, depth, up, over, ty) in zip(records, spec["states"]):
        expected = {"type": "BUTTONRECORD", "buttonHasBlendMode": "false", "buttonHasFilterList": "false",
                    "buttonStateDown": "true", "buttonStateHitTest": "true",
                    "buttonStateOver": str(over).lower(), "buttonStateUp": str(up).lower(),
                    "characterId": str(character), "placeDepth": str(depth), "reserved": "0"}
        matrix = {"type": "MATRIX", "hasRotate": "false", "hasScale": "false",
                  "nRotateBits": "0", "nScaleBits": "0", "nTranslateBits": "11" if ty else "0",
                  "translateX": "0", "translateY": str(ty)}
        color = {"type": "CXFORMWITHALPHA", "hasAddTerms": "false", "hasMultTerms": "false", "nbits": "1"}
        toolchain.require(record.tag == "item" and record.attrib == expected
                          and [child.tag for child in record] == ["placeMatrix", "colorTransform"]
                          and record[0].attrib == matrix and record[1].attrib == color
                          and len(record[0]) == 0 and len(record[1]) == 0,
                          "HERO_LEVEL_BUTTON_STATE_REFUSED", str(ident))


def _validate_asset_actions(ident: int, tag, raw_tag, data: bytes) -> None:
    """Allow only the two checked Stop/End frames on each native thumb segment."""
    permitted = ()
    if ident in THUMB_STOP_TAGS:
        toolchain.require(raw_tag.code == 39 and toolchain.sha(raw_tag.raw) == THUMB_STOP_TAGS[ident]
                          and tag.get("type") == "DefineSpriteTag" and tag.get("frameCount") == "2"
                          and tag.get("hasEndTag") == "true",
                          "HERO_LEVEL_ACTION_IN_ASSET_REFUSED", str(ident))
        native = g.sprite_children(data, raw_tag)
        toolchain.require([child.code for child in native] == [12, 43, 26, 1, 12, 43, 26, 1, 0]
                          and native[0].raw == native[4].raw == STOP_ACTION_RAW,
                          "HERO_LEVEL_ACTION_IN_ASSET_REFUSED", str(ident))
        sub_tags = tag.find("subTags")
        toolchain.require(sub_tags is not None, "HERO_LEVEL_ACTION_IN_ASSET_REFUSED", str(ident))
        children = list(sub_tags)
        toolchain.require([child.get("type") for child in children] ==
                          ["DoActionTag", "FrameLabelTag", "PlaceObject2Tag", "ShowFrameTag",
                           "DoActionTag", "FrameLabelTag", "PlaceObject2Tag", "ShowFrameTag"]
                          and children[1].get("name") == "up" and children[5].get("name") == "over"
                          and (int(children[2].get("characterId", "-1")),
                               int(children[6].get("characterId", "-1"))) == THUMB_FRAME_CHARACTERS[ident],
                          "HERO_LEVEL_ACTION_IN_ASSET_REFUSED", str(ident))
        permitted = (children[0], children[4])
        toolchain.require(all(child.attrib == {"type": "DoActionTag", "actionBytes": "0700",
                                               "forceWriteAsLong": "true"} for child in permitted),
                          "HERO_LEVEL_ACTION_IN_ASSET_REFUSED", str(ident))
    for element in tag.iter():
        typ = element.get("type")
        toolchain.require(typ not in ("DoInitActionTag", "BUTTONCONDACTION")
                          and (element.tag != "actions" or (len(element) == 0 and not (element.text or "").strip()))
                          and element.get("placeFlagHasClipActions") in (None, "false")
                          and (typ != "DoActionTag" or element in permitted),
                          "HERO_LEVEL_ACTION_IN_ASSET_REFUSED", str(ident))


def _occupied(data: bytes, movie, *, unique: bool = True) -> set[int]:
    occupied = set()
    for tag in movie.tags:
        if tag.code in DEF_CODES and tag.len >= 2:
            ident = struct.unpack_from("<H", data, tag.body)[0]
            toolchain.require(not unique or ident not in occupied, "HERO_LEVEL_DUPLICATE_CHARACTER", str(ident))
            occupied.add(ident)
        elif tag.code == 71:
            body = data[tag.body:tag.body + tag.len]
            end = body.find(b"\0")
            toolchain.require(end >= 0 and end + 5 <= len(body) and body[end + 1:end + 3] == b"\x01\x00",
                              "HERO_LEVEL_IMPORT_MALFORMED")
            count = struct.unpack_from("<H", body, end + 3)[0]
            at = end + 5
            for _ in range(count):
                toolchain.require(at + 2 <= len(body), "HERO_LEVEL_IMPORT_MALFORMED")
                ident = struct.unpack_from("<H", body, at)[0]
                at += 2
                name_end = body.find(b"\0", at)
                toolchain.require(name_end >= 0 and (not unique or ident not in occupied), "HERO_LEVEL_IMPORT_MALFORMED")
                occupied.add(ident)
                at = name_end + 1
            toolchain.require(at == len(body), "HERO_LEVEL_IMPORT_MALFORMED")
        else:
            toolchain.require(tag.code != 57, "HERO_LEVEL_LEGACY_IMPORT_UNSUPPORTED")
    return occupied


def _checked_donor(data: bytes):
    toolchain.require((len(data), toolchain.sha(data)) == DONOR_PIN, "HERO_LEVEL_DONOR_IDENTITY_MISMATCH")
    movie = g.Movie(data, "hero_level_donor")
    toolchain.require(movie.sig == b"GFX" and movie.version == 8 and movie.file_length == len(data)
                      and len(movie.tags) == 589 and movie.tags[-1].code == 0,
                      "HERO_LEVEL_DONOR_STRUCTURE")
    for ident, digest in ROOT_TAG_PINS.items():
        matches = [tag for tag in movie.tags if tag.code == 39 and tag.len >= 2
                   and struct.unpack_from("<H", data, tag.body)[0] == ident]
        toolchain.require(len(matches) == 1 and toolchain.sha(matches[0].raw) == digest,
                          "HERO_LEVEL_DONOR_COMPONENT_MISMATCH", str(ident))
    return movie


def _xml_selection(xml: bytes, source, hero_occupied: set[int]):
    """Apply the same bounded reference traversal as the public scroll packet."""
    root = ET.parse(io.BytesIO(xml)).getroot()
    top = root.find("tags")
    toolchain.require(top is not None and len(top) == len(source.tags) - 1,
                      "HERO_LEVEL_XML_TAG_CENSUS")
    definitions = {}
    for index, tag in enumerate(top):
        typ = tag.get("type", "")
        ident = None
        if typ.startswith("Define"):
            for key in ("spriteId", "shapeId", "buttonId", "characterID"):
                if key in tag.attrib:
                    ident = int(tag.attrib[key])
                    break
        elif typ == "UnknownTag" and tag.get("tagId") == "1001":
            ident = int.from_bytes(bytes.fromhex(tag.get("unknownData", ""))[:2], "little")
        elif typ == "ImportAssets2Tag":
            tags, names = tag.find("tags"), tag.find("names")
            toolchain.require(tags is not None and names is not None and len(tags) == len(names),
                              "HERO_LEVEL_XML_IMPORT")
            for item in tags:
                value = int(item.text)
                toolchain.require(value not in definitions, "HERO_LEVEL_XML_DUPLICATE_ID", str(value))
                definitions[value] = index
        if ident is not None:
            toolchain.require(ident not in definitions, "HERO_LEVEL_XML_DUPLICATE_ID", str(ident))
            definitions[ident] = index

    seen, pending = set(), list(ROOTS)
    while pending:
        ident = pending.pop()
        if ident in seen:
            continue
        toolchain.require(ident in definitions, "HERO_LEVEL_UNDEFINED_REFERENCE", str(ident))
        seen.add(ident)
        tag = top[definitions[ident]]
        typ = tag.get("type", "")
        toolchain.require(typ in DEFINITION_TYPES and source.tags[definitions[ident]].code == DEFINITION_TYPES[typ],
                          "HERO_LEVEL_UNSUPPORTED_DEFINITION", typ)
        raw_tag = source.tags[definitions[ident]]
        if typ != "ImportAssets2Tag":
            toolchain.require(raw_tag.len >= 2 and struct.unpack_from("<H", source.d, raw_tag.body)[0] == ident,
                              "HERO_LEVEL_XML_DEFINITION_ID_MISMATCH", str(ident))
        if typ == "UnknownTag":
            toolchain.require(tag.get("tagId") == "1001" and bytes.fromhex(tag.get("unknownData", "")) ==
                              source.d[raw_tag.body:raw_tag.body + raw_tag.len],
                              "HERO_LEVEL_EXTERNAL_IMAGE_MISMATCH", str(ident))
        if typ in ("DefineShapeTag", "DefineShape2Tag", "DefineShape3Tag"):
            styles = Counter((int(element.get("fillStyleType")), int(element.get("bitmapId")))
                             for element in tag.iter() if element.get("type") == "FILLSTYLE"
                             and element.get("bitmapId") not in (None, "0", "65535"))
            expected_styles = Counter({(kind, bitmap): count for kind, bitmap, count in BITMAP_STYLES.get(ident, ())})
            toolchain.require(styles == expected_styles, "HERO_LEVEL_SHAPE_BITMAP_INVENTORY", str(ident))
            body = source.d[raw_tag.body:raw_tag.body + raw_tag.len]
            for (kind, bitmap), count in styles.items():
                token = bytes([kind]) + struct.pack("<H", bitmap)
                toolchain.require(_occurrences(body, token) == count, "HERO_LEVEL_SHAPE_BITMAP_SOURCE", str(ident))
        if typ == "ImportAssets2Tag":
            toolchain.require(tag.get("url") == "../fonts/gfxfontlib.swf", "HERO_LEVEL_IMPORT_SOURCE")
            toolchain.require(ident in FONT_IMPORTS and toolchain.sha(raw_tag.raw) == FONT_IMPORTS[ident]
                              and [item.tag for item in tag] == ["tags", "names"]
                              and [item.text for item in tag[0]] == [str(ident)]
                              and [item.text for item in tag[1]] == ["$NormalFont"],
                              "HERO_LEVEL_FONT_IMPORT_MISMATCH", str(ident))
        if typ == "DefineButton2Tag":
            _validate_scroll_button(ident, tag, raw_tag, source.d)
        _validate_asset_actions(ident, tag, raw_tag, source.d)
        for element in tag.iter():
            for key, value in element.attrib.items():
                if key in REF_KEYS:
                    reference = int(value)
                    if reference not in (0, 65535, ident):
                        pending.append(reference)
    toolchain.require(set(ROOT_TAG_PINS).issubset(seen), "HERO_LEVEL_REQUIRED_CLOSURE_MISSING")
    toolchain.require(set(THUMB_STOP_TAGS).issubset(seen), "HERO_LEVEL_REQUIRED_THUMB_MISSING")
    toolchain.require(seen == CLOSURE_IDS and Counter(top[definitions[ident]].get("type") for ident in seen)
                      == CLOSURE_TYPE_COUNTS, "HERO_LEVEL_CLOSURE_INVENTORY_MISMATCH")
    mapping = {ident: FIRST_PRIVATE_ID + i for i, ident in enumerate(sorted(seen))}
    toolchain.require(max(mapping.values()) <= 65535 and not (set(mapping.values()) & hero_occupied)
                      and not (set(mapping.values()) & set(definitions)), "HERO_LEVEL_CHARACTER_COLLISION")
    indexes = {definitions[ident] for ident in seen}
    id_checks = []
    for index in indexes:
        tag = top[index]
        typ = tag.get("type")
        if typ == "UnknownTag":
            payload = bytes.fromhex(tag.get("unknownData", ""))
            old = int.from_bytes(payload[:2], "little")
            toolchain.require(tag.get("tagId") == "1001" and old in mapping,
                              "HERO_LEVEL_UNKNOWN_DEFINITION")
            tag.set("unknownData", (mapping[old].to_bytes(2, "little") + payload[2:]).hex())
        elif typ == "ImportAssets2Tag":
            tags, names = tag.find("tags"), tag.find("names")
            for position in reversed(range(len(tags))):
                old = int(tags[position].text)
                if old not in mapping:
                    tags.remove(tags[position])
                    names.remove(names[position])
                else:
                    tags[position].text = str(mapping[old])
        else:
            for element in tag.iter():
                for key, value in list(element.attrib.items()):
                    if key in ID_KEYS:
                        old = int(value)
                        toolchain.require(old in mapping or old in (0, 65535),
                                          "HERO_LEVEL_XML_UNMAPPED_REFERENCE", str(old))
                        wanted = mapping.get(old, old)
                        element.set(key, str(wanted))
                        id_checks.append((element, key, wanted))
    toolchain.require(all(int(element.get(key)) == wanted for element, key, wanted in id_checks),
                      "HERO_LEVEL_XML_REMAP_MISMATCH")
    auxiliary = []
    for index, tag in enumerate(top):
        code = source.tags[index].code
        if code not in (74, 78):
            continue
        raw = source.d[source.tags[index].body:source.tags[index].body + source.tags[index].len]
        toolchain.require(len(raw) >= 2, "HERO_LEVEL_AUX_TAG_MALFORMED")
        old = struct.unpack_from("<H", raw)[0]
        if old not in mapping:
            continue
        key = "textID" if code == 74 else "characterId"
        toolchain.require(int(tag.get(key, "-1")) == old, "HERO_LEVEL_AUX_REFERENCE_MISMATCH", str(old))
        toolchain.require(code == 78 and old == 620 and toolchain.sha(source.tags[index].raw) == SCALING_GRID_PIN,
                          "HERO_LEVEL_UNEXPECTED_AUXILIARY", str(old))
        tag.set(key, str(mapping[old]))
        indexes.add(index)
        auxiliary.append((code, old))
    toolchain.require(auxiliary == [(78, 620)], "HERO_LEVEL_AUXILIARY_INVENTORY_MISMATCH")
    indexes = sorted(indexes)
    codes = [source.tags[index].code for index in indexes]
    toolchain.require(all(code in DEF_CODES or code in (71, 74, 78) for code in codes)
                      and not ({12, 56, 59} & set(codes)), "HERO_LEVEL_FOREIGN_TAG_REFUSED")
    return ET.tostring(root, encoding="utf-8", xml_declaration=True), {
        "mapping": mapping, "indexes": indexes, "codes": codes,
        "definition_indexes": {ident: definitions[ident] for ident in seen},
        "checked_xml_identity_and_reference_attributes": len(id_checks),
    }


def _verify_remapped_assets(source, remapped, info: dict) -> dict:
    """Check emitted IDs and supported binary references after the XML roundtrip."""
    mapping = info["mapping"]
    counts = Counter()
    for old, index in info["definition_indexes"].items():
        before, after = source.tags[index], remapped.tags[index]
        toolchain.require(before.code == after.code, "HERO_LEVEL_REMAP_DEFINITION_CODE", str(old))
        original = source.d[before.body:before.body + before.len]
        result = remapped.d[after.body:after.body + after.len]
        if before.code == 71:
            end = original.find(b"\0")
            toolchain.require(end >= 0 and original[end + 1:end + 5] == b"\x01\x00\x01\x00"
                              and struct.unpack_from("<H", original, end + 5)[0] == old,
                              "HERO_LEVEL_REMAP_FONT_SOURCE", str(old))
            expected = bytearray(original)
            struct.pack_into("<H", expected, end + 5, mapping[old])
            toolchain.require(bytes(expected) == result, "HERO_LEVEL_REMAP_FONT_MISMATCH", str(old))
            counts["font_imports"] += 1
            continue
        toolchain.require(len(result) >= 2 and struct.unpack_from("<H", result)[0] == mapping[old],
                          "HERO_LEVEL_REMAP_DEFINITION_ID", str(old))
        if before.code == 1001:
            toolchain.require(original[2:] == result[2:], "HERO_LEVEL_REMAP_IMAGE_MISMATCH", str(old))
            counts["external_images"] += 1
        elif before.code == 34:
            spec = SCROLL_BUTTONS[old]
            expected = bytearray(original)
            for offset in spec["offsets"]:
                value = struct.unpack_from("<H", original, offset)[0]
                toolchain.require(value in mapping, "HERO_LEVEL_REMAP_BUTTON_REFERENCE", str(value))
                struct.pack_into("<H", expected, offset, mapping[value])
            toolchain.require(bytes(expected) == result, "HERO_LEVEL_REMAP_BUTTON_MISMATCH", str(old))
            counts["scroll_buttons"] += 1
        elif before.code == 37:
            old_end = g.parse_rect(original, 2)
            new_end = g.parse_rect(result, 2)
            old_flags, old_font, old_height = struct.unpack_from("<HHH", original, old_end)
            new_flags, new_font, new_height = struct.unpack_from("<HHH", result, new_end)
            toolchain.require(old_font in mapping and (new_flags, new_font, new_height) ==
                              (old_flags, mapping[old_font], old_height),
                              "HERO_LEVEL_REMAP_TEXT_FONT_MISMATCH", str(old))
            counts["text_fonts"] += 1
        elif before.code == 39:
            old_children = g.sprite_children(source.d, before)
            new_children = g.sprite_children(remapped.d, after)
            toolchain.require([child.code for child in old_children] == [child.code for child in new_children],
                              "HERO_LEVEL_REMAP_SPRITE_CENSUS", str(old))
            for left, right in zip(old_children, new_children):
                if left.code in (26, 70):
                    offset = 3 if left.code == 26 else 4
                    left_flags, right_flags = source.d[left.body], remapped.d[right.body]
                    toolchain.require(left_flags & 2 and right_flags & 2 and
                                      not (left_flags & 0x80) and not (right_flags & 0x80),
                                      "HERO_LEVEL_REMAP_PLACE_FLAGS", str(old))
                    if left.code == 70:
                        toolchain.require(source.d[left.body + 1] == remapped.d[right.body + 1] == 1,
                                          "HERO_LEVEL_REMAP_PLACE3_FLAGS", str(old))
                    old_ref = struct.unpack_from("<H", source.d, left.body + offset)[0]
                    new_ref = struct.unpack_from("<H", remapped.d, right.body + offset)[0]
                    toolchain.require(old_ref in mapping and new_ref == mapping[old_ref],
                                      "HERO_LEVEL_REMAP_SPRITE_REFERENCE", str(old_ref))
                    counts["sprite_character_references"] += 1
                elif left.code == 12:
                    toolchain.require(old in THUMB_STOP_TAGS and
                                      source.d[left.body:left.body + left.len] == b"\x07\x00" and
                                      remapped.d[right.body:right.body + right.len] == b"\x07\x00",
                                      "HERO_LEVEL_REMAP_THUMB_ACTION", str(old))
                    counts["thumb_stop_frames"] += 1
            counts["sprites"] += 1
        elif before.code in (2, 22, 32):
            for kind, bitmap, count in BITMAP_STYLES.get(old, ()):
                token = bytes([kind]) + struct.pack("<H", mapping[bitmap])
                old_token = bytes([kind]) + struct.pack("<H", bitmap)
                toolchain.require(_occurrences(result, token) == count and _occurrences(result, old_token) == 0,
                                  "HERO_LEVEL_REMAP_SHAPE_BITMAP_MISMATCH", str(old))
                counts["bitmap_fill_references"] += count
            counts["shapes"] += 1
    toolchain.require(counts == {"font_imports": 2, "external_images": 23, "scroll_buttons": 2,
                                "text_fonts": 7, "sprites": 35, "sprite_character_references": 68,
                                "thumb_stop_frames": 6, "shapes": 26, "bitmap_fill_references": 29},
                      "HERO_LEVEL_REMAP_INVENTORY_MISMATCH")
    grid = [index for index in info["indexes"] if source.tags[index].code == 78]
    toolchain.require(len(grid) == 1, "HERO_LEVEL_REMAP_GRID_MISSING")
    source_grid, result_grid = source.tags[grid[0]], remapped.tags[grid[0]]
    original = source.d[source_grid.body:source_grid.body + source_grid.len]
    result = remapped.d[result_grid.body:result_grid.body + result_grid.len]
    toolchain.require(len(result) == len(original) and len(result) >= 2
                      and struct.unpack_from("<H", result)[0] == mapping[620]
                      and original[2:] == result[2:], "HERO_LEVEL_REMAP_GRID_MISMATCH")
    return dict(counts)


def transplant(imported: bytes, donor: bytes, xml_roundtrip) -> tuple[bytes, dict]:
    source = _checked_donor(donor)
    hero = g.Movie(imported, "hero_level_target")
    occupied = _occupied(imported, hero)
    for tag in hero.tags:
        if tag.code != 56:
            continue
        body = imported[tag.body:tag.body + tag.len]
        toolchain.require(len(body) >= 2, "HERO_LEVEL_EXPORT_MALFORMED")
        count, at = struct.unpack_from("<H", body)[0], 2
        for _ in range(count):
            toolchain.require(at + 2 <= len(body), "HERO_LEVEL_EXPORT_MALFORMED")
            end = body.find(b"\0", at + 2)
            toolchain.require(end >= 0 and body[at + 2:end] not in
                              (ROW_SYMBOL.encode(), DROPDOWN_SYMBOL.encode()),
                              "HERO_LEVEL_EXPORT_COLLISION")
            at = end + 1
        toolchain.require(at == len(body), "HERO_LEVEL_EXPORT_MALFORMED")
    remapped, info = xml_roundtrip(b"FWS" + donor[3:], lambda xml: _xml_selection(xml, source, occupied))
    parsed = g.Movie(remapped, "hero_level_remapped")
    toolchain.require(len(parsed.tags) == len(source.tags)
                      and [parsed.tags[i].code for i in info["indexes"]] == info["codes"],
                      "HERO_LEVEL_ROUNDTRIP_TAG_MISMATCH")
    remap_checks = _verify_remapped_assets(source, parsed, info)
    mapping, indexes = info["mapping"], info["indexes"]
    payload = b"".join(parsed.tags[i].raw for i in indexes)
    exports = b"".join(export_tags(mapping))
    frames = [(i, tag) for i, tag in enumerate(hero.tags) if tag.code == 1]
    toolchain.require(bool(frames), "HERO_LEVEL_TARGET_FRAME_MISSING")
    index, frame = frames[0]
    insert = payload + exports
    result = bytearray(imported[:frame.off] + insert + imported[frame.off:])
    struct.pack_into("<I", result, 4, len(result))
    result = bytes(result)
    recovered = bytearray(result[:frame.off] + result[frame.off + len(insert):])
    struct.pack_into("<I", recovered, 4, len(recovered))
    toolchain.require(bytes(recovered) == imported, "HERO_LEVEL_EXACT_INVERSE")
    after = g.Movie(result, "hero_level_result")
    toolchain.require([t.raw for t in after.tags[:index]] == [t.raw for t in hero.tags[:index]]
                      and [t.raw for t in after.tags[index + len(indexes) + 2:]] ==
                          [t.raw for t in hero.tags[index:]], "HERO_LEVEL_UNRELATED_TAG_CHANGED")
    final_occupied = _occupied(result, after)
    toolchain.require(final_occupied == occupied | set(mapping.values()), "HERO_LEVEL_DEFINITION_SET_MISMATCH")
    return result, {"donor_sha256": toolchain.sha(donor), "source_roots": list(ROOTS),
                    "source_component_tags_sha256": ROOT_TAG_PINS, "mapping": mapping,
                    "native_thumb_stop_frames": {str(ident): {"source_tag_sha256": digest,
                        "frames": 2, "action_bytes": "0700"} for ident, digest in THUMB_STOP_TAGS.items()},
                    "native_scroll_buttons": {str(ident): {"source_tag_sha256": spec["sha256"],
                        "conditional_actions": 0} for ident, spec in SCROLL_BUTTONS.items()},
                    "remap_checks": remap_checks,
                    "xml_identity_and_reference_attributes": info["checked_xml_identity_and_reference_attributes"],
                    "selected_tag_indexes": indexes, "selected_tag_codes": info["codes"],
                    "payload_bytes": len(payload), "payload_sha256": toolchain.sha(payload),
                    "result_bytes": len(result), "result_sha256": toolchain.sha(result),
                    "source_order_retained": True, "character_collision_check": True,
                    "untouched_hero_tags": len(hero.tags), "exact_inverse": True,
                    "limits": "Native geometry, text, popup, scrolling and input require a live case."}


def export_tags(mapping: dict[int, int]) -> tuple[bytes, bytes]:
    row, dropdown = ROOTS
    return (g.emit_long_tag(56, struct.pack("<HH", 1, mapping[row]) + ROW_SYMBOL.encode() + b"\0"),
            g.emit_long_tag(56, struct.pack("<HH", 1, mapping[dropdown]) + DROPDOWN_SYMBOL.encode() + b"\0"))


def extract_compact_level_skin(built: bytes, target: g.Movie) -> tuple[tuple[bytes, ...], int]:
    """Reuse the checked level art from a locally produced hero movie."""
    source = g.Movie(built, "compact_level_skin_source")
    mapping = {ident: FIRST_PRIVATE_ID + offset for offset, ident in enumerate(sorted(CLOSURE_IDS))}
    exports = export_tags(mapping)
    matches = [index for index in range(len(CLOSURE_IDS) + 1, len(source.tags) - 1)
               if (source.tags[index].raw, source.tags[index + 1].raw) == exports]
    toolchain.require(len(matches) == 1, "COMPACT_LEVEL_SKIN_EXPORTS")
    end = matches[0]
    tags = tuple(tag.raw for tag in source.tags[end - len(CLOSURE_IDS) - 1:end])
    payload = b"".join(tags)
    toolchain.require((len(payload), toolchain.sha(payload)) == COMPACT_SKIN_PIN, "COMPACT_LEVEL_SKIN_IDENTITY")
    toolchain.require(set(mapping.values()).isdisjoint(_occupied(target.d, target, unique=False)),
                      "COMPACT_LEVEL_SKIN_CHARACTER_COLLISION")
    toolchain.require(all(symbol.encode() + b"\0" not in tag.raw
                          for tag in target.tags if tag.code == 56 for symbol in (ROW_SYMBOL, DROPDOWN_SYMBOL)),
                      "COMPACT_LEVEL_SKIN_EXPORT_COLLISION")
    return tags + exports, mapping[ROOTS[1]]
