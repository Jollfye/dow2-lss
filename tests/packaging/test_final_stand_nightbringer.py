"""Integration and module checks for Nightbringer summon assets and SGA5 compression rules."""
from __future__ import annotations

import configparser
import hashlib
import re
import struct
import sys
from pathlib import Path
from typing import Any

import pytest

_TESTS_ROOT = Path(__file__).resolve().parents[1]
_PACKAGING_ROOT = Path(__file__).resolve().parents[2] / "packaging"
for _extra in (_TESTS_ROOT, _PACKAGING_ROOT):
    if str(_extra) not in sys.path:
        sys.path.insert(0, str(_extra))

from allure_helpers import (  # noqa: E402
    allure,
    attach_json,
    check_eq,
    check_in,
    check_true,
    hide_params,
)
from final_stand import final_stand_nightbringer as actor  # noqa: E402
from generate_descriptor import transform_lssfs_direct, transform_lssfs_local  # noqa: E402
from movies import ui_archive  # noqa: E402
from tables.sga_index import ArchiveIndex, read_index  # noqa: E402

GAME = Path(r"C:\Program Files (x86)\Steam\steamapps\common\Dawn of War II - Retribution")


def _read_member_bytes(index: ArchiveIndex, path: str) -> bytes:
    matches = [item for item in index.members(directory_prefix=path.rpartition("/")[0]) if item.path == path]
    assert len(matches) == 1, f"Expected unique archive member for {path}, got {len(matches)}"
    item = matches[0]
    return index.read_payload(item, item.size)


@pytest.fixture(scope="module")
@allure.title("Final Stand Nightbringer and summon donor archives")
def nightbringer_donors(request: pytest.FixtureRequest) -> dict[str, Any]:
    fs_data_path = GAME / "finalstand/Archives/finalstand_data.sga"
    if not fs_data_path.is_file():
        pytest.skip("Final Stand donors unavailable")

    with allure.step("Load stock and Final Stand SGA donor archives"):
        stock = read_index(GAME / "GameAssets/Archives/005_data.sga", "DATA")
        fs_data = read_index(fs_data_path, "DATA")
        assets, specs, (necron_archive,) = actor.read_summon_assets([stock], fs_data)
        bundle: dict[str, Any] = {
            "stock": stock,
            "fs_data": fs_data,
            "assets": assets,
            "specs": specs,
            "necron_archive": necron_archive,
        }
        attach_json(
            "Loaded Nightbringer donor summary",
            {
                "necron_archive": necron_archive.path.name,
                "attrib_members": sorted(p for p, s in specs.items() if s["toc"] == "ATTRIB"),
                "data_members": sorted(p for p, s in specs.items() if s["toc"] == "DATA"),
            },
        )

    def cleanup() -> None:
        with allure.step("Release cached Nightbringer donor asset bundle"):
            bundle.clear()

    request.addfinalizer(cleanup)
    return bundle


@allure.epic("AI Companion & Clone Tactics")
@allure.feature("Nightbringer & Summon Assets")
@allure.story("Unified LSSFS Module Mount Order & Stock Attrib Parity")
@allure.label("layer", "integration")
@allure.label("owner", "lss-packaging")
@allure.severity(allure.severity_level.CRITICAL)
@allure.tag("python", "final-stand", "nightbringer")
@allure.title("LSSFS module keeps [attrib:common] byte-identical to stock and prepends LSSFS\\Data + LSSFS.sga in [data:common]")
@allure.description(
    "To preserve byte-exact Final Stand 0.81 `dataCRC` and `GetSyncToken` parity while supporting isolated "
    "native map staging (`LSSFS\\Data`) and UI/asset overlays (`LSSFS\\Archives\\LSSFS.sga`), the unified "
    "`LSSFS.module` descriptor must never modify `[attrib:common]`.\n\n"
    "This test verifies that:\n\n"
    "1. `transform_lssfs_direct` and `transform_lssfs_local` emit identical bytes (single unified descriptor);\n"
    "2. the raw `[attrib:common]` section is byte-identical to stock `finalstand.module` (zero `LSSFS.sga` mount);\n"
    "3. `[data:common]` prepends `folder.01 = LSSFS\\Data` ahead of `finalstand\\Data` and `GameAssets\\Data`, "
    "and prepends `archive.01 = LSSFS\\Archives\\LSSFS.sga` ahead of stock archives;\n"
    "4. all other non-`[global]` sections remain identical to stock `finalstand.module`.\n\n"
    "**Technical terms:**\n\n"
    "1. `transform_lssfs_direct` / `transform_lssfs_local` — emit the unified `[data:common]`-only `LSSFS.module`.\n"
    "2. `attrib:common` / `data:common` — Relic `.module` INI sections controlling attribute and data mount priority."
)
def test_lssfs_module_preserves_stock_attrib_and_mounts_data_folder_and_archive_first() -> None:
    module_path = GAME / "finalstand.module"
    if not module_path.is_file():
        pytest.skip("Final Stand module unavailable")

    def extract_raw_section(raw: bytes, name: str) -> bytes:
        pattern = rb"(?ms)^\[" + re.escape(name.encode("ascii")) + rb"\]\r?\n.*?(?=^\[[^\r\n]+\]\r?\n|\Z)"
        matches = list(re.finditer(pattern, raw))
        assert len(matches) == 1, f"Expected unique [{name}] section, got {len(matches)}"
        return matches[0].group()

    with allure.step("Transform Steam finalstand.module into unified LSSFS descriptor"):
        original = module_path.read_bytes()
        direct_bytes = transform_lssfs_direct(original)
        local_bytes = transform_lssfs_local(original)
        stock = configparser.ConfigParser(strict=False)
        direct = configparser.ConfigParser(strict=False)
        stock.read_string(original.decode("ascii"))
        direct.read_string(direct_bytes.decode("ascii"))

        def entries(section: configparser.SectionProxy, prefix: str) -> list[str]:
            return [value for key, value in section.items() if key.startswith(prefix)]

        attach_json(
            "Stock vs unified LSSFS module mount order",
            {
                "sections": direct.sections(),
                "data_folders": entries(direct["data:common"], "folder."),
                "data_first_archives": entries(direct["data:common"], "archive.")[:3],
                "attrib_folders": entries(direct["attrib:common"], "folder."),
                "attrib_archives": entries(direct["attrib:common"], "archive."),
            },
        )

    with allure.step("Verify unified bytes, byte-identical [attrib:common], and [data:common] mount order"):
        check_eq("transform_lssfs_local returns the same unified descriptor bytes as transform_lssfs_direct",
                 local_bytes, direct_bytes)
        check_eq("Section order matches stock finalstand.module", direct.sections(), stock.sections())
        check_eq(
            "Raw [attrib:common] section is byte-identical to stock finalstand.module",
            extract_raw_section(direct_bytes, "attrib:common"),
            extract_raw_section(original, "attrib:common"),
        )
        for section in stock.sections():
            if section not in ("global", "data:common"):
                check_eq(f"Section [{section}] matches stock finalstand.module",
                         dict(direct[section]), dict(stock[section]))
        check_eq(
            "[data:common] prepends folder.01 = LSSFS\\Data ahead of stock folders",
            entries(direct["data:common"], "folder."),
            ["LSSFS\\Data", *entries(stock["data:common"], "folder.")],
        )
        check_eq(
            "[data:common] prepends archive.01 = LSSFS\\Archives\\LSSFS.sga ahead of stock archives",
            entries(direct["data:common"], "archive."),
            ["LSSFS\\Archives\\LSSFS.sga", *entries(stock["data:common"], "archive.")],
        )


@allure.epic("AI Companion & Clone Tactics")
@allure.feature("Nightbringer & Summon Assets")
@allure.story("Nightbringer Portraits, Awakened Idle Audio & Zero ATTRIB Overrides")
@allure.label("layer", "integration")
@allure.label("owner", "lss-packaging")
@allure.severity(allure.severity_level.CRITICAL)
@allure.tag("python", "final-stand", "nightbringer")
@allure.title("Nightbringer summon assets emit DATA-only DDS portraits and idle audio with zero RBF overrides")
@allure.description(
    "Summoning the Nightbringer in Final Stand must display a dedicated HUD portrait and squad tab icon "
    "without touching the boss entity, animations, or any `.rbf` attribute files (which would break stock "
    "Final Stand 0.81 `dataCRC` / `GetSyncToken` parity), while restoring the stock Necron Overlord idle audio "
    "loop inside the awakened motiontree.\n\n"
    "This test verifies that:\n\n"
    "1. forbidden Nightbringer entity, squad `.rbf`, `.hkanim`, and stock `.motiontree` files are excluded;\n"
    "2. `read_summon_assets` emits matching 60x60 DXT5 `squad_tabs` crop plus full `icon_squads` and `portraits` "
    "textures for `fs_nightbringer`;\n"
    "3. the `ATTRIB` TOC manifest is completely empty (zero `.rbf` overrides) and `DATA` contains only "
    "`nightbringer.motiontree` plus the 9 summon `.dds` textures;\n"
    "4. `nightbringer.motiontree` preserves all non-`sfx_idle` chunks and restores the stock `sfx_idle` audio action.\n\n"
    "**Technical terms:**\n\n"
    "1. `read_summon_assets` — builds DATA-only DDS and motiontree summon assets from pinned SGA donors.\n"
    "2. `squad_tabs` — 60x60 DXT5 center-cropped HUD squad tab texture derived from an 84x84 icon.\n"
    "3. `FOLDMODL` / `FOLDACTC` / `DATAACTN` — Relic motiontree chunk tags containing `sfx_idle`."
)
def test_visible_actor_and_portrait_match_the_gameplay_case(nightbringer_donors: dict[str, Any]) -> None:
    stock: ArchiveIndex = nightbringer_donors["stock"]
    assets: dict[str, bytes] = nightbringer_donors["assets"]
    specs: dict[str, dict[str, Any]] = nightbringer_donors["specs"]
    necron_archive: ArchiveIndex = nightbringer_donors["necron_archive"]

    with allure.step("Verify Nightbringer source archive and forbidden asset/RBF exclusions"):
        forbidden_paths = (
            "simulation/attrib/ebps/core/race_necron/survive/necron_nightbringer.rbf",
            "simulation/attrib/sbps/core/race_necron/survive/necron_nightbringer.rbf",
            *(f"simulation/attrib/sbps/{blueprint}.rbf" for blueprint, *_rest in actor.PROTECTOR_PORTRAITS),
            "art/race_necron/troops/night_bringer/night_bringer.hkanim",
            "art/race_necron/troops/night_bringer/night_bringer.motiontree",
        )
        attach_json(
            "Nightbringer exclusion check",
            {
                "necron_archive": necron_archive.path.name.lower(),
                "forbidden_paths": list(forbidden_paths),
            },
        )
        check_eq("Donor archive filename equals race_necron.sga", necron_archive.path.name.lower(), "race_necron.sga")
        for forbidden in forbidden_paths:
            check_true(f"Forbidden asset excluded: {forbidden}", forbidden not in assets)
        check_eq(
            "Zero .rbf attribute files emitted in summon assets",
            [path for path in assets if path.lower().endswith(".rbf")],
            [],
        )

    with allure.step("Verify Nightbringer DDS textures and 60x60 DXT5 squad_tabs crop"):
        face = _read_member_bytes(stock, actor.FACE)
        tab_path = f"ui/textures/necron/squad_tabs/{actor.ICON}.dds"
        icon_path = f"ui/textures/necron/icon_squads/{actor.ICON}.dds"
        portrait_path = f"ui/textures/necron/portraits/{actor.ICON}.dds"
        tab = assets[tab_path]
        tab_dims = struct.unpack_from("<II", tab, 12)
        expected_crop = b"".join(face[128 + (y * 21 + 3) * 16 : 128 + (y * 21 + 18) * 16] for y in range(3, 18))
        attach_json(
            "Nightbringer DDS texture verification",
            {"tab_dimensions": list(tab_dims), "tab_bytes": len(tab), "face_bytes": len(face)},
        )
        check_eq(
            "Generated Nightbringer textures match actor.minion_images(face)",
            {k: assets[k] for k in (tab_path, icon_path, portrait_path)},
            actor.minion_images(face),
        )
        check_eq("squad_tabs DDS dimensions equal (60, 60)", tab_dims, (60, 60))
        check_eq("squad_tabs DXT5 payload matches 15x15 block center-crop", tab[128:], expected_crop)
        check_eq("icon_squads DDS matches donor face texture", assets[icon_path], face)
        check_eq("portraits DDS matches donor face texture", assets[portrait_path], face)

    with allure.step("Verify ATTRIB TOC is empty and DATA manifest contains only motiontree and summon textures"):
        expected_textures = {
            actor.AWAKENED_MOTION,
            *(f"ui/textures/necron/{folder}/{actor.ICON}.dds" for folder in ("squad_tabs", "portraits", "icon_squads")),
            *(
                f"ui/textures/{race}/{folder}/{icon}.dds"
                for _bp, _orig, race, icon, _face_pin in actor.PROTECTOR_PORTRAITS
                for folder in ("portraits", "squad_tabs")
            ),
        }
        actual_attrib = {path for path, spec in specs.items() if spec["toc"] == "ATTRIB"}
        actual_data = {path for path, spec in specs.items() if spec["toc"] == "DATA"}
        attach_json(
            "Generated ATTRIB and DATA asset manifests",
            {"attrib_paths": sorted(actual_attrib), "data_paths": sorted(actual_data)},
        )
        check_eq("ATTRIB TOC manifest is empty for dataCRC parity", actual_attrib, set())
        check_eq("DATA TOC manifest matches Nightbringer, motiontree, and minion textures", actual_data, expected_textures)

    with allure.step("Verify awakened Nightbringer motiontree chunk integrity and sfx_idle restoration"):
        updated = assets[actor.AWAKENED_MOTION]
        updated_sha = hashlib.sha256(updated).hexdigest().upper()
        awakened_raw = _read_member_bytes(necron_archive, actor.AWAKENED_MOTION)
        stock_raw = _read_member_bytes(stock, actor.STOCK_MOTION)
        (awakened_model,) = actor._blocks(awakened_raw[36:])
        (updated_model,) = actor._blocks(updated[36:])
        (stock_model,) = actor._blocks(stock_raw[36:])
        expected_other_tags = {
            b"FOLDMTRE",
            b"FOLDEVCT",
            b"DATADTBP",
            b"FOLDBBPC",
            b"FOLDHAVA",
            b"DATASTRT",
            b"DATACUAT",
        }
        awakened_other = [chunk for chunk in actor._blocks(actor._content(awakened_model)) if chunk[:8] != b"FOLDACTC"]
        updated_other = [chunk for chunk in actor._blocks(actor._content(updated_model)) if chunk[:8] != b"FOLDACTC"]
        updated_actions = actor._child(updated_model, b"FOLDACTC")
        awakened_actions = actor._child(awakened_model, b"FOLDACTC")
        updated_idle = actor._child(updated_actions, b"DATAACTN", b"sfx_idle")
        stock_idle = actor._child(actor._child(stock_model, b"FOLDACTC"), b"DATAACTN", b"sfx_idle")
        attach_json(
            "Awakened motiontree verification",
            {
                "motion_path": actor.AWAKENED_MOTION,
                "bytes": len(updated),
                "sha256": updated_sha,
                "non_action_tags": sorted(tag.decode("ascii") for tag in {c[:8] for c in updated_other}),
            },
        )
        check_eq("Updated motiontree size equals 12074 bytes", len(updated), 12074)
        check_eq(
            "Updated motiontree SHA-256 matches pinned checksum",
            updated_sha,
            "944D69AC7413EB67273E2484048D455DB36FFF369AE560A97F99452A80A769AA",
        )
        check_eq("Motiontree 36-byte header matches awakened donor", updated[:36], awakened_raw[:36])
        check_eq("Awakened root chunk tag equals FOLDMODL", awakened_model[:8], b"FOLDMODL")
        check_eq("Updated root chunk tag equals FOLDMODL", updated_model[:8], b"FOLDMODL")
        check_eq("Non-action sibling tags match expected 7 Relic chunk tags", {c[:8] for c in updated_other}, expected_other_tags)
        check_eq("Non-action sibling chunks remain byte-identical", updated_other, awakened_other)
        check_eq("Updated sfx_idle chunk matches stock motiontree", updated_idle, stock_idle)
        check_in(
            "Restored sfx_idle references nightbringer_loop audio",
            b"abilities\\necron\\nightbringer\\nightbringer_loop",
            updated_idle,
        )
        check_eq(
            "All non-sfx_idle action chunks remain byte-identical to awakened donor",
            [c for c in actor._blocks(actor._content(updated_actions)) if actor._label(c) != b"sfx_idle"],
            [c for c in actor._blocks(actor._content(awakened_actions)) if actor._label(c) != b"sfx_idle"],
        )


@allure.epic("AI Companion & Clone Tactics")
@allure.feature("Nightbringer & Summon Assets")
@allure.story("Summoned Minion Squad Icons & Portraits")
@allure.label("layer", "integration")
@allure.label("owner", "lss-packaging")
@allure.severity(allure.severity_level.NORMAL)
@allure.tag("python", "final-stand", "nightbringer")
@allure.title("Summoned minion portrait and cropped squad tab texture: {squad_subpath}")
@allure.description(
    "Final Stand summoned minion squads (Kroot Protector, Necron Immortals, Necron Warriors) must ship "
    "their true faction portraits and cropped squad tabs on the HUD while emitting zero `.rbf` overrides "
    "(icon_name is applied in memory at runtime by `LSSFS.dll`).\n\n"
    "This test verifies that for each summoned minion squad:\n\n"
    "1. no `.rbf` override is emitted for the squad blueprint;\n"
    "2. the generated `portraits` DDS matches the donor `icon_squads` artwork;\n"
    "3. the generated `squad_tabs` DDS carries a valid 60x60 DXT5 header and 15x15 block center-crop.\n\n"
    "**Technical terms:**\n\n"
    "1. `DXT5` — 4x4 block-compressed DDS pixel format (`16` bytes per block).\n"
    "2. `squad_tabs` — 60x60 (`15x15` blocks) center-cropped tab texture from an 84x84 (`21x21` blocks) source."
)
@pytest.mark.parametrize(
    ("squad_subpath", "race", "icon_name"),
    [
        ("race_tau/kroot_protector", "tau", "tau_kroot"),
        ("race_necron/survive/immortals", "necron", "necron_immortal"),
        ("race_necron/survive/warriors", "necron", "necron_warrior"),
    ],
)
def test_minion_squad_portrait_and_tab_textures(
    nightbringer_donors: dict[str, Any],
    squad_subpath: str,
    race: str,
    icon_name: str,
) -> None:
    fs_data: ArchiveIndex = nightbringer_donors["fs_data"]
    assets: dict[str, bytes] = nightbringer_donors["assets"]

    rbf_path = f"simulation/attrib/sbps/core/{squad_subpath}.rbf"
    folder = f"ui/textures/{race}"
    portrait_path = f"{folder}/portraits/{icon_name}.dds"
    tab_path = f"{folder}/squad_tabs/{icon_name}.dds"

    with allure.step("Verify zero RBF attribute override emitted for summon squad"):
        check_true(f"No RBF attribute override emitted for {rbf_path}", rbf_path not in assets)

    with allure.step("Inspect minion portrait and 60x60 DXT5 squad_tabs textures"):
        art = _read_member_bytes(fs_data, f"{folder}/icon_squads/{icon_name}.dds")
        tab = assets[tab_path]
        dds_header_nums = struct.unpack_from("<6I", tab, 8)
        dds_caps = struct.unpack_from("<I", tab, 108)
        expected_crop = b"".join(art[128 + (y * 21 + 3) * 16 : 128 + (y * 21 + 18) * 16] for y in range(3, 18))
        attach_json(
            "Minion DDS texture verification",
            {
                "portrait_path": portrait_path,
                "tab_path": tab_path,
                "dds_header_fields": list(dds_header_nums),
                "dds_caps": dds_caps[0],
                "fourcc": tab[84:88].decode("ascii", errors="replace"),
            },
        )
        with allure.step("Verify minion portrait and DXT5 center-crop"):
            check_eq("Portrait DDS matches donor icon_squads artwork", assets[portrait_path], art)
            check_eq("squad_tabs DDS header fields equal (0x81007, 60, 60, 3600, 0, 0)", dds_header_nums, (0x81007, 60, 60, 3600, 0, 0))
            check_eq("squad_tabs DDS caps equal (0x1000,)", dds_caps, (0x1000,))
            check_eq("squad_tabs DDS FourCC equals DXT5", tab[84:88], b"DXT5")
            check_eq("squad_tabs DXT5 payload matches 15x15 block center-crop", tab[128:], expected_crop)


@allure.epic("AI Companion & Clone Tactics")
@allure.feature("SGA5 Archive Compression Rules")
@allure.story("Buffer vs Stream Compression by Asset Extension")
@allure.label("layer", "module")
@allure.label("owner", "lss-packaging")
@allure.severity(allure.severity_level.NORMAL)
@allure.tag("python", "sga5", "archive")
@allure.title("SGA5 archive compression rule for .{asset_extension} ({expected_compression})")
@allure.description(
    "When packaging LSS or LSSFS `.sga` archives, Relic's SGA5 archive tool requires Havok animation assets "
    "to use `Buffer` compression while motiontrees, RBF attributes, SCAR scripts, and Flash GFX movies use "
    "`Stream` compression.\n\n"
    "This test verifies that:\n\n"
    "1. `BUFFER_COMPRESSED_EXTENSIONS` contains only `hkanim` and `hkx`;\n"
    "2. `ArchiveProfile.design()` emits `<CompressionRule ... CompressionType=\"Buffer\" />` for Havok assets "
    "and `CompressionType=\"Stream\"` for non-Havok assets.\n\n"
    "**Technical terms:**\n\n"
    "1. `BUFFER_COMPRESSED_EXTENSIONS` — frozenset of extensions requiring SGA5 `Buffer` compression.\n"
    "2. `ArchiveProfile.design()` — generates Relic `ArchiveDesign` XML passed to the SGA5 packer.\n"
    "3. `CompressionType` — SGA5 XML attribute (`Buffer` or `Stream`) governing asset decompression behavior."
)
@pytest.mark.parametrize(
    ("asset_extension", "sample_path", "expected_compression"),
    [
        ("hkanim", "art/race_necron/troops/night_bringer/night_bringer.hkanim", "Buffer"),
        ("hkx", "art/race_necron/troops/night_bringer/idle.hkx", "Buffer"),
        ("motiontree", "art/race_necron/troops/night_bringer/night_bringer.motiontree", "Stream"),
        ("rbf", "simulation/attrib/sbps/core/test.rbf", "Stream"),
        ("scar", "scenarios/mp/test.scar", "Stream"),
        ("gfx", "ui/movies/front_end/test.gfx", "Stream"),
    ],
)
@hide_params("sample_path", "expected_compression")
def test_buffer_compression_for_havok_animations_and_stream_for_other_assets(
    asset_extension: str,
    sample_path: str,
    expected_compression: str,
) -> None:
    expected_rule = (
        f'<CompressionRule Extensions="{asset_extension}" MinSize="-1" MaxSize="-1" '
        f'CompressionType="{expected_compression}" />'
    )

    with allure.step("Generate SGA5 ArchiveDesign XML for sample asset"):
        sample = ui_archive.ArchiveProfile(
            "Sample.sga",
            "Sample.sga",
            "0" * 64,
            0,
            "0" * 64,
            0,
            {"asset": {"path": sample_path, "bytes": 1, "sha256": "0" * 64}},
        )
        design_xml = sample.design().decode("ascii")
        attach_json(
            "SGA5 ArchiveDesign rule evaluation",
            {
                "extension": asset_extension,
                "sample_path": sample_path,
                "expected_compression": expected_compression,
                "expected_rule_xml": expected_rule,
                "buffer_extensions": sorted(ui_archive.BUFFER_COMPRESSED_EXTENSIONS),
            },
        )

    with allure.step("Verify extension classification and XML CompressionRule"):
        check_eq(
            "BUFFER_COMPRESSED_EXTENSIONS equals {'hkanim', 'hkx'}",
            ui_archive.BUFFER_COMPRESSED_EXTENSIONS,
            frozenset({"hkanim", "hkx"}),
        )
        if expected_compression == "Buffer":
            check_in(
                f".{asset_extension} is classified under BUFFER_COMPRESSED_EXTENSIONS",
                asset_extension,
                ui_archive.BUFFER_COMPRESSED_EXTENSIONS,
            )
        else:
            check_true(
                f".{asset_extension} is excluded from BUFFER_COMPRESSED_EXTENSIONS",
                asset_extension not in ui_archive.BUFFER_COMPRESSED_EXTENSIONS,
            )
        check_in(
            f"ArchiveDesign XML emits {expected_compression} rule for .{asset_extension}",
            expected_rule,
            design_xml,
        )


if __name__ == "__main__":
    raise SystemExit(pytest.main([__file__, "-v"]))
