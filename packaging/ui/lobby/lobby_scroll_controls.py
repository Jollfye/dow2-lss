"""Derive the native scroll closure and bound release from caller-owned inputs."""
from __future__ import annotations

import importlib.util
import io
import json
from pathlib import Path
import struct
import sys
import xml.etree.ElementTree as ET

from game_input_profile import OPTIONS_MOVIE
from . import lobby_compact_layout as compact
from . import lobby_mode_and_start_rules as release
from ui.codec import gfx_codec as codec
from . import lobby_action_tails as safety
from ui.codec import toolchain


PUBLIC = Path(__file__).absolute().parents[3]
PACKET = PUBLIC / "scripts" / "ui_scroll_inputs" / "source" / "rebuild_scroll_closure.py"
METADATA = PUBLIC / "scripts" / "ui_scroll_inputs" / "metadata" / "closure-metadata.json"
PACKET_SHA256 = "58A8531B6A37289D6030456745E30451DACAF232B8F3360FFC4DC58F1230CD81"
METADATA_SHA256 = "6D2FFED660DF6C0866EED1E538C7F068992EDBBE40932E4FD1C3B6A3969A2927"
OPTIONS_PIN = OPTIONS_MOVIE.pin
REMAP_PIN = (80859, "5A405620862E400AE8AA22D4A8DB4D7491C84F5AA1CAF568DB8E5FF1666CCE0C")
MANIFEST_SHA256 = "859858BFE7E39B8D71A3A96391250A81F66CB236401CA2D96653358DC77CA9EE"
PAYLOAD_PIN = (6588, "C6B13D9B47D6A1C053275DFA3B933AFD27178802E6B4C99398B5A55B3FCBBA8D")
RESULT_PIN = (138556, "C05C2C4EBDAC9D55D16F4AB71F8EA195068E26AD1D5306BA81EC522FC3BB4E15")


def _packet():
    """Reuse the pinned public selection algorithm without invoking its CLI or runner."""
    original, fact, identity = toolchain.read_pinned(PACKET, None, PACKET_SHA256, "SCROLL_PACKET", 100_000)
    spec = importlib.util.spec_from_file_location("lss_public_scroll_packet", fact["path"])
    toolchain.require(spec is not None and spec.loader is not None, "SCROLL_PACKET_IMPORT_UNAVAILABLE")
    packet = importlib.util.module_from_spec(spec)
    old_bytecode = sys.dont_write_bytecode
    try:
        sys.dont_write_bytecode = True
        spec.loader.exec_module(packet)
    except (ImportError, OSError, ValueError) as exc:
        raise toolchain.Refusal("SCROLL_PACKET_IMPORT_FAILED", str(exc)) from exc
    finally:
        sys.dont_write_bytecode = old_bytecode
    current, current_fact, current_identity = toolchain.read_pinned(
        fact["path"], len(original), PACKET_SHA256, "SCROLL_PACKET_AFTER", 100_000)
    toolchain.require(current == original and current_fact == fact and current_identity == identity,
                      "SCROLL_PACKET_CHANGED_DURING_IMPORT")
    return packet


def _movie(raw: bytes, label: str, tags: int | None = None):
    try:
        toolchain.require(len(raw) >= 8 and raw[:4] in (b"GFX\x08", b"FWS\x08")
                          and struct.unpack_from("<I", raw, 4)[0] == len(raw), label + "_HEADER")
        movie = codec.Movie(raw)
        toolchain.require(bool(movie.tags) and movie.tags[-1].code == 0
                          and (tags is None or len(movie.tags) == tags), label + "_TAG_CENSUS")
        cursor = movie.first_tag
        for index, tag in enumerate(movie.tags):
            toolchain.require(tag.off == cursor and tag.body in (tag.off + 2, tag.off + 6)
                              and tag.body + tag.len <= len(raw) and tag.raw == raw[tag.off:tag.body + tag.len]
                              and (tag.code != 0 or (index == len(movie.tags) - 1 and tag.len == 0)),
                              label + "_TAG_BOUNDS")
            cursor = tag.body + tag.len
        toolchain.require(cursor == len(raw), label + "_TAG_END")
        return movie
    except (IndexError, ValueError, struct.error, SystemExit) as exc:
        raise toolchain.Refusal(label + "_PARSE", str(exc)) from exc


def derive_closure(base: bytes, options: bytes, xml_roundtrip) -> tuple[bytes, dict]:
    toolchain.require(len(base) == 131744 and toolchain.sha(base) == compact.BOUND_BASE_SHA256,
                      "SCROLL_BASE_IDENTITY_MISMATCH")
    toolchain.require((len(options), toolchain.sha(options)) == OPTIONS_PIN, "SCROLL_OPTIONS_IDENTITY_MISMATCH")
    donor = _movie(options, "SCROLL_OPTIONS", 468)
    metadata_raw, _, _ = toolchain.read_pinned(METADATA, None, METADATA_SHA256, "SCROLL_METADATA", 100_000)
    try:
        metadata = json.loads(metadata_raw)
    except ValueError as exc:
        raise toolchain.Refusal("SCROLL_METADATA_JSON", str(exc)) from exc
    packet = _packet()

    def select(xml: bytes):
        try:
            root, mapping, indexes, codes = packet.select_and_remap(
                io.BytesIO(xml), base, donor.tags, metadata, codec)
            manifest = json.dumps({"map": mapping, "indexes": indexes, "count": len(mapping)}, indent=2) + "\n"
            manifest_bytes = manifest.replace("\n", "\r\n").encode("utf-8")
            toolchain.require(toolchain.sha(manifest_bytes) == MANIFEST_SHA256, "SCROLL_MANIFEST_IDENTITY_MISMATCH")
            xml_result = ET.tostring(root, encoding="utf-8", xml_declaration=True)
            return xml_result, {"mapping": mapping, "indexes": indexes, "codes": codes,
                                "manifest_sha256": toolchain.sha(manifest_bytes)}
        except (packet.Refusal, ValueError, KeyError, IndexError, ET.ParseError, struct.error) as exc:
            raise toolchain.Refusal("SCROLL_SELECTION_REFUSED", str(exc)) from exc

    remapped, selection = xml_roundtrip(b"FWS" + options[3:], select)
    toolchain.require((len(remapped), toolchain.sha(remapped)) == REMAP_PIN, "SCROLL_REMAP_IDENTITY_MISMATCH")
    removie = _movie(remapped, "SCROLL_REMAP", 468)
    indexes, codes, mapping = selection["indexes"], selection["codes"], selection["mapping"]
    toolchain.require([removie.tags[index].code for index in indexes] == codes, "SCROLL_REMAP_TAG_CODES")
    imported = b"".join(removie.tags[index].raw for index in indexes)
    export = codec.make_tag(56, struct.pack("<HH", 1, mapping[116]) + b"lss_options_scroll_item\0")
    payload = imported + export
    toolchain.require((len(payload), toolchain.sha(payload)) == PAYLOAD_PIN, "SCROLL_PAYLOAD_IDENTITY_MISMATCH")
    return payload, {"options_sha256": toolchain.sha(options), "collision_base_sha256": toolchain.sha(base),
                     "collision_base": "freshly generated 0B9F", "definitions": len(mapping),
                     "source_tags": len(indexes), "payload_tags": len(indexes) + 1,
                     "manifest_sha256": selection["manifest_sha256"], "remapped_sha256": toolchain.sha(remapped),
                     "payload_bytes": len(payload), "payload_sha256": toolchain.sha(payload),
                     "collision_check_passed": True}


def _root(movie, name: str):
    found = []
    for tag in movie.tags:
        if tag.code == 12:
            stream = movie.d[tag.body:tag.body + tag.len]
            found.extend((stream, item) for item in codec.find_function_actions(stream, (name,)))
    toolchain.require(len(found) == 1, "BOUND_FUNCTION_NOT_UNIQUE", name)
    return found[0]


def validate_bound(data: bytes, base: bytes, catalog: dict) -> dict:
    """Validate the bound localization ABI and untouched native getter."""
    toolchain.require((len(data), toolchain.sha(data)) == RESULT_PIN, "BOUND_RELEASE_IDENTITY_MISMATCH")
    movie, original = _movie(data, "BOUND_RELEASE"), _movie(base, "BOUND_BASE")
    stream, receiver = _root(movie, release.LOCALE_RECEIVER)
    header = (b"Receive_LssLocalizedText\0" + struct.pack("<H", 8) + b"\x09\x2a\x00"
              + b"".join(bytes([i]) + ("locale" + str(i)).encode("ascii") + b"\0" for i in range(1, 9)))
    toolchain.require(stream[receiver["payload"]:receiver["code_len_off"]] == header, "BOUND_RECEIVER_ABI")
    body = stream[receiver["code_off"]:receiver["nxt"]]
    toolchain.require(all(field.encode("ascii") + b"\0" in body for field in release.LOCALE_FIELDS)
                      and b"Receive_SetStartButtonText\0" in body, "BOUND_RECEIVER_FIELDS")
    setter_stream, setter = _root(movie, "Receive_SetStartButtonText")
    setter_body = setter_stream[setter["code_off"]:setter["nxt"]]
    toolchain.require(isinstance(catalog, dict), "BOUND_CATALOG_MISMATCH")
    entries = catalog.get("entries", [])
    toolchain.require(catalog.get("schema") == "lss-owned-english-tooltips-v1"
                      and isinstance(entries, list) and len(entries) == 6 and isinstance(entries[0], dict)
                      and entries[0].get("key") == "local.start_tooltip"
                      and entries[0].get("id") == 65001001
                      and entries[0].get("text") == release.LOCAL_START_TOOLTIP, "BOUND_CATALOG_MISMATCH")
    toolchain.require(all(part in setter_body for part in (release.LOCAL_START_TOOLTIP.encode("ascii") + b"\0",
                      b"_lss_tooltip_local_start\0", b"$9123872\0", b"_lss_localized_description\0",
                      b"_lss_localized_start\0")), "BOUND_START_FALLBACK")
    safety._branches(body)
    safety._branches(setter_body)
    old_stream, old_getter = _root(original, "Receive_GetTooltipInfo")
    new_stream, new_getter = _root(movie, "Receive_GetTooltipInfo")
    toolchain.require(old_stream[old_getter["off"]:old_getter["nxt"]]
                      == new_stream[new_getter["off"]:new_getter["nxt"]], "BOUND_NATIVE_GETTER_CHANGED")
    return {"locale_receiver_abi": True, "owned_fields": list(release.LOCALE_FIELDS),
            "english_fallback_retained": True, "native_tooltip_getter_unchanged": True,
            "receiver_and_setter_branches_valid": True}


def derive_final(base: bytes, payload: bytes, catalog: dict) -> tuple[bytes, dict]:
    try:
        result, facts = compact.patch(base, release, payload, profile="bound")
    except (ValueError, KeyError, IndexError, struct.error, SystemExit) as exc:
        raise toolchain.Refusal("BOUND_COMPACT_REFUSED", str(exc)) from exc
    facts["localization_validation"] = validate_bound(result, base, catalog)
    return result, facts
