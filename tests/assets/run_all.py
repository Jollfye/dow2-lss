#!/usr/bin/env python3
"""Run all local game-asset, SWF movie, and UI archive producer regressions end-to-end."""
from __future__ import annotations

import argparse
import hashlib
import json
import os
from pathlib import Path
import platform
import socket
import sys
import time
import uuid

sys.dont_write_bytecode = True
sys.path.insert(0, str(Path(__file__).resolve().parent))
import _common as common  # noqa: E402

ASSETS_DIR = Path(__file__).resolve().parent
OUT = common.OUT

_STAGE_DESCRIPTIONS: dict[str, tuple[str, str]] = {
    "test_art_producer.py": (
        "Wargear Art & Cell Table Generation",
        "Builds the companion art and equipment-slot cell lookup tables directly from game archives "
        "and attribute binaries, ensuring every hero item icon and UI slot mapping resolves cleanly "
        "and invalid inputs are rejected.\n\n"
        "**Technical terms:**\n"
        "1. `SGA` — Relic game archive format (`000_data.sga`..`005_data.sga`).\n"
        "2. `RB2` / `FLB` — Binary attribute database (`attribmegabinary.rb2`) and field name lookup table (`fieldnames.flb`).\n"
        "3. `JSONL` — Line-delimited JSON table consumed by native wargear resource generators.",
    ),
    "test_companion_art_generation.py": (
        "Companion Art C++ Resource Table Generation",
        "Generates compile-ready C++ lookup tables from extracted wargear art and cell mappings and "
        "verifies negative refusal controls against corrupted or incomplete table inputs.\n\n"
        "**Technical terms:**\n"
        "1. `cell` — Zero-based Last Stand hero equipment slot index in generated tables.\n"
        "2. `refusal control` — Negative test input expected to trigger a clean generator error rather than emitting bad code.",
    ),
    "test_matchmaking_movie.py": (
        "Last Stand Matchmaking Flash Movie Producer",
        "Patches the lobby matchmaking Scaleform Flash movie using game donors, ActionScript compilation, "
        "and FFDec export/import, plus verifies refusal checks for malformed movie inputs.\n\n"
        "**Technical terms:**\n"
        "1. `GFX` / `SWF` — Scaleform GFx Flash movie binary asset used by the Dawn of War II menu UI.\n"
        "2. `FFDec` — JPEXS Free Flash Decompiler CLI used to export and re-import compiled ActionScript.",
    ),
    "test_hero_movie.py": (
        "Hero Selection Flash Movie & Node Lifecycle Regression",
        "Produces the custom hero-selection panel Flash movie incorporating level dropdown assets and "
        "exercises the companion/host UI state machine through the Node ActionScript lifecycle fixture.\n\n"
        "**Technical terms:**\n"
        "1. `level donor` — Patched matchmaking movie supplying level-dropdown UI symbols.\n"
        "2. `lifecycle fixture` — Node-executed ActionScript harness (`hero_editor_lifecycle_fixture.js`) checking slot edits.",
    ),
    "test_party_movie.py": (
        "Party Panel Flash Movie Producer",
        "Produces the in-lobby party status Flash movie from the owned donor file so ally rank emblems, "
        "wargear tooltips, and AI companion slots render reliably in the lobby.\n\n"
        "**Technical terms:**\n"
        "1. `party panel` — Scaleform UI movie (`last_stand_party_panel.gfx`) displaying the 3-player squad strip.\n"
        "2. `donor` — Clean game UI `.gfx` asset supplied externally for reproducible patching.",
    ),
    "test_inventory_movie.py": (
        "Detached Inventory Flash Movie Producer",
        "Generates the detached hero wargear inventory movie with ActionScript compilation via FFDec/JDK "
        "and confirms invalid SWF tag injections are refused cleanly.\n\n"
        "**Technical terms:**\n"
        "1. `detached inventory` — Secondary UI movie (`last_stand_inventory.gfx`) driving companion gear previews.\n"
        "2. `SWF tag` — Binary Scaleform/Flash block record validated before movie finalization.",
    ),
    "test_ui_archive.py": (
        "Unified LSS.sga UI Archive Packing",
        "Packs the four freshly built UI Flash movies into a deployable `LSS.sga` archive using the game "
        "archiver tool and verifies the archive contains every required movie entry.\n\n"
        "**Technical terms:**\n"
        "1. `LSS.sga` — Shipped Last Stand UI archive mounted by Dawn of War II at launch.\n"
        "2. `Archiver` — Official game `Archive.exe` packager producing engine-readable `.sga` files.",
    ),
}


def _now_ms() -> int:
    return time.time_ns() // 1_000_000


def _write_allure_stage_result(
    allure_dir: Path,
    *,
    label: str,
    script_name: str,
    extra_args: list[str],
    start_ms: int,
    stop_ms: int,
    passed: bool,
    stdout_text: str,
    stderr_text: str,
    error_message: str = "",
) -> None:
    allure_dir.mkdir(parents=True, exist_ok=True)
    stop_safe = max(stop_ms, start_ms + 1)
    story_title, description = _STAGE_DESCRIPTIONS[script_name]
    full_name = f"tests/assets/run_all.py#{script_name}"
    history_id = hashlib.md5(full_name.encode("utf-8")).hexdigest()
    result_uuid = str(uuid.uuid4())
    attach_uuid = f"{uuid.uuid4()}-attachment.txt"
    combined_log = "\n".join(
        part for part in (stdout_text.strip(), stderr_text.strip()) if part
    ) or "(no console output)"
    (allure_dir / attach_uuid).write_text(combined_log + "\n", encoding="utf-8")

    payload = {
        "uuid": result_uuid,
        "historyId": history_id,
        "testCaseId": history_id,
        "fullName": full_name,
        "name": f"Asset pipeline: {story_title}",
        "description": description,
        "status": "passed" if passed else "failed",
        "statusDetails": {"message": error_message} if error_message else {},
        "stage": "finished",
        "start": start_ms,
        "stop": stop_safe,
        "labels": [
            {"name": "epic", "value": "Packaging, Assets & Quality Gates"},
            {"name": "feature", "value": "Asset & Movie Producers"},
            {"name": "story", "value": story_title},
            {"name": "layer", "value": "integration"},
            {"name": "language", "value": "python"},
            {"name": "owner", "value": "lss-assets"},
            {"name": "severity", "value": "normal"},
            {"name": "framework", "value": "python-assets"},
            {"name": "suite", "value": "tests.assets.run_all"},
            {"name": "package", "value": "tests.assets"},
            {"name": "host", "value": socket.gethostname()},
            {"name": "thread", "value": f"{os.getpid()}-MainThread"},
            {"name": "tag", "value": "python"},
            {"name": "tag", "value": "assets"},
            {"name": "tag", "value": f"os:{platform.system().lower()}"},
        ],
        "parameters": [
            {"name": "stage", "value": label, "mode": "hidden"},
            {"name": "script", "value": script_name},
            {"name": "cli_args_count", "value": str(len(extra_args)), "mode": "hidden"},
        ],
        "steps": [
            {
                "name": f"Execute asset producer script ({script_name})",
                "status": "passed" if passed else "failed",
                "statusDetails": {"message": error_message} if error_message else {},
                "stage": "finished",
                "start": start_ms,
                "stop": stop_safe,
                "steps": [
                    {
                        "name": "Process exited with zero status code",
                        "status": "passed" if passed else "failed",
                        "statusDetails": {"message": error_message} if error_message else {},
                        "stage": "finished",
                        "start": stop_safe,
                        "stop": stop_safe,
                    }
                ],
                "attachments": [
                    {
                        "name": f"{script_name} output",
                        "source": attach_uuid,
                        "type": "text/plain",
                    }
                ],
            }
        ],
    }
    (allure_dir / f"{result_uuid}-result.json").write_text(
        json.dumps(payload, ensure_ascii=False, indent=2) + "\n",
        encoding="utf-8",
    )


def _run_step(
    label: str,
    script_name: str,
    extra_args: list[str],
    allure_dir: Path | None = None,
) -> None:
    started = time.perf_counter()
    start_ms = _now_ms()
    print(f"[Assets] {label}...", flush=True)
    command = [sys.executable, "-B", str(ASSETS_DIR / script_name), *extra_args]
    result = common.run_subprocess(command, timeout=900)
    elapsed = time.perf_counter() - started
    stop_ms = _now_ms()
    if result.stdout:
        print(result.stdout.rstrip(), flush=True)
    if result.returncode != 0:
        if result.stderr:
            print(result.stderr.rstrip(), file=sys.stderr, flush=True)
        err_msg = f"{label} failed with exit code {result.returncode} ({elapsed:.2f}s)"
        if allure_dir is not None:
            _write_allure_stage_result(
                allure_dir,
                label=label,
                script_name=script_name,
                extra_args=extra_args,
                start_ms=start_ms,
                stop_ms=stop_ms,
                passed=False,
                stdout_text=result.stdout or "",
                stderr_text=result.stderr or "",
                error_message=err_msg,
            )
        raise RuntimeError(err_msg)
    if allure_dir is not None:
        _write_allure_stage_result(
            allure_dir,
            label=label,
            script_name=script_name,
            extra_args=extra_args,
            start_ms=start_ms,
            stop_ms=stop_ms,
            passed=True,
            stdout_text=result.stdout or "",
            stderr_text=result.stderr or "",
        )
    print(f"[Assets] PASS {label} ({elapsed:.2f}s)", flush=True)


def main(argv: list[str] | None = None) -> int:
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("--archives-dir", required=True, type=Path)
    ap.add_argument("--inputs-dir", required=True, type=Path)
    ap.add_argument("--roster", required=True, type=Path)
    ap.add_argument("--ffdec-dir", required=True, type=Path)
    ap.add_argument("--jdk-dir", required=True, type=Path)
    ap.add_argument("--archiver", type=Path, default=None)
    ap.add_argument("--hero-donor", type=Path, default=None)
    ap.add_argument("--level-donor", type=Path, default=None)
    ap.add_argument("--art", type=Path, default=None)
    ap.add_argument("--cell", type=Path, default=None)
    ap.add_argument("--run-id", default=uuid.uuid4().hex[:10])
    ap.add_argument("--keep-output", action="store_true")
    ap.add_argument(
        "--allure-results-dir",
        type=Path,
        default=Path(os.environ["LSS_ALLURE_RESULTS_DIR"]) if os.environ.get("LSS_ALLURE_RESULTS_DIR") else None,
    )
    args = ap.parse_args(argv)
    allure_dir = args.allure_results_dir.resolve() if args.allure_results_dir is not None else None

    run_id = common.validate_run_id(args.run_id)
    archives_dir = args.archives_dir.resolve(strict=True)
    inputs_dir = args.inputs_dir.resolve(strict=True)
    roster = args.roster.resolve(strict=True)
    ffdec_dir = args.ffdec_dir.resolve(strict=True)
    jdk_dir = args.jdk_dir.resolve(strict=True)
    archiver = args.archiver.resolve(strict=True) if args.archiver is not None else None
    hero_donor = (args.hero_donor or (inputs_dir / "last_stand_hero_selection_panel.gfx")).resolve(strict=True)

    prefixes = (
        f"art-regression-{run_id}-",
        f"final-match-{run_id}-",
        f"hero-{run_id}-",
        f"party-movie-{run_id}-",
        f"inventory-cli-{run_id}-",
        f"ui-archive-{run_id}-",
    )

    started_all = time.perf_counter()
    completed = 0
    try:
        # 1. Stock SGA + RB2/FLB -> companion art + cell tables
        _run_step(
            "1/7 art & cell table producer",
            "test_art_producer.py",
            [
                "--archive-dir", str(archives_dir),
                "--rb2", str(inputs_dir / "attribmegabinary.rb2"),
                "--fieldnames", str(inputs_dir / "fieldnames.flb"),
                "--heroes", str(inputs_dir / "heroes.scar"),
                "--run-id", run_id,
                "--keep-output",
            ],
            allure_dir,
        )
        completed += 1
        art_table = (args.art or (OUT / f"art-regression-{run_id}-positive" / "wargear_ordinal_art_table.jsonl")).resolve(strict=True)
        cell_table = (args.cell or (OUT / f"art-regression-{run_id}-cell" / "wargear_ordinal_cell_table.jsonl")).resolve(strict=True)

        # 2. CMake unified resource table generator + 3 refusal checks
        _run_step(
            "2/7 companion art resource generator",
            "test_companion_art_generation.py",
            ["--art", str(art_table), "--cell", str(cell_table)],
            allure_dir,
        )
        completed += 1

        # 3. Matchmaking movie producer (builds level donor consumed by hero movie)
        _run_step(
            "3/7 matchmaking movie producer",
            "test_matchmaking_movie.py",
            [
                "--donor", str(inputs_dir / "last_stand_matchmaking.gfx"),
                "--hero-donor", str(hero_donor),
                "--options-donor", str(inputs_dir / "options_form.gfx"),
                "--ffdec-dir", str(ffdec_dir),
                "--jdk-dir", str(jdk_dir),
                "--run-id", run_id,
                "--keep-output",
            ],
            allure_dir,
        )
        completed += 1
        matchmaking_movie = (OUT / f"final-match-{run_id}-good" / "last_stand_matchmaking.gfx").resolve(strict=True)
        level_donor = (args.level_donor or matchmaking_movie).resolve(strict=True)

        # 4. Hero selection movie producer + Node lifecycle fixture
        _run_step(
            "4/7 hero movie producer + lifecycle fixture",
            "test_hero_movie.py",
            [
                "--donor", str(hero_donor),
                "--level-donor", str(level_donor),
                "--roster", str(roster),
                "--ffdec-dir", str(ffdec_dir),
                "--jdk-dir", str(jdk_dir),
                "--run-id", run_id,
                "--keep-output",
            ],
            allure_dir,
        )
        completed += 1
        hero_movie = (OUT / f"hero-{run_id}-good" / "last_stand_hero_selection_panel.gfx").resolve(strict=True)

        # 5. Party panel movie producer
        _run_step(
            "5/7 party movie producer",
            "test_party_movie.py",
            [
                "--donor", str(inputs_dir / "last_stand_party_panel.gfx"),
                "--run-id", run_id,
                "--keep-output",
            ],
            allure_dir,
        )
        completed += 1
        party_movie = (OUT / f"party-movie-{run_id}-good" / "last_stand_party_panel.gfx").resolve(strict=True)

        # 6. Inventory movie producer
        _run_step(
            "6/7 inventory movie producer",
            "test_inventory_movie.py",
            [
                "--donor", str(inputs_dir / "last_stand_inventory.gfx"),
                "--ffdec-dir", str(ffdec_dir),
                "--jdk-dir", str(jdk_dir),
                "--run-id", run_id,
                "--keep-output",
            ],
            allure_dir,
        )
        completed += 1
        inventory_movie = (OUT / f"inventory-cli-{run_id}-good" / "last_stand_inventory.gfx").resolve(strict=True)

        # 7. UI archive producer packing the four freshly built movies
        if archiver is not None:
            _run_step(
                "7/7 LSS.sga UI archive producer",
                "test_ui_archive.py",
                [
                    "--hero", str(hero_movie),
                    "--matchmaking", str(matchmaking_movie),
                    "--party", str(party_movie),
                    "--inventory", str(inventory_movie),
                    "--archiver", str(archiver),
                    "--run-id", run_id,
                    "--keep-output",
                ],
                allure_dir,
            )
            completed += 1
        else:
            print("[Assets] SKIP 7/7 LSS.sga UI archive producer (--archiver not supplied)", flush=True)

        total_elapsed = time.perf_counter() - started_all
        total_expected = 7 if archiver is not None else 6
        print(f"Public asset tests: {completed}/{total_expected} passed in {total_elapsed:.2f}s", flush=True)
        return 0
    finally:
        if not args.keep_output:
            for prefix in prefixes:
                common.cleanup_out_prefix(prefix)


if __name__ == "__main__":
    try:
        raise SystemExit(main())
    except Exception as exc:
        print(f"Public asset tests FAIL: {exc}", file=sys.stderr)
        raise SystemExit(1)
