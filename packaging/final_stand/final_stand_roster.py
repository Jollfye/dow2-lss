"""Read Final Stand hero progression and gear from its native tuning data."""
from __future__ import annotations

import argparse
import json
import sys
from pathlib import Path

sys.dont_write_bytecode = True
_PACKAGING_ROOT = Path(__file__).resolve().parents[1]
if str(_PACKAGING_ROOT) not in sys.path:
    sys.path.insert(0, str(_PACKAGING_ROOT))
from tables.cell_table import parse_heroes  # noqa: E402
from final_stand.final_stand_debrief_portraits import debrief_portrait_header  # noqa: E402
from game_input_profile import (  # noqa: E402
    FINAL_STAND_DATA_FILES, FS_FIELDNAMES, FS_HERO_MOVIE, FS_RANDOM_HEROES,
    FS_READY_SELECTOR_ITEMS, FS_TUNING, PROFILES,
)
from tables import retribution_attributes as attrib  # noqa: E402
from tables.last_stand_roster import (  # noqa: E402
    native_progression_header,
    read_roster as read_tuning_roster,
    wargear_blueprints,
    wargear_unlock_levels,
)
from tables.sga_index import ArchiveIndex, Member, read_index  # noqa: E402
from ui.codec import toolchain  # noqa: E402

TUNING = FS_TUNING.pin
FIELDNAMES = FS_FIELDNAMES.pin
ROSTER = (108047, "9A2229EAE6AFF94B2E4930F550B6AEB8DA47441F521171CAB17A704F1882AB0F")
NATIVE_HEADER = "final_stand_roster.generated.h"
RANDOM_HEADER = "final_stand_random_pool.generated.h"
EQUIPMENT_HEADER = "final_stand_host_equipment.generated.h"
DEBRIEF_HEADER = "final_stand_debrief_portraits.generated.h"
# Ordinals used by the native inventory movie's Wargear enums.
MOVIE_WARGEAR_TYPES = ("weapon", "armour", "accessory", "commander_accessory", "consumable", "expendable")
MOVIE_WARGEAR_QUALITIES = ("common", "rare", "epic", "legendary")


def read_random_heroes(path: Path) -> tuple[bytes, dict, list]:
    donor, fact, _ = toolchain.read_pinned(path, *FS_RANDOM_HEROES.pin, "FS_RANDOM_HEROES",
                                          FS_RANDOM_HEROES.pin[0])
    return donor, fact, parse_heroes(donor.decode("ascii"))


def random_selector_source(donor: Path, attributes: Path | None) -> dict:
    movie = donor.with_name(Path(FS_HERO_MOVIE.member).name)
    if movie.exists():
        _, fact, _ = toolchain.read_pinned(movie, *FS_HERO_MOVIE.pin, "FS_HERO_SELECTOR", FS_HERO_MOVIE.pin[0])
        return {"source": "movie", **fact}
    size, digest = FS_HERO_MOVIE.pin
    profile = {"member": FS_HERO_MOVIE.member, "bytes": size, "sha256": digest}
    data = attributes.with_name(FS_HERO_MOVIE.archive) if attributes else None
    if data and data.exists():
        archive_pin = FINAL_STAND_DATA_FILES[PROFILES["lssfs"].archive_directory + "/" + FS_HERO_MOVIE.archive]
        archive = toolchain.hash_pinned(data, archive_pin[1], "FS_SELECTOR_DATA_ARCHIVE")
        return {"source": "stock_data_archive", "archive": archive["path"], **profile}
    # Split donor builds may carry only the pinned tuning and bot data. Bind
    # those inputs to the supported stock profile without claiming a movie read.
    return {"source": "stock_profile", **profile}


def playable_random_squads(bot_heroes: list, roster: dict) -> list[str]:
    catalogue = roster["heroes"]
    toolchain.require(len(catalogue) > max(FS_READY_SELECTOR_ITEMS), "FS_RANDOM_SELECTOR_ROSTER")
    playable = [catalogue[item]["blueprint"].lower() for item in FS_READY_SELECTOR_ITEMS]
    # OPEN peers exchange the pool index. Preserve existing indexes and append
    # the additional playable heroes in native selector order.
    bots = [hero["sbp"].replace("\\", "/").lower() for hero in bot_heroes]
    toolchain.require(bots and len(set(bots)) == len(bots) and set(bots) <= set(playable),
                      "FS_RANDOM_POOL_IDENTITY")
    return bots + [squad for squad in playable if squad not in bots]


def random_pool_header(heroes: list, roster: dict) -> bytes:
    pool = playable_random_squads(heroes, roster)
    lines = ["constexpr const char* kRandomSquads[] = {",
             *(f"    {json.dumps(squad)}," for squad in pool), "};", ""]
    return "\n".join(lines).encode("ascii")


def read_roster(tuning: bytes, fieldnames: bytes) -> dict:
    document = attrib.RbfDocument(tuning, attrib.read_fieldnames(fieldnames))
    return {"schema": "lssfs-last-stand-roster-v1", **read_tuning_roster(document, include_small_portraits=True)}


def read_attribute_archive(path: Path, label: str) -> tuple[ArchiveIndex, dict[str, Member], dict]:
    archive_relative = PROFILES["lssfs"].archive_directory + "/" + FS_TUNING.archive
    size, digest = FINAL_STAND_DATA_FILES[archive_relative]
    source = toolchain.hash_pinned(path, digest, label)
    archive = read_index(Path(source["path"]), FS_TUNING.alias)
    toolchain.require(archive.identity == source["identity"] and source["bytes"] == size, label + "_CHANGED")
    return archive, {member.path: member for member in archive.members()}, source


def read_wargear_record(path: str, archive: ArchiveIndex, members: dict[str, Member],
                        fieldnames: list[str], missing_reason: str) -> tuple[attrib.RbfDocument, int]:
    member = members.get("simulation/attrib/" + path.lower() + ".rbf")
    toolchain.require(member is not None, missing_reason, path)
    record = attrib.RbfDocument(archive.read_payload(member, 64 * 1024), fieldnames)
    return record, record.field(0, "wargear", attrib.TABLE).value


def weapon_slot(record: attrib.RbfDocument, gear: int) -> tuple[int, bool]:
    slot = record.field(gear, "slot", attrib.INTEGER).value
    exclusive = record.field(gear, "exclusive", attrib.BOOLEAN).value != 0
    return slot, exclusive


def record_text(record: attrib.RbfDocument, table: int, name: str) -> str:
    return record.text(record.field(table, name, attrib.STRING).value)


def host_equipment_placement(record: attrib.RbfDocument, gear: int) -> tuple[str, bool]:
    category = record_text(record, gear, "type")
    if category == "weapon":
        slot, exclusive = weapon_slot(record, gear)
        placements = {0: "PrimaryWeapon", 1: "PrimaryWeapon", 2: "OffhandWeapon"}
        toolchain.require(slot in placements and (not exclusive or slot in (0, 1)),
                          "FS_HOST_WEAPON_PLACEMENT", str(slot))
        multi_squads = record.field(gear, "multi_squads", attrib.TABLE).value
        toolchain.require(not record.fields(multi_squads), "FS_HOST_WEAPON_SQUAD_OVERRIDE")
        return placements[slot], exclusive
    placements = {"accessory": "Accessory", "armour": "Armor", "commander_accessory": "CommanderAccessory"}
    toolchain.require(category in placements, "FS_HOST_EQUIPMENT_CATEGORY", category)
    return placements[category], False


FALLBACK_WARGEAR_DESCRIPTION_UCS = {
    "wargear/wargear/core/race_imperial_guard/accessories/survive/acc_valk_reinforce": 65002023,
    "wargear/wargear/core/race_necron/accessories_glyphs/survive/nec_glyph_combat": 65002024,
}


def host_gear_presentation(record: attrib.RbfDocument, gear: int, blueprint_path: str = "") -> str:
    category = record_text(record, gear, "type")
    quality = record_text(record, gear, "quality")
    toolchain.require(category in MOVIE_WARGEAR_TYPES, "FS_HOST_MOVIE_GEAR_TYPE", category)
    toolchain.require(quality in MOVIE_WARGEAR_QUALITIES, "FS_HOST_MOVIE_GEAR_QUALITY", quality)
    name = record.field(gear, "name", attrib.INTEGER).value
    slot = record.field(gear, "slot", attrib.INTEGER).value
    ui = record.field(gear, "ui", attrib.TABLE).value
    icon = record_text(record, ui, "icon_name")
    race_blueprint = record_text(record, gear, "race")
    root, _, race = race_blueprint.partition("\\")
    toolchain.require(root == "racebps" and race and "/" not in race and "\\" not in race,
                      "FS_HOST_MOVIE_GEAR_RACE", race_blueprint)
    # The mounted UI texture indices use the wargear's authored race folder.
    # The movie adds its own img:// prefix to this resource key.
    icon_path = f"DATA:UI/textures/{race}/icon_wargear/{icon}" if icon else ""
    descriptions = record.fields(record.field(gear, "description_strings", attrib.TABLE).value)
    toolchain.require(all(field.name == "description" and field.kind == attrib.INTEGER for field in descriptions),
                      "FS_HOST_MOVIE_GEAR_DESCRIPTION", str(name))
    description_values = [field.value for field in descriptions]
    if not any(description_values) and blueprint_path:
        fallback_ucs = FALLBACK_WARGEAR_DESCRIPTION_UCS.get(blueprint_path.lower().replace("\\", "/"))
        if fallback_ucs:
            description_values = [fallback_ucs]
    description_ids = ", ".join(f"{value}u" for value in description_values)
    return (f"    {{{name}u, {MOVIE_WARGEAR_TYPES.index(category)}u, {slot}u, "
            f"{MOVIE_WARGEAR_QUALITIES.index(quality)}u, {json.dumps(icon_path)}, {{{description_ids}}}}},")


def read_squad_record(archive, members, fieldnames, path):
    member = members.get("simulation/attrib/" + path.lower().replace("\\", "/") + ".rbf")
    toolchain.require(member is not None, "FS_STARTER_BLUEPRINT_MISSING", path)
    return attrib.RbfDocument(archive.read_payload(member, 256 * 1024), fieldnames)


def entity_default_wargear(squad: str, archive: ArchiveIndex, members: dict[str, Member],
                           fieldnames: list[str]) -> set[str]:
    roster_squad = read_squad_record(archive, members, fieldnames, squad)
    loadout = roster_squad.field(0, "squad_loadout_ext", attrib.TABLE).value
    units = roster_squad.field(loadout, "unit_list", attrib.TABLE).value
    unit = roster_squad.field(units, "squad_loadout_unit_entry", attrib.TABLE).value
    entity = read_squad_record(archive, members, fieldnames, record_text(roster_squad, unit, "type"))
    wargear = entity.field(0, "wargear_ext", attrib.TABLE).value
    defaults = entity.field(wargear, "default_wargear", attrib.TABLE).value
    return {entity.text(item.value).lower().replace("\\", "/") for item in entity.fields(defaults)
            if item.name == "wargear" and item.kind == attrib.STRING}


_IGNORED_REQUIREMENT_KINDS = frozenset(("required_squad_type", "required_leveling"))


def filter_equipment_requirements(fields: list[attrib.Field]) -> list[attrib.Field]:
    """Keep equipment tag rules while ignoring squad-type and leveling gates."""
    kept: list[attrib.Field] = []
    for field in fields:
        toolchain.require(field.kind == attrib.TABLE, "FS_HOST_EQUIPMENT_REQUIREMENT", field.name)
        if field.name not in _IGNORED_REQUIREMENT_KINDS:
            kept.append(field)
    return kept


def emit_equipment_requirements(record: attrib.RbfDocument, fields: list[attrib.Field],
                                tag_index, requirement_rows: list[str]) -> int:
    """Append C++ EquipmentRequirement rows matching game requirement evaluation."""
    def emit_node(field: attrib.Field) -> tuple[str, int, int]:
        table = field.value
        if field.name == "required_wargear_tag":
            tag = tag_index(record_text(record, table, "wargear_tag"))
            return "Tag", tag, 0
        if field.name == "required_unary_expr":
            operation = record_text(record, table, "operation")
            if operation != "not":
                return "False", 0, 0
            children = filter_equipment_requirements(
                record.fields(record.field(table, "requirements", attrib.TABLE).value)
            )
            toolchain.require(children, "FS_HOST_EQUIPMENT_REQUIREMENT_CHILDREN", operation)
            operands = emit_equipment_requirements(record, children, tag_index, requirement_rows)
            return "Not", operands, len(children)
        if field.name == "required_binary_expr":
            operation = record_text(record, table, "operation")
            toolchain.require(operation in ("and", "or"), "FS_HOST_EQUIPMENT_REQUIREMENT",
                              field.name + ": " + operation)
            lhs = filter_equipment_requirements(
                record.fields(record.field(table, "requirements_lhs", attrib.TABLE).value)
            )
            rhs = filter_equipment_requirements(
                record.fields(record.field(table, "requirements_rhs", attrib.TABLE).value)
            )
            toolchain.require(lhs and rhs, "FS_HOST_EQUIPMENT_REQUIREMENT_CHILDREN", operation)
            pair_first = len(requirement_rows)
            requirement_rows.extend(["", ""])
            for offset, side in enumerate((lhs, rhs)):
                if len(side) == 1:
                    kind, operand, count = emit_node(side[0])
                else:
                    side_first = emit_equipment_requirements(record, side, tag_index, requirement_rows)
                    kind, operand, count = "All", side_first, len(side)
                requirement_rows[pair_first + offset] = f"    {{Requirement::{kind}, {operand}u, {count}u}},"
            return ("All" if operation == "and" else "Any"), pair_first, 2
        toolchain.require(False, "FS_HOST_EQUIPMENT_REQUIREMENT", field.name)
        raise AssertionError("unreachable")

    first = len(requirement_rows)
    requirement_rows.extend([""] * len(fields))
    for index, field in enumerate(fields, first):
        kind, operand, count = emit_node(field)
        requirement_rows[index] = f"    {{Requirement::{kind}, {operand}u, {count}u}},"
    return first


def host_equipment_header(roster: dict, keys: bytes, archive: ArchiveIndex, members: dict[str, Member]) -> bytes:
    heroes = roster["heroes"]
    blueprints = wargear_blueprints([wargear_unlock_levels(hero) for hero in heroes])
    indices = {path: index for index, path in enumerate(blueprints)}
    fieldnames = attrib.read_fieldnames(keys)
    placements = []
    equipment_rows, requirement_rows, starter_rows, presentation_rows = [], [], [], []
    entity_offhand_rows = []
    tags = {"": 0}

    def tag_index(tag: str) -> int:
        return tags.setdefault(tag, len(tags))

    for path in blueprints:
        record, gear = read_wargear_record(path, archive, members, fieldnames, "FS_HOST_EQUIPMENT_MISSING")
        placement, exclusive = host_equipment_placement(record, gear)
        unique = bool(record.field(gear, "unique", attrib.BOOLEAN).value)
        tag = tag_index(record_text(record, gear, "wargear_tag"))
        fields = filter_equipment_requirements(record.fields(record.field(gear, "requirements", attrib.TABLE).value))
        first = emit_equipment_requirements(record, fields, tag_index, requirement_rows)
        count = len(fields)
        placements.append(placement)
        equipment_rows.append(f"    {{Placement::{placement}, {str(exclusive).lower()}, {str(unique).lower()}, "
                              f"{tag}u, {first}u, {count}u}},")
        presentation_rows.append(host_gear_presentation(record, gear, path))
    for hero_index, hero in enumerate(heroes):
        squad = hero["blueprint"]
        equipped = entity_default_wargear(squad, archive, members, fieldnames)
        starters = {}
        primary_candidates = []
        for path in hero["default_wargear"]:
            index = indices[path.lower()]
            placement = placements[index]
            if placement == "PrimaryWeapon":
                primary_candidates.append(index)
            if path.lower() in equipped:
                toolchain.require(placement not in starters, "FS_HOST_STARTER_PLACEMENT_AMBIGUOUS", squad)
                starters[placement] = index
        armor = starters.get("Armor", len(blueprints))
        # The entity distinguishes which group-zero items actually start in a
        # cell, including the Warboss's slot-zero hammer. Tau's entity rifle
        # uses a different path from its single inventory primary.
        primary = starters.get("PrimaryWeapon")
        if primary is None:
            toolchain.require(len(primary_candidates) == 1, "FS_HOST_STARTER_WEAPON_AMBIGUOUS", squad)
            primary = primary_candidates[0]
        offhand = starters.get("OffhandWeapon", len(blueprints))
        starter_rows.append(f"    {{{armor}u, {primary}u, {offhand}u}},")
        if offhand == len(blueprints):
            # An entity can supply its own offhand without an inventory unlock.
            # Read FS-authored equipped items separately from progression gear.
            entity_offhands = []
            for path in sorted(equipped - indices.keys()):
                if "simulation/attrib/" + path + ".rbf" not in members:
                    continue
                record, gear = read_wargear_record(path, archive, members, fieldnames, "FS_HOST_EQUIPMENT_MISSING")
                if record_text(record, gear, "type") == "weapon" and weapon_slot(record, gear) == (2, False):
                    native_path = json.dumps(path.replace("/", "\\"))
                    display = host_gear_presentation(record, gear).strip().removesuffix(",")
                    entity_offhands.append(f"    {{{hero_index}u, {native_path}, {display}}},")
            toolchain.require(len(entity_offhands) <= 1, "FS_HOST_ENTITY_OFFHAND_AMBIGUOUS", squad)
            entity_offhand_rows.extend(entity_offhands)
    lines = [
        "constexpr AuthoredEquipment kEquipment[] = {", *equipment_rows, "};",
        "constexpr FinalStandGearPresentation kGearPresentation[] = {", *presentation_rows, "};",
        "constexpr EquipmentRequirement kEquipmentRequirements[] = {", *requirement_rows, "};",
        "constexpr StarterEquipment kStarterEquipment[] = {", *starter_rows, "};",
        "constexpr FinalStandEntityOffhand kEntityOffhands[] = {", *entity_offhand_rows, "};",
        "",
    ]
    archive.current()
    return "\n".join(lines).encode("ascii")


def build(tuning: Path, fieldnames: Path, output: Path, random_donor: Path | None = None,
          attribute_archive: Path | None = None) -> dict:
    output = toolchain.preflight_output(output)
    data, tuning_fact, _ = toolchain.read_pinned(tuning, *TUNING, "FS_TUNING", TUNING[0])
    names, fieldnames_fact, _ = toolchain.read_pinned(fieldnames, *FIELDNAMES, "FS_FIELDNAMES", FIELDNAMES[0])
    roster = read_roster(data, names)
    encoded = (json.dumps(roster, indent=2) + "\n").encode("utf-8")
    toolchain.require((len(encoded), toolchain.sha(encoded)) == ROSTER, "FS_ROSTER_OUTPUT_IDENTITY")
    if random_donor is not None:
        selector_fact = random_selector_source(random_donor, attribute_archive)
        _, random_fact, heroes = read_random_heroes(random_donor)
        pool = random_pool_header(heroes, roster)
    if attribute_archive is not None:
        archive, members, attribute_fact = read_attribute_archive(attribute_archive, "FS_HOST_ATTRIBUTES")
        equipment = host_equipment_header(roster, names, archive, members)
        keys = attrib.read_fieldnames(names)
        portraits = debrief_portrait_header(roster["heroes"],
                                            lambda squad: read_squad_record(archive, members, keys, squad))
        archive.current()
    output = toolchain.create_output(output)
    target = output / "last_stand_roster.json"
    toolchain.write_new(target, encoded)
    native = output / NATIVE_HEADER
    header = native_progression_header(roster)
    toolchain.write_new(native, header)
    receipt = {
        "status": "PASS_SCOPED",
        "tuning": tuning_fact,
        "fieldnames": fieldnames_fact,
        "roster": {"path": str(target), "bytes": len(encoded), "sha256": toolchain.sha(encoded)},
        "native_header": {"path": str(native), "bytes": len(header), "sha256": toolchain.sha(header)},
        "hero_records": len(roster["heroes"]),
        "maximum_level": len(roster["required_xp_by_level"]) - 1,
        "scope": {"native_editor_binding": False, "installation_changed": False},
    }
    if random_donor is not None:
        random_header = output / RANDOM_HEADER
        toolchain.write_new(random_header, pool)
        receipt["random_donor"] = random_fact
        receipt["hero_selector"] = selector_fact
        receipt["random_pool_header"] = {
            "path": str(random_header), "bytes": len(pool), "sha256": toolchain.sha(pool),
        }
    if attribute_archive is not None:
        equipment_header = output / EQUIPMENT_HEADER
        toolchain.write_new(equipment_header, equipment)
        portrait_header = output / DEBRIEF_HEADER
        toolchain.write_new(portrait_header, portraits)
        receipt["debrief_portraits_header"] = {
            "path": str(portrait_header), "bytes": len(portraits), "sha256": toolchain.sha(portraits),
        }
        receipt["attribute_archive"] = attribute_fact
        receipt["host_equipment_header"] = {
            "path": str(equipment_header), "bytes": len(equipment), "sha256": toolchain.sha(equipment),
        }
    toolchain.write_new(output / "roster_receipt.json", (json.dumps(receipt, indent=2) + "\n").encode("utf-8"))
    return receipt


def main(argv=None) -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--tuning", required=True, type=Path)
    parser.add_argument("--fieldnames", required=True, type=Path)
    parser.add_argument("--random-donor", type=Path, help="owned Final Stand heroes.scar for LSSFS")
    parser.add_argument("--attribute-archive", type=Path, help="owned Final Stand finalstand_attrib.sga for LSSFS")
    parser.add_argument("--output-dir", required=True, type=Path)
    args = parser.parse_args(argv)
    try:
        print(json.dumps(build(args.tuning, args.fieldnames, args.output_dir, args.random_donor, args.attribute_archive)))
        return 0
    except (toolchain.Refusal, OSError, ValueError) as exc:
        reason = exc.reason if isinstance(exc, toolchain.Refusal) else "FS_ROSTER_INPUT_FAILED"
        print(json.dumps({"status": "REFUSED", "reason": reason, "detail": str(exc)}), file=sys.stderr)
        return 2


if __name__ == "__main__":
    raise SystemExit(main())
