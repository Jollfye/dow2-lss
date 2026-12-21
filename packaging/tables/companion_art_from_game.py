"""Build the Last Stand art catalogue from owned attributes and archive indices."""
from __future__ import annotations

import argparse
from collections import defaultdict
import json
from pathlib import Path
import sys

sys.dont_write_bytecode = True
_PACKAGING_ROOT = Path(__file__).resolve().parents[1]
if str(_PACKAGING_ROOT) not in sys.path:
    sys.path.insert(0, str(_PACKAGING_ROOT))
from tables.companion_tables import BODY_SHA256, TABLE_PINS, render_build_table  # noqa: E402
from tables import retribution_attributes as attrib  # noqa: E402
from tables.last_stand_roster import TUNING_RECORD, level_wargear, read_roster  # noqa: E402
from tables.sga_index import read_index  # noqa: E402
from ui.codec import toolchain  # noqa: E402


STOCK_ARCHIVES = tuple(f"{number:03d}_data.sga" for number in range(6))


def read_art_paths(raw_path: Path) -> tuple[set[str], dict, tuple]:
    index = read_index(raw_path, "DATA")
    paths = {f"DATA:UI/{member.path[3:-4]}"
             for member in index.members(directory_prefix="ui/textures/", directory_suffix="/icon_wargear")
             if member.path.endswith(".dds")}
    return paths, index.fact(), index.identity


def derive_art(rb2: bytes, fieldnames: bytes, art_paths: set[str]) -> list[dict]:
    names, records = attrib.read_megabinary(rb2)
    by_blueprint = dict(zip(names, records))
    keys = attrib.read_fieldnames(fieldnames)

    def document(blueprint: str) -> attrib.RbfDocument:
        key = blueprint.replace("/", "\\").lower()
        toolchain.require(key in by_blueprint, "COMPANION_ART_BLUEPRINT", blueprint)
        offset, size = by_blueprint[key]
        return attrib.RbfDocument(rb2[offset:offset + size], keys, offset=offset)

    def icon(blueprint: str) -> str:
        record = document(blueprint)
        wargear = record.field(0, "wargear", attrib.TABLE).value
        ui = record.field(wargear, "ui", attrib.TABLE).value
        return record.text(record.field(ui, "icon_name", attrib.STRING).value)

    icons = defaultdict(set)
    for path in art_paths:
        folder, stem = path.rsplit("/", 1)
        icons[stem].add(folder)

    heroes = read_roster(document(TUNING_RECORD))["heroes"]
    folders_by_race = {}
    rows = []

    def add(page: int, list_index: int, group: int, slot: int, folder: str, stem: str) -> None:
        art = f"{folder}/{stem}"
        toolchain.require(f"{folder}/{stem.lower()}" in art_paths, "COMPANION_ART_TEXTURE_MISSING", art)
        rows.append({"ordinal": len(rows), "art": art, "art_len": len(art), "page": page,
                     "list": list_index, "group": group, "slot": slot})

    for page, hero in enumerate(heroes):
        entries = [(group, slot, icon(blueprint)) for group, level in enumerate(level_wargear(hero))
                   for slot, blueprint in enumerate(level)]
        folders = set.intersection(*(icons[stem.lower()] for _, _, stem in entries))
        toolchain.require(len(folders) == 1, "COMPANION_ART_HERO_FOLDER", f"page {page}: {sorted(folders)}")
        folder, = folders
        race = hero["blueprint"].lower().split("/")[2]
        toolchain.require(race not in folders_by_race or folders_by_race[race] == folder,
                          "COMPANION_ART_RACE_FOLDER", race)
        folders_by_race[race] = folder
        for group, slot, stem in entries:
            add(page, 0, group, slot, folder, stem)

    for page, hero in enumerate(heroes):
        for group, prestige in enumerate(hero["prestige"]):
            for slot, blueprint in enumerate(prestige["wargear"]):
                race = blueprint.lower().split("/")[3]
                toolchain.require(race in folders_by_race, "COMPANION_ART_PRESTIGE_RACE", race)
                add(page, 1, group, slot, folders_by_race[race], icon(blueprint))
    return rows


def build(rb2: Path, fieldnames: Path, archive_dir: Path, output: Path) -> dict:
    output = toolchain.preflight_output(output)
    game_archives = toolchain.checked_existing(archive_dir, "dir", "COMPANION_ART_ARCHIVE_DIR")
    rb2_pin = TABLE_PINS["megabinary"]
    fields_pin = TABLE_PINS["fieldnames"]
    megabinary, rb2_fact, rb2_id = toolchain.read_pinned(
        rb2, rb2_pin["bytes"], rb2_pin["sha256"], "COMPANION_ART_RB2", rb2_pin["bytes"])
    fields, fieldnames_fact, fieldnames_id = toolchain.read_pinned(
        fieldnames, fields_pin["bytes"], fields_pin["sha256"], "COMPANION_ART_FIELDNAMES", fields_pin["bytes"])
    art_paths = set()
    inputs = [(rb2_fact, rb2_id), (fieldnames_fact, fieldnames_id)]
    for name in STOCK_ARCHIVES:
        paths, fact, identity = read_art_paths(game_archives / name)
        art_paths.update(paths)
        inputs.append((fact, identity))

    raw = render_build_table(derive_art(megabinary, fields, art_paths))
    for fact, identity in inputs:
        path = toolchain.checked_existing(fact["path"], "file", "COMPANION_ART_INPUT")
        toolchain.require(toolchain.file_identity(path.lstat()) == identity, "COMPANION_ART_INPUT_CHANGED", str(path))

    output = toolchain.create_output(output)
    path = output / "wargear_ordinal_art_table.jsonl"
    toolchain.write_new(path, raw)
    toolchain.read_pinned(path, len(raw), toolchain.sha(raw), "COMPANION_ART_READBACK", len(raw))
    receipt = {"status": "OK", "art_table": {"bytes": len(raw), "sha256": toolchain.sha(raw),
                                              "body_sha256": BODY_SHA256},
               "inputs": [fact for fact, _ in inputs]}
    toolchain.write_new(output / "art_receipt.json", (json.dumps(receipt, indent=2) + "\n").encode("utf-8"))
    return receipt["art_table"]


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--rb2", type=Path, required=True)
    parser.add_argument("--fieldnames", type=Path, required=True)
    parser.add_argument("--archive-dir", type=Path, required=True)
    parser.add_argument("--output-dir", type=Path, required=True)
    args = parser.parse_args()
    try:
        fact = build(args.rb2, args.fieldnames, args.archive_dir, args.output_dir)
        print(json.dumps({"status": "OK", "art_table": fact, "output_dir": str(args.output_dir)}))
        return 0
    except (toolchain.Refusal, OSError, ValueError) as exc:
        reason = getattr(exc, "reason", "COMPANION_ART_REBUILD_FAILED")
        print(json.dumps({"status": "REFUSED", "reason": reason, "detail": getattr(exc, "detail", str(exc))}),
              file=sys.stderr)
        return 2


if __name__ == "__main__":
    raise SystemExit(main())
