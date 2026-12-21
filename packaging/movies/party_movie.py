#!/usr/bin/env python3
"""Derive the supported PARTY movie from a caller-owned original GFX."""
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
from movies import lobby_base_stage as base_cli  # noqa: E402
from ui.codec import gfx_codec, toolchain  # noqa: E402
from ui.lobby import (  # noqa: E402
    lobby_base_layout,
    lobby_action_tails,
    party_panel_interactions,
    party_panel_transform,
)


PUBLIC = Path(os.path.abspath(__file__)).parents[2]


def main(argv=None) -> int:
    variants = {"lss": (party_panel_transform.STANDALONE, "callbacks"),
                "lssfs": (party_panel_transform.FINAL_STAND, "party")}
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--donor", required=True, type=Path, help="caller-owned original party panel GFX")
    parser.add_argument("--variant", choices=variants, default="lss", help="party panel profile")
    parser.add_argument("--output-dir", required=True, type=Path, help="new direct child of public/out")
    args = parser.parse_args(argv)
    profile, last_stage = variants[args.variant]
    output = None
    created = False
    try:
        toolchain.require(os.name == "nt", "WINDOWS_REQUIRED")
        output = toolchain.preflight_output(args.output_dir)
        size, digest = profile.pins["donor"]
        donor, donor_fact, donor_id = toolchain.read_pinned(args.donor, size, digest, "DONOR", size)
        sources = {"cli": Path(__file__), "base_cli": Path(base_cli.__file__),
                   "base_emitters": Path(lobby_base_layout.__file__), "codec": Path(gfx_codec.__file__),
                   "tail_safety": Path(lobby_action_tails.__file__), "party": Path(party_panel_transform.__file__),
                   "interaction": Path(party_panel_interactions.__file__), "toolchain": Path(toolchain.__file__),
                   "input_profile": PUBLIC / "packaging" / "game_input_profile.py",
                   "package": PUBLIC / "packaging" / "ui" / "__init__.py", "python": Path(sys.executable)}
        if profile.preserve_native:
            ui = PUBLIC / "packaging" / "ui" / "final_stand"
            sources.update(local_party=ui / "final_stand_local_party.py",
                           host_wargear=ui / "final_stand_party_wargear.py")
        facts = {name: base_cli.file_fact(path, "SOURCE_" + name) for name, path in sources.items()}
        try:
            movie, stages = party_panel_transform.derive(donor, profile)
        except (ValueError, KeyError, IndexError, struct.error, SystemExit) as exc:
            raise toolchain.Refusal("PARTY_TRANSFORM_REFUSED", str(exc)) from exc
        current, current_fact, current_id = toolchain.read_pinned(donor_fact["path"], size, digest,
                                                                 "DONOR_AFTER", size)
        toolchain.require(current == donor and current_fact == donor_fact and current_id == donor_id,
                          "DONOR_CHANGED_DURING_BUILD")
        for name, path in sources.items():
            toolchain.require(base_cli.file_fact(path, "SOURCE_AFTER_" + name) == facts[name],
                              "SOURCE_CHANGED_DURING_BUILD", name)
        output = toolchain.create_output(output)
        created = True
        movie_path = output / "last_stand_party_panel.gfx"
        toolchain.write_new(movie_path, movie)
        result_size, result_hash = profile.pins[last_stage]
        written, result, _ = toolchain.read_pinned(movie_path, result_size, result_hash, "WRITTEN_MOVIE", result_size)
        toolchain.require(written == movie, "WRITTEN_MOVIE_BYTES_MISMATCH")
        receipt = {"schema": "lss-party-movie-v1",
                   "status": "PASS_SCOPED", "variant": args.variant, "donor": donor_fact,
                   "source_files": {name: fact for name, (fact, _) in facts.items()}, "stages": stages,
                   "movie": result, "scope": {"input_extraction_origin": "caller_supplied_unobserved",
                                                "ffdec_used": False, "game_launched": False,
                                                "installed": False, "ui_archive_built": False}}
        toolchain.write_new(output / "party_movie_receipt.json",
                            (json.dumps(receipt, indent=2) + "\n").encode("utf-8"))
        print(json.dumps({"status": receipt["status"], "movie": result,
                          "receipt": str(output / "party_movie_receipt.json")}))
        return 0
    except (toolchain.Refusal, base_cli.Refusal, OSError, ValueError, struct.error) as exc:
        reason = exc.reason if isinstance(exc, toolchain.Refusal) else "UNEXPECTED_ERROR"
        detail = exc.detail if isinstance(exc, toolchain.Refusal) else str(exc)
        failure = {"schema": "lss-party-movie-v1",
                   "status": "REFUSED", "reason": reason,
                   "detail": detail, "output_created": created}
        if created and output is not None:
            try:
                toolchain.write_new(output / "party_movie_failure.json",
                                    (json.dumps(failure, indent=2) + "\n").encode("utf-8"))
            except (toolchain.Refusal, OSError):
                pass
        print(json.dumps(failure), file=sys.stderr)
        return 2


if __name__ == "__main__":
    raise SystemExit(main())
