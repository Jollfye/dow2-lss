"""Check the standalone LSS and LSSFS native lobby catalog contracts."""
from __future__ import annotations

import importlib
import json
import re
import sys
from dataclasses import dataclass
from pathlib import Path
from unittest.mock import patch

import pytest

PUBLIC = Path(__file__).resolve().parents[2]
try:
    import launcher_resources
    import stage_helpers
    from allure_helpers import allure, attach_json, check_eq, check_false, check_true
    from final_stand import final_stand_package
except ImportError:  # pragma: no cover - direct script execution without pytest.ini
    for _extra in (PUBLIC / "tests", PUBLIC / "packaging", PUBLIC / "scripts"):
        if str(_extra) not in sys.path:
            sys.path.insert(0, str(_extra))
    launcher_resources = importlib.import_module("launcher_resources")
    stage_helpers = importlib.import_module("stage_helpers")
    _allure_helpers = importlib.import_module("allure_helpers")
    allure = _allure_helpers.allure
    attach_json = _allure_helpers.attach_json
    check_eq = _allure_helpers.check_eq
    check_false = _allure_helpers.check_false
    check_true = _allure_helpers.check_true
    final_stand_package = importlib.import_module("final_stand.final_stand_package")

_UTF16LE_BOM = b"\xff\xfe"


@dataclass(frozen=True)
class _ParsedUcsCatalog:
    bom: bytes
    has_trailing_crlf: bool
    rows: dict[str, str]


def _parse_ucs_catalog(data: bytes) -> _ParsedUcsCatalog:
    """Decode a UTF-16LE BOM (.ucs) localization table into ordered {id: text} rows."""
    bom = data[:2]
    entries = data[2:].decode("utf-16le").split("\r\n")
    has_trailing_crlf = entries[-1] == ""
    raw_entries = entries[:-1] if has_trailing_crlf else entries
    rows = dict(entry.split("\t", 1) for entry in raw_entries if entry)
    return _ParsedUcsCatalog(bom=bom, has_trailing_crlf=has_trailing_crlf, rows=rows)


@allure.epic("Storage, Launcher & Localization")
@allure.feature("Localization Catalogs")
@allure.story("LSSFS catalog translation sharing and ID isolation")
@allure.label("layer", "integration")
@allure.label("owner", "lss-packaging")
@allure.severity(allure.severity_level.CRITICAL)
@allure.tag("python", "localization", "lss", "lssfs")
@allure.title("LSSFS locale catalogs inherit shared translations and isolate IDs from LSS")
@allure.description(
    """In all 10 supported game languages, the Final Stand mod (`LSSFS`) displays its own lobby labels while reusing shared mode and selector strings from standalone `LSS`.

This test verifies that:

1. `LSSFS.ucs` covers the exact same set and order of languages as `LSS.ucs` and matches `install_manifest.h`;
2. every `LSSFS.ucs` file uses UTF-16LE with BOM, owns IDs `65002001..65002029` without colliding with `LSS` IDs, and inherits the 14 shared selector, invite-link, and host-indicator translations;
3. all 10 locales keep `LSSFS` `65002011` synchronized with `LSS` `65001001` (`"Start a match on the selected map."`), English/Russian `65002001`, `65002011`, `65001027`, and `65002029` match expected wording, and UI strings exclude slash-joined alternatives, `"2 players"` wording, `"LSS"` branding, and `"VANILLA"` references.

**Technical terms:**

1. `.ucs` — Relic UTF-16LE BOM (`0xFF 0xFE`) CRLF-delimited `<id>\\t<text>` localization catalog.
2. `65001001..65001027` — standalone `LSS` native lobby string ID range.
3. `65002001..65002029` — `LSSFS` native lobby string ID range.
4. `install_manifest.h` — compiled C++ launcher file list defining staged asset paths."""
)
def test_final_stand_catalogs_share_translations_and_own_their_ids() -> None:
    with allure.step("Load standalone LSS, Final Stand LSSFS, and install manifest paths"):
        standalone = {
            path.replace("LSS.ucs", "LSSFS.ucs"): data
            for _, path, data in stage_helpers.locale_rows()
        }
        final_stand = final_stand_package.localized_catalogs()
        manifest = (PUBLIC / "src/launcher/install/install_manifest.h").read_text(encoding="utf-8")
        fs_paths = re.findall(r'"(GameAssets/Locale/[^"/]+/LSSFS\.ucs)"', manifest)
        attach_json(
            "Locale catalog path comparison",
            {
                "standalone_mapped_paths": list(standalone),
                "final_stand_paths": list(final_stand),
                "manifest_lssfs_paths": fs_paths,
            },
        )
        check_eq("LSS and LSSFS cover identical ordered locale paths", list(final_stand), list(standalone))
        check_eq("LSSFS locale path order matches install_manifest.h", list(final_stand), fs_paths)

    expected_fs_ids = [str(ident) for ident in range(65002001, 65002030)]
    shared_lss_ids = (*range(65001007, 65001011), *range(65001002, 65001007))
    shared_invite_lss_ids = tuple(range(65001023, 65001027))
    shared_invite_fs_ids = tuple(range(65002025, 65002029))
    summary: list[dict[str, object]] = []

    with allure.step("Validate UTF-16LE encoding, ID ownership, and text rules for all 10 locales"):
        for path, data in final_stand.items():
            locale_name = path.split("/")[2]
            with allure.step(f"Verify {locale_name} catalog ({path})"):
                fs_cat = _parse_ucs_catalog(data)
                lss_cat = _parse_ucs_catalog(standalone[path])
                rows = fs_cat.rows
                base = lss_cat.rows

                check_eq("LSSFS catalog starts with UTF-16LE BOM", fs_cat.bom, _UTF16LE_BOM)
                check_true("LSSFS catalog ends with CRLF terminator", fs_cat.has_trailing_crlf)
                check_eq("LSS catalog starts with UTF-16LE BOM", lss_cat.bom, _UTF16LE_BOM)
                check_true("LSS catalog ends with CRLF terminator", lss_cat.has_trailing_crlf)
                check_eq("LSSFS owns IDs 65002001..65002029", list(rows), expected_fs_ids)
                check_false(
                    "LSSFS string IDs do not overlap with LSS string IDs",
                    bool(rows.keys() & base.keys()),
                )
                check_eq(
                    "LSSFS rows 65002002..65002010 match the 9 shared LSS translations",
                    list(rows.values())[1:10],
                    [base[str(ident)] for ident in shared_lss_ids],
                )
                check_eq(
                    "LSSFS rows 65002025..65002028 match the 4 shared LSS invite-link translations",
                    [rows[str(ident)] for ident in shared_invite_fs_ids],
                    [base[str(ident)] for ident in shared_invite_lss_ids],
                )
                check_eq(
                    "LSSFS row 65002029 matches LSS row 65001027 host indicator tooltip",
                    rows["65002029"],
                    base["65001027"],
                )
                is_english = path == "GameAssets/Locale/English/LSSFS.ucs"
                check_eq(
                    "LSSFS row 65002011 matches LSS row 65001001 unified Start tooltip",
                    rows["65002011"],
                    base["65001001"],
                )
                check_eq(
                    "English-only Start tooltip text matches expected English phrasing",
                    rows["65002011"] == "Start a match on the selected map.",
                    is_english,
                )
                if is_english:
                    check_eq(
                        "English map prompt matches expected phrasing",
                        rows["65002001"],
                        "Choose a map and press Start to begin.",
                    )
                    check_eq(
                        "English host indicator tooltip matches expected phrasing",
                        rows["65002029"],
                        "Party host indicator.",
                    )
                if path == "GameAssets/Locale/Russian/LSSFS.ucs":
                    check_eq(
                        "Russian map prompt matches expected phrasing",
                        rows["65002001"],
                        "Выберите карту и нажмите Начать.",
                    )
                    check_eq(
                        "Russian Start tooltip matches expected phrasing",
                        rows["65002011"],
                        "Начать матч на выбранной карте.",
                    )
                    check_eq(
                        "Russian host indicator tooltip matches expected phrasing",
                        rows["65002029"],
                        "Индикатор хоста лобби.",
                    )

                lss_slash_violations = [
                    ident for ident in (*range(65001012, 65001023), 65001027) if re.search(r"\S/\S", base[str(ident)])
                ]
                check_eq("LSS strings 65001012..65001022 and 65001027 contain no slash-joined pairs", lss_slash_violations, [])
                check_false("LSS string 65001020 omits '2 players'", "2 players" in base["65001020"])

                checked_fs_ids = (*range(65002012, 65002023), 65002023, 65002024, *shared_invite_fs_ids, 65002029)
                empty_fs = [ident for ident in checked_fs_ids if not rows[str(ident)]]
                lss_brand_fs = [ident for ident in checked_fs_ids if re.search(r"\bLSS\b", rows[str(ident)])]
                vanilla_fs = [ident for ident in checked_fs_ids if "VANILLA" in rows[str(ident)].upper()]
                slash_fs = [ident for ident in checked_fs_ids if re.search(r"\S/\S", rows[str(ident)])]
                check_eq("Checked LSSFS strings are all non-empty", empty_fs, [])
                check_eq("Checked LSSFS strings contain no 'LSS' brand token", lss_brand_fs, [])
                check_eq("Checked LSSFS strings contain no 'VANILLA' token", vanilla_fs, [])
                check_eq("Checked LSSFS strings contain no slash-joined pairs", slash_fs, [])

                summary.append(
                    {
                        "locale": locale_name,
                        "path": path,
                        "lssfs_row_count": len(rows),
                        "lss_row_count": len(base),
                        "is_english_tooltip": is_english,
                    }
                )
        attach_json("LSSFS locale catalog validation summary", summary)


@allure.epic("Storage, Launcher & Localization")
@allure.feature("Localization Catalogs")
@allure.story("LSS catalog install manifest order and ID range")
@allure.label("layer", "integration")
@allure.label("owner", "lss-packaging")
@allure.severity(allure.severity_level.CRITICAL)
@allure.tag("python", "localization", "lss")
@allure.title("LSS locale catalogs match compiled install manifest order and contiguous IDs")
@allure.description(
    """When the installer deploys localized lobby text for standalone `LSS`, each language `.ucs` file must be staged in the exact order compiled into the installer manifest and carry the complete `65001001..65001027` string range.

This test verifies that:

1. generated `LSS.ucs` paths match the `install_manifest.h` sequence;
2. every staged catalog begins with a UTF-16LE BOM, ends with a CRLF terminator, and defines contiguous numeric IDs `65001001..65001027`.

**Technical terms:**

1. `install_manifest.h` — compiled C++ installer manifest listing `GameAssets/Locale/<lang>/LSS.ucs` targets.
2. `stage_helpers.locale_rows()` — packaging helper returning staged locale paths and raw `.ucs` payloads."""
)
def test_catalogs_match_the_compiled_install_path_order() -> None:
    with allure.step("Compare generated LSS.ucs paths against install_manifest.h"):
        manifest = (PUBLIC / "src/launcher/install/install_manifest.h").read_text(encoding="utf-8")
        install_paths = re.findall(r'"(GameAssets/Locale/[^"/]+/LSS\.ucs)"', manifest)
        rows = stage_helpers.locale_rows()
        staged_paths = [path for _, path, _ in rows]
        attach_json(
            "LSS install manifest vs staged catalog paths",
            {"install_manifest_paths": install_paths, "staged_paths": staged_paths},
        )
        check_eq("Staged LSS.ucs path order matches install_manifest.h", staged_paths, install_paths)

    expected_ids = list(range(65001001, 65001028))
    parsed_summary: list[dict[str, object]] = []
    with allure.step("Verify BOM, trailing CRLF, and contiguous ID range across all LSS catalogs"):
        for _, path, data in rows:
            locale_name = path.split("/")[2]
            with allure.step(f"Verify {locale_name} catalog ({path})"):
                parsed = _parse_ucs_catalog(data)
                ids = [int(ident) for ident in parsed.rows]
                check_eq("Catalog starts with UTF-16LE BOM", parsed.bom, _UTF16LE_BOM)
                check_true("Catalog ends with trailing CRLF terminator", parsed.has_trailing_crlf)
                check_eq("Catalog defines contiguous IDs 65001001..65001027", ids, expected_ids)
                non_empty_invites = all(bool(parsed.rows.get(str(ident))) for ident in range(65001023, 65001028))
                check_true("Invite-link and host-indicator strings 65001023..65001027 are non-empty", non_empty_invites)
                parsed_summary.append({"locale": locale_name, "path": path, "count": len(ids)})
        attach_json("LSS catalog ID verification summary", parsed_summary)


@allure.epic("Storage, Launcher & Localization")
@allure.feature("Localization Catalogs")
@allure.story("Missing translation fallback rejection")
@allure.label("layer", "integration")
@allure.label("owner", "lss-packaging")
@allure.severity(allure.severity_level.NORMAL)
@allure.tag("python", "localization", "negative-control")
@allure.title("Release staging rejects a catalog that falls back to an English row")
@allure.description(
    """A release build must not silently ship untranslated English text inside a non-English lobby catalog.

This test verifies that:

1. removing French translation `65001007` causes `catalog_bytes()` to report `[65001007]` missing and emit the English fallback `"RANDOM"`;
2. `stage_helpers.locale_rows()` refuses the incomplete catalog with `LOCALE_MISSING_TRANSLATION:fr:65001007`.

**Technical terms:**

1. `catalog_bytes()` — builds raw UTF-16LE `.ucs` bytes and reports missing translation IDs.
2. `LOCALE_MISSING_TRANSLATION` — fail-closed packaging error emitted when any non-English row uses fallback text."""
)
def test_release_refuses_a_fallback_row() -> None:
    with allure.step("Remove French row 65001007 and generate fallback catalog bytes"):
        catalog = stage_helpers.module(PUBLIC / "scripts/lss_locale_catalogs.py", "lss_locale_catalogs")
        english, translations = catalog.source_catalogs()
        del translations["fr"]["65001007"]
        data, missing = catalog.catalog_bytes("fr", english, translations)
        parsed = _parse_ucs_catalog(data)
        attach_json(
            "Injected missing translation state",
            {"locale": "fr", "missing_ids": missing, "fallback_65001007": parsed.rows.get("65001007")},
        )
        check_eq("catalog_bytes reports missing ID [65001007]", missing, [65001007])
        check_true(
            "Fallback row emits 65001007\\tRANDOM\\r\\n in UTF-16LE payload",
            "65001007\tRANDOM\r\n" in data[2:].decode("utf-16le"),
        )

    with (
        allure.step("Verify stage_helpers.locale_rows() rejects missing translation"),
        patch.object(catalog, "source_catalogs", return_value=(english, translations)),
        patch.object(stage_helpers, "module", return_value=catalog),
    ):
        with pytest.raises(ValueError, match=r"^LOCALE_MISSING_TRANSLATION:fr:65001007$") as exc_info:
            stage_helpers.locale_rows()
        check_eq(
            "Raised error matches LOCALE_MISSING_TRANSLATION:fr:65001007",
            str(exc_info.value),
            "LOCALE_MISSING_TRANSLATION:fr:65001007",
        )


@allure.epic("Storage, Launcher & Localization")
@allure.feature("Localization Catalogs")
@allure.story("Locale catalog install order mismatch rejection")
@allure.label("layer", "integration")
@allure.label("owner", "lss-packaging")
@allure.severity(allure.severity_level.NORMAL)
@allure.tag("python", "localization", "negative-control")
@allure.title("Release staging rejects reordered locale language lists")
@allure.description(
    """Staged localization files must stay aligned with the fixed language order compiled into the native installer.

This test verifies that swapping two languages in `lss_locale_catalogs.LANGUAGES` causes `stage_helpers.locale_rows()` to raise `LOCALE_ORDER`.

**Technical terms:**

1. `LANGUAGES` — ordered tuple of locale codes defined in `scripts/lss_locale_catalogs.py`.
2. `LOCALE_ORDER` — packaging validation error raised when locale ordering drifts from the installer manifest."""
)
def test_release_refuses_a_different_install_order() -> None:
    with allure.step("Swap two languages in catalog.LANGUAGES"):
        catalog = stage_helpers.module(PUBLIC / "scripts/lss_locale_catalogs.py", "lss_locale_catalogs")
        languages = list(catalog.LANGUAGES)
        languages[1], languages[2] = languages[2], languages[1]
        attach_json("Reordered language sequence", {"languages": languages})

    with (
        allure.step("Verify stage_helpers.locale_rows() raises LOCALE_ORDER"),
        patch.object(catalog, "LANGUAGES", languages),
        patch.object(stage_helpers, "module", return_value=catalog),
    ):
        with pytest.raises(ValueError, match=r"^LOCALE_ORDER$") as exc_info:
            stage_helpers.locale_rows()
        check_eq("Raised error matches LOCALE_ORDER", str(exc_info.value), "LOCALE_ORDER")


@allure.epic("Storage, Launcher & Localization")
@allure.feature("Localization Catalogs")
@allure.story("Launcher resource staging and archive hash pinning")
@allure.label("layer", "integration")
@allure.label("owner", "lss-packaging")
@allure.severity(allure.severity_level.CRITICAL)
@allure.tag("python", "localization", "launcher", "security")
@allure.title("Launcher resource bundler stages all locales, transforms descriptor, and enforces archive hash pins")
@allure.description(
    """When packaging the launcher executable, all 10 locale catalogs, the `LSS.sga` archive, and the transformed `LSS.module` descriptor must be embedded with strict hash verification.

This test verifies that:

1. `retribution_resources()` embeds every `.ucs` catalog, the pinned `LSS.sga` payload, and the transformed `LSS.module` descriptor;
2. a mismatched archive payload triggers `ACCEPTED_NONNATIVE_HASH_MISMATCH:LSS/Archives/LSS.sga`.

**Technical terms:**

1. `retribution_resources()` — packages embedded launcher resources from staged files.
2. `transform_lss` — transforms a stock `DOW2.module` descriptor into `LSS.module`.
3. `ACCEPTED_NONNATIVE_HASH_MISMATCH` — fail-closed integrity error when `LSS.sga` bytes diverge from the pinned hash."""
)
def test_launcher_resources_stages_catalogs_and_pins_archive() -> None:
    rows = stage_helpers.locale_rows()
    archive = PUBLIC / "out/LSS.sga"
    game = PUBLIC / "out/game"
    contents = {
        stage_helpers.INSTALL_MANIFEST: stage_helpers.INSTALL_MANIFEST.read_bytes(),
        archive: b"fixture archive",
        game / "DOW2.module": b"fixture descriptor",
    }

    with (
        allure.step("Build staged launcher resources using fixture archive and descriptor"),
        patch.object(stage_helpers, "checked_path", side_effect=lambda path, _: path),
        patch.object(stage_helpers, "read_file", side_effect=contents.__getitem__),
        patch.object(stage_helpers, "match_ref") as match_ref,
        patch.object(launcher_resources, "transform_lss", return_value=b"transformed") as transform,
    ):
        resources = launcher_resources.retribution_resources(game, archive)
        attach_json(
            "Staged launcher resource keys",
            {"resource_count": len(resources), "keys": sorted(resources)},
        )
        check_eq("match_ref helper called once", match_ref.call_count, 1)
        transform.assert_called_once_with(b"fixture descriptor")
        mismatched_locales = [path for _, path, data in rows if resources.get(path) != data]
        check_eq("All staged locale catalog bytes match source rows", mismatched_locales, [])
        check_eq("LSS.sga payload matches fixture bytes", resources["LSS/Archives/LSS.sga"], b"fixture archive")
        check_eq("LSS.module matches transformed descriptor", resources["LSS.module"], b"transformed")

    with (
        allure.step("Verify mismatched LSS.sga payload raises ACCEPTED_NONNATIVE_HASH_MISMATCH"),
        patch.object(stage_helpers, "checked_path", side_effect=lambda path, _: path),
        patch.object(stage_helpers, "read_file", return_value=b"bad archive"),
    ):
        with pytest.raises(
            ValueError,
            match=r"^ACCEPTED_NONNATIVE_HASH_MISMATCH:LSS/Archives/LSS\.sga$",
        ) as exc_info:
            launcher_resources.retribution_resources(game, archive)
        check_eq(
            "Raised error matches ACCEPTED_NONNATIVE_HASH_MISMATCH:LSS/Archives/LSS.sga",
            str(exc_info.value),
            "ACCEPTED_NONNATIVE_HASH_MISMATCH:LSS/Archives/LSS.sga",
        )


@allure.epic("Storage, Launcher & Localization")
@allure.feature("Localization Catalogs")
@allure.story("C++ LobbyTextCatalog resource ID and English fallback parity")
@allure.label("layer", "integration")
@allure.label("owner", "lss-packaging")
@allure.severity(allure.severity_level.CRITICAL)
@allure.tag("python", "localization", "cpp")
@allure.title("C++ LobbyTextCatalog constants and fallbacks match UCS invite-link and Start tooltip strings")
@allure.description(
    """When native `.ucs` resources are absent or fail lookup, `LobbyTextCatalog` falls back to compiled English constants that must remain synchronized with the `.ucs` source catalogs.

This test verifies that:

1. `src/ui/lobby/lobby_text_catalog.h` declares the exact invite-link `.ucs` IDs (`65001023..65001026`, `65002025..65002028`) and matching English fallback constants;
2. `src/ui/lobby/lobby_text_catalog.cpp` declares the matching unified Start tooltip English fallback (`"Start a match on the selected map."`).

**Technical terms:**

1. `lobby_text_catalog.h` — C++ header declaring invite-link `.ucs` IDs and English fallback constants.
2. `kLobbyLocaleFallbacks` — compiled fallback table in `lobby_text_catalog.cpp`."""
)
def test_cpp_lobby_text_catalog_parity() -> None:
    with allure.step("Verify C++ lobby_text_catalog.h and .cpp match UCS IDs and English fallbacks"):
        header = (PUBLIC / "src/ui/lobby/lobby_text_catalog.h").read_text(encoding="utf-8")
        source = (PUBLIC / "src/ui/lobby/lobby_text_catalog.cpp").read_text(encoding="utf-8")
        expected_patterns = (
            ("kLssCopyLinkTooltipId = 65001023u", r"kLssCopyLinkTooltipId\s*=\s*65001023u"),
            ("kLssLinkCopiedTooltipId = 65001024u", r"kLssLinkCopiedTooltipId\s*=\s*65001024u"),
            ("kLssStaleLobbyTitleId = 65001025u", r"kLssStaleLobbyTitleId\s*=\s*65001025u"),
            ("kLssStaleLobbyBodyId = 65001026u", r"kLssStaleLobbyBodyId\s*=\s*65001026u"),
            ("kLssFsCopyLinkTooltipId = 65002025u", r"kLssFsCopyLinkTooltipId\s*=\s*65002025u"),
            ("kLssFsLinkCopiedTooltipId = 65002026u", r"kLssFsLinkCopiedTooltipId\s*=\s*65002026u"),
            ("kLssFsStaleLobbyTitleId = 65002027u", r"kLssFsStaleLobbyTitleId\s*=\s*65002027u"),
            ("kLssFsStaleLobbyBodyId = 65002028u", r"kLssFsStaleLobbyBodyId\s*=\s*65002028u"),
            ("kCopyLinkTooltipFallback matches English", r'kCopyLinkTooltipFallback\[\]\s*=\s*L"Copy invite link"'),
            ("kLinkCopiedTooltipFallback matches English", r'kLinkCopiedTooltipFallback\[\]\s*=\s*L"Link copied!"'),
            ("kStaleLobbyTitleFallback matches English", r'kStaleLobbyTitleFallback\[\]\s*=\s*L"Lobby Unavailable"'),
            (
                "kStaleLobbyBodyFallback matches English",
                r'kStaleLobbyBodyFallback\[\]\s*=\s*\r?\n\s*L"This lobby no longer exists or is already closed\."',
            ),
        )
        matched = {}
        for label, pattern in expected_patterns:
            hit = re.search(pattern, header) is not None
            matched[label] = hit
            check_true(f"lobby_text_catalog.h declares {label}", hit)

        start_fb = 'L"Start a match on the selected map."' in source
        matched["kLobbyLocaleFallbacks[2] unified Start tooltip"] = start_fb
        check_true("lobby_text_catalog.cpp declares unified Start English fallback", start_fb)
        attach_json("C++ LobbyTextCatalog parity checks", matched)

    with allure.step("Verify localization catalogs avoid Scaleform-unsupported typographic quotes"):
        bad_quotes = tuple("«»„“”")
        loc_dir = PUBLIC / "assets/shared/localization"
        violations: list[dict[str, str]] = []
        for entry in json.loads((loc_dir / "tooltips.json").read_text(encoding="utf-8")).get("entries", []):
            text = str(entry.get("text", ""))
            if any(q in text for q in bad_quotes):
                violations.append({"file": "tooltips.json", "id": str(entry.get("id", "")), "text": text})
        for key, value in json.loads((loc_dir / "ui_labels.json").read_text(encoding="utf-8")).items():
            text = str(value)
            if any(q in text for q in bad_quotes):
                violations.append({"file": "ui_labels.json", "id": str(key), "text": text})
        for lang, table in json.loads((loc_dir / "translations.json").read_text(encoding="utf-8")).get("translations", {}).items():
            for key, value in table.items():
                text = str(value)
                if any(q in text for q in bad_quotes):
                    violations.append({"file": f"translations.json:{lang}", "id": str(key), "text": text})
        check_eq("All 10-locale JSON strings exclude Scaleform-unsupported quotes", violations, [])


if __name__ == "__main__":
    raise SystemExit(pytest.main([__file__, "-v"]))
