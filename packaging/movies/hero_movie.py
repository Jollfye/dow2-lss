#!/usr/bin/env python3
"""Candidate HERO producer from a caller-owned 005_data movie.

Shared additive ActionScript hooks are compiled cleanly and bytecode-spliced.
The compact level skin is transplanted from the freshly produced matchmaking movie.
All game-derived output remains under the ignored output directory.
"""
from __future__ import annotations

import argparse
import json
import os
from pathlib import Path
import struct
import sys

sys.dont_write_bytecode = True
_PACKAGING_ROOT = Path(__file__).resolve().parents[1]
if str(_PACKAGING_ROOT) not in sys.path:
    sys.path.insert(0, str(_PACKAGING_ROOT))
from game_input_profile import HERO_MOVIE, LSS_ROSTER  # noqa: E402
from movies import lobby_base_stage as movie_validation  # noqa: E402
from ui.codec import gfx_codec, toolchain  # noqa: E402
from ui.hero import hero_level_skin, hero_movie_splice as splice  # noqa: E402


PUBLIC = Path(os.path.abspath(__file__)).parents[2]
DONOR_BYTES, DONOR_SHA256 = HERO_MOVIE.pin
ROSTER = LSS_ROSTER
# Updated only from the measured compiled and skin-transplanted output, never guessed.
MOVIE_BYTES = 152440
MOVIE_SHA256 = "4B96674640A8282BB8F6C119C4D6711BFE409DA979398A3AD24030825007A488"


def main(argv=None) -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--donor", required=True, type=Path, help="caller-owned 005_data HERO GFX")
    parser.add_argument("--level-donor", required=True, type=Path, help="locally produced matchmaking GFX")
    parser.add_argument("--roster", required=True, type=Path, help="generated Retribution last_stand_roster.json")
    parser.add_argument("--ffdec-dir", required=True, type=Path)
    parser.add_argument("--jdk-dir", required=True, type=Path)
    parser.add_argument("--output-dir", required=True, type=Path, help="new direct child of public/out")
    args = parser.parse_args(argv)
    output = None
    created = False
    try:
        toolchain.require(os.name == "nt", "WINDOWS_REQUIRED")
        output = toolchain.preflight_output(args.output_dir)
        donor, donor_fact, donor_id = toolchain.read_pinned(
            args.donor, DONOR_BYTES, DONOR_SHA256, "HERO_DONOR", DONOR_BYTES)
        movie_validation.movie_shape(donor, "hero_donor", 606)
        level_size, level_sha = hero_level_skin.DONOR_PIN
        level_donor, level_fact, level_id = toolchain.read_pinned(
            args.level_donor, level_size, level_sha, "HERO_LEVEL_DONOR", level_size)
        hero_level_skin._checked_donor(level_donor)
        roster, roster_fact, roster_id = toolchain.read_pinned(
            args.roster, ROSTER[0], ROSTER[1], "HERO_ROSTER", ROSTER[0])
        source = splice.source(roster, "HERO")
        template = splice.empty_root_template(donor, "HERO")
        sources = {
            "cli": Path(__file__),
            "movie_validation": Path(movie_validation.__file__),
            "codec": Path(gfx_codec.__file__),
            "toolchain": Path(toolchain.__file__),
            "splice": Path(splice.__file__),
            "level_skin": Path(hero_level_skin.__file__),
            "level_skin_shared": PUBLIC / "packaging" / "ui" / "lobby" / "lobby_level_dropdown_skin.py",
            "package": PUBLIC / "packaging" / "ui" / "__init__.py",
            "level_actions": splice.LEVEL_ACTIONS,
            "reward_actions": splice.REWARD_ACTIONS,
            "rank_actions": splice.RANK_ACTIONS,
            "style_actions": splice.STYLE_ACTIONS,
            "python": Path(sys.executable),
        }
        source_facts = {name: movie_validation.file_fact(path, "SOURCE_" + name)
                        for name, path in sources.items()}
        tools = toolchain.inspect_tools(args.ffdec_dir, args.jdk_dir, output)
        output = toolchain.create_output(output)
        created = True

        def finish(compiled, xml_roundtrip):
            spliced, splice_structure = splice.derive_movie(
                donor, (DONOR_BYTES, DONOR_SHA256), compiled, "HERO", has_portrait_routes=False)
            movie, skin_structure = hero_level_skin.transplant(spliced, level_donor, xml_roundtrip)
            toolchain.write_new(output / "scratch" / "hero_level_candidate.gfx", movie)
            toolchain.write_new(output / "scratch" / "hero_level_candidate.json",
                                (json.dumps({"splice": splice_structure, "skin": skin_structure}, indent=2) + "\n").encode("utf-8"))
            toolchain.require(len(movie) == MOVIE_BYTES and toolchain.sha(movie) == MOVIE_SHA256,
                              "HERO_FINAL_MOVIE_IDENTITY_MISMATCH")
            return {"movie": movie, "splice_structure": splice_structure, "skin_structure": skin_structure}

        _, compiler, built = toolchain.compile_additive_then(tools, output, template, source, finish)
        movie = built["movie"]
        splice_structure = built["splice_structure"]
        skin_structure = built["skin_structure"]
        current, current_fact, current_id = toolchain.read_pinned(
            donor_fact["path"], DONOR_BYTES, DONOR_SHA256, "HERO_DONOR_AFTER", DONOR_BYTES)
        toolchain.require(current == donor and current_fact == donor_fact and current_id == donor_id,
                          "HERO_DONOR_CHANGED_DURING_BUILD")
        current_level, current_level_fact, current_level_id = toolchain.read_pinned(
            level_fact["path"], level_size, level_sha, "HERO_LEVEL_DONOR_AFTER", level_size)
        toolchain.require(current_level == level_donor and current_level_fact == level_fact and
                          current_level_id == level_id, "HERO_LEVEL_DONOR_CHANGED_DURING_BUILD")
        current_roster, current_roster_fact, current_roster_id = toolchain.read_pinned(
            roster_fact["path"], ROSTER[0], ROSTER[1], "HERO_ROSTER_AFTER", ROSTER[0])
        toolchain.require(current_roster == roster and current_roster_fact == roster_fact and
                          current_roster_id == roster_id, "HERO_ROSTER_CHANGED_DURING_BUILD")
        for name, path in sources.items():
            toolchain.require(movie_validation.file_fact(path, "SOURCE_AFTER_" + name) == source_facts[name],
                              "HERO_SOURCE_CHANGED_DURING_BUILD", name)
        toolchain.verify_tools_unchanged(tools)
        movie_path = output / "last_stand_hero_selection_panel.gfx"
        toolchain.write_new(movie_path, movie)
        _, movie_fact, _ = toolchain.read_pinned(movie_path, MOVIE_BYTES, MOVIE_SHA256,
                                                 "HERO_WRITTEN_MOVIE", MOVIE_BYTES)
        receipt = {"schema": "lss-hero-movie-v2", "status": "PASS_SCOPED", "variant": "lss",
                   "donor": donor_fact, "level_donor": level_fact, "roster": roster_fact,
                   "source_files": {name: fact for name, (fact, _) in source_facts.items()},
                   "toolchain": {"versions": tools["versions"], "toolpins": tools["metadata"],
                                 "files": [{k: v for k, v in row.items() if k != "identity"}
                                           for row in tools["records"]]},
                   "compiler": compiler, "splice_structure": splice_structure,
                   "level_skin_structure": skin_structure, "movie": movie_fact,
                   "scope": {"input_extraction_origin": "caller_supplied_unobserved",
                             "ui_archive_built": False, "game_launched": False, "installed": False}}
        toolchain.write_new(output / "hero_movie_receipt.json",
                            (json.dumps(receipt, indent=2) + "\n").encode("utf-8"))
        print(json.dumps({"status": receipt["status"], "movie": movie_fact,
                          "receipt": str(output / "hero_movie_receipt.json")}))
        return 0
    except (toolchain.Refusal, movie_validation.Refusal, OSError, ValueError, TypeError,
            KeyError, struct.error) as exc:
        reason = exc.reason if isinstance(exc, toolchain.Refusal) else "UNEXPECTED_ERROR"
        detail = exc.detail if isinstance(exc, toolchain.Refusal) else str(exc)
        failure = {"schema": "lss-hero-movie-v2", "status": "REFUSED", "reason": reason,
                   "detail": detail, "output_created": created}
        if created and output is not None:
            try:
                toolchain.write_new(output / "hero_movie_failure.json",
                                    (json.dumps(failure, indent=2) + "\n").encode("utf-8"))
            except (toolchain.Refusal, OSError):
                pass
        print(json.dumps(failure), file=sys.stderr)
        return 2


if __name__ == "__main__":
    raise SystemExit(main())
