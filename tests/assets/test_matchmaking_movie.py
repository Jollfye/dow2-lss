#!/usr/bin/env python3
"""One owned-input matchmaking generation and focused refusal controls."""
from __future__ import annotations

import argparse
import json
import os
from pathlib import Path
import struct
import sys
from types import SimpleNamespace
import uuid

sys.dont_write_bytecode = True
sys.path.insert(0, str(Path(__file__).resolve().parent))
import _common as common  # noqa: E402

PUBLIC = common.PUBLIC
PACKAGING = common.PACKAGING
OUT = common.OUT
CLI = PACKAGING / "movies" / "matchmaking_movie.py"

from movies import matchmaking_movie as producer  # noqa: E402
from ui.codec import gfx_codec as codec, toolchain  # noqa: E402
from ui.lobby import (  # noqa: E402
    lobby_action_tails as tails,
    lobby_scroll_controls as scroll,
    lobby_slot_arrows as arrows,
)


def invoke(donor: Path, hero: Path, options: Path, ffdec: Path, jdk: Path, output: Path):
    return common.run_subprocess(
        [
            sys.executable, "-B", str(CLI), "--donor", str(donor), "--hero-donor", str(hero),
            "--options-donor", str(options), "--ffdec-dir", str(ffdec),
            "--jdk-dir", str(jdk), "--output-dir", str(output),
        ],
        timeout=720,
    )


def codec_controls() -> None:
    small, large = b"a" * 62, b"b" * 63
    short_tag, long_tag = codec.make_tag(2, small), codec.make_tag(2, large)
    common.require(
        len(short_tag) == 64 and len(long_tag) == 69
        and struct.unpack_from("<H", short_tag)[0] == (2 << 6) | 62
        and struct.unpack_from("<H", long_tag)[0] == (2 << 6) | 63
        and struct.unpack_from("<I", long_tag, 2)[0] == 63,
        "tag header boundary",
    )
    matrix = codec.encode_matrix({"scale_x": 65536, "scale_y": 65536, "rot0": 0, "rot1": 0, "tx": 12, "ty": -9})
    body = b"\x26" + struct.pack("<HH", 7, 123) + matrix + b"sample\0"
    raw = codec.make_tag(26, body)
    tag = codec.walk_tags(raw, 0, len(raw))[0]
    place = codec.decode_place(SimpleNamespace(d=raw), tag)
    common.require(
        place["depth"] == 7 and place["char"] == 123 and place["name"] == "sample"
        and place["matrix"]["tx"] == 12 and place["matrix"]["ty"] == -9
        and place["bytes_consumed"] == len(body),
        "PlaceObject2 decoding",
    )


def arrow_controls(hero: bytes) -> None:
    tags, facts = arrows.derive_from_owned_hero(hero)
    common.require(
        len(tags) == 4 and [row["target_id"] for row in facts["definitions"]] == [600, 601, 602, 603]
        and all(row["inverse_matches_source"] for row in facts["definitions"]),
        "owned arrow primitives",
    )
    changed = bytearray(hero)
    changed[-1] ^= 1
    common.expect_toolchain_refusal(lambda: arrows.derive_from_owned_hero(bytes(changed)), "FINAL_ARROW_HERO_IDENTITY")
    movie = arrows._movie(hero)
    body = arrows._one(movie, 2, 281)
    changed_body = bytearray(body)
    changed_body[11] ^= 1
    spec = arrows.SHAPES[281]
    saved = spec["source_sha256"]
    try:
        spec["source_sha256"] = toolchain.sha(changed_body)
        common.expect_toolchain_refusal(lambda: arrows._shape(281, bytes(changed_body)),
                                        "FINAL_ARROW_SOURCE_SHAPE_LAYOUT_281")
    finally:
        spec["source_sha256"] = saved
    saved = spec["target_sha256"]
    try:
        spec["target_sha256"] = "0" * 64
        common.expect_toolchain_refusal(lambda: arrows._shape(281, body), "FINAL_ARROW_TARGET_SHAPE_IDENTITY_281")
    finally:
        spec["target_sha256"] = saved
    source_tag = next(tag for tag in movie.tags if tag.code == 2 and tag.len >= 2
                      and struct.unpack_from("<H", hero, tag.body)[0] == 281)
    changed = bytearray(hero)
    struct.pack_into("<H", changed, source_tag.body, 280)
    saved_pin = arrows.HERO_PIN
    try:
        arrows.HERO_PIN = (len(changed), toolchain.sha(changed))
        common.expect_toolchain_refusal(lambda: arrows.derive_from_owned_hero(bytes(changed)),
                                        "FINAL_ARROW_SOURCE_TAG_NOT_UNIQUE_281")
    finally:
        arrows.HERO_PIN = saved_pin


def open_visibility_expression(code: bytes, mode: int, item: int, selector: int):
    """Interpret the actual bounded AVM1 level expression, refusing unknown opcodes."""
    class Box:
        def __init__(self, selected):
            self.selected = selected

        def GetSelectedItem(self):
            return self.selected

    pool = {152: "g_dropDownBoxes", 190: "GetSelectedItem", 226: "Receive_SetDropDownVisible"}
    boxes = [Box(0), Box(mode), Box(item if selector == 2 else 1), Box(item if selector == 3 else 1)]
    stack, calls = [], []
    for action in codec.iter_actions(code):
        op = action["op"]
        if op == 0x96:
            pos = action["payload"]
            while pos < action["nxt"]:
                kind = code[pos]
                pos += 1
                if kind == 7:
                    stack.append(struct.unpack_from("<i", code, pos)[0])
                    pos += 4
                elif kind == 8:
                    stack.append(pool[code[pos]])
                    pos += 1
                else:
                    raise AssertionError("visibility push kind")
        elif op == 0x1C:
            common.require(stack.pop() == "g_dropDownBoxes", "visibility global")
            stack.append(boxes)
        elif op == 0x4E:
            name, obj = stack.pop(), stack.pop()
            stack.append(obj[name])
        elif op == 0x52:
            name, obj, count = stack.pop(), stack.pop(), stack.pop()
            common.require(name == "GetSelectedItem" and count == 0, "visibility method")
            stack.append(obj.GetSelectedItem())
        elif op == 0x49:
            right, left = stack.pop(), stack.pop()
            stack.append(left == right)
        elif op == 0x4D:
            right, left = stack.pop(), stack.pop()
            stack.extend((right, left))
        elif op == 0x67:
            right, left = stack.pop(), stack.pop()
            stack.append(left > right)
        elif op == 0x10:
            right, left = stack.pop(), stack.pop()
            stack.append(bool(left) and bool(right))
        elif op == 0x3D:
            name, count = stack.pop(), stack.pop()
            args = [stack.pop() for _ in range(count)]
            common.require(name == "Receive_SetDropDownVisible" and count == 2, "visibility receiver")
            calls.append(tuple(args))
            stack.append(None)
        elif op == 0x17:
            stack.pop()
        else:
            raise AssertionError("unexpected visibility opcode " + hex(op))
    common.require(not stack and len(calls) == 1, "visibility stack or call count")
    return calls[0]


def open_visibility_controls(baseline: bytes) -> None:
    release = producer.lobby_mode_and_start_rules
    intermediate, arrow_facts = release.open_slot_arrows(baseline)
    candidate, facts = release.derive_open_slots(baseline)
    common.require(arrow_facts["movie_inverse"] and arrow_facts["root_inverse"]
                   and facts["level_expression_inverse"], "OPEN source inverse")
    restored = bytearray(candidate)
    offsets = release._open_level_expression_offsets(intermediate)
    common.require(len(offsets) == 2, "OPEN bounded expression count")
    for (start, expression), selector, level in zip(offsets, (2, 3), (4, 5)):
        offset = start + 75
        common.require(intermediate[start:start + len(expression)] == expression
                       and candidate[offset:offset + 2] == b"\x4d\x67", "OPEN level patch")
        restored[offset:offset + 2] = b"\x49\x12"
        for mode in (0, 1, 2):
            for item in (0, 1, 2, 3, 4):
                common.require(
                    open_visibility_expression(candidate[start:start + 101], mode, item, selector)
                    == (level, mode == 2 and item not in (3, 4)),
                    "OPEN visibility truth table",
                )
    common.require(bytes(restored) == intermediate, "OPEN level whole-movie inverse")
    missing = bytearray(intermediate)
    missing[offsets[0][0] + 4] ^= 1
    duplicated = bytearray(intermediate)
    first, second = offsets
    common.require(len(first[1]) == len(second[1]), "OPEN expression fixture length")
    duplicated[second[0]:second[0] + len(second[1])] = first[1]
    for changed_anchor in (missing, duplicated):
        try:
            release._open_level_expression_offsets(bytes(changed_anchor))
        except ValueError as exc:
            common.require(str(exc) == "OPEN_LEVEL_EXPRESSION_PIN", "OPEN bounded anchor refusal")
        else:
            raise AssertionError("missing or ambiguous OPEN expression accepted")
    changed = bytearray(baseline)
    changed[-1] ^= 1
    try:
        release.derive_open_slots(bytes(changed))
    except ValueError as exc:
        common.require(str(exc) == "OPEN_BASE_PIN", "OPEN changed-base refusal")
    else:
        raise AssertionError("OPEN changed base accepted")


def level_style_expression(code: bytes, mode: int, item: int, slot: int, sibling: int) -> bool:
    """Interpret the generated style predicate, refusing unexpected instructions."""
    boxes = [0, mode, sibling, sibling]
    boxes[2 + slot] = item
    stack = []
    for action in codec.iter_actions(code):
        op = action["op"]
        if op == 0x96:
            pos = action["payload"]
            while pos < action["nxt"]:
                kind = code[pos]
                pos += 1
                if kind == 0:
                    end = code.index(b"\0", pos, action["nxt"])
                    stack.append(code[pos:end].decode("latin-1"))
                    pos = end + 1
                elif kind == 7:
                    stack.append(struct.unpack_from("<i", code, pos)[0])
                    pos += 4
                else:
                    raise AssertionError("style push kind")
        elif op == 0x1C:
            common.require(stack.pop() == "g_dropDownBoxes", "style global")
            stack.append(boxes)
        elif op == 0x4E:
            name, obj = stack.pop(), stack.pop()
            stack.append(obj[name])
        elif op == 0x52:
            name, selected, count = stack.pop(), stack.pop(), stack.pop()
            common.require(name == "GetSelectedItem" and count == 0, "style method")
            stack.append(selected)
        elif op == 0x49:
            right, left = stack.pop(), stack.pop()
            stack.append(left == right)
        elif op in (0x10, 0x11):
            right, left = stack.pop(), stack.pop()
            stack.append((bool(left) and bool(right)) if op == 0x10 else (bool(left) or bool(right)))
        else:
            raise AssertionError("unexpected style opcode " + hex(op))
    common.require(len(stack) == 1 and isinstance(stack[0], bool), "style stack")
    return stack[0]


def lobby_level_controls(e86e: bytes, final: bytes) -> None:
    release = producer.lobby_mode_and_start_rules
    native_stream = producer.root_stream(producer.movie_shape(e86e, "VISIBILITY_NATIVE"))
    final_stream = producer.root_stream(producer.movie_shape(final, "VISIBILITY_FINAL"))

    def body(stream: bytes, name: str) -> bytes:
        functions = codec.find_function_actions(stream, (name,))
        common.require(len(functions) == 1, name + " unique")
        function = functions[0]
        return stream[function["code_off"]:function["nxt"]]

    native = body(native_stream, tails.VISIBLE)
    tail = tails._caption_tail()
    old = tails._levels_predicate()
    common.require(
        len(native) == 32 and toolchain.sha(native) == tails.NATIVE_VISIBLE_SHA and tail.startswith(old),
        "native visibility receiver",
    )
    common.require(
        body(final_stream, tails.VISIBLE) == native + tails._range_predicate() + tail[len(old):],
        "level visibility must preserve native receiver without a kind override",
    )

    setter = body(final_stream, tails.START)
    for slot in (0, 1):
        predicate = release._as_companion_level_style_enabled(slot)
        clip = release._as_call_method(release._as_member(release._as_global("g_dropDownBoxes"), 4 + slot), "GetMC")
        owned = (
            release._as_member(clip, "_lss_companion_level_xscale")
            + release.enc_push([b"\x03"])
            + bytes([0x49, release.NOT])
        )
        restore = predicate + bytes([release.NOT]) + owned + bytes([0x10])
        common.require(
            setter.count(predicate) == 2
            and setter.count(predicate + b"\x12\x9d\x02\x00") == 1
            and setter.count(restore + b"\x12\x9d\x02\x00") == 1,
            "style apply and restore predicates",
        )
        for mode in (0, 1, 2):
            for item in (-1, 0, 1, 2, 3, 4, 5):
                for sibling in (1, 2, 3, 4):
                    common.require(
                        level_style_expression(predicate, mode, item, slot, sibling)
                        == (mode == 2 and item in (1, 2)),
                        "style predicate truth table",
                    )


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--donor", required=True, type=Path)
    parser.add_argument("--hero-donor", required=True, type=Path)
    parser.add_argument("--options-donor", required=True, type=Path)
    parser.add_argument("--ffdec-dir", required=True, type=Path)
    parser.add_argument("--jdk-dir", required=True, type=Path)
    parser.add_argument("--run-id", default=uuid.uuid4().hex[:10])
    parser.add_argument("--keep-output", action="store_true")
    args = parser.parse_args(argv)
    common.require(os.name == "nt", "Windows is required")
    common.validate_run_id(args.run_id)
    donor = toolchain.checked_existing(args.donor, "file", "TEST_DONOR")
    hero = toolchain.checked_existing(args.hero_donor, "file", "TEST_HERO")
    options = toolchain.checked_existing(args.options_donor, "file", "TEST_OPTIONS")
    ffdec = toolchain.checked_existing(args.ffdec_dir, "dir", "TEST_FFDEC")
    jdk = toolchain.checked_existing(args.jdk_dir, "dir", "TEST_JDK")
    donor_raw = donor.read_bytes()
    hero_raw = hero.read_bytes()
    options_raw = options.read_bytes()
    common.require(
        (len(donor_raw), toolchain.sha(donor_raw)) == (producer.chain.DONOR_BYTES, producer.chain.DONOR_SHA256)
        and (len(hero_raw), toolchain.sha(hero_raw)) == arrows.HERO_PIN
        and (len(options_raw), toolchain.sha(options_raw)) == scroll.OPTIONS_PIN,
        "input identity",
    )
    dependencies = [
        CLI, PACKAGING / "movies" / "lobby_base_stage.py", PACKAGING / "movies" / "lobby_xml_roundtrip.py",
        PACKAGING / "ui" / "__init__.py", PACKAGING / "ui" / "codec" / "gfx_codec.py",
        PACKAGING / "ui" / "codec" / "toolchain.py", PACKAGING / "ui" / "lobby" / "lobby_base_layout.py",
        PACKAGING / "ui" / "lobby" / "lobby_action_tails.py", PACKAGING / "ui" / "lobby" / "lobby_slot_arrows.py",
        PACKAGING / "ui" / "lobby" / "lobby_level_dropdown_skin.py",
        PACKAGING / "ui" / "lobby" / "lobby_mode_and_start_rules.py",
        PACKAGING / "ui" / "lobby" / "lobby_copy_link_button.py",
        PACKAGING / "ui" / "lobby" / "lobby_compact_layout.py",
        PACKAGING / "ui" / "lobby" / "lobby_scroll_controls.py",
        scroll.PACKET, scroll.METADATA, PUBLIC / "assets" / "shared" / "localization" / "tooltips.json",
        toolchain.TOOLPINS, toolchain.PREFS_SOURCE, toolchain.PROBE_SOURCE, donor, hero, options,
    ]
    before = {str(path): toolchain.sha(path.read_bytes()) for path in dependencies}
    stem = f"final-match-{args.run_id}-"
    fixture = toolchain.create_output(toolchain.preflight_output(OUT / (stem + "fixtures")))
    wrong = fixture / "wrong.gfx"
    toolchain.write_new(wrong, b"unsupported movie\n")
    wrong_ffdec = fixture / "wrong-ffdec"
    toolchain.make_directory(wrong_ffdec)
    existing = toolchain.create_output(toolchain.preflight_output(OUT / (stem + "existing")))
    sentinel = existing / "sentinel.txt"
    toolchain.write_new(sentinel, b"preserve\n")
    codec_controls()
    arrow_controls(hero_raw)

    good = OUT / (stem + "good")
    result = invoke(donor, hero, options, ffdec, jdk, good)
    common.require(result.returncode == 0, f"positive exit {result.returncode}: {result.stderr}")
    output = good / "last_stand_matchmaking.gfx"
    movie = output.read_bytes()
    common.require((len(movie), toolchain.sha(movie)) == producer.MATCHMAKING_MOVIE_PIN,
                   "final matchmaking movie pin")
    receipt = json.loads((good / "final_match_base_receipt.json").read_text(encoding="utf-8"))
    common.require(
        receipt["status"] == "PASS_SCOPED" and receipt["hero"]["sha256"] == arrows.HERO_PIN[1]
        and receipt["precompact"]["tag_preimage_inverse"]["exact_inverse_with_in_memory_tag_preimages"]
        and receipt["precompact"]["tag_preimage_inverse"]["native_tooltip_getter_unchanged"]
        and receipt["precompact"]["tag_preimage_inverse"]["other_root_actions_unchanged"]
        and receipt["precompact"]["sha256"] == producer.OUTPUT_SHA256
        and receipt["five_f_stages"][-1]["sha256"] == tails.PINS["5f"][1]
        and receipt["scroll"]["payload_sha256"] == scroll.PAYLOAD_PIN[1]
        and receipt["scroll"]["manifest_sha256"] == scroll.MANIFEST_SHA256
        and receipt["scroll"]["collision_base_sha256"] == producer.OUTPUT_SHA256
        and receipt["scroll"]["collision_check_passed"]
        and receipt["compact"]["wholeMovieExactInverseCandidateBase"]
        and receipt["compact"]["popupTemplate"] == {"outer": 1082, "popup": 1079, "scrollbox": 1078}
        and not receipt["compact"]["frameUpdatesPreserved"]
        and all(
            receipt["compact"]["constructorABI"][name][slot]["flagMember"] == "FLAG_HAS_SCROLLBOX"
            and receipt["compact"]["constructorABI"][name][slot]["rowSymbol"] == "lss_options_scroll_item"
            and receipt["compact"]["constructorABI"][name][slot]["preCallValues"] == 6
            for name in ("Receive_PopulateDropDownList", "Receive_PopulateDropDownListWithImage")
            for slot in ("AI1", "AI2")
        )
        and receipt["open_slots"]["level_expression_inverse"]
        and receipt["scope"]["scroll_built"] is True,
        "receipt scope",
    )

    generated_base = (good / "scratch" / "template.swf").read_bytes()
    imported = (good / "scratch" / "compiled_import.swf").read_bytes()
    e86e, _ = producer.chain.validate_result(b"GFX" + generated_base[3:], imported)
    lobby_level_controls(e86e, movie)
    five_f, _ = tails.derive_5f(e86e)
    replay, facts = producer.derive_precompact(five_f, hero_raw)
    common.require(
        (len(replay), toolchain.sha(replay)) == (producer.OUTPUT_BYTES, producer.OUTPUT_SHA256)
        and facts["tag_preimage_inverse"]["exact_inverse_with_in_memory_tag_preimages"],
        "0B9F pure replay",
    )
    source_xml = (good / "scratch" / "xml" / "original.xml").read_bytes()
    remapped = (good / "scratch" / "xml" / "remapped.swf").read_bytes()

    def cached_roundtrip(swf, edit):
        common.require(swf == b"FWS" + options_raw[3:], "same-run options FWS")
        _, selection = edit(source_xml)
        return remapped, selection

    payload, closure_facts = scroll.derive_closure(replay, options_raw, cached_roundtrip)
    common.require(
        (len(payload), toolchain.sha(payload)) == scroll.PAYLOAD_PIN
        and closure_facts["manifest_sha256"] == scroll.MANIFEST_SHA256,
        "same-run closure replay",
    )
    catalog = json.loads((PUBLIC / "assets" / "shared" / "localization" / "tooltips.json").read_bytes())
    final, compact_facts = scroll.derive_final(replay, payload, catalog)
    common.require(
        (len(final), toolchain.sha(final)) == scroll.RESULT_PIN
        and compact_facts["wholeMovieExactInverseCandidateBase"]
        and compact_facts["rootExactInverse"],
        "same-run compact replay",
    )
    open_visibility_controls(final)
    rebuilt_open, open_facts = producer.lobby_mode_and_start_rules.derive_open_slots(final)
    rebuilt_avail, readiness_facts = producer.lobby_mode_and_start_rules.derive_start_availability(rebuilt_open)
    rebuilt_callbacks, callback_facts = producer.lobby_mode_and_start_rules.derive_lobby_callbacks(rebuilt_avail)
    rebuilt_final, copy_link_facts = producer.lobby_copy_link_button.derive_copy_link_button(
        rebuilt_callbacks, variant=producer.lobby_copy_link_button.VARIANT_LSS,
    )
    common.require(
        (len(rebuilt_open), toolchain.sha(rebuilt_open)) == producer.lobby_mode_and_start_rules.OPEN_RESULT_PIN
        and (len(rebuilt_avail), toolchain.sha(rebuilt_avail))
        == producer.lobby_mode_and_start_rules.START_AVAILABILITY_PIN
        and rebuilt_final == movie and open_facts["level_expression_inverse"]
        and readiness_facts["movie_inverse"] and callback_facts["movie_inverse"]
        and copy_link_facts["movie_inverse"] and copy_link_facts["info_sprite"]["row3_aligned"],
        "same-run OPEN + start-availability + lobby-callbacks + copy-link replay",
    )
    common.expect_toolchain_refusal(lambda: scroll.derive_final(replay, b"bad payload", catalog),
                                    "BOUND_COMPACT_REFUSED")
    packet = scroll._packet()
    try:
        packet.validate_collision({1000}, {1: 1000})
    except packet.Refusal as exc:
        common.require(str(exc) == "BASE_CHARACTER_ID_COLLISION", "wrong collision refusal")
    else:
        raise AssertionError("injected character collision accepted")

    damaged = bytearray(remapped)
    damaged[-1] ^= 1

    def bad_roundtrip(swf, edit):
        common.require(swf == b"FWS" + options_raw[3:], "bad-roundtrip options FWS")
        _, selection = edit(source_xml)
        return bytes(damaged), selection

    common.expect_toolchain_refusal(lambda: scroll.derive_closure(replay, options_raw, bad_roundtrip),
                                    "SCROLL_REMAP_IDENTITY_MISMATCH")
    corrupted = bytearray(five_f)
    corrupted[-1] ^= 1
    common.expect_toolchain_refusal(lambda: producer.derive_precompact(bytes(corrupted), hero_raw),
                                    "FIVE_F_IDENTITY_MISMATCH")

    bad = OUT / (stem + "bad-donor")
    common.assert_refusal(invoke(wrong, hero, options, ffdec, jdk, bad), "DONOR_IDENTITY_MISMATCH")
    common.require(not os.path.lexists(bad), "wrong donor output created")
    bad = OUT / (stem + "bad-hero")
    common.assert_refusal(invoke(donor, wrong, options, ffdec, jdk, bad), "HERO_IDENTITY_MISMATCH")
    common.require(not os.path.lexists(bad), "wrong hero output created")
    bad = OUT / (stem + "bad-options")
    common.assert_refusal(invoke(donor, hero, wrong, ffdec, jdk, bad), "OPTIONS_IDENTITY_MISMATCH")
    common.require(not os.path.lexists(bad), "wrong options output created")
    bad = OUT / (stem + "bad-tool")
    common.assert_refusal(invoke(donor, hero, options, wrong_ffdec, jdk, bad), "FFDEC_")
    common.require(not os.path.lexists(bad), "wrong tool output created")
    common.assert_refusal(invoke(donor, hero, options, ffdec, jdk, existing), "OUTPUT_ALREADY_EXISTS")
    common.require(sentinel.read_bytes() == b"preserve\n", "existing output changed")
    nested = fixture / "nested"
    common.assert_refusal(invoke(donor, hero, options, ffdec, jdk, nested), "OUTPUT_MUST_BE_DIRECT_CHILD_OF_PUBLIC_OUT")
    common.require(not os.path.lexists(nested), "nested output created")

    saved = producer.OUTPUT_SHA256
    saved_transform = producer.lobby_mode_and_start_rules.patch_product_start_tooltip
    try:
        producer.OUTPUT_SHA256 = "0" * 64
        producer.lobby_mode_and_start_rules.patch_product_start_tooltip = lambda *_: (replay, {})
        common.expect_toolchain_refusal(lambda: producer.derive_precompact(five_f, hero_raw),
                                        "PRECOMPACT_IDENTITY_MISMATCH")
    finally:
        producer.OUTPUT_SHA256 = saved
        producer.lobby_mode_and_start_rules.patch_product_start_tooltip = saved_transform
    common.require(before == {str(path): toolchain.sha(path.read_bytes()) for path in dependencies},
                   "dependency changed")
    if not args.keep_output:
        common.cleanup_out_prefix(stem)
    print(json.dumps({
        "status": "PASS",
        "run_id": args.run_id,
        "positive_output": str(good),
        "cases": [
            "real_generation", "intermediate_pins", "native_getter", "tag_inverse",
            "same_run_replay", "closure_manifest_and_payload", "character_collision",
            "wrong_remap", "wrong_payload", "compact_inverse", "codec_tag_boundary",
            "codec_place", "arrow_inverse", "arrow_source_identity", "arrow_layout",
            "arrow_target_identity", "arrow_tag_anchor", "open_actual_level_30_cases",
            "open_inverse_and_refusal", "native_visibility_and_shared_level_style",
            "wrong_five_f", "wrong_output_pin", "wrong_donor", "wrong_hero",
            "wrong_options", "wrong_tool", "existing_output", "nested_output",
        ],
    }))
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
