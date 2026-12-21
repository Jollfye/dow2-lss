#!/usr/bin/env python3
"""Derive the supported matchmaking movie from caller-owned game members."""
from __future__ import annotations

import argparse
import difflib
import json
import os
from pathlib import Path
import struct
import sys

sys.dont_write_bytecode = True
_PACKAGING_ROOT = Path(__file__).resolve().parents[1]
if str(_PACKAGING_ROOT) not in sys.path:
    sys.path.insert(0, str(_PACKAGING_ROOT))
from movies import lobby_base_stage as base_cli  # noqa: E402
from movies import lobby_xml_roundtrip as chain  # noqa: E402
from movies.last_stand_ui_identity import MATCHMAKING_MOVIE_PIN  # noqa: E402
from ui.codec import gfx_codec, toolchain  # noqa: E402
from ui.lobby import (  # noqa: E402
    lobby_slot_arrows,
    lobby_level_dropdown_skin,
    lobby_mode_and_start_rules,
    lobby_scroll_controls,
    lobby_base_layout,
    lobby_action_tails,
    lobby_copy_link_button,
)


PUBLIC = Path(os.path.abspath(__file__)).parents[2]
OUTPUT_BYTES = 131744
OUTPUT_SHA256 = "E31271D8D160ACC8682B84BE40A719C6A2C83C9EFF8585D1995B23DD28EB57D0"


def movie_shape(raw: bytes, label: str):
    try:
        toolchain.require(len(raw) >= 8 and raw[:4] == b"GFX\x08"
                          and struct.unpack_from("<I", raw, 4)[0] == len(raw), label + "_HEADER")
        movie = gfx_codec.Movie(raw)
        toolchain.require(bool(movie.tags) and movie.tags[-1].code == 0, label + "_END_MISSING")
        cursor = movie.first_tag
        for index, tag in enumerate(movie.tags):
            toolchain.require(tag.off == cursor and tag.body in (tag.off + 2, tag.off + 6)
                              and tag.body + tag.len <= len(raw) and tag.raw == raw[tag.off:tag.body + tag.len]
                              and (tag.code != 0 or (index == len(movie.tags) - 1 and tag.len == 0)),
                              label + "_TAG_BOUNDS")
            cursor = tag.body + tag.len
        toolchain.require(cursor == len(raw), label + "_TRAILING_BYTES")
        return movie
    except (IndexError, ValueError, struct.error, SystemExit) as exc:
        raise toolchain.Refusal(label + "_PARSE", str(exc)) from exc


def root_definition(movie, name: str) -> bytes:
    matches = []
    for tag in movie.tags:
        if tag.code == 12:
            stream = movie.d[tag.body:tag.body + tag.len]
            for function in gfx_codec.find_function_actions(stream, (name,)):
                matches.append(stream[function["off"]:function["nxt"]])
    toolchain.require(len(matches) == 1, "NATIVE_FUNCTION_NOT_UNIQUE", name)
    return matches[0]


def root_stream(movie) -> bytes:
    tags = [tag for tag in movie.tags if tag.code == 12]
    toolchain.require(len(tags) == 1, "ROOT_ACTION_NOT_UNIQUE")
    tag = tags[0]
    return movie.d[tag.body:tag.body + tag.len]


def tag_preimage_inverse(before: bytes, after: bytes) -> dict:
    """Recover the input using in-memory preimages for changed tag runs."""
    old = movie_shape(before, "PRECOMPACT_SOURCE")
    new = movie_shape(after, "PRECOMPACT_RESULT")
    toolchain.require(old.first_tag == new.first_tag and before[:4] == after[:4]
                      and before[8:old.first_tag] == after[8:new.first_tag], "PRECOMPACT_HEADER_CHANGED")
    old_tags = [tag.raw for tag in old.tags]
    new_tags = [tag.raw for tag in new.tags]
    matcher = difflib.SequenceMatcher(None, old_tags, new_tags, autojunk=False)
    restored = []
    unchanged = source_changed = target_changed = 0
    for operation, left, left_end, right, right_end in matcher.get_opcodes():
        if operation == "equal":
            toolchain.require(old_tags[left:left_end] == new_tags[right:right_end], "TAG_MATCH_INCONSISTENT")
            restored.extend(new_tags[right:right_end])
            unchanged += left_end - left
        else:
            restored.extend(old_tags[left:left_end])
            source_changed += left_end - left
            target_changed += right_end - right
    inverse = bytearray(after[:new.first_tag] + b"".join(restored))
    struct.pack_into("<I", inverse, 4, len(inverse))
    toolchain.require(bytes(inverse) == before, "TAG_PREIMAGE_INVERSE_MISMATCH")
    toolchain.require(root_definition(old, "Receive_GetTooltipInfo")
                      == root_definition(new, "Receive_GetTooltipInfo"), "NATIVE_GETTER_CHANGED")
    edited = ("Receive_PopulateDropDownList", "Receive_PopulateDropDownListWithImage",
              "Receive_SetStartButtonText", "Receive_SetDropDownEnabled", lobby_mode_and_start_rules.LOCALE_RECEIVER)
    toolchain.require(lobby_mode_and_start_rules.strip_named_functions(root_stream(old), edited)
                      == lobby_mode_and_start_rules.strip_named_functions(root_stream(new), edited),
                      "OTHER_ROOT_ACTIONS_CHANGED")
    return {"source_tags": len(old_tags), "result_tags": len(new_tags),
            "unchanged_tag_matches": unchanged, "source_tags_in_preimage_journal": source_changed,
            "result_tags_in_changed_runs": target_changed, "native_tooltip_getter_unchanged": True,
            "other_root_actions_unchanged": True, "exact_inverse_with_in_memory_tag_preimages": True}


def derive_precompact(five_f: bytes, hero: bytes) -> tuple[bytes, dict]:
    size, digest = lobby_action_tails.PINS["5f"]
    toolchain.require(len(five_f) == size and toolchain.sha(five_f) == digest, "FIVE_F_IDENTITY_MISMATCH")
    try:
        result, facts = lobby_mode_and_start_rules.patch_product_start_tooltip(five_f, hero)
    except (ValueError, KeyError, IndexError, struct.error, SystemExit) as exc:
        raise toolchain.Refusal("PRECOMPACT_TRANSFORM_REFUSED", str(exc)) from exc
    toolchain.require(len(result) == OUTPUT_BYTES and toolchain.sha(result) == OUTPUT_SHA256,
                      "PRECOMPACT_IDENTITY_MISMATCH")
    inverse = tag_preimage_inverse(five_f, result)
    return result, {"bytes": len(result), "sha256": toolchain.sha(result), "transform": facts,
                    "tag_preimage_inverse": inverse}


def main(argv=None) -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--donor", required=True, type=Path, help="owned original matchmaking movie")
    parser.add_argument("--hero-donor", required=True, type=Path, help="owned original 005 hero movie")
    parser.add_argument("--ffdec-dir", required=True, type=Path)
    parser.add_argument("--jdk-dir", required=True, type=Path)
    parser.add_argument("--output-dir", required=True, type=Path, help="new direct child of public/out")
    parser.add_argument("--options-donor", required=True, type=Path, help="owned original options-form movie")
    args = parser.parse_args(argv)
    output = None
    created = False
    try:
        toolchain.require(os.name == "nt", "WINDOWS_REQUIRED")
        output = toolchain.preflight_output(args.output_dir)
        donor, donor_fact, donor_id = toolchain.read_pinned(
            args.donor, chain.DONOR_BYTES, chain.DONOR_SHA256, "DONOR", chain.DONOR_BYTES)
        hero_size, hero_hash = lobby_slot_arrows.HERO_PIN
        hero, hero_fact, hero_id = toolchain.read_pinned(args.hero_donor, hero_size, hero_hash, "HERO", hero_size)
        lobby_slot_arrows.derive_from_owned_hero(hero)
        options_size, options_hash = lobby_scroll_controls.OPTIONS_PIN
        options, options_fact, options_id = toolchain.read_pinned(
            args.options_donor, options_size, options_hash, "OPTIONS", options_size)
        sources = {"cli": Path(__file__), "base_cli": Path(base_cli.__file__), "chain": Path(chain.__file__),
                   "base": Path(lobby_base_layout.__file__), "tails": Path(lobby_action_tails.__file__),
                   "codec": Path(gfx_codec.__file__), "toolchain": Path(toolchain.__file__),
                   "arrows": Path(lobby_slot_arrows.__file__), "skin": Path(lobby_level_dropdown_skin.__file__),
                   "release": Path(lobby_mode_and_start_rules.__file__), "scroll": Path(lobby_scroll_controls.__file__),
                   "compact": Path(lobby_scroll_controls.compact.__file__),
                   "copy_link": Path(lobby_copy_link_button.__file__),
                   "package": PUBLIC / "packaging" / "ui" / "__init__.py", "python": Path(sys.executable)}
        sources.update({"scroll_packet": lobby_scroll_controls.PACKET, "scroll_metadata": lobby_scroll_controls.METADATA,
                        "catalog": PUBLIC / "assets" / "shared" / "localization" / "tooltips.json"})
        source_facts = {name: base_cli.file_fact(path, "SOURCE_" + name) for name, path in sources.items()}
        catalog_fact = source_facts["catalog"][0]
        catalog_raw, _, _ = toolchain.read_pinned(catalog_fact["path"], catalog_fact["bytes"],
                                                  catalog_fact["sha256"], "CATALOG", 100_000)
        try:
            catalog = json.loads(catalog_raw)
        except ValueError as exc:
            raise toolchain.Refusal("CATALOG_JSON_INVALID", str(exc)) from exc
        base = chain.build_base(donor)
        fws = b"FWS" + base[3:]
        toolchain.require(toolchain.sha(fws) == chain.BASE_FWS_SHA256, "BASE_FWS_IDENTITY_MISMATCH")
        tools = toolchain.inspect_tools(args.ffdec_dir, args.jdk_dir, output)
        output = toolchain.create_output(output)
        created = True
        def finish(imported, xml_roundtrip=None):
            e86e, structure = chain.validate_result(base, imported)
            five_f, stages = lobby_action_tails.derive_5f(e86e)
            precompact, precompact_facts = derive_precompact(five_f, hero)
            payload, scroll_facts = lobby_scroll_controls.derive_closure(precompact, options, xml_roundtrip)
            compact, compact_facts = lobby_scroll_controls.derive_final(precompact, payload, catalog)
            try:
                open_movie, open_facts = lobby_mode_and_start_rules.derive_open_slots(compact)
                start_movie, readiness_facts = lobby_mode_and_start_rules.derive_start_availability(open_movie)
                callbacks_movie, callback_facts = lobby_mode_and_start_rules.derive_lobby_callbacks(start_movie)
                movie, copy_link_facts = lobby_copy_link_button.derive_copy_link_button(
                    callbacks_movie, variant=lobby_copy_link_button.VARIANT_LSS,
                )
            except (ValueError, KeyError, IndexError, struct.error, SystemExit) as exc:
                raise toolchain.Refusal("OPEN_MATCHMAKING_TRANSFORM_REFUSED", str(exc)) from exc
            return {"movie": movie, "structure": structure, "stages": stages, "precompact": precompact_facts,
                    "scroll": scroll_facts, "compact": compact_facts, "open_slots": open_facts,
                    "start_availability": readiness_facts, "lobby_callbacks": callback_facts,
                    "copy_link_button": copy_link_facts}

        _, compiler, built = toolchain.compile_export_import_then(
            tools, output, fws, chain.edit_exported, finish)
        inputs = [
            ("DONOR", donor_fact, donor_id, donor, chain.DONOR_BYTES, chain.DONOR_SHA256),
            ("HERO", hero_fact, hero_id, hero, hero_size, hero_hash),
        ]
        inputs.append(("OPTIONS", options_fact, options_id, options, *lobby_scroll_controls.OPTIONS_PIN))
        for label, fact, identity, initial, size, digest in inputs:
            current, current_fact, current_id = toolchain.read_pinned(
                fact["path"], size, digest, label + "_AFTER", size)
            toolchain.require(current == initial and current_fact == fact and current_id == identity,
                              label + "_CHANGED_DURING_BUILD")
        for name, path in sources.items():
            toolchain.require(base_cli.file_fact(path, "SOURCE_AFTER_" + name) == source_facts[name],
                              "SOURCE_CHANGED_DURING_BUILD", name)
        toolchain.verify_tools_unchanged(tools)
        result_size, result_hash = MATCHMAKING_MOVIE_PIN
        movie_name = "last_stand_matchmaking.gfx"
        movie_path = output / movie_name
        toolchain.write_new(movie_path, built["movie"])
        written, result_fact, _ = toolchain.read_pinned(movie_path, result_size, result_hash, "WRITTEN_MOVIE", result_size)
        toolchain.require(written == built["movie"], "WRITTEN_MOVIE_BYTES_MISMATCH")
        schema = "lss-matchmaking-release-v1"
        receipt = {"schema": schema,
                   "status": "PASS_SCOPED", "donor": donor_fact,
                   "hero": hero_fact, "options": options_fact,
                   "source_files": {k: v for k, (v, _) in source_facts.items()},
                   "base_structure": built["structure"], "five_f_stages": built["stages"],
                   "precompact": built["precompact"], "scroll": built["scroll"], "compact": built["compact"],
                   "open_slots": built["open_slots"], "start_availability": built["start_availability"],
                   "copy_link_button": built["copy_link_button"],
                   "movie": result_fact, "compiler": compiler,
                   "toolchain": {"versions": tools["versions"], "toolpins": tools["metadata"],
                                 "files": [{k: v for k, v in row.items() if k != "identity"}
                                           for row in tools["records"]]},
                   "scope": {"input_extraction_origin": "caller_supplied_unobserved",
                             "scroll_built": True,
                             "ui_archive_built": False, "installed": False, "game_launched": False}}
        toolchain.write_new(output / "final_match_base_receipt.json",
                            (json.dumps(receipt, indent=2) + "\n").encode("utf-8"))
        print(json.dumps({"status": receipt["status"], "movie": result_fact,
                          "receipt": str(output / "final_match_base_receipt.json")}))
        return 0
    except (toolchain.Refusal, base_cli.Refusal, OSError, ValueError, struct.error) as exc:
        reason = exc.reason if isinstance(exc, toolchain.Refusal) else "UNEXPECTED_ERROR"
        detail = exc.detail if isinstance(exc, toolchain.Refusal) else str(exc)
        schema = "lss-matchmaking-release-v1"
        failure = {"schema": schema, "status": "REFUSED", "reason": reason,
                   "detail": detail, "output_created": created}
        if created and output is not None:
            try:
                toolchain.write_new(output / "final_match_base_failure.json",
                                    (json.dumps(failure, indent=2) + "\n").encode("utf-8"))
            except (toolchain.Refusal, OSError):
                pass
        print(json.dumps(failure), file=sys.stderr)
        return 2


if __name__ == "__main__":
    raise SystemExit(main())
