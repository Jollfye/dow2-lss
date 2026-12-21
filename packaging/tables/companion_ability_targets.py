"""Generate companion cast geometry from the mounted heroes, gear and ability attributes."""
from __future__ import annotations

import argparse
import json
from pathlib import Path
import struct
import sys

sys.dont_write_bytecode = True
sys.path.insert(0, str(Path(__file__).resolve().parents[1]))

from game_input_profile import FIELDNAMES, MEGABINARY  # noqa: E402
from tables import retribution_attributes as attrib  # noqa: E402
from tables.last_stand_roster import TUNING_RECORD, level_wargear, read_roster  # noqa: E402
from ui.codec import toolchain  # noqa: E402


def referenced_abilities(document, field_name=None):
    paths = set()
    for table in range(document.tables):
        for field in document.fields(table):
            if field.kind == attrib.STRING and (field_name is None or field.name == field_name):
                value = document.text(field.value).lower().replace("/", "\\")
                if value.startswith("ability\\"):
                    paths.add(value.removesuffix(".rbf"))
    return paths


def cast_geometry(document):
    bag = document.field(0, "ability_bag", attrib.TABLE).value
    activation = document.text(document.field(bag, "activation", attrib.STRING).value)
    if activation != "targeted":
        return None
    targeted = document.field(bag, "targeted", attrib.TABLE).value
    target = document.text(document.field(targeted, "target", attrib.STRING).value)
    if document.field(targeted, "range_ignore", attrib.BOOLEAN).value:
        return target, None, None

    def distance(key):
        bits = document.field(targeted, key, attrib.FLOAT).value
        return struct.unpack("<f", struct.pack("<I", bits))[0]

    return target, distance("min_range"), distance("range")


def render_rules(heroes, read_record, available_abilities):
    paths = set()
    equipment = {gear for hero in heroes for group in level_wargear(hero) for gear in group}
    for hero in heroes:
        squad = read_record(hero["blueprint"])
        paths.update(referenced_abilities(squad))
        loadout = squad.field(0, "squad_loadout_ext", attrib.TABLE).value
        units = squad.field(loadout, "unit_list", attrib.TABLE).value
        for entry in squad.fields(units):
            entity = read_record(squad.text(squad.field(entry.value, "type", attrib.STRING).value))
            paths.update(referenced_abilities(entity))
    for gear in sorted(equipment):
        paths.update(referenced_abilities(read_record(gear)))
    pending = paths & available_abilities
    by_path = {}
    while pending:
        path = pending.pop()
        record = read_record(path)
        by_path[path] = cast_geometry(record)
        # Several grants replace themselves after casting, including turrets and awakened skills.
        pending.update((referenced_abilities(record, "ability_to_add") & available_abilities) - by_path.keys())

    # Resolve blueprint IDs lazily, after the native ability dictionary is available.
    lines = ["-- Generated from mounted Last Stand ability attributes.", "do",
             "  local byName = {"]
    for path, rule in sorted(by_path.items()):
        if rule is None:
            continue
        target, low, high = rule
        limits = "" if high is None else f", minRange={low:g}, range={high:g}"
        lines.append(f"    [{json.dumps(path)}] = {{target={json.dumps(target)}{limits}}},")
    lines.extend(("  }", "  local byId", "  function LssCompanionAbilityTargetRule(id)",
                  "    if not byId then", "      byId = {}", "      for path, rule in pairs(byName) do",
                  "        local ability = Util_GetAbilityID(path)",
                  "        if ability ~= nil then byId[ability] = rule end", "      end",
                  "    end", "    return byId[id]", "  end", "end", ""))
    return "\n".join(lines).encode("ascii")


def retribution_rules(inputs):
    def pinned(entry):
        return toolchain.read_pinned(inputs / Path(entry.member).name, *entry.pin,
                                     "LSS_ABILITY_ATTRIBUTES", entry.pin[0])[0]

    attributes = pinned(MEGABINARY)
    fields = attrib.read_fieldnames(pinned(FIELDNAMES))
    names, bodies = attrib.read_megabinary(attributes)
    records = dict(zip(names, bodies))

    def read_record(path):
        offset, size = records[path.lower().replace("/", "\\")]
        return attrib.RbfDocument(attributes[offset:offset + size], fields, offset=offset)

    return render_rules(read_roster(read_record(TUNING_RECORD))["heroes"], read_record, records.keys())


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--retribution-inputs", type=Path, required=True)
    parser.add_argument("--output", type=Path, required=True)
    args = parser.parse_args()
    rules = retribution_rules(args.retribution_inputs)
    args.output.parent.mkdir(parents=True, exist_ok=True)
    args.output.write_bytes(rules)
