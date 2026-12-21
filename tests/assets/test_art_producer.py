#!/usr/bin/env python3
"""Exercise the public game-derived art and cell CLI chain with fresh scratch.

Invokes `packaging/tables/companion_art_from_game.py` directly on the
caller-supplied `attribmegabinary.rb2`, `fieldnames.flb`, and owned stock
archives (`000_data.sga`..`005_data.sga`), checks all positive identities and
negative refusal controls, and chains its output into `cell_table.py`.
"""
from __future__ import annotations

import argparse
import hashlib
import json
import os
from pathlib import Path
import stat
import subprocess
import sys
import uuid

sys.dont_write_bytecode = True
sys.path.insert(0, str(Path(__file__).resolve().parent))
import _common as common  # noqa: E402

PUBLIC = common.PUBLIC
OUT = common.OUT
PRODUCER = PUBLIC / "packaging" / "tables" / "companion_art_from_game.py"
CELL_PRODUCER = PUBLIC / "packaging" / "tables" / "cell_table.py"
DEFAULT_READER = PUBLIC / "src" / "adapters" / "dow2" / "ui" / "lobby" / "party" / "companion_loadout_display.cpp"
PINS = json.loads((PUBLIC / "packaging" / "config" / "companion_table_pins.json").read_text(encoding="utf-8"))
PACKAGING_DEPS = [
    PRODUCER,
    PUBLIC / "packaging" / "tables" / "companion_tables.py",
    PUBLIC / "packaging" / "config" / "companion_table_pins.json",
    PUBLIC / "packaging" / "tables" / "last_stand_roster.py",
    PUBLIC / "packaging" / "tables" / "retribution_attributes.py",
    PUBLIC / "packaging" / "tables" / "sga_index.py",
    PUBLIC / "packaging" / "ui" / "codec" / "toolchain.py",
    CELL_PRODUCER,
    PUBLIC / "packaging" / "tables" / "cell_reader_bounds.py",
]
RB2_PIN = (PINS["megabinary"]["bytes"], PINS["megabinary"]["sha256"])
FIELDNAMES_PIN = (PINS["fieldnames"]["bytes"], PINS["fieldnames"]["sha256"])
GAME_ART_PIN = (PINS["game_art"]["bytes"], PINS["game_art"]["sha256"])
BODY_SHA = PINS["art_rows_sha256"]
GAME_CELL_PIN = (PINS["game_cell"]["bytes"], PINS["game_cell"]["sha256"])
STOCK_ARCHIVES = tuple(f"{number:03d}_data.sga" for number in range(6))
REPARSE = getattr(stat, "FILE_ATTRIBUTE_REPARSE_POINT", 0x400)


def snapshot(paths: list[Path]) -> dict[str, tuple[int, str]]:
    return {str(path): common.identity(path) for path in paths}


def remove_owned(directory: Path, expected: dict[str, tuple[int, str]]) -> None:
    """Remove exactly the checked files in one direct child of `public/out`; never recurse."""
    common.safe_directory(PUBLIC)
    common.safe_directory(OUT)
    common.safe_directory(directory)
    common.require(OUT.resolve(strict=True).parent == PUBLIC.resolve(strict=True), "out left public")
    common.require(directory.resolve(strict=True).parent == OUT.resolve(strict=True), "scratch left out")
    common.require(
        {item.name for item in directory.iterdir()} == set(expected),
        f"unexpected scratch contents in {directory}: {[i.name for i in directory.iterdir()]}",
    )
    files = [directory / name for name in sorted(expected)]
    for path in files:
        info = path.lstat()
        common.require(
            stat.S_ISREG(info.st_mode)
            and info.st_nlink == 1
            and not stat.S_ISLNK(info.st_mode)
            and not (getattr(info, "st_file_attributes", 0) & REPARSE),
            f"scratch file is not a plain single-link file: {path}",
        )
        common.require(path.resolve(strict=True).parent == directory.resolve(strict=True), "scratch file escaped")
        common.require(common.identity(path) == expected[path.name], f"scratch file changed: {path}")
    for path in files:
        path.unlink()
    directory.rmdir()


def art_command(rb2: Path, fieldnames: Path, archive_dir: Path, output: Path) -> list[str]:
    return [
        sys.executable, "-B", str(PRODUCER), "--rb2", str(rb2), "--fieldnames", str(fieldnames),
        "--archive-dir", str(archive_dir), "--output-dir", str(output),
    ]


def verify_positive_art(
    result: subprocess.CompletedProcess, directory: Path, rb2: Path, fieldnames: Path, archive_dir: Path
) -> dict[str, tuple[int, str]]:
    common.require(result.returncode == 0, f"positive art exit {result.returncode}: {result.stderr}")
    art = directory / "wargear_ordinal_art_table.jsonl"
    receipt_file = directory / "art_receipt.json"
    common.require(common.identity(art) == GAME_ART_PIN, f"game_art identity differs: {common.identity(art)} != {GAME_ART_PIN}")
    raw = art.read_bytes()
    common.require(not raw.startswith(b"\xef\xbb\xbf") and raw.endswith(b"\n"), "JSONL BOM or final LF")
    header_raw, body = raw.split(b"\n", 1)
    header = json.loads(header_raw)
    rows = [json.loads(line) for line in body.splitlines()]
    common.require(hashlib.sha256(body).hexdigest().upper() == BODY_SHA == header["table_sha256"], "art body hash")
    common.require(header["table_bytes"] == len(body), "art body byte count")
    common.require([row["ordinal"] for row in rows] == list(range(272)), "art ordinal density")
    counts = header["counts"]
    common.require(
        (counts["entries"], counts["min_ordinal"], counts["max_ordinal"],
         counts["art_alias_groups"], counts["art_alias_ordinals"]) == (272, 0, 271, 3, 26),
        f"unexpected art counts: {counts}",
    )
    expected_fields = {"ordinal", "art", "art_len", "page", "list", "group", "slot"}
    common.require(all(set(row) == expected_fields and row["art_len"] == len(row["art"]) for row in rows),
                   "art row schema mismatch")
    receipt = json.loads(receipt_file.read_text(encoding="utf-8"))
    common.require(receipt.get("status") == "OK", f"unexpected art receipt status: {receipt}")
    common.require(
        receipt["art_table"] == {"bytes": GAME_ART_PIN[0], "sha256": GAME_ART_PIN[1], "body_sha256": BODY_SHA},
        "art_receipt table identity mismatch",
    )
    input_paths = {item["path"] for item in receipt["inputs"]}
    common.require(
        str(rb2.resolve(strict=True)) in input_paths
        and str(fieldnames.resolve(strict=True)) in input_paths
        and all(str((archive_dir / name).resolve(strict=True)) in input_paths for name in STOCK_ARCHIVES),
        "art_receipt missing expected inputs",
    )
    common.require({item.name for item in directory.iterdir()} == {art.name, receipt_file.name}, "art output file set")
    return {art.name: common.identity(art), receipt_file.name: common.identity(receipt_file)}


def verify_refusal(result: subprocess.CompletedProcess, output: Path, reason: str) -> None:
    common.assert_refusal(result, reason, exact=True)
    common.require(not os.path.lexists(output), f"refusal created output: {output}")


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--archive-dir", required=True, type=Path)
    parser.add_argument("--reader", type=Path, default=DEFAULT_READER)
    parser.add_argument("--rb2", required=True, type=Path)
    parser.add_argument("--fieldnames", required=True, type=Path)
    parser.add_argument("--heroes", required=True, type=Path)
    parser.add_argument("--run-id", default=uuid.uuid4().hex[:10])
    parser.add_argument("--keep-output", action="store_true")
    args = parser.parse_args(argv)
    token = common.validate_run_id(args.run_id)

    archive_dir = args.archive_dir.resolve(strict=True)
    common.safe_directory(archive_dir)
    reader = args.reader.resolve(strict=True)
    rb2 = args.rb2.resolve(strict=True)
    fieldnames = args.fieldnames.resolve(strict=True)
    heroes = args.heroes.resolve(strict=True)
    archive_files = [archive_dir / name for name in STOCK_ARCHIVES]
    for arc in archive_files:
        common.require(arc.is_file(), f"missing stock archive: {arc}")

    tracked = list(dict.fromkeys([*PACKAGING_DEPS, reader, rb2, fieldnames, heroes, Path(__file__).resolve()]))
    before_small = snapshot(tracked)
    before_archives = {str(p): common.stat_identity(p) for p in archive_files}
    common.require(before_small[str(rb2)] == RB2_PIN, f"rb2 pin mismatch: {before_small[str(rb2)]}")
    common.require(before_small[str(fieldnames)] == FIELDNAMES_PIN, f"fieldnames pin mismatch: {before_small[str(fieldnames)]}")

    common.ensure_out()
    stem = f"art-regression-{token}"
    controls = OUT / f"{stem}-inputs"
    bad_archives = OUT / f"{stem}-badarc"
    empty_archives = OUT / f"{stem}-emptyarc"
    names = ("positive", "bad-rb2", "bad-fieldnames", "missing-archive", "bad-archive", "existing", "cell")
    outputs = {name: OUT / f"{stem}-{name}" for name in names}
    common.require(not any(os.path.lexists(p) for p in (controls, bad_archives, empty_archives, *outputs.values())),
                   "scratch path collision")

    controls.mkdir()
    bad_archives.mkdir()
    empty_archives.mkdir()
    print(f"Scratch: {controls}")

    bad_rb2 = controls / "bad.rb2"
    bad_fieldnames = controls / "bad.flb"
    bad_sga = bad_archives / "000_data.sga"
    bad_rb2.write_bytes(b"bad-rb2\n")
    bad_fieldnames.write_bytes(b"bad-fieldnames\n")
    bad_sga.write_bytes(b"not-an-sga-archive" * 16)
    control_pins = {p.name: common.identity(p) for p in (bad_rb2, bad_fieldnames)}
    bad_sga_pin = {"000_data.sga": common.identity(bad_sga)}

    outputs["existing"].mkdir()
    sentinel = outputs["existing"] / "keep.txt"
    sentinel.write_bytes(b"existing output must remain unchanged\n")
    existing_pin = {sentinel.name: common.identity(sentinel)}

    failures: list[str] = []
    positive_files: dict[str, tuple[int, str]] | None = None
    cell_files: dict[str, tuple[int, str]] | None = None

    def execute(name: str, cmd: list[str], evaluate) -> None:
        try:
            common.require(snapshot(tracked) == before_small, f"{name}: inputs changed before case")
            common.require({str(p): common.stat_identity(p) for p in archive_files} == before_archives,
                           f"{name}: archives changed before case")
            result = common.run_subprocess(cmd, timeout=120)
            evaluate(result)
            common.require(snapshot(tracked) == before_small, f"{name}: inputs changed during case")
            common.require({str(p): common.stat_identity(p) for p in archive_files} == before_archives,
                           f"{name}: archives changed during case")
            common.require({p.name: common.identity(p) for p in (bad_rb2, bad_fieldnames)} == control_pins,
                           f"{name}: controls changed")
            print(f"PASS {name}")
        except Exception as exc:
            failures.append(f"{name}: {exc}")
            print(f"FAIL {name}: {exc}", file=sys.stderr)

    def positive(result: subprocess.CompletedProcess) -> None:
        nonlocal positive_files
        positive_files = verify_positive_art(result, outputs["positive"], rb2, fieldnames, archive_dir)

    execute("positive", art_command(rb2, fieldnames, archive_dir, outputs["positive"]), positive)

    refusal_cases = [
        ("bad-rb2", bad_rb2, fieldnames, archive_dir, "COMPANION_ART_RB2_IDENTITY_MISMATCH"),
        ("bad-fieldnames", rb2, bad_fieldnames, archive_dir, "COMPANION_ART_FIELDNAMES_IDENTITY_MISMATCH"),
        ("missing-archive", rb2, fieldnames, empty_archives, "SGA_ARCHIVE_UNREADABLE"),
        ("bad-archive", rb2, fieldnames, bad_archives, "SGA_FORMAT"),
    ]
    for name, c_rb2, c_flb, c_arc, reason in refusal_cases:
        execute(name, art_command(c_rb2, c_flb, c_arc, outputs[name]),
                lambda result, out=outputs[name], expected=reason: verify_refusal(result, out, expected))

    def existing(result: subprocess.CompletedProcess) -> None:
        common.require(result.returncode == 2, f"existing output should be refused: {result.returncode}")
        response = json.loads(result.stderr)
        common.require(response.get("reason") == "OUTPUT_ALREADY_EXISTS", f"wrong existing refusal: {response}")
        common.require(common.identity(sentinel) == existing_pin[sentinel.name], "existing sentinel mutated")

    execute("existing", art_command(rb2, fieldnames, archive_dir, outputs["existing"]), existing)

    if positive_files is not None:
        art = outputs["positive"] / "wargear_ordinal_art_table.jsonl"
        cell_cmd = [
            sys.executable, "-B", str(CELL_PRODUCER), "--art", str(art),
            "--rb2", str(rb2), "--fieldnames", str(fieldnames),
            "--heroes", str(heroes), "--reader", str(reader),
            "--output-dir", str(outputs["cell"]),
        ]

        def cell(result: subprocess.CompletedProcess) -> None:
            nonlocal cell_files
            common.require(result.returncode == 0, f"cell exit {result.returncode}: {result.stderr}")
            table = outputs["cell"] / "wargear_ordinal_cell_table.jsonl"
            receipt_file = outputs["cell"] / "cell_receipt.json"
            common.require(common.identity(table) == GAME_CELL_PIN,
                           f"generated-art cell identity differs: {common.identity(table)}")
            cell_header, cell_body = table.read_bytes().split(b"\n", 1)
            header = json.loads(cell_header)
            rows = [json.loads(line) for line in cell_body.splitlines()]
            common.require(
                header["table_bytes"] == len(cell_body)
                and header["table_sha256"] == hashlib.sha256(cell_body).hexdigest().upper(),
                "cell body identity",
            )
            common.require(
                [row["ordinal"] for row in rows] == list(range(272))
                and sum(row["slot"] is not None for row in rows) == 272
                and sum(row["refusal"] == "category_ambiguous" for row in rows) == 0,
                "cell census",
            )
            receipt = json.loads(receipt_file.read_text(encoding="utf-8"))
            common.require(
                receipt.get("status") == "OK"
                and receipt.get("reader_verification") == "source_bounds"
                and receipt["inputs"]["art"]["path"] == str(art.resolve(strict=True))
                and receipt["inputs"]["art"]["sha256"] == GAME_ART_PIN[1]
                and receipt["cell_table"]["reader_bounds"]["source"] == str(reader),
                "cell receipt mismatch",
            )
            common.require({item.name for item in outputs["cell"].iterdir()} == {table.name, receipt_file.name},
                           "cell output file set")
            cell_files = {table.name: common.identity(table), receipt_file.name: common.identity(receipt_file)}

        execute("public-cell-chain", cell_cmd, cell)

    if failures:
        print(f"Scratch retained after failure: {controls}; {outputs}", file=sys.stderr)
        return 1
    common.require(positive_files is not None, "positive art output missing")
    common.require(cell_files is not None, "cell chain output missing")
    assert positive_files is not None and cell_files is not None
    remove_owned(outputs["existing"], existing_pin)
    remove_owned(bad_archives, bad_sga_pin)
    remove_owned(empty_archives, {})
    remove_owned(controls, control_pins)
    if not args.keep_output:
        remove_owned(outputs["cell"], cell_files)
        remove_owned(outputs["positive"], positive_files)
    print("PASS all cases; original inputs and sources unchanged after every case")
    return 0


if __name__ == "__main__":
    try:
        raise SystemExit(main())
    except (AssertionError, OSError, ValueError, KeyError) as exc:
        print(f"FAIL setup or cleanup: {exc}", file=sys.stderr)
        raise SystemExit(1)
