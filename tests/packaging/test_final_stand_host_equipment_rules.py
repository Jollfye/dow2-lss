"""Module tests for Final Stand host weapon placement, requirements, and wargear presentation."""
from __future__ import annotations

from pathlib import Path
import sys
from typing import Callable

import pytest

_TESTS_ROOT = Path(__file__).resolve().parents[1]
_PACKAGING_ROOT = Path(__file__).resolve().parents[2] / "packaging"
for _extra in (_TESTS_ROOT, _PACKAGING_ROOT):
    if str(_extra) not in sys.path:
        sys.path.insert(0, str(_extra))

from allure_helpers import allure, attach_json, check_eq, check_in, check_true, hide_params  # noqa: E402
from final_stand.final_stand_roster import (  # noqa: E402
    FALLBACK_WARGEAR_DESCRIPTION_UCS,
    emit_equipment_requirements,
    filter_equipment_requirements,
    host_equipment_placement,
    host_gear_presentation,
)
from tables import retribution_attributes as attrib  # noqa: E402
from ui.codec import toolchain  # noqa: E402


class _FakeRbf:
    def __init__(self, tables: list[list[attrib.Field]], strings: list[str]) -> None:
        self._tables = tables
        self._strings = strings

    def fields(self, table_index: int) -> list[attrib.Field]:
        return self._tables[table_index]

    def field(self, table_index: int, name: str, kind: int | None = None) -> attrib.Field:
        matches = [field for field in self._tables[table_index] if field.name == name]
        if len(matches) != 1 or (kind is not None and matches[0].kind != kind):
            raise AssertionError(f"missing {name} (kind={kind}) in table {table_index}")
        return matches[0]

    def text(self, string_index: int) -> str:
        return self._strings[string_index]


def _make_doc() -> tuple[_FakeRbf, Callable[[str], int], Callable[[list[attrib.Field]], int]]:
    tables: list[list[attrib.Field]] = []
    strings: list[str] = []

    def add_string(value: str) -> int:
        if value not in strings:
            strings.append(value)
        return strings.index(value)

    def add_table(fields: list[attrib.Field]) -> int:
        idx = len(tables)
        tables.append(fields)
        return idx

    return _FakeRbf(tables, strings), add_string, add_table


@allure.epic("Hero Editor & Wargear")
@allure.feature("Final Stand Host Equipment Rules")
@allure.story("Weapon Slot Placement & Two-Handed Exclusivity")
@allure.label("layer", "module")
@allure.label("owner", "lss-packaging")
@allure.severity(allure.severity_level.CRITICAL)
@allure.tag("python", "final-stand", "wargear")
@allure.title("Host weapon slot placement: {scenario}")
@allure.description(
    "In the Last Stand hero editor, weapons map into either the main weapon slot or the off-hand slot, "
    "and two-handed exclusive weapons occupy only the main weapon slot.\n\n"
    "This test verifies that:\n\n"
    "1. weapon slots `0` and `1` map to `PrimaryWeapon` for both normal and exclusive weapons;\n"
    "2. non-exclusive slot `2` weapons map to `OffhandWeapon`;\n"
    "3. an exclusive weapon assigned to slot `2` (off-hand) is rejected with `toolchain.Refusal`.\n\n"
    "**Technical terms:**\n\n"
    "1. `host_equipment_placement` — packaging rule resolving RBF wargear category, slot, and exclusivity.\n"
    "2. `slot 0..2` — weapon slot indexes in Final Stand RBF wargear records.\n"
    "3. `exclusive` — boolean RBF flag indicating a two-handed weapon that locks the off-hand slot.\n"
    "4. `toolchain.Refusal` — packaging validation exception raised on invalid attribute layouts."
)
@pytest.mark.parametrize(
    ("scenario", "slot", "exclusive", "expected_placement"),
    [
        ("Slot 0 non-exclusive weapon maps to PrimaryWeapon", 0, 0, ("PrimaryWeapon", False)),
        ("Slot 0 exclusive weapon maps to PrimaryWeapon", 0, 1, ("PrimaryWeapon", True)),
        ("Slot 1 non-exclusive weapon maps to PrimaryWeapon", 1, 0, ("PrimaryWeapon", False)),
        ("Slot 1 exclusive weapon maps to PrimaryWeapon", 1, 1, ("PrimaryWeapon", True)),
        ("Slot 2 non-exclusive weapon maps to OffhandWeapon", 2, 0, ("OffhandWeapon", False)),
        ("Slot 2 exclusive weapon raises Refusal", 2, 1, None),
    ],
)
@hide_params("expected_placement")
def test_weapon_slots_map_zero_and_one_to_primary_and_two_to_offhand(
    scenario: str,
    slot: int,
    exclusive: int,
    expected_placement: tuple[str, bool] | None,
) -> None:
    with allure.step("Build synthetic weapon RBF record"):
        doc, add_string, add_table = _make_doc()
        empty_tbl = add_table([])
        gear = add_table(
            [
                attrib.Field("type", attrib.STRING, add_string("weapon"), 0),
                attrib.Field("slot", attrib.INTEGER, slot, 0),
                attrib.Field("exclusive", attrib.BOOLEAN, exclusive, 0),
                attrib.Field("multi_squads", attrib.TABLE, empty_tbl, 0),
            ]
        )
        attach_json(
            "Synthetic weapon RBF input",
            {
                "scenario": scenario,
                "type": "weapon",
                "slot": slot,
                "exclusive": bool(exclusive),
                "multi_squads_count": 0,
            },
        )

    with allure.step("Evaluate host_equipment_placement rule"):
        if expected_placement is None:
            with pytest.raises(toolchain.Refusal) as exc_info:
                host_equipment_placement(doc, gear)
            attach_json(
                "Refusal outcome",
                {"refused": True, "error": str(exc_info.value)},
            )
            with allure.step("Verify exclusive off-hand configuration is refused"):
                check_in(
                    "Refusal message identifies FS_HOST_WEAPON_PLACEMENT",
                    "FS_HOST_WEAPON_PLACEMENT",
                    str(exc_info.value),
                )
            return

        actual = host_equipment_placement(doc, gear)
        attach_json(
            "Resolved weapon placement",
            {"placement": actual[0], "exclusive": actual[1]},
        )
        with allure.step("Verify resolved weapon slot and exclusive flag"):
            check_eq(
                f"Resolved placement equals {expected_placement[0]!r}",
                actual[0],
                expected_placement[0],
            )
            check_eq(
                f"Resolved exclusive flag equals {expected_placement[1]}",
                actual[1],
                expected_placement[1],
            )


@allure.epic("Hero Editor & Wargear")
@allure.feature("Final Stand Host Equipment Rules")
@allure.story("Wargear Requirement Filtering & Expression Emission")
@allure.label("layer", "module")
@allure.label("owner", "lss-packaging")
@allure.severity(allure.severity_level.NORMAL)
@allure.tag("python", "final-stand", "wargear")
@allure.title("Equipment requirements filter non-wargear nodes and emit unary/binary expressions")
@allure.description(
    "Wargear equip rules in the hero editor evaluate boolean tag trees (AND, OR, NOT) while ignoring "
    "match-leveling or squad-type restrictions.\n\n"
    "This test verifies that:\n\n"
    "1. `filter_equipment_requirements` keeps all 5 tag/boolean requirement nodes (including empty, `usage`, "
    "`usage_and_display`, and `display` reasons) while dropping `required_squad_type` and `required_leveling`;\n"
    "2. `emit_equipment_requirements` starts emission at root index `0` and emits `Requirement::False` for "
    "empty inner expressions;\n"
    "3. multi-child `not`, binary `or`, and binary `and` nodes emit `Requirement::Not`, `Requirement::Any`, "
    "and nested `Requirement::All` rows accurately.\n\n"
    "**Technical terms:**\n\n"
    "1. `filter_equipment_requirements` — retains wargear tag and unary/binary expression fields.\n"
    "2. `emit_equipment_requirements` — serializes requirement AST nodes into C++ `Requirement` table rows.\n"
    "3. `Requirement::Not` / `Requirement::Any` / `Requirement::All` / `Requirement::False` — C++ requirement node opcodes."
)
def test_requirements_include_usage_empty_reasons_unary_false_and_binary() -> None:
    with allure.step("Build synthetic RBF requirement tree with unary, binary, and ignored fields"):
        doc, add_string, add_table = _make_doc()

        def req_tag(tag_name: str, reason: str) -> attrib.Field:
            return attrib.Field(
                "required_wargear_tag",
                attrib.TABLE,
                add_table(
                    [
                        attrib.Field("wargear_tag", attrib.STRING, add_string(tag_name), 0),
                        attrib.Field("reason", attrib.STRING, add_string(reason), 0),
                    ]
                ),
                0,
            )

        def req_unary(op: str, children: list[attrib.Field], reason: str) -> attrib.Field:
            return attrib.Field(
                "required_unary_expr",
                attrib.TABLE,
                add_table(
                    [
                        attrib.Field("operation", attrib.STRING, add_string(op), 0),
                        attrib.Field("requirements", attrib.TABLE, add_table(children), 0),
                        attrib.Field("reason", attrib.STRING, add_string(reason), 0),
                    ]
                ),
                0,
            )

        def req_binary(
            op: str, lhs: list[attrib.Field], rhs: list[attrib.Field], reason: str
        ) -> attrib.Field:
            return attrib.Field(
                "required_binary_expr",
                attrib.TABLE,
                add_table(
                    [
                        attrib.Field("operation", attrib.STRING, add_string(op), 0),
                        attrib.Field("requirements_lhs", attrib.TABLE, add_table(lhs), 0),
                        attrib.Field("requirements_rhs", attrib.TABLE, add_table(rhs), 0),
                        attrib.Field("reason", attrib.STRING, add_string(reason), 0),
                    ]
                ),
                0,
            )

        top_fields = [
            req_tag("techmarine_armour", ""),
            req_unary("not", [req_tag("apothecary_armour", ""), req_tag("power_armour", "usage")], "usage"),
            req_unary("not", [req_unary("or", [req_tag("a", "usage")], "usage")], "usage_and_display"),
            req_binary("or", [req_tag("default_armour", "")], [req_tag("techmarine_armour", "")], "usage"),
            req_binary("and", [req_tag("alpha", "usage"), req_tag("beta", "usage")], [req_tag("gamma", "")], "display"),
            attrib.Field("required_squad_type", attrib.TABLE, add_table([]), 0),
            attrib.Field("required_leveling", attrib.TABLE, add_table([]), 0),
        ]
        attach_json(
            "Top-level requirement field names",
            {"field_names": [field.name for field in top_fields]},
        )

    with allure.step("Filter requirement fields"):
        kept = filter_equipment_requirements(top_fields)
        attach_json(
            "Filtered requirement nodes",
            {"kept_count": len(kept), "kept_names": [field.name for field in kept]},
        )
        with allure.step("Verify non-wargear requirement nodes are excluded"):
            check_eq("Kept requirement node count equals 5", len(kept), 5)

    with allure.step("Emit C++ Requirement table rows"):
        tags = {"": 0}
        rows: list[str] = []
        first = emit_equipment_requirements(
            doc, kept, lambda name: tags.setdefault(name, len(tags)), rows
        )
        joined = "\n".join(rows)
        attach_json(
            "Emitted C++ requirement rows and tag table",
            {"first_index": first, "tags": tags, "rows": rows},
        )

        with allure.step("Verify emitted root index and boolean node encodings"):
            check_eq("Root emitted requirement index equals 0", first, 0)
            check_in("Requirement::False row emitted for empty sub-expression", "Requirement::False, 0u, 0u", joined)
            check_in(
                "techmarine_armour tag row emitted with resolved tag ID",
                f"Requirement::Tag, {tags['techmarine_armour']}u, 0u",
                joined,
            )
            check_true(
                "Multi-child NOT emits Requirement::Not with child count 2u",
                any("Requirement::Not," in row and ", 2u" in row for row in rows),
            )
            check_true(
                "Binary OR emits Requirement::Any with child count 2u",
                any("Requirement::Any," in row and ", 2u" in row for row in rows),
            )
            check_eq(
                "Binary AND emits 2 Requirement::All rows (LHS 2-item group + outer AND)",
                sum(1 for row in rows if "Requirement::All," in row),
                2,
            )


@allure.epic("Hero Editor & Wargear")
@allure.feature("Final Stand Host Equipment Rules")
@allure.story("Open Hero Wargear Description Fallbacks")
@allure.label("layer", "module")
@allure.label("owner", "lss-packaging")
@allure.severity(allure.severity_level.NORMAL)
@allure.tag("python", "final-stand", "wargear")
@allure.title("Host gear presentation applies fallback UCS descriptions only when empty and mapped")
@allure.description(
    "Some Final Stand open-hero accessories omit inline `description_strings` in their RBF records and "
    "must fall back to curated localized UCS IDs in the host gear presentation table.\n\n"
    "This test verifies that:\n\n"
    "1. known open-hero fallback wargear keys are registered in `FALLBACK_WARGEAR_DESCRIPTION_UCS`;\n"
    "2. a mapped item with empty `description_strings` emits its fallback UCS ID (`{65002024u}`);\n"
    "3. an unmapped closed-hero item with empty `description_strings` emits an empty list (`{}`);\n"
    "4. an item that already defines `description_strings` preserves its explicit UCS ID (`{9111111u}`).\n\n"
    "**Technical terms:**\n\n"
    "1. `FALLBACK_WARGEAR_DESCRIPTION_UCS` — mapping of blueprint paths to curated UCS description IDs.\n"
    "2. `host_gear_presentation` — formats C++ presentation rows for host wargear movies.\n"
    "3. `description_strings` — RBF sub-table listing UCS integer IDs for wargear tooltips."
)
def test_host_gear_presentation_fallback_for_empty_open_hero_descriptions() -> None:
    def make_gear(descs: list[int]) -> tuple[_FakeRbf, int]:
        doc, add_string, add_table = _make_doc()
        ui_tbl = add_table([attrib.Field("icon_name", attrib.STRING, add_string("icon_test"), 0)])
        desc_tbl = add_table([attrib.Field("description", attrib.INTEGER, d, 0) for d in descs])
        gear = add_table(
            [
                attrib.Field("type", attrib.STRING, add_string("accessory"), 0),
                attrib.Field("quality", attrib.STRING, add_string("epic"), 0),
                attrib.Field("name", attrib.INTEGER, 66702294, 0),
                attrib.Field("slot", attrib.INTEGER, 1, 0),
                attrib.Field("ui", attrib.TABLE, ui_tbl, 0),
                attrib.Field("race", attrib.STRING, add_string("racebps\\necron"), 0),
                attrib.Field("description_strings", attrib.TABLE, desc_tbl, 0),
            ]
        )
        return doc, gear

    valk_key = "wargear/wargear/core/race_imperial_guard/accessories/survive/acc_valk_reinforce"
    glyph_key = "wargear/wargear/core/race_necron/accessories_glyphs/survive/nec_glyph_combat"
    sister_key = "wargear/wargear/core/race_finalstand_sister/weapon/sister_rapier"

    with allure.step("Verify fallback UCS registry includes open-hero accessories"):
        attach_json("Registered fallback UCS mappings", FALLBACK_WARGEAR_DESCRIPTION_UCS)
        check_in("Imperial Guard Valkyrie accessory has fallback UCS ID", valk_key, FALLBACK_WARGEAR_DESCRIPTION_UCS)
        check_in("Necron Combat Glyph has fallback UCS ID", glyph_key, FALLBACK_WARGEAR_DESCRIPTION_UCS)

    with allure.step("Format gear with empty description_strings"):
        doc_empty, gear_empty = make_gear([])
        row_fallback = host_gear_presentation(doc_empty, gear_empty, glyph_key)
        row_closed = host_gear_presentation(doc_empty, gear_empty, sister_key)
        attach_json(
            "Empty description_strings formatting results",
            {"mapped_fallback_row": row_fallback, "unmapped_closed_row": row_closed},
        )
        with allure.step("Verify fallback applies only to mapped open-hero wargear"):
            check_in("Mapped Necron glyph receives fallback {65002024u}", "{65002024u}", row_fallback)
            check_in("Unmapped closed-hero item keeps empty description list {}", "{}", row_closed)

    with allure.step("Format mapped gear that already specifies explicit description_strings"):
        doc_existing, gear_existing = make_gear([9111111])
        row_existing = host_gear_presentation(doc_existing, gear_existing, glyph_key)
        attach_json("Explicit description_strings formatting result", {"existing_row": row_existing})
        with allure.step("Verify explicit UCS description ID is preserved"):
            check_in("Existing description ID {9111111u} is retained without override", "{9111111u}", row_existing)


if __name__ == "__main__":
    raise SystemExit(pytest.main([__file__, "-v"]))
