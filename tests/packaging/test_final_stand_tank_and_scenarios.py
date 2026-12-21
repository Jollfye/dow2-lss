"""Integration checks for Final Stand scenario safe lookups, overlay SCAR guards, and tactics C++ header."""
from __future__ import annotations

import hashlib
from io import BytesIO
from pathlib import Path
import sys
from zipfile import ZipFile

import pytest

_TESTS_ROOT = Path(__file__).resolve().parents[1]
_PACKAGING_ROOT = Path(__file__).resolve().parents[2] / "packaging"
for _extra in (_TESTS_ROOT, _PACKAGING_ROOT):
    if str(_extra) not in sys.path:
        sys.path.insert(0, str(_extra))

from allure_helpers import allure, attach_json, check_eq, check_in, check_true  # noqa: E402
from final_stand import final_stand_mission, final_stand_scenarios  # noqa: E402
from tables import ai_tactics_header  # noqa: E402

STEAM_FS_ARCHIVES = Path(
    r"C:\Program Files (x86)\Steam\steamapps\common\Dawn of War II - Retribution\FinalStand\Archives"
)


@allure.epic("Match Execution & SCAR Runtime")
@allure.feature("Final Stand Scenario Packaging")
@allure.story("Safe Marker/EGroup Lookups & Arena Asset Aliases")
@allure.label("layer", "integration")
@allure.label("owner", "lss-packaging")
@allure.severity(allure.severity_level.NORMAL)
@allure.tag("python", "final-stand", "scenarios")
@allure.title("Scenario asset extractor injects safe marker/egroup guards, cinematics map, and atmosphere alias")
@allure.description(
    "When importing Final Stand arenas into LSSFS, missing map markers, entity groups, cinematics, or "
    "atmosphere presets must fall back cleanly instead of crashing SCAR startup.\n\n"
    "This test verifies that `read_scenario_assets`:\n\n"
    "1. injects `LssFsScenarioSafeLookupsInstalled` with guarded `Marker_FromName` and `EGroup_FromName` wrappers;\n"
    "2. builds `LssFsScenarioCinematics` aliasing `.nis` cinematics for the target scenario;\n"
    "3. rewrites `.atmospherepreset` references to `lssfs_`-prefixed local copies.\n\n"
    "**Technical terms:**\n\n"
    "1. `read_scenario_assets` — extracts and rewrites Final Stand scenario pak entries for LSSFS.\n"
    "2. `LssFsScenarioSafeLookupsInstalled` — Lua idempotency guard for wrapped `Marker_FromName` and `EGroup_FromName`.\n"
    "3. `LssFsScenarioCinematics` — Lua table remapping scenario `.nis` cinematic paths."
)
def test_scenario_assets_injects_safe_marker_and_egroup_guard() -> None:
    scenario = final_stand_scenarios.PAK_SCENARIO
    target_scenario = "survive_lssfs_calderis"

    with allure.step("Build synthetic Final Stand scenario pak ZIP"):
        buf = BytesIO()
        with ZipFile(buf, "w") as arc:
            for suffix in final_stand_scenarios.SCENARIO_FILES:
                content = (
                    b'LOAD_DATA = "Survive//Data//LS2//Waves.scar"\r\n'
                    b'ATMOSPHERE_WAVE_20 = "maps\\\\atmospheres\\\\survive01b.atmospherepreset"\r\n'
                    if suffix == ".scar"
                    else b"dummy"
                )
                arc.writestr(f"Data/{final_stand_scenarios.MAP_FOLDER}/{scenario}{suffix}", content)
            arc.writestr(f"Data/{final_stand_scenarios.LOADING_FOLDER}/{scenario}.dds", b"dds")
            arc.writestr(f"Data/{final_stand_scenarios.CINEMATICS_FOLDER}/final_wave_intro.nis", b"nis")
            arc.writestr(f"Data/{final_stand_scenarios.ATMOSPHERE_FOLDER}/survive01b.atmospherepreset", b"atmo")
        buf.seek(0)
        attach_json(
            "Synthetic scenario pak inputs",
            {
                "source_scenario": scenario,
                "target_scenario": target_scenario,
                "suffixes": list(final_stand_scenarios.SCENARIO_FILES),
            },
        )

    with allure.step("Read and transform scenario assets"):
        with ZipFile(buf, "r") as arc:
            assets = final_stand_scenarios.read_scenario_assets(arc, target_scenario)
        script_path = f"{final_stand_scenarios.MAP_FOLDER}/{target_scenario}.scar"
        script = assets[script_path].decode("ascii")
        attach_json(
            "Transformed scenario asset manifest",
            {"script_path": script_path, "asset_keys": sorted(assets.keys()), "script_bytes": len(script)},
        )

    with allure.step("Verify injected safe lookup wrappers and resource aliases"):
        check_in("Safe lookup install guard injected", "LssFsScenarioSafeLookupsInstalled", script)
        check_in("Marker_FromName safe wrapper injected", "Marker_FromName", script)
        check_in("EGroup_FromName safe wrapper injected", "EGroup_FromName", script)
        check_in("Cinematics alias table injected", "LssFsScenarioCinematics", script)
        check_in("Atmosphere preset rewritten to lssfs_ prefix", "lssfs_survive01b.atmospherepreset", script)


@allure.epic("Match Execution & SCAR Runtime")
@allure.feature("Final Stand Mission Overlay")
@allure.story("Embedded Modular SCAR Runtimes & Tank/Doppelganger Guards")
@allure.label("layer", "integration")
@allure.label("owner", "lss-packaging")
@allure.severity(allure.severity_level.CRITICAL)
@allure.tag("python", "final-stand", "scar")
@allure.title("Steam Final Stand mission overlay embeds all modular SCAR runtimes and safety guards")
@allure.description(
    "When building the LSSFS mission overlay from Steam's Final Stand archives, the generated Lua payload "
    "must bundle all shared ability, companion tactics, summoned vehicle, and doppelganger safety guards.\n\n"
    "This test verifies that `build_overlay_lua`:\n\n"
    "1. produces an overlay exceeding `10,000` bytes from pinned Steam `finalstand_data.sga` and `finalstand_attrib.sga`;\n"
    "2. installs all modular runtime guards (`LssAbilityRuntimeInstalled`, `LssAbilityTargetingInstalled`, "
    "`LssFsMissionRuntimeInstalled`, `LssFsSummonedVehiclesInstalled`, `LssAiCompanionTacticsInstalled`, "
    "`LssDoppelgangerRuntimeInstalled`);\n"
    "3. embeds position-targeted ability overrides (`plasma_grenade` range `30`, `drop_turret_missile`), "
    "autonomous summoned-vehicle handling, armor string guards, self-hero lookup guards, and `LssFsDoppelgangerNames`.\n\n"
    "**Technical terms:**\n\n"
    "1. `build_overlay_lua` — stitches donor Final Stand SCAR scripts with LSSFS modular runtime layers.\n"
    "2. `SummonedVehicleAutonomous` — SCAR hook enabling autonomous AI behavior on summoned tanks/vehicles.\n"
    "3. `LssFsDoppelgangerNames` — blueprint-to-name lookup used when rendering doppelganger clone identities."
)
def test_steam_fs_overlay_embeds_modular_scars_and_guards() -> None:
    data_arc = STEAM_FS_ARCHIVES / "finalstand_data.sga"
    attr_arc = STEAM_FS_ARCHIVES / "finalstand_attrib.sga"
    if not (data_arc.is_file() and attr_arc.is_file()):
        pytest.skip("Steam Final Stand archives not present")

    with allure.step("Build Final Stand mission overlay from Steam SGA donors"):
        donors, _ = final_stand_mission.read_data_archive_donors(data_arc)
        overlay, facts = final_stand_mission.build_overlay_lua(
            donors[final_stand_mission.PLAYER_SCRIPT][0],
            donors[final_stand_mission.SETUP_SCRIPT][0],
            donors[final_stand_mission.FS_RANDOM_HEROES.member][0],
            donors[final_stand_mission.FS_RANDOM_HEROES.member][1],
            donors[final_stand_mission.WAVE_MANAGER_SCRIPT][0],
            donors[final_stand_mission.ACTION_SCRIPT][0],
            attr_arc,
        )
        text = overlay.decode("utf-8")
        attach_json("Generated Steam FS overlay facts", facts)

    with allure.step("Verify overlay size and embedded modular SCAR runtime markers"):
        check_true(f"Overlay size ({facts['overlay_bytes']} bytes) exceeds 10000 bytes", facts["overlay_bytes"] > 10000)
        for marker in (
            "LssAbilityRuntimeInstalled",
            "LssAbilityTargetingInstalled",
            "LssFsMissionRuntimeInstalled",
            "LssFsSummonedVehiclesInstalled",
            "LssAiCompanionTacticsInstalled",
            "LssDoppelgangerRuntimeInstalled",
        ):
            check_in(f"Modular runtime marker {marker} present", marker, text)

    with allure.step("Verify ability targeting rules, vehicle autonomy, and hero/clone guards"):
        check_in(
            "Plasma grenade targeting override (range=30) embedded",
            r'["ability\\core\\race_marine\\plasma_grenade"] = {target="position", minRange=0, range=30}',
            text,
        )
        check_in(
            "Imperial Guard missile turret drop targeting override embedded",
            r'["ability\\core\\race_imperial_guard\\survive\\drop_turret_missile"] = {target="position"',
            text,
        )
        check_in("SummonedVehicleAutonomous symbol present", "SummonedVehicleAutonomous", text)
        check_in("Hero wargear armor string guard present", 'type(hero.wargear.armor) == "string"', text)
        check_in(
            "GetHero self.hero companion/loadout guard present",
            "if (self.hero ~= nil and (player == nil or player == self.player) and companion == nil and hostLoadout == nil) then return self.hero end",
            text,
        )
        check_in("LssFsDoppelgangerNames lookup present", "LssFsDoppelgangerNames[hero.data.blueprintString]", text)


@allure.epic("Match Execution & SCAR Runtime")
@allure.feature("AI Companion Tactics Header Sync")
@allure.story("Generated C++ SCAR Header Parity")
@allure.label("layer", "integration")
@allure.label("owner", "lss-packaging")
@allure.severity(allure.severity_level.CRITICAL)
@allure.tag("python", "scar", "codegen")
@allure.title("Checked-in ai_companion_tactics_scar.h matches combined SCAR source bytes")
@allure.description(
    "The native C++ runtime embeds the shared AI companion tactics SCAR script as a generated byte array header "
    "(`ai_companion_tactics_scar.h`). Drift between the `.scar` sources and the checked-in C++ header would cause "
    "in-game companion behavior to diverge from tested Lua sources.\n\n"
    "This test verifies that:\n\n"
    "1. `DEFAULT_HEADER` matches `render_ai_tactics_header(combined_tactics_source())` byte-for-byte;\n"
    "2. the combined SCAR source retains the `plasma_grenade` range-25 targeting entry;\n"
    "3. the rendered C++ header declares `kAiCompanionTacticsScar` and `kAiCompanionTacticsScarSize`.\n\n"
    "**Technical terms:**\n\n"
    "1. `ai_tactics_header` — code generator packing shared `.scar` modules into C++ byte arrays.\n"
    "2. `kAiCompanionTacticsScar` / `kAiCompanionTacticsScarSize` — embedded C++ byte array and length symbols."
)
def test_lss_ai_tactics_header_matches_scar_source() -> None:
    with allure.step("Render expected C++ header from combined SCAR sources and read checked-in header"):
        source = ai_tactics_header.combined_tactics_source()
        expected = ai_tactics_header.render_ai_tactics_header(source)
        actual = ai_tactics_header.DEFAULT_HEADER.read_text(encoding="ascii")
        attach_json(
            "SCAR-to-C++ header sync summary",
            {
                "header_path": ai_tactics_header.DEFAULT_HEADER.name,
                "source_bytes": len(source),
                "expected_sha256": hashlib.sha256(expected.encode("ascii")).hexdigest().upper(),
                "actual_sha256": hashlib.sha256(actual.encode("ascii")).hexdigest().upper(),
            },
        )

    with allure.step("Verify header parity, source targeting rule, and C++ symbol declarations"):
        check_eq("Checked-in C++ header matches freshly rendered SCAR header", actual, expected)
        check_in(
            "Combined SCAR source contains plasma_grenade targeting entry (range=25)",
            rb'["ability\\core\\race_marine\\plasma_grenade"] = {target="position", minRange=0, range=25}',
            source,
        )
        check_in("Header declares kAiCompanionTacticsScar byte array", "kAiCompanionTacticsScar", actual)
        check_in("Header declares kAiCompanionTacticsScarSize constant", "kAiCompanionTacticsScarSize", actual)


if __name__ == "__main__":
    raise SystemExit(pytest.main([__file__, "-v"]))
