#!/usr/bin/env python3
"""Build the Last Stand lobby's wargear cell table from owned game data."""
from __future__ import annotations

import argparse
import hashlib
import json
import os
import re
import stat
import struct
import sys
from pathlib import Path

sys.dont_write_bytecode = True
_PACKAGING_ROOT = Path(__file__).resolve().parents[1]
if str(_PACKAGING_ROOT) not in sys.path:
    sys.path.insert(0, str(_PACKAGING_ROOT))
from tables import cell_reader_bounds  # noqa: E402 - do not write bytecode beside public source
from tables.companion_tables import TABLE_PINS, canon, canonical_body  # noqa: E402
from game_input_profile import HEROES as HEROES_INPUT  # noqa: E402
from tables.last_stand_roster import TUNING_RECORD, level_wargear, read_roster  # noqa: E402
from tables import retribution_attributes as attrib  # noqa: E402
from ui.codec import toolchain  # noqa: E402

PUBLIC = Path(__file__).resolve().parents[2]
RB2_BYTES = TABLE_PINS["megabinary"]["bytes"]
RB2_SHA256 = TABLE_PINS["megabinary"]["sha256"]
FIELDNAMES_BYTES = TABLE_PINS["fieldnames"]["bytes"]
FIELDNAMES_SHA256 = TABLE_PINS["fieldnames"]["sha256"]
HEROES_BYTES, HEROES_SHA256 = HEROES_INPUT.pin


CELLS = 7


ACCESSORY_CELLS = [0, 1, 2]


CELL_OF_SLOT = {"armor": 3, "commander_accessories": 4, "weapon": 5, "offhand": 6}


SLOT_NAMES = ["accessories", "armor", "commander_accessories", "weapon", "offhand"]


CATEGORY_TO_SLOT = {"accessory": "accessories", "armour": "armor",
                    "commander_accessory": "commander_accessories", "weapon": "weapon"}


HERODATA_TO_SLOT = {"accessories": "accessories", "armor": "armor",
                    "commander accessories": "commander_accessories", "weapon": "weapon"}


EXPECT_LIMITS = {"accessories": 3, "armor": 1, "commander accessories": 1, "weapon": 1}


REFUSAL_AMBIGUOUS = "category_ambiguous"


REFUSAL_UNKNOWN = "category_unknown"


HEADER_EV = "wargear_ordinal_cell_table"


HEADER_FORMAT = 1


HERO_RE = re.compile(r'name\s*=\s*"([^"]+)"\s*,\s*sbp\s*=\s*"([^"]+)"')


GROUP_RE = re.compile(r'wargearType\s*=\s*"([^"]+)"')


LIMIT_RE = re.compile(r'limit\s*=\s*(\d+)')


ENTRY_RE = re.compile(r'\{\s*blueprint\s*=\s*"([^"]+)"\s*,\s*(?:pair\s*=\s*"([^"]+)"\s*(?:,\s*)?)?\}')


class Refusal(Exception):
    """A named refusal.  The name is the deliverable; the detail is for the reader."""

    def __init__(self, name: str, detail: str = ""):
        super().__init__(f"{name}: {detail}" if detail else name)
        self.name = name
        self.detail = detail


def refuse(name: str, detail: str = "") -> None:
    raise Refusal(name, detail)


def sha256_bytes(data: bytes) -> str:
    return hashlib.sha256(data).hexdigest().upper()


def scar_unescape(s: str) -> str:
    """Convert a SCAR string's doubled path separators to attribute paths."""
    return s.replace("\\\\", "\\")


def parse_heroes(text: str) -> list:
    """The mission's `heroData`, per hero: `{name, sbp, groups:[{type, limit, items, offhand}]}`.

    The file is a SCAR table literal and this parser reads exactly its measured shape; anything it does
    not recognise is a NAMED refusal rather than a partial table (`heroes_shape_unexpected`)."""
    heads = list(HERO_RE.finditer(text))
    if not heads:
        refuse("heroes_shape_unexpected", "no `name`/`sbp` hero blocks found")
    heroes = []
    for i, m in enumerate(heads):
        end = heads[i + 1].start() if i + 1 < len(heads) else len(text)
        block = text[m.start():end]
        groups = []
        gmarks = list(GROUP_RE.finditer(block))
        for j, g in enumerate(gmarks):
            gend = gmarks[j + 1].start() if j + 1 < len(gmarks) else len(block)
            gtext = block[g.start():gend]
            lm = LIMIT_RE.search(gtext)
            if not lm:
                refuse("heroes_shape_unexpected", f"{m.group(2)}: `wargearType` with no `limit`")
            # Match the offhand table declaration: the same word is also a `pair` value,
            # so a substring search would cut the main list at the first paired weapon.
            off = re.search(r'offhandList\s*=\s*\{', gtext)
            off_at = off.start() if off else -1
            main_text = gtext if off_at < 0 else gtext[:off_at]
            off_text = "" if off_at < 0 else gtext[off_at:]
            items = [{"path": scar_unescape(e.group(1)), "pair": e.group(2)}
                     for e in ENTRY_RE.finditer(main_text)]
            offhand = [scar_unescape(e.group(1)) for e in ENTRY_RE.finditer(off_text)]
            if not items:
                refuse("heroes_shape_unexpected", f"{m.group(2)}: group {g.group(1)!r} carries no items")
            groups.append({"type": g.group(1), "limit": int(lm.group(1)), "items": items,
                           "offhand": offhand})
        if not groups:
            refuse("heroes_shape_unexpected", f"{m.group(2)}: no `wargear` groups")
        heroes.append({"name": m.group(1), "sbp": scar_unescape(m.group(2)), "groups": groups})
    return heroes


def parse_megabinary(data: bytes) -> tuple:
    try:
        return attrib.read_megabinary(data)
    except attrib.FormatError as exc:
        refuse(exc.section, str(exc))


def load_fieldnames(raw: bytes) -> list:
    """Parse the caller-supplied, already pinned FLB pointer/string layout."""
    try:
        return attrib.read_fieldnames(raw)
    except attrib.FormatError as exc:
        refuse("fieldnames_framing", str(exc))


def authored_weapon_fields(data: bytes, off: int, size: int, keys: list) -> dict:
    """Read the weapon's authored cell, exclusivity and squad overrides."""
    try:
        doc = attrib.RbfDocument(data[off:off + size], keys, offset=off)
        table = doc.field(0, "wargear", attrib.TABLE).value
        slot = doc.field(table, "slot", attrib.INTEGER)
        exclusive = doc.field(table, "exclusive", attrib.BOOLEAN)
        multi = doc.field(table, "multi_squads", attrib.TABLE)
        multi_squads_count = len(doc.fields(multi.value))
    except attrib.FormatError as exc:
        refuse("weapon_rbf_" + exc.section, str(exc))
    return {"slot": slot.value, "exclusive": exclusive.value == 1,
            "multi_squads_count": multi_squads_count}


def derive(art_rows: list, heroes: list, data: bytes, fieldnames: list) -> tuple[list, dict]:
    """Resolve authored wargear placements in catalogue order."""
    names, recs = parse_megabinary(data)
    by_name = {name: i for i, name in enumerate(names)}
    if TUNING_RECORD not in by_name:
        refuse("hero_roster_missing", TUNING_RECORD)
    offset, size = recs[by_name[TUNING_RECORD]]
    roster = read_roster(attrib.RbfDocument(data[offset:offset + size], fieldnames, offset=offset))
    hero_paths = [hero["blueprint"].replace("/", "\\").lower() for hero in roster["heroes"]]
    groups_by_page = [level_wargear(hero) for hero in roster["heroes"]]
    prestige_by_page = [[group["wargear"] for group in hero["prestige"]]
                        for hero in roster["heroes"]]

    by_sbp = {h["sbp"]: h for h in heroes}
    limits = {}
    for h in heroes:
        for g in h["groups"]:
            limits.setdefault(g["type"], set()).add(g["limit"])
    for gtype, want in EXPECT_LIMITS.items():
        if limits.get(gtype) != {want}:
            refuse("limit_shape_unexpected",
                   f"heroData's `{gtype}` limit reads {sorted(limits.get(gtype, []))}, not [{want}] - "
                   f"the engine's own cell map rests on it")
    for gtype in limits:
        if gtype not in EXPECT_LIMITS:
            refuse("limit_shape_unexpected", f"heroData carries an unmeasured wargearType {gtype!r}")

    rows = []
    weapon_attempts = 0
    weapon_gaps = []
    for entry in art_rows:
        ordinal, art, page = entry["ordinal"], entry["art"], entry["page"]
        if not 0 <= page < len(hero_paths):
            refuse("hero_page_unknown", f"ordinal {ordinal}: page {page}")
        sbp = hero_paths[page]
        group, slot_index = entry["group"], entry["slot"]
        if entry["list"] not in (0, 1):
            refuse("wargear_list_unknown", f"ordinal {ordinal}: list {entry['list']}")
        groups = (groups_by_page if entry["list"] == 0 else prestige_by_page)[page]
        if not 0 <= group < len(groups) or not 0 <= slot_index < len(groups[group]):
            refuse("wargear_position_unknown", f"ordinal {ordinal}: group {group}, slot {slot_index}")
        bp_name = groups[group][slot_index].replace("/", "\\").lower()
        rec = by_name.get(bp_name)
        herodata = None
        pair = None
        slot = None
        refusal = None
        if rec is None:
            refusal = REFUSAL_UNKNOWN
        else:
            off, size = recs[rec]
            document = attrib.RbfDocument(data[off:off + size], fieldnames, offset=off)
            gear = document.field(0, "wargear", attrib.TABLE).value
            category = document.text(document.field(gear, "type", attrib.STRING).value)
            ui = document.field(gear, "ui", attrib.TABLE).value
            icon = document.text(document.field(ui, "icon_name", attrib.STRING).value)
            if icon != art.rsplit("/", 1)[-1]:
                refuse("wargear_icon_mismatch", f"ordinal {ordinal}: {bp_name}")
            if category not in CATEGORY_TO_SLOT:
                refusal = REFUSAL_UNKNOWN
            else:
                h = by_sbp.get(sbp)
                if h is None:
                    refuse("hero_block_missing", f"page {page}: no heroData block for {sbp}")
                for g in h["groups"]:
                    item = next((it for it in g["items"] if it["path"] == bp_name), None)
                    if item is not None:
                        herodata = g["type"]
                        pair = int(item.get("pair") == "offhandList")
                        break
                    if bp_name and bp_name in g["offhand"]:
                        herodata = g["type"]
                        slot = "offhand"
                        break
                if herodata is not None and slot is None:
                    mapped = HERODATA_TO_SLOT[herodata]
                    if mapped != CATEGORY_TO_SLOT[category]:
                        refuse("herodata_category_disagrees", f"ordinal {ordinal}: {category}, {herodata}")
                    slot = mapped
                if slot is None:
                    slot = CATEGORY_TO_SLOT[category]
                    if slot == "weapon" and pair is None:
                        pair = 0
                if category == "weapon":
                    weapon_attempts += 1
                    gap = None
                    try:
                        authored = authored_weapon_fields(data, *recs[rec], fieldnames)
                        if authored["slot"] not in (1, 2):
                            gap = "authored_slot_unsupported"
                        elif authored["multi_squads_count"]:
                            gap = "authored_multi_squads_nonempty"
                        else:
                            slot = "weapon" if authored["slot"] == 1 else "offhand"
                            pair = int(not authored["exclusive"])
                    except Refusal as exc:
                        gap = str(exc)
                    if gap is not None:
                        weapon_gaps.append({"ordinal": ordinal, "gap": gap})
        rows.append({
            "ordinal": ordinal,
            "art": art,
            "page": page,
            "slot": slot,
            "pair": pair,
            "refusal": refusal,
        })
    return rows, {"attempted": weapon_attempts, "gaps": weapon_gaps}


def header_for(rows: list, art_header: dict, body: bytes) -> dict:
    placed = sum(1 for r in rows if r["slot"])
    return {
        "counts": {
            "category_ambiguous": sum(r["refusal"] == REFUSAL_AMBIGUOUS for r in rows),
            "category_unknown": sum(r["refusal"] == REFUSAL_UNKNOWN for r in rows),
            "cells": CELLS,
            "entries": len(rows),
            "max_ordinal": rows[-1]["ordinal"],
            "min_ordinal": rows[0]["ordinal"],
            "placed": placed,
            "unplaced": len(rows) - placed,
        },
        "ev": HEADER_EV,
        "format": HEADER_FORMAT,
        "kind": "derived",
        "slot_vocabulary": SLOT_NAMES,
        "slot_cells": {"accessories": ACCESSORY_CELLS,
                       **{slot: [cell] for slot, cell in CELL_OF_SLOT.items()}},
        "source_art_table": {"sha256": art_header["table_sha256"]},
        "table_bytes": len(body),
        "table_sha256": sha256_bytes(body),
    }


def verify_table(header: dict, rows: list, art_header: dict, art_rows: list,
                 body_len: int = -1) -> list:
    problems = []

    def bad(name, detail):
        problems.append(f"{name}: {detail}")

    if header.get("ev") != HEADER_EV:
        bad("table_malformed", f"ev={header.get('ev')!r}")
        return problems
    if header.get("kind") != "derived":
        bad("header_authority_missing", f"kind={header.get('kind')!r}")
    if header.get("format") != HEADER_FORMAT:
        bad("table_unsupported", f"format={header.get('format')!r}")
    if body_len >= 0 and header.get("table_bytes") != body_len:
        bad("table_size_mismatch", f"declared {header.get('table_bytes')}, body {body_len}")
    if header.get("source_art_table", {}).get("sha256") != art_header.get("table_sha256"):
        bad("art_table_hash_mismatch", "the header pins a different art table than the one on disk")
    counts = header.get("counts", {})
    if counts.get("entries") != len(rows):
        bad("counts_mismatch", f"entries={counts.get('entries')} rows={len(rows)}")
    if counts.get("min_ordinal") != rows[0]["ordinal"] or counts.get("max_ordinal") != rows[-1]["ordinal"]:
        bad("counts_mismatch", "min/max ordinal disagree with the rows")
    ordinals = [r["ordinal"] for r in rows]
    if len(set(ordinals)) != len(ordinals):
        bad("duplicate_ordinal", "an ordinal appears twice")
    if ordinals != list(range(ordinals[0], ordinals[0] + len(ordinals))):
        bad("ordinals_not_dense", "the ordinal space has a hole")
    art_ord = {r["ordinal"]: r for r in art_rows}
    if set(art_ord) != set(ordinals):
        bad("entry_disagrees_with_art_table", "the ordinal spaces differ")
    for r in rows:
        a = art_ord.get(r["ordinal"])
        if a is None:
            continue
        if r["art"] != a["art"] or r["page"] != a["page"]:
            bad("entry_disagrees_with_art_table",
                f"ordinal {r['ordinal']}: art/page differ from the art table")
        if r["slot"] is not None and r["slot"] not in SLOT_NAMES:
            bad("slot_vocabulary_unknown", f"ordinal {r['ordinal']}: slot={r['slot']!r}")
        if (r["slot"] is None) == (r["refusal"] is None):
            # an entry either carries a slot or a NAMED refusal - never neither (that would be a silent
            # hole) and never both (that would be a refusal something could still draw from)
            bad("refusal_without_category",
                f"ordinal {r['ordinal']}: slot={r['slot']!r} refusal={r['refusal']!r}")
        if r["refusal"] is not None and r["refusal"] not in (REFUSAL_AMBIGUOUS, REFUSAL_UNKNOWN):
            bad("refusal_without_category", f"ordinal {r['ordinal']}: refusal={r['refusal']!r}")
        if r["slot"] in ("weapon", "offhand") and r["pair"] is not None and r["pair"] not in (0, 1):
            bad("cell_map_disagrees_with_limit", f"ordinal {r['ordinal']}: pair={r['pair']!r}")
    placed = sum(1 for r in rows if r["slot"])
    if counts.get("placed") != placed or counts.get("unplaced") != len(rows) - placed:
        bad("counts_mismatch", "placed/unplaced disagree with the rows")
    for name, n in (("category_ambiguous", counts.get("category_ambiguous")),
                    ("category_unknown", counts.get("category_unknown"))):
        have = sum(1 for r in rows if r["refusal"] == name)
        if n != have:
            bad("counts_mismatch", f"{name}: header {n} rows {have}")
    for slot, cells in header.get("slot_cells", {}).items():
        if slot not in SLOT_NAMES:
            bad("slot_vocabulary_unknown", f"{slot!r} is not a slot of this vocabulary")
        if slot == "accessories" and list(cells) != ACCESSORY_CELLS:
            bad("cell_map_disagrees_with_limit", "the accessory cells are not 0,1,2")
        if slot in CELL_OF_SLOT and list(cells) != [CELL_OF_SLOT[slot]]:
            bad("cell_map_disagrees_with_limit", f"{slot!r} is not cell {CELL_OF_SLOT[slot]}")
    if list(header.get("slot_vocabulary", [])) != SLOT_NAMES:
        bad("slot_vocabulary_unknown", "the declared vocabulary is not this reader's own")
    return problems


def read_supplied(raw_path: str, label: str) -> tuple[bytes, dict, tuple]:
    """Read a caller-provided file and bind its receipt to the bytes read."""
    unreadable = "reader_bound_unreadable" if label == "reader" else label + "_unreadable"
    try:
        path = Path(raw_path).resolve(strict=True)
        with path.open("rb") as stream:
            before = os.fstat(stream.fileno())
            if not stat.S_ISREG(before.st_mode):
                refuse(unreadable, "Input is not a regular file")
            raw = stream.read()
            after = os.fstat(stream.fileno())
        final = path.stat()
    except OSError as exc:
        refuse(unreadable, str(exc))
    def identity(s):
        return (s.st_dev, s.st_ino, s.st_size, s.st_mtime_ns)
    if identity(before) != identity(after) or identity(after) != identity(final):
        refuse(label + "_changed_during_read", str(path))
    return raw, {"path": str(path), "bytes": len(raw), "sha256": sha256_bytes(raw)}, identity(after)


def check_pin(raw: bytes, label: str, size: int, expected: str) -> None:
    if len(raw) != size or sha256_bytes(raw) != expected:
        refuse(label + "_sha256_mismatch", "Input does not match the supported identity")


def parse_table(raw: bytes, event: str, label: str) -> tuple[dict, list]:
    if raw.startswith(b"\xef\xbb\xbf"):
        refuse(label + "_table_has_bom")
    try:
        head_raw, body = raw.split(b"\n", 1)
        header = json.loads(head_raw.decode("utf-8"))
        rows = [json.loads(line.decode("utf-8")) for line in body.splitlines() if line.strip()]
        if not isinstance(header, dict) or not all(isinstance(row, dict) for row in rows):
            refuse(label + "_table_malformed", "Expected JSON objects")
        if header.get("ev") != event:
            refuse(label + "_table_malformed", "Unexpected event")
        if header.get("table_sha256") != sha256_bytes(body):
            refuse(label + "_table_hash_mismatch", "Body digest differs from header")
        if header["counts"]["entries"] != len(rows):
            refuse(label + "_count_mismatch")
        if [row["ordinal"] for row in rows] != list(range(272)):
            refuse(label + "_ordinals_not_dense")
    except (KeyError, TypeError, ValueError) as exc:
        refuse(label + "_table_malformed", str(exc))
    return header, rows


def check_art_pin(art_raw: bytes) -> None:
    game_art = TABLE_PINS["game_art"]
    art_pin = game_art if len(art_raw) == game_art["bytes"] else TABLE_PINS["recorded_art"]
    check_pin(art_raw, "art", art_pin["bytes"], art_pin["sha256"])


def derive_cell(art_raw: bytes, rb2_raw: bytes, fieldnames_raw: bytes,
                heroes_raw: bytes, reader_raw: bytes, reader_path: str) -> tuple[bytes, dict]:
    """Derive and validate before writing; all game data is supplied by the caller."""
    check_art_pin(art_raw)
    check_pin(rb2_raw, "rb2", RB2_BYTES, RB2_SHA256)
    check_pin(fieldnames_raw, "fieldnames", FIELDNAMES_BYTES, FIELDNAMES_SHA256)
    check_pin(heroes_raw, "heroes", HEROES_BYTES, HEROES_SHA256)
    art_header, art_rows = parse_table(art_raw, "wargear_ordinal_art_table", "art")
    heroes = parse_heroes(heroes_raw.decode("utf-8", errors="replace"))
    try:
        reader_text = reader_raw.decode("utf-8").replace("\r\n", "\n").replace("\r", "\n")
    except UnicodeDecodeError as exc:
        refuse("reader_bound_unreadable", str(exc))
    keys = load_fieldnames(fieldnames_raw)
    rows, weapon_fields = derive(art_rows, heroes, rb2_raw, keys)
    body = canonical_body(rows)
    header = header_for(rows, art_header, body)
    raw = canon(header) + b"\n" + body
    problems = verify_table(header, rows, art_header, art_rows, len(body))
    if problems:
        name, _, detail = problems[0].partition(": ")
        refuse(name, detail)
    counts = header["counts"]
    if (counts["entries"], counts["placed"], counts["category_ambiguous"],
            counts["category_unknown"]) != (272, 272, 0, 0):
        refuse("cell_census_mismatch", str(counts))
    try:
        bounds = cell_reader_bounds.read_bounds(reader_text, reader_path)
    except cell_reader_bounds.BoundsUnreadable as exc:
        refuse(exc.name, exc.detail)
    bound_problems = cell_reader_bounds.check_artefact(raw, bounds, "generated cell table")
    if bound_problems:
        refuse(*bound_problems[0])
    pin = TABLE_PINS["game_cell"]
    check_pin(raw, "game_cell", pin["bytes"], pin["sha256"])
    facts = {"entries": counts["entries"], "placed": counts["placed"],
             "category_ambiguous": counts["category_ambiguous"],
             "body_sha256": header["table_sha256"], "bytes": len(raw),
             "sha256": sha256_bytes(raw), "reader_bounds": bounds,
             "reader_measurements": cell_reader_bounds.measure(raw),
             "weapon_fields": weapon_fields}
    return raw, facts


def checked_dir(path: Path) -> None:
    """Refuse reparse points in an existing output path and its ancestors."""
    reparse = getattr(stat, "FILE_ATTRIBUTE_REPARSE_POINT", 0x400)
    for item in reversed((path, *path.parents)):
        st = item.lstat()
        if stat.S_ISLNK(st.st_mode) or getattr(st, "st_file_attributes", 0) & reparse:
            refuse("output_reparse_or_symlink", str(item))
        if not stat.S_ISDIR(st.st_mode):
            refuse("output_not_directory", str(item))


def create_output(raw_path: str) -> Path:
    original = Path(raw_path)
    if ".." in original.parts:
        refuse("output_parent_component")
    path = Path(os.path.abspath(original))
    root = PUBLIC / "out"
    if os.path.normcase(str(path.parent)) != os.path.normcase(str(root)):
        refuse("output_must_be_direct_child_of_public_out")
    if not re.fullmatch(r"[A-Za-z0-9_-]{1,80}", path.name):
        refuse("output_name_invalid")
    if re.fullmatch(r"(?i)(CON|PRN|AUX|NUL|COM[1-9]|LPT[1-9])", path.name):
        refuse("output_name_reserved")
    try:
        checked_dir(PUBLIC)
        if not root.exists():
            root.mkdir()
        checked_dir(root)
        path.mkdir()
        checked_dir(path)
    except FileExistsError:
        refuse("output_already_exists", str(path))
    except OSError as exc:
        refuse("output_unavailable", str(exc))
    return path


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    for flag in ("art", "rb2", "fieldnames", "heroes", "reader", "output-dir"):
        parser.add_argument("--" + flag, required=True)
    args = parser.parse_args()
    paths = {"art": args.art, "rb2": args.rb2, "fieldnames": args.fieldnames,
             "heroes": args.heroes, "reader": args.reader}
    loaded = {label: read_supplied(path, label) for label, path in paths.items()}
    raw = {label: item[0] for label, item in loaded.items()}
    result, facts = derive_cell(raw["art"], raw["rb2"], raw["fieldnames"],
                               raw["heroes"], raw["reader"], loaded["reader"][1]["path"])
    for label, (initial, identity, file_id) in loaded.items():
        current, current_identity, current_id = read_supplied(identity["path"], label)
        if current != initial or current_identity != identity or current_id != file_id:
            refuse(label + "_changed_during_generation")
    receipt = {"status": "OK", "inputs": {label: item[1] for label, item in loaded.items()},
               "cell_table": facts,
               "reader_verification": "source_bounds"}
    output = create_output(args.output_dir)
    try:
        with (output / "wargear_ordinal_cell_table.jsonl").open("xb") as stream:
            stream.write(result)
        with (output / "cell_receipt.json").open("xb") as stream:
            stream.write((json.dumps(receipt, indent=2, sort_keys=True) + "\n").encode("utf-8"))
    except OSError as exc:
        refuse("output_write_failed", str(exc))
    print(json.dumps({"status": "OK", "output_dir": str(output), "cell_table": facts}, sort_keys=True))
    return 0


if __name__ == "__main__":
    try:
        raise SystemExit(main())
    except Refusal as exc:
        print(json.dumps({"status": "REFUSED", "reason": exc.name, "detail": exc.detail},
                         sort_keys=True), file=sys.stderr)
        raise SystemExit(2)
    except toolchain.Refusal as exc:
        print(json.dumps({"status": "REFUSED", "reason": exc.reason, "detail": exc.detail},
                         sort_keys=True), file=sys.stderr)
        raise SystemExit(2)
    except (OSError, ValueError, KeyError, IndexError, TypeError, struct.error) as exc:
        print(json.dumps({"status": "REFUSED", "reason": "input_or_output_error", "detail": str(exc)},
                         sort_keys=True), file=sys.stderr)
        raise SystemExit(2)
