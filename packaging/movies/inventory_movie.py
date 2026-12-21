#!/usr/bin/env python3
"""Derive the supported Last Stand inventory movie from an owned original and local tools.

This builds one game-derived resource locally; it does not install, launch, or
produce the other UI movies or the UI archive.  See docs/INVENTORY_MOVIE.md.
"""
from __future__ import annotations

import argparse
import json
import os
from pathlib import Path
import re
import struct
import sys
from typing import NamedTuple

sys.dont_write_bytecode = True
_PACKAGING_ROOT = Path(__file__).resolve().parents[1]
if str(_PACKAGING_ROOT) not in sys.path:
    sys.path.insert(0, str(_PACKAGING_ROOT))
from game_input_profile import FS_INVENTORY_MOVIE, INVENTORY_MOVIE  # noqa: E402
from ui.codec import toolchain  # noqa: E402


PUBLIC = Path(os.path.abspath(__file__)).parents[2]
SOURCE = PUBLIC / "assets/shared/ui/wargear/inventory_actions.as.in"
SOURCE_BYTES = 7428
SOURCE_SHA256 = "DC771B32FB9533A8374DED382A5D3208D7CA561CC4D054F376DD53EABCC5C977"
HOST_EDITOR_SOURCE = PUBLIC / "assets/shared/ui/wargear/detached_inventory.as"
HOST_EDITOR_SOURCE_PIN = (25982, "BE46F495AF0DD2E6C0ADA8DB7C881BDAD2C404A9993409B9A9234C9073715B89")
FS_OFFHAND_SOURCE = PUBLIC / "assets/final_stand/ui/wargear/entity_offhand_tooltip.as"
FS_OFFHAND_SOURCE_PIN = (2451, "C103852A2667787307D51EDFFAAA9695FD4000A2F9EFD491A8AE371D05607B4B")
STOCK_ACTION_SHA256 = "AF699963A0A3C3A013C53FBC5DD492F41D11C16564324D9D299F800A9F57FBE9"


class InventoryProfile(NamedTuple):
    donor: tuple[int, str]
    action_source: tuple[int, str]
    template: tuple[int, str]
    action_tag: tuple[int, str]
    movie: tuple[int, str]
    max_hero_id: int
    unbound_hero_id: int
    host_editor: bool = False
    entity_offhand_tooltip: bool = False


PROFILES = {
    "lss": InventoryProfile(
        donor=INVENTORY_MOVIE.pin,
        action_source=(33363, "509FFD0225F8AC6107E5FAF8BCDF763665A63E6F7A111B1A183A28102A7EAB74"),
        template=(91177, "3C726FDECEBF5560D9A93D76B7C176A52E4522FDCA92948E733CB9AC1026E623"),
        action_tag=(24831, "82BBBDCA0BA7E3B1691100F067849755E11E1612B1B086DADBC24B204B5D6500"),
        movie=(159525, "89BD9BE94EB304EA4CC52960D8F7DACEDD132453EF1EBAEFAC8F0CC5A65C8D26"),
        max_hero_id=7,
        unbound_hero_id=9,
        host_editor=True,
    ),
    "lssfs": InventoryProfile(
        donor=FS_INVENTORY_MOVIE.pin,
        action_source=(7391, "F4A8A837E910DC8BF7FD672631D4AE351CD2F228A1420F6621CC5BE63C74BCDE"),
        template=(91264, "FFF73C5A3E4FE06DE58010E42579F88CF4F2B00562E1F7C6811D7B5DF4FCD48B"),
        action_tag=(3892, "FB978C99EBB17E3AFB6AADC7F0170A0D9C25CC44DCB6EF39506BD2C4004BC3F5"),
        movie=(138673, "E82F9F0872BD95B5D670282BE6F99B6C26E1C07D2C82586FE0D916C7BA8D43DE"),
        max_hero_id=0xFFFFFFFF,
        unbound_hero_id=-1,
    ),
}
PROFILES["lssfs-local"] = PROFILES["lssfs"]._replace(
    action_source=(35826, "DE05143CD81D8E7476435483FCF8103EAE85EEEE01A39ED0E276C18C44459FC8"),
    action_tag=(26667, "45415E3EACD5A958BC27FCD6C0ACB3ED9DAE5BFF3C41499591BFDCB0651936B8"),
    movie=(161448, "1353477E5570674466ACC569755690E54242127122B9515C087802F5EFE26D1C"),
    host_editor=True,
    entity_offhand_tooltip=True,
)

FUNCTIONS = ("Send_OnRelease", "LssAiInventoryIsInteger", "Receive_SetLssAiInventoryEditorState",
             "LssAiInventoryEmitReady", "Receive_ProbeLssAiInventoryReadyBinding",
             "LssHostInventoryOwnerMatches", "Receive_SetLssHostInventoryInputOwner",
             "Receive_ResetLssHostInventoryDrag", "Receive_ReleaseLssHostInventoryInputOwner")
HOST_EDITOR_FUNCTIONS = tuple("Receive_LssFsHostInventory" + name for name in
                              ("UseStock", "Begin", "Add", "Present", "Edit", "Hover", "End"))
GLOBALS = ("g_lssAiInventoryOwnershipLatched", "g_lssAiInventoryOwnerValid",
           "g_lssAiInventoryEditorSlot", "g_lssAiInventoryCanonicalHero",
           "g_lssAiInventoryGeneration", "g_lssAiInventoryRequestToken",
           "g_lssHostInventoryMode", "g_lssHostInventoryGeneration", "g_lssHostInventoryToken")


def parse_movie(codec, raw: bytes, label: str, signatures: tuple[bytes, ...] = (b"GFX",)):
    toolchain.require(len(raw) >= 8 and raw[:3] in signatures and raw[3] == 8,
                      label + "_SIGNATURE_MISMATCH")
    toolchain.require(struct.unpack_from("<I", raw, 4)[0] == len(raw), label + "_LENGTH_MISMATCH")
    try:
        movie = codec.Movie(raw, label)
        toolchain.require(bool(movie.tags), label + "_NO_TAGS")
        cursor = movie.first_tag
        for tag in movie.tags:
            toolchain.require(tag.off == cursor and tag.body in (tag.off + 2, tag.off + 6)
                              and tag.body + tag.len <= len(raw), label + "_TAG_BOUNDS")
            toolchain.require(tag.raw == raw[tag.off:tag.body + tag.len]
                              and len(tag.raw) == tag.body - tag.off + tag.len,
                              label + "_TAG_BYTES")
            cursor = tag.body + tag.len
        toolchain.require(movie.tags[-1].code == 0 and cursor == len(raw), label + "_TAG_END")
        return movie
    except (IndexError, ValueError, struct.error, SystemExit) as exc:
        raise toolchain.Refusal(label + "_PARSE_FAILED", str(exc)) from exc


def _pool_at_function(codec, body: bytes, function: dict) -> list[bytes]:
    """Decode the active constant pool; do not import or bundle game AS2 text."""
    try:
        actions = codec.iter_actions(body)
        pools = [a for a in actions if a["op"] == 0x88 and a["off"] < function["off"]]
        toolchain.require(bool(pools), "DONOR_CONSTANT_POOL_MISSING")
        action = pools[-1]
        payload = body[action["payload"]:action["payload"] + action["size"]]
        toolchain.require(len(payload) >= 2, "DONOR_CONSTANT_POOL_TRUNCATED")
        count = struct.unpack_from("<H", payload, 0)[0]
        pos = 2
        values = []
        for _ in range(count):
            end = payload.find(b"\0", pos)
            toolchain.require(end >= pos, "DONOR_CONSTANT_POOL_TRUNCATED")
            values.append(payload[pos:end])
            pos = end + 1
        toolchain.require(pos == len(payload), "DONOR_CONSTANT_POOL_TRAILING_BYTES")
        return values
    except (IndexError, ValueError, struct.error, SystemExit) as exc:
        raise toolchain.Refusal("DONOR_CONSTANT_POOL_PARSE_FAILED", str(exc)) from exc


def donor_fallback(codec, stock_body: bytes) -> tuple[bytes, dict]:
    """Recover the stock event/member names from the donor's exact AVM1 function."""
    try:
        matches = codec.find_function_actions(stock_body, ("Send_OnRelease",))
        toolchain.require(len(matches) == 1, "DONOR_RELEASE_FUNCTION_COUNT")
        function = matches[0]
        toolchain.require(function["op"] == 0x8E, "DONOR_RELEASE_FUNCTION_KIND")
        declaration = stock_body[function["payload"]:function["code_off"]]
        name_end = declaration.find(b"\0")
        toolchain.require(name_end >= 0 and declaration[:name_end] == b"Send_OnRelease"
                          and len(declaration) == name_end + 1 + 7,
                          "DONOR_RELEASE_DECLARATION")
        parameters, registers, flags, code_len = struct.unpack_from("<HBHH", declaration, name_end + 1)
        toolchain.require((parameters, registers, flags, code_len) == (0, 2, 0x29, 14),
                          "DONOR_RELEASE_DECLARATION")
        code = stock_body[function["code_off"]:function["code_off"] + code_len]
        records = codec.iter_actions(code)
        # The final zero byte is GetURL2's operand; this function ends at the
        # declared code length without a separate ActionEnd opcode.
        toolchain.require([item["op"] for item in records] == [0x96, 0x4E, 0x9A]
                          and records[-1]["nxt"] == len(code), "DONOR_RELEASE_ACTION_SHAPE")
        first = records[0]
        push = code[first["payload"]:first["payload"] + first["size"]]
        get_url = records[2]
        url_flags = code[get_url["payload"]:get_url["payload"] + get_url["size"]]
        toolchain.require(len(push) == 6 and push[0] == 8 and push[2:5] == b"\x04\x01\x08"
                          and url_flags == b"\0", "DONOR_RELEASE_ACTION_SHAPE")
        pool = _pool_at_function(codec, stock_body, function)
        toolchain.require(push[1] < len(pool) and push[5] < len(pool), "DONOR_RELEASE_POOL_INDEX")
        command = pool[push[1]]
        member = pool[push[5]]
        prefix = b"FSCommand:"
        toolchain.require(command.startswith(prefix), "DONOR_RELEASE_COMMAND_SHAPE")
        event = command[len(prefix):]
        identifier = rb"[A-Za-z_$][A-Za-z0-9_$]*"
        toolchain.require(re.fullmatch(identifier, event) is not None
                          and re.fullmatch(identifier, member) is not None,
                          "DONOR_RELEASE_IDENTIFIER_SHAPE")
        expression = b'fscommand("' + event + b'",this.' + member + b");"
        return expression, {"function": "Send_OnRelease", "event": event.decode("ascii"),
                            "member": member.decode("ascii"), "source": "owned donor action pool"}
    except (IndexError, ValueError, struct.error, SystemExit) as exc:
        raise toolchain.Refusal("DONOR_RELEASE_PARSE_FAILED", str(exc)) from exc


def validate_donor(codec, raw: bytes):
    donor = parse_movie(codec, raw, "DONOR")
    actions = [tag for tag in donor.tags if tag.code == 12]
    shows = [tag for tag in donor.tags if tag.code == 1]
    ends = [tag for tag in donor.tags if tag.code == 0]
    toolchain.require(len(donor.tags) == 705 and len(actions) == len(shows) == len(ends) == 1,
                      "DONOR_TAG_CENSUS_MISMATCH")
    stock = actions[0]
    toolchain.require(stock.off < shows[0].off < ends[0].off
                      and toolchain.sha(stock.raw) == STOCK_ACTION_SHA256,
                      "DONOR_ACTION_IDENTITY_MISMATCH")
    return donor, stock


def focused_source(codec, donor, stock, source_template: bytes, profile: InventoryProfile,
                   host_editor_source: bytes = b"") -> tuple[bytes, dict]:
    stock_body = donor.d[stock.body:stock.body + stock.len]
    fallback, provenance = donor_fallback(codec, stock_body)
    source = source_template
    replacements = (
        (b"{{OWNED_STOCK_FALLBACK}}", 1, fallback),
        (b"{{MAX_CANONICAL_HERO_ID}}", 1, str(profile.max_hero_id).encode("ascii")),
        (b"{{UNBOUND_HERO_ID}}", 2, str(profile.unbound_hero_id).encode("ascii")),
    )
    for name, count, value in replacements:
        toolchain.require(source.count(name) == count, "AS2_TEMPLATE_PLACEHOLDER_MISMATCH")
        source = source.replace(name, value)
    if profile.host_editor:
        source += b"\n" + host_editor_source
    toolchain.require((len(source), toolchain.sha(source)) == profile.action_source, "AS2_SOURCE_IDENTITY_MISMATCH")
    return source, provenance


def join_movie(donor, tags: list[bytes]) -> bytes:
    result = bytearray(donor.d[:donor.first_tag] + b"".join(tags))
    struct.pack_into("<I", result, 4, len(result))
    return bytes(result)


def make_template(codec, donor, stock, profile: InventoryProfile) -> bytes:
    tags = [codec.emit_long_tag(12, b"\0") if tag is stock else tag.raw for tag in donor.tags]
    raw = join_movie(donor, tags)
    toolchain.require((len(raw), toolchain.sha(raw)) == profile.template,
                      "FFDEC_TEMPLATE_IDENTITY_MISMATCH")
    movie = parse_movie(codec, raw, "FFDEC_TEMPLATE")
    toolchain.require(sum(tag.code == 12 for tag in movie.tags) == 1, "FFDEC_TEMPLATE_ACTION_COUNT")
    return raw


def validate_compiled(codec, raw: bytes, profile: InventoryProfile):
    compiled = parse_movie(codec, raw, "COMPILED", (b"GFX", b"FWS"))
    actions = [tag for tag in compiled.tags if tag.code == 12]
    toolchain.require(len(actions) == 1, "COMPILED_ACTION_COUNT")
    action = actions[0]
    body = compiled.d[action.body:action.body + action.len]
    toolchain.require(action.len == profile.action_tag[0] - 6
                      and (len(action.raw), toolchain.sha(action.raw)) == profile.action_tag,
                      "COMPILED_ACTION_IDENTITY_MISMATCH")
    try:
        expected = FUNCTIONS + HOST_EDITOR_FUNCTIONS if profile.host_editor else FUNCTIONS
        if profile.entity_offhand_tooltip:
            expected += ("Receive_LssFsAddEntityOffhand", "Receive_LssFsEntityOffhandTooltip")
        names = [record["name"] for record in codec.find_function_actions(body, expected)]
        toolchain.require(sorted(names) == sorted(expected), "COMPILED_ACTION_FUNCTIONS_MISMATCH")
        for symbol in (*GLOBALS, "accept_btn", "OnLssAiInventoryDraftEvent", ";6;0", ";0;0"):
            toolchain.require(symbol.encode("ascii") in body, "COMPILED_ACTION_SYMBOL_MISSING", symbol)
    except (IndexError, ValueError, struct.error, SystemExit) as exc:
        raise toolchain.Refusal("COMPILED_ACTION_PARSE_FAILED", str(exc)) from exc
    return action.raw


def derive_movie(codec, donor, action: bytes, profile: InventoryProfile) -> bytes:
    tags = []
    inserted = 0
    for tag in donor.tags:
        if tag.code == 1:
            tags.append(action)
            inserted += 1
        tags.append(tag.raw)
    toolchain.require(inserted == 1, "SHOWFRAME_INSERTION_COUNT")
    raw = join_movie(donor, tags)
    toolchain.require((len(raw), toolchain.sha(raw)) == profile.movie, "MOVIE_IDENTITY_MISMATCH")
    movie = parse_movie(codec, raw, "MOVIE")
    matches = [n for n, tag in enumerate(movie.tags) if tag.code == 12 and tag.raw == action]
    toolchain.require(len(movie.tags) == len(donor.tags) + 1 and len(matches) == 1
                      and matches[0] + 1 < len(movie.tags)
                      and movie.tags[matches[0] + 1].code == 1, "MOVIE_ACTION_PLACEMENT")
    inverse_tags = [tag.raw for n, tag in enumerate(movie.tags) if n != matches[0]]
    toolchain.require(len(inverse_tags) == len(donor.tags)
                      and all(raw_tag == old.raw for raw_tag, old in zip(inverse_tags, donor.tags))
                      and join_movie(movie, inverse_tags) == donor.d,
                      "MOVIE_INVERSE_MISMATCH")
    return raw


def compile_actions(tools: dict, output: Path, template: bytes, source: bytes) -> tuple[bytes, dict]:
    return toolchain.compile_additive(tools, output, template, source)


def main(argv=None) -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--donor", required=True, type=Path, help="caller-owned original inventory GFX")
    parser.add_argument("--variant", choices=PROFILES, default="lss", help="inventory movie profile")
    parser.add_argument("--ffdec-dir", required=True, type=Path, help="separately supplied FFDec directory")
    parser.add_argument("--jdk-dir", required=True, type=Path, help="separately supplied JDK directory")
    parser.add_argument("--output-dir", required=True, type=Path, help="new direct child of public/out")
    args = parser.parse_args(argv)
    profile = PROFILES[args.variant]
    output = None
    created = False
    try:
        toolchain.require(os.name == "nt", "WINDOWS_REQUIRED")
        output = toolchain.preflight_output(args.output_dir)
        original, original_fact, original_identity = toolchain.read_pinned(
            args.donor, *profile.donor, "DONOR", profile.donor[0])
        source_template, source_fact, source_identity = toolchain.read_pinned(
            SOURCE, SOURCE_BYTES, SOURCE_SHA256, "AS2_TEMPLATE", SOURCE_BYTES)
        host_source, host_fact, host_identity = b"", None, None
        if profile.host_editor:
            host_source, host_fact, host_identity = toolchain.read_pinned(
                HOST_EDITOR_SOURCE, *HOST_EDITOR_SOURCE_PIN, "HOST_EDITOR_AS2", HOST_EDITOR_SOURCE_PIN[0])
        offhand_fact, offhand_identity = None, None
        if profile.entity_offhand_tooltip:
            offhand, offhand_fact, offhand_identity = toolchain.read_pinned(
                FS_OFFHAND_SOURCE, *FS_OFFHAND_SOURCE_PIN, "FS_OFFHAND_AS2", FS_OFFHAND_SOURCE_PIN[0])
            host_source += b"\n" + offhand
        try:
            from ui.codec import gfx_codec as codec
        except ImportError as exc:
            raise toolchain.Refusal("GFX_CODEC_UNAVAILABLE", str(exc)) from exc
        donor, stock = validate_donor(codec, original)
        source, fallback = focused_source(codec, donor, stock, source_template, profile, host_source)
        template = make_template(codec, donor, stock, profile)
        tools = toolchain.inspect_tools(args.ffdec_dir, args.jdk_dir, output)
        output = toolchain.create_output(output)
        created = True
        compiled, compiler = compile_actions(tools, output, template, source)
        action = validate_compiled(codec, compiled, profile)
        movie = derive_movie(codec, donor, action, profile)
        donor_path = toolchain.checked_existing(original_fact["path"], "file", "DONOR_AFTER")
        toolchain.require(toolchain.file_identity(donor_path.lstat()) == original_identity,
                          "DONOR_CHANGED_DURING_BUILD")
        source_path = toolchain.checked_existing(source_fact["path"], "file", "AS2_TEMPLATE_AFTER")
        toolchain.require(toolchain.file_identity(source_path.lstat()) == source_identity,
                          "AS2_TEMPLATE_CHANGED_DURING_BUILD")
        if host_fact is not None:
            host_path = toolchain.checked_existing(host_fact["path"], "file", "HOST_EDITOR_AS2_AFTER")
            toolchain.require(toolchain.file_identity(host_path.lstat()) == host_identity,
                              "HOST_EDITOR_AS2_CHANGED_DURING_BUILD")
        if offhand_fact is not None:
            offhand_path = toolchain.checked_existing(offhand_fact["path"], "file", "FS_OFFHAND_AS2_AFTER")
            toolchain.require(toolchain.file_identity(offhand_path.lstat()) == offhand_identity,
                              "FS_OFFHAND_AS2_CHANGED_DURING_BUILD")
        toolchain.verify_tools_unchanged(tools)
        result_path = output / "last_stand_inventory.gfx"
        toolchain.write_new(result_path, movie)
        _, result_fact, _ = toolchain.read_pinned(result_path, *profile.movie, "WRITTEN_MOVIE", profile.movie[0])
        receipt = {"schema": "lss-inventory-movie-v1", "status": "PASS_SCOPED",
                   "variant": args.variant,
                   "donor": original_fact, "source_template": source_fact,
                   "derived_action_source": {"bytes": len(source), "sha256": toolchain.sha(source),
                                             "stock_fallback": fallback},
                   "toolchain": {"versions": tools["versions"], "toolpins": tools["metadata"],
                                 "files": [{k: v for k, v in record.items() if k != "identity"}
                                           for record in tools["records"]]},
                   "compiler": compiler, "action": {"bytes": len(action), "sha256": toolchain.sha(action)},
                   "movie": result_fact, "original_tags_preserved": len(donor.tags), "inverse_matches_donor": True,
                   "scope": {"input_extraction_origin": "caller_supplied_unobserved", "game_launched": False,
                             "installed": False, "other_ui_movies_built": False, "ui_archive_built": False}}
        if host_fact is not None:
            receipt["host_editor_source"] = host_fact
        if offhand_fact is not None:
            receipt["entity_offhand_tooltip_source"] = offhand_fact
        toolchain.write_new(output / "inventory_receipt.json",
                            (json.dumps(receipt, indent=2) + "\n").encode("utf-8"))
        print(json.dumps({"status": receipt["status"], "movie": result_fact,
                          "receipt": str(output / "inventory_receipt.json")}))
        return 0
    except (toolchain.Refusal, OSError, ValueError, struct.error) as exc:
        reason = exc.reason if isinstance(exc, toolchain.Refusal) else "UNEXPECTED_ERROR"
        detail = exc.detail if isinstance(exc, toolchain.Refusal) else str(exc)
        failure = {"schema": "lss-inventory-movie-v1", "status": "REFUSED",
                   "reason": reason, "detail": detail, "output_created": created}
        if created and output is not None:
            try:
                toolchain.write_new(output / "inventory_failure.json",
                                    (json.dumps(failure, indent=2) + "\n").encode("utf-8"))
            except (toolchain.Refusal, OSError):
                pass
        print(json.dumps(failure), file=sys.stderr)
        return 2


if __name__ == "__main__":
    raise SystemExit(main())
