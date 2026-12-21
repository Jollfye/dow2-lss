"""Read the authored hero and wargear order from Last Stand tuning."""
from __future__ import annotations

import argparse
import json
import struct
import sys
from pathlib import Path

sys.dont_write_bytecode = True
_PACKAGING_ROOT = Path(__file__).resolve().parents[1]
if str(_PACKAGING_ROOT) not in sys.path:
    sys.path.insert(0, str(_PACKAGING_ROOT))
from tables.companion_tables import TABLE_PINS  # noqa: E402
from tables import retribution_attributes as attrib  # noqa: E402
from ui.codec import toolchain  # noqa: E402


TUNING_RECORD = r"tuning\tuning_info"
LSS_NATIVE_HEADER = "lss_roster.generated.h"


def _rows(document: attrib.RbfDocument, table: int, name: str, kind: int) -> list[int]:
    fields = document.fields(table)
    toolchain.require(all(field.name == name and field.kind == kind for field in fields),
                      "LAST_STAND_ROSTER_ROW_SHAPE", name)
    return [field.value for field in fields]


def _text(document: attrib.RbfDocument, table: int, name: str) -> str:
    return document.text(document.field(table, name, attrib.STRING).value).replace("\\", "/")


def _wargear(document: attrib.RbfDocument, row: int) -> list[str]:
    table = document.field(row, "wargear", attrib.TABLE).value
    return [document.text(value).replace("\\", "/") for value in _rows(document, table, "wargear", attrib.STRING)]


def _experience(document: attrib.RbfDocument) -> list[int]:
    table = 0
    for name in ("leveling", "last_stand_tables", "level_xp_table"):
        table = document.field(table, name, attrib.TABLE).value
    points = []
    for row in _rows(document, table, "level_xp_points", attrib.TABLE):
        value = document.field(row, "required_xp_points", attrib.FLOAT).value
        xp, = struct.unpack("<f", struct.pack("<I", value))
        toolchain.require(xp.is_integer() and xp >= 0 and (not points or xp >= points[-1]), "LAST_STAND_ROSTER_XP")
        points.append(int(xp))
    toolchain.require(len(points) > 1 and points[0] == 0, "LAST_STAND_ROSTER_XP_LEVELS")
    return points


def _hero(document: attrib.RbfDocument, row: int, level_count: int, include_small_portraits: bool) -> dict:
    blueprint = _text(document, row, "blueprint")
    ui = document.field(row, "ui_info", attrib.TABLE).value
    leveling = document.field(row, "leveling", attrib.TABLE).value
    level_rows = _rows(document, leveling, "level", attrib.TABLE)
    toolchain.require(len(level_rows) == level_count, "LAST_STAND_ROSTER_HERO_LEVELS", blueprint)
    prestige = document.field(row, "prestige_levels", attrib.TABLE).value
    hero = {
        "blueprint": blueprint,
        "name_ucs": document.field(ui, "name", attrib.INTEGER).value,
        "portrait_image": _text(document, ui, "portrait_image"),
        "default_wargear": _wargear(document, level_rows[0]),
        "levels": [{"level": level,
                    "wargear": _wargear(document, entry),
                    "image": _text(document, entry, "level_image"),
                    "background": _text(document, entry, "level_image_bg"),
                    "title_ucs": document.field(entry, "level_title", attrib.INTEGER).value}
                   for level, entry in enumerate(level_rows[1:], 1)],
        "prestige": [{"wargear": _wargear(document, entry),
                      "image": _text(document, entry, "prestige_level_image"),
                      "title_ucs": document.field(entry, "prestige_level_title", attrib.INTEGER).value}
                     for entry in _rows(document, prestige, "items", attrib.TABLE)],
    }
    if include_small_portraits:
        hero["portrait_image_small"] = _text(document, ui, "portrait_image_small")
    return hero


def read_roster(document: attrib.RbfDocument, *, include_small_portraits: bool = False) -> dict:
    points = _experience(document)
    last_stand = document.field(0, "last_stand", attrib.TABLE).value
    heroes = document.field(last_stand, "heroes", attrib.TABLE).value
    rows = [_hero(document, row, len(points), include_small_portraits)
            for row in _rows(document, heroes, "hero", attrib.TABLE)]
    paths = {hero["blueprint"].lower() for hero in rows}
    toolchain.require(rows and len(paths) == len(rows) and all(path.startswith("sbps/") for path in paths),
                      "LAST_STAND_ROSTER_HERO_BLUEPRINTS")
    return {"required_xp_by_level": points, "heroes": rows}


def level_wargear(hero: dict) -> list[list[str]]:
    """Return the default group followed by the unlock groups in level order."""
    return [hero["default_wargear"], *(level["wargear"] for level in hero["levels"])]


def first_reward_blueprint(level: dict) -> str:
    return level["wargear"][0].lower() if level["wargear"] else ""


def wargear_unlock_levels(hero: dict) -> dict[str, int]:
    levels = {path.lower(): 1 for path in hero["default_wargear"]}
    for level in hero["levels"]:
        for path in level["wargear"]:
            levels.setdefault(path.lower(), level["level"])
    for group in hero["prestige"]:
        for path in group["wargear"]:
            levels.setdefault(path.lower(), 0)
    return levels


def wargear_blueprints(unlocks: list[dict[str, int]]) -> list[str]:
    return sorted({path for gear in unlocks for path in gear})


def native_progression_header(roster: dict) -> bytes:
    heroes = roster["heroes"]
    unlocks = [wargear_unlock_levels(hero) for hero in heroes]
    blueprints = wargear_blueprints(unlocks)
    blueprint_index = {path: index for index, path in enumerate(blueprints)}
    xp = ", ".join(f"{value}u" for value in roster["required_xp_by_level"])
    hero_rows = []
    gear_rows = []
    for hero, gear in zip(heroes, unlocks):
        defaults = {path.lower() for path in hero["default_wargear"]}
        portrait = json.dumps(hero["portrait_image"])
        small_portrait = json.dumps(hero["portrait_image_small"])
        hero_rows.append(f"    {{{json.dumps(hero['blueprint'].lower())}, {portrait}, {small_portrait}, "
                         f"{len(gear_rows)}u, {len(gear)}u}},")
        for path, level in sorted(gear.items()):
            default = "true" if path in defaults else "false"
            gear_rows.append(f"    {{{blueprint_index[path]}u, {level}u, {default}}},")
    lines = [
        "constexpr unsigned kExperienceByLevel[] = {" + xp + "};",
        "constexpr const char* kWargearBlueprints[] = {",
        *(f"    {json.dumps(path)}," for path in blueprints),
        "};",
        "constexpr AuthoredWargear kHeroWargear[] = {",
        *gear_rows,
        "};",
        "constexpr AuthoredHero kHeroes[] = {",
        *hero_rows,
        "};",
        "constexpr AuthoredLevel kHeroLevels[][ARRAYSIZE(kExperienceByLevel) - 1] = {",
    ]
    for hero in heroes:
        lines.append("    {")
        for level in hero["levels"]:
            title = f"{level['title_ucs']}u"
            reward = blueprint_index.get(first_reward_blueprint(level), len(blueprints))
            lines.append(f"        {{{title}, {reward}u}},")
        lines.append("    },")
    lines.append("};")
    return ("\n".join(lines) + "\n").encode("ascii")


def build_retribution_roster(attrib_path: Path, fieldnames_path: Path, output: Path) -> dict:
    output = toolchain.preflight_output(output)
    rb2_pin = TABLE_PINS["megabinary"]
    fields_pin = TABLE_PINS["fieldnames"]
    rb2, rb2_fact, _ = toolchain.read_pinned(
        attrib_path, rb2_pin["bytes"], rb2_pin["sha256"], "LSS_ROSTER_RB2", rb2_pin["bytes"])
    fieldnames, fieldnames_fact, _ = toolchain.read_pinned(
        fieldnames_path, fields_pin["bytes"], fields_pin["sha256"], "LSS_ROSTER_FIELDNAMES", fields_pin["bytes"])
    names, records = attrib.read_megabinary(rb2)
    by_blueprint = dict(zip(names, records))
    key = TUNING_RECORD.lower()
    toolchain.require(key in by_blueprint, "LSS_ROSTER_TUNING_MISSING", key)
    offset, size = by_blueprint[key]
    keys = attrib.read_fieldnames(fieldnames)
    document = attrib.RbfDocument(rb2[offset:offset + size], keys, offset=offset)
    roster = {"schema": "lss-last-stand-roster-v1", **read_roster(document, include_small_portraits=True)}
    encoded = (json.dumps(roster, indent=2) + "\n").encode("utf-8")
    header = native_progression_header(roster)
    output = toolchain.create_output(output)
    target = output / "last_stand_roster.json"
    toolchain.write_new(target, encoded)
    native = output / LSS_NATIVE_HEADER
    toolchain.write_new(native, header)
    receipt = {
        "status": "PASS_SCOPED",
        "attrib": rb2_fact,
        "fieldnames": fieldnames_fact,
        "roster": {"path": str(target), "bytes": len(encoded), "sha256": toolchain.sha(encoded)},
        "native_header": {"path": str(native), "bytes": len(header), "sha256": toolchain.sha(header)},
        "hero_records": len(roster["heroes"]),
        "maximum_level": len(roster["required_xp_by_level"]) - 1,
        "scope": {"native_editor_binding": False, "installation_changed": False},
    }
    toolchain.write_new(output / "roster_receipt.json", (json.dumps(receipt, indent=2) + "\n").encode("utf-8"))
    return receipt


def main(argv=None) -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--attrib", required=True, type=Path)
    parser.add_argument("--fieldnames", required=True, type=Path)
    parser.add_argument("--output-dir", required=True, type=Path)
    args = parser.parse_args(argv)
    try:
        print(json.dumps(build_retribution_roster(args.attrib, args.fieldnames, args.output_dir)))
        return 0
    except (toolchain.Refusal, attrib.FormatError, OSError, ValueError) as exc:
        reason = exc.reason if isinstance(exc, toolchain.Refusal) else "LSS_ROSTER_INPUT_FAILED"
        print(json.dumps({"status": "REFUSED", "reason": reason, "detail": str(exc)}), file=sys.stderr)
        return 2


if __name__ == "__main__":
    raise SystemExit(main())
