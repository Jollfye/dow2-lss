"""Project the native Final Stand random pool onto its authored level rules."""
from __future__ import annotations

import json
from pathlib import Path

from final_stand.final_stand_roster import (parse_heroes, read_attribute_archive, read_random_heroes, read_roster,
                                      read_wargear_record, wargear_unlock_levels, weapon_slot)
from game_input_profile import FS_FIELDNAMES, FS_TUNING
from tables import retribution_attributes as attrib
from tables.sga_index import ArchiveIndex, Member
from ui.codec import toolchain


def game_path(path: str) -> str:
    return path.replace("/", "\\").lower()


def combat_defaults(hero: dict, archive: ArchiveIndex, members: dict[str, Member],
                    fieldnames: list[str]) -> list[str]:
    armor = None
    weapons = {}
    for path in hero["default_wargear"]:
        category = path.split("/")[4]
        if category == "armor" and armor is None:
            armor = path
        if category not in ("weapon_melee", "weapon_ranged"):
            continue
        record, gear = read_wargear_record(path, archive, members, fieldnames, "FS_STARTER_WEAPON_MISSING")
        slot, exclusive = weapon_slot(record, gear)
        weapons.setdefault(slot, (path, exclusive))

    toolchain.require(armor is not None and 1 in weapons, "FS_STARTER_COMBAT_CELLS_MISSING", hero["blueprint"])
    primary, exclusive = weapons[1]
    selected = [armor, primary]
    if not exclusive and 2 in weapons:
        selected.append(weapons[2][0])
    return [game_path(path) for path in selected]


def random_wargear_table_from_bytes(donor_bytes: bytes, donor_fact: dict, attribute_path: Path) -> tuple[bytes, dict]:
    native_heroes = parse_heroes(donor_bytes.decode("ascii"))
    archive, members, source = read_attribute_archive(attribute_path, "FS_RANDOM_ATTRIBUTES")
    tuning, keys = (archive.read_member(members[item.member], item.pin) for item in (FS_TUNING, FS_FIELDNAMES))
    fieldnames = attrib.read_fieldnames(keys)
    roster = read_roster(tuning, keys)
    authored = {game_path(hero["blueprint"]): hero for hero in roster["heroes"]}

    lines = [f"local LssFsMaximumLevel = {len(roster['required_xp_by_level']) - 1}",
             "local LssFsRandomWargear = {"]
    profiles = []
    for native in native_heroes:
        squad = game_path(native["sbp"])
        toolchain.require(squad in authored, "FS_RANDOM_HERO_NOT_IN_ROSTER", squad)
        hero = authored[squad]
        starters = combat_defaults(hero, archive, members, fieldnames)
        levels = {game_path(path): level for path, level in wargear_unlock_levels(hero).items() if level}
        options = {game_path(path) for group in native["groups"]
                   for path in [*(item["path"] for item in group["items"]), *group["offhand"]]}
        present = sorted(options & levels.keys())
        lines.append(f"\t[{json.dumps(squad)}] = {{")
        lines.append("\t\tstarter = {" + ", ".join(map(json.dumps, starters)) + "},")
        lines.append("\t\tunlock = {")
        lines.extend(f"\t\t\t[{json.dumps(path)}] = {levels[path]}," for path in present)
        lines.extend(("\t\t},", "\t},"))
        profiles.append({"squad": squad, "starter": starters, "native_items": len(options),
                         "items_with_level_gate": len(present)})
    archive.current()
    lines.extend(("}", ""))
    return "\r\n".join(lines).encode("ascii"), {"donor": donor_fact, "attributes": source, "heroes": profiles}


def random_wargear_table(donor_path: Path, attribute_path: Path) -> tuple[bytes, dict]:
    donor_bytes, donor_fact, _ = read_random_heroes(donor_path)
    return random_wargear_table_from_bytes(donor_bytes, donor_fact, attribute_path)
