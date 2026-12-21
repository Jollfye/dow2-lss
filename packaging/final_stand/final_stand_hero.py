"""Build the Final Stand hero movie with an owned level control."""
from __future__ import annotations

import argparse
import json
from pathlib import Path
import struct
import sys

sys.dont_write_bytecode = True
_PACKAGING_ROOT = Path(__file__).resolve().parents[1]
if str(_PACKAGING_ROOT) not in sys.path:
    sys.path.insert(0, str(_PACKAGING_ROOT))
from movies import hero_movie as hero  # noqa: E402
from movies.matchmaking_movie import movie_shape  # noqa: E402
from final_stand.final_stand_roster import ROSTER  # noqa: E402
from game_input_profile import FS_HERO_MOVIE, FS_HERO_OUTPUT, FS_READY_SELECTOR_ITEMS  # noqa: E402
from movies.lobby_base_stage import file_fact  # noqa: E402
from ui.codec import toolchain  # noqa: E402
from ui.hero import hero_level_skin, hero_movie_splice as splice  # noqa: E402


DONOR = FS_HERO_MOVIE.pin
LEVEL_SKIN_DONOR = (hero.MOVIE_BYTES, hero.MOVIE_SHA256)
HERO_MOVIE = FS_HERO_OUTPUT


def derive_movie(donor: bytes, compiled: bytes, level_skin: bytes) -> tuple[bytes, dict]:
    native = movie_shape(donor, "FS_HERO_DONOR")
    skin, _ = hero_level_skin.extract_compact_level_skin(level_skin, native)
    return splice.derive_movie(
        donor, DONOR, compiled, "FS_HERO", has_portrait_routes=True, skin_tags=skin
    )


def main(argv=None) -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--donor", type=Path, required=True)
    parser.add_argument("--level-skin", type=Path, required=True)
    parser.add_argument("--roster", type=Path, required=True)
    parser.add_argument("--ffdec-dir", type=Path, required=True)
    parser.add_argument("--jdk-dir", type=Path, required=True)
    parser.add_argument("--output-dir", type=Path, required=True)
    args = parser.parse_args(argv)
    try:
        toolchain.require(sys.platform == "win32", "WINDOWS_REQUIRED")
        output = toolchain.preflight_output(args.output_dir)
        inputs = (
            ("hero", args.donor, DONOR),
            ("level_skin", args.level_skin, LEVEL_SKIN_DONOR),
            ("roster", args.roster, ROSTER),
        )
        records = {role: toolchain.read_pinned(path, *pin, role, pin[0]) for role, path, pin in inputs}
        sources = {"recipe": file_fact(Path(__file__), "recipe"), **splice.source_facts()}
        source = splice.source(
            records["roster"][0], "FS_HERO", ready_selector_items=FS_READY_SELECTOR_ITEMS
        )
        donor, _, _ = records["hero"]
        template = splice.empty_root_template(donor, "FS_HERO")
        tools = toolchain.inspect_tools(args.ffdec_dir, args.jdk_dir, output)
        output = toolchain.create_output(output)
        compiled, compiler = toolchain.compile_additive(tools, output, template, source)
        result, structure = derive_movie(donor, compiled, records["level_skin"][0])
        toolchain.write_new(output / "scratch" / "fs_hero_candidate.gfx", result)
        identity = (len(result), toolchain.sha(result))
        toolchain.require(identity == HERO_MOVIE, "FS_HERO_MOVIE_IDENTITY", str(identity))
        for role, _, pin in inputs:
            path = records[role][1]["path"]
            toolchain.require(toolchain.read_pinned(path, *pin, role + "_after", pin[0]) == records[role],
                              "FS_HERO_INPUT_CHANGED", role)
        for key, (fact, src_identity) in sources.items():
            toolchain.require(file_fact(Path(fact["path"]), key + "_after") == (fact, src_identity),
                              "FS_HERO_SOURCE_CHANGED", key)
        toolchain.verify_tools_unchanged(tools)
        target = output / "last_stand_hero_selection_panel.gfx"
        toolchain.write_new(target, result)
        _, fact, _ = toolchain.read_pinned(target, *HERO_MOVIE, "FS_HERO_WRITTEN", HERO_MOVIE[0])
        receipt = {"schema": "lss-hero-movie-v2", "status": "PASS_SCOPED", "variant": "lssfs",
                   "movie": fact, "structure": structure,
                   "inputs": {name: record[1] for name, record in records.items()},
                   "sources": {name: value[0] for name, value in sources.items()}, "compiler": compiler,
                   "scope": {"hero_level_control": True, "hero_level_confirmation": True,
                             "authored_experience_projection": True,
                             "next_wargear_projection": True,
                             "companion_rank_projection": True,
                             "native_roster_binding": False, "game_launched": False}}
        toolchain.write_new(output / "hero_movie_receipt.json", (json.dumps(receipt, indent=2) + "\n").encode("utf-8"))
        print(json.dumps({"status": receipt["status"], "movie": fact}))
        return 0
    except (toolchain.Refusal, OSError, ValueError, struct.error) as exc:
        reason = exc.reason if isinstance(exc, toolchain.Refusal) else "BUILD_FAILED"
        detail = exc.detail if isinstance(exc, toolchain.Refusal) and exc.detail else str(exc)
        print(json.dumps({"status": "REFUSED", "reason": reason, "detail": detail}), file=sys.stderr)
        return 2


if __name__ == "__main__":
    raise SystemExit(main())
