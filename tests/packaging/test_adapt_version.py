#!/usr/bin/env python3
"""Offline integration tests for scripts/adapt_version.py."""

from __future__ import annotations

import hashlib
import importlib
import io
import json
import struct
import sys
import tempfile
import zipfile
import zlib
from contextlib import redirect_stdout
from dataclasses import dataclass
from pathlib import Path
from typing import Any

import pytest

try:
    import adapt_version
    from allure_helpers import (
        allure,
        attach_json,
        check_eq,
        check_in,
        check_true,
    )
    from game_input_profile import ArchiveInput
except ImportError:  # pragma: no cover - direct script execution without pytest.ini
    _tests_dir = Path(__file__).resolve().parents[1]
    _pub_dir = _tests_dir.parent
    for _extra in (_tests_dir, _pub_dir / "scripts", _pub_dir / "packaging"):
        _text = str(_extra)
        if _text not in sys.path:
            sys.path.insert(0, _text)
    adapt_version = importlib.import_module("adapt_version")
    _allure_helpers = importlib.import_module("allure_helpers")
    allure = _allure_helpers.allure
    attach_json = _allure_helpers.attach_json
    check_eq = _allure_helpers.check_eq
    check_in = _allure_helpers.check_in
    check_true = _allure_helpers.check_true
    ArchiveInput = importlib.import_module("game_input_profile").ArchiveInput

_TESTS_ROOT = Path(__file__).resolve().parents[1]
_PUBLIC_ROOT = _TESTS_ROOT.parent


def _make_pe32(*, is_dll: bool, payload: bytes = b"\x00" * 32) -> bytes:
    lfanew = 0x40
    characteristics = 0x2102 if is_dll else 0x0102
    dos = bytearray(lfanew)
    dos[0:2] = b"MZ"
    struct.pack_into("<i", dos, 60, lfanew)
    nt = b"PE\x00\x00" + struct.pack("<HHIIIHH", 0x014C, 1, 0, 0, 0, 0x00E0, characteristics)
    opt = struct.pack("<H", 0x010B) + bytes(0x00E0 - 2)
    return bytes(dos) + nt + opt + payload


def _make_sga(payload: bytes = b"dummy-sga") -> bytes:
    return b"_ARCHIVE" + payload


def _make_sga5(alias: str, files: dict[str, bytes]) -> bytes:
    """Build a minimal uncompressed SGA5 archive accepted by tables.sga_index."""
    grouped: dict[str, list[tuple[str, bytes]]] = {}
    for raw_path, payload in sorted(files.items()):
        norm = raw_path.replace("\\", "/").lower()
        if "/" in norm:
            folder, basename = norm.rsplit("/", 1)
        else:
            folder, basename = "", norm
        grouped.setdefault(folder, []).append((basename, payload))

    data_blob = bytearray()
    name_blob = bytearray()

    def add_name(text: str) -> int:
        offset = len(name_blob)
        name_blob.extend(text.encode("ascii") + b"\x00")
        return offset

    dir_records: list[bytes] = []
    file_records: list[bytes] = []
    for folder, entries in grouped.items():
        folder_name_offset = add_name(folder)
        first_idx = len(file_records)
        for basename, payload in entries:
            name_offset = add_name(basename)
            prefix = basename.encode("ascii").ljust(256, b"\x00") + struct.pack("<I", zlib.crc32(payload) & 0xFFFFFFFF)
            data_blob.extend(prefix)
            relative = len(data_blob)
            data_blob.extend(payload)
            file_records.append(struct.pack("<IIIIIH", name_offset, relative, len(payload), len(payload), 0, 0))
        end_idx = len(file_records)
        dir_records.append(struct.pack("<IHHHH", folder_name_offset, 0, 0, first_idx, end_idx))

    toc_offset = 24
    alias_bytes = alias.encode("ascii")
    toc_entry = struct.pack("<64s64s5H", alias_bytes, alias_bytes, 0, len(dir_records), 0, len(file_records), 0)
    dirs_offset = toc_offset + len(toc_entry)
    files_offset = dirs_offset + 12 * len(dir_records)
    names_offset = files_offset + 22 * len(file_records)
    index_header = struct.pack(
        "<IHIHIHIH",
        toc_offset,
        1,
        dirs_offset,
        len(dir_records),
        files_offset,
        len(file_records),
        names_offset,
        len(name_blob),
    )
    index_blob = index_header + toc_entry + b"".join(dir_records) + b"".join(file_records) + bytes(name_blob)

    header_base = 196
    index_offset = header_base + len(data_blob)
    header = bytearray(header_base)
    header[0:12] = b"_ARCHIVE\x05\x00\x00\x00"
    struct.pack_into("<5I", header, 0xAC, len(index_blob), header_base, index_offset, 1, 0)
    return bytes(header) + bytes(data_blob) + index_blob


def _make_zip_pak(members: dict[str, bytes]) -> bytes:
    buf = io.BytesIO()
    with zipfile.ZipFile(buf, "w", compression=zipfile.ZIP_DEFLATED) as archive:
        for name, data in members.items():
            archive.writestr(name, data)
    return buf.getvalue()


def _sha256_bytes(data: bytes) -> str:
    return hashlib.sha256(data).hexdigest().upper()


@dataclass
class _PinWorkspace:
    root: Path
    engine: dict[str, bytes]
    fs: dict[str, bytes]
    header: Path
    profile_path: Path
    companion_path: Path

    def populate_game_tree(self, name: str, files: dict[str, bytes]) -> Path:
        game_root = self.root / name
        for rel, content in files.items():
            target = game_root / rel
            target.parent.mkdir(parents=True, exist_ok=True)
            target.write_bytes(content)
        return game_root

    def write_pins(self, engine_bytes: dict[str, bytes], fs_bytes: dict[str, bytes]) -> None:
        self.header.write_text(
            "\n".join(
                [
                    f'#define LSS_SUPPORTED_GAME_SHA256 "{_sha256_bytes(engine_bytes["DOW2.exe"])}"',
                    f'#define LSS_SUPPORTED_SIM_ENGINE_SHA256 "{_sha256_bytes(engine_bytes["SimEngine.dll"])}"',
                    f'#define LSS_SUPPORTED_LOCALIZER_SHA256 "{_sha256_bytes(engine_bytes["Localizer.dll"])}"',
                ]
            )
            + "\n",
            encoding="utf-8",
        )
        profile = {
            "game_executable": {
                "bytes": len(engine_bytes["DOW2.exe"]),
                "sha256": _sha256_bytes(engine_bytes["DOW2.exe"]),
            },
            "profiler": {
                "bytes": len(fs_bytes["Profiler.dll"]),
                "sha256": _sha256_bytes(fs_bytes["Profiler.dll"]),
            },
            "last_stand_patch": {
                "bytes": len(fs_bytes["fsmods/LastStandPatch.dll"]),
                "sha256": _sha256_bytes(fs_bytes["fsmods/LastStandPatch.dll"]),
            },
            "original_descriptor": {
                "bytes": len(fs_bytes["finalstand.module"]),
                "sha256": _sha256_bytes(fs_bytes["finalstand.module"]),
            },
            "local_scenarios": {
                "archive": {
                    "path": "finalstand/Archives/content_data.sga",
                    "bytes": len(fs_bytes["finalstand/Archives/content_data.sga"]),
                    "sha256": _sha256_bytes(fs_bytes["finalstand/Archives/content_data.sga"]),
                },
                "routes": {"colosseum": {"lobby_map": "survive03", "scenario": "survive01"}},
            },
            "data_files": {
                "finalstand_content.module": {
                    "bytes": len(fs_bytes["finalstand_content.module"]),
                    "sha256": _sha256_bytes(fs_bytes["finalstand_content.module"]),
                },
                "finalstand.config": {
                    "bytes": len(fs_bytes["finalstand.config"]),
                    "sha256": _sha256_bytes(fs_bytes["finalstand.config"]),
                },
                "finalstand/Archives/finalstand_data.sga": {
                    "bytes": len(fs_bytes["finalstand/Archives/finalstand_data.sga"]),
                    "sha256": _sha256_bytes(fs_bytes["finalstand/Archives/finalstand_data.sga"]),
                },
                "finalstand/Archives/finalstand_attrib.sga": {
                    "bytes": len(fs_bytes["finalstand/Archives/finalstand_attrib.sga"]),
                    "sha256": _sha256_bytes(fs_bytes["finalstand/Archives/finalstand_attrib.sga"]),
                },
            },
        }
        self.profile_path.write_text(json.dumps(profile, indent=2), encoding="utf-8")
        self.companion_path.write_text(
            json.dumps({"megabinary": {"bytes": 1, "sha256": "0" * 64}}),
            encoding="utf-8",
        )


def _compact_report(report: dict[str, Any]) -> dict[str, Any]:
    keys = (
        "variant",
        "status",
        "exit_code",
        "final_stand_version",
        "update_kind",
        "changed_files",
        "invalid_files",
        "engine_mismatches",
        "changed_inner_members",
        "skipped_sga_archives",
        "changed_map_paks",
        "new_map_paks",
        "invalid_map_paks",
        "recommended_actions",
    )
    return {k: report[k] for k in keys if k in report}


@pytest.fixture
@allure.title("Synthetic engine and Final Stand pin workspace")
def pin_workspace(request: pytest.FixtureRequest) -> _PinWorkspace:
    temp_dir = tempfile.TemporaryDirectory(prefix="lss_pin_ws_")
    root = Path(temp_dir.name)
    with allure.step("Create synthetic Retribution engine, Final Stand donors, and hash pins"):
        engine = {
            "DOW2.exe": _make_pe32(is_dll=False, payload=b"dow2"),
            "SimEngine.dll": _make_pe32(is_dll=True, payload=b"sim"),
            "Localizer.dll": _make_pe32(is_dll=True, payload=b"loc"),
        }
        fs = {
            "finalstand.module": b"[global]\n",
            "Profiler.dll": _make_pe32(is_dll=True, payload=b"prof"),
            "fsmods/LastStandPatch.dll": _make_pe32(is_dll=True, payload=b"patch"),
            "finalstand_content.module": b"content\n",
            "finalstand.config": b"config\n",
            "finalstand/Archives/finalstand_data.sga": _make_sga(b"data"),
            "finalstand/Archives/finalstand_attrib.sga": _make_sga(b"attrib"),
            "finalstand/Archives/content_data.sga": _make_sga(b"content"),
        }
        ws = _PinWorkspace(
            root=root,
            engine=engine,
            fs=fs,
            header=root / "supported_game.h",
            profile_path=root / "final_stand_mount_profile.json",
            companion_path=root / "companion_table_pins.json",
        )
        ws.write_pins(engine, fs)
        attach_json(
            "Synthetic pin workspace manifest",
            {
                "engine_files": sorted(engine),
                "final_stand_files": sorted(fs),
                "dow2_sha256": _sha256_bytes(engine["DOW2.exe"]),
            },
        )

    def cleanup() -> None:
        with allure.step("Release synthetic pin workspace buffers and directory"):
            engine.clear()
            fs.clear()
            temp_dir.cleanup()

    request.addfinalizer(cleanup)
    return ws


@allure.epic("Storage, Launcher & Localization")
@allure.feature("Version Adaptation & Pin Verification")
@allure.story("Verified Game Installations")
@allure.label("layer", "integration")
@allure.label("owner", "lss-packaging")
@allure.severity(allure.severity_level.BLOCKER)
@allure.tag("python", "versioning")
@allure.title("Verified standalone LSS and Final Stand LSSFS installations auto-detect cleanly")
@allure.description(
    "Before installing or launching LSS or LSSFS, version adaptation checks whether the player's "
    "Retribution installation matches pinned game and Final Stand files.\n\n"
    "This test verifies that:\n\n"
    "1. a clean Retribution directory auto-detects as `lss` with status `VERIFIED` and exit code `0`;\n"
    "2. a Retribution directory containing pinned Final Stand files auto-detects as `lssfs` with status `VERIFIED` and exit code `0`.\n\n"
    "**Technical terms:**\n\n"
    "1. `inspect_installation` — adaptation analyzer comparing a game folder against pinned SHA-256 manifests.\n"
    "2. `variant=\"auto\"` — automatic detection selecting `lssfs` when Final Stand donor artifacts exist, otherwise `lss`."
)
def test_verified_lss_and_lssfs_installations(pin_workspace: _PinWorkspace) -> None:
    with allure.step("Populate and inspect standalone LSS installation tree"):
        lss_game = pin_workspace.populate_game_tree("game_lss", pin_workspace.engine)
        lss_report = adapt_version.inspect_installation(
            lss_game,
            variant="auto",
            supported_header=pin_workspace.header,
            fs_profile_path=pin_workspace.profile_path,
            companion_pins_path=pin_workspace.companion_path,
        )
        attach_json("LSS inspection report", _compact_report(lss_report))
        with allure.step("Verify LSS auto-detection status and exit code"):
            check_eq("Detected variant = lss", lss_report["variant"], "lss")
            check_eq("Status = VERIFIED", lss_report["status"], "VERIFIED")
            check_eq("Exit code = 0", lss_report["exit_code"], 0)

    with allure.step("Populate and inspect Final Stand LSSFS installation tree"):
        fs_game = pin_workspace.populate_game_tree("game_fs", {**pin_workspace.engine, **pin_workspace.fs})
        fs_report = adapt_version.inspect_installation(
            fs_game,
            variant="auto",
            supported_header=pin_workspace.header,
            fs_profile_path=pin_workspace.profile_path,
            companion_pins_path=pin_workspace.companion_path,
        )
        attach_json("LSSFS inspection report", _compact_report(fs_report))
        with allure.step("Verify LSSFS auto-detection status and exit code"):
            check_eq("Detected variant = lssfs", fs_report["variant"], "lssfs")
            check_eq("Status = VERIFIED", fs_report["status"], "VERIFIED")
            check_eq("Exit code = 0", fs_report["exit_code"], 0)


@allure.epic("Storage, Launcher & Localization")
@allure.feature("Version Adaptation & Pin Verification")
@allure.story("Final Stand Donor Update Detection")
@allure.label("layer", "integration")
@allure.label("owner", "lss-packaging")
@allure.severity(allure.severity_level.CRITICAL)
@allure.tag("python", "versioning")
@allure.title("Updated LastStandPatch.dll reports UPDATED_FINAL_STAND and builds candidate profile")
@allure.description(
    "When Final Stand ships a newer valid DLL patch on top of a supported Retribution build, "
    "packaging should flag the change as a soft warning and generate an updated candidate profile.\n\n"
    "This test verifies that:\n\n"
    "1. replacing `fsmods/LastStandPatch.dll` with a valid newer PE32 DLL returns `UPDATED_FINAL_STAND` and exit code `0`;\n"
    "2. `build_candidate_profile` updates the `last_stand_patch` SHA-256 while preserving scenario routes.\n\n"
    "**Technical terms:**\n\n"
    "1. `UPDATED_FINAL_STAND` — non-fatal status indicating valid updated Final Stand files relative to pinned hashes.\n"
    "2. `build_candidate_profile` — helper generating an updated mount profile JSON from an inspection report."
)
def test_updated_final_stand_patch_reports_soft_warning_and_builds_candidate_profile(
    pin_workspace: _PinWorkspace,
) -> None:
    with allure.step("Install updated valid LastStandPatch.dll into synthetic game tree"):
        updated_patch = _make_pe32(is_dll=True, payload=b"patch-v09")
        fs_updated = {**pin_workspace.fs, "fsmods/LastStandPatch.dll": updated_patch}
        game = pin_workspace.populate_game_tree("game_updated_fs", {**pin_workspace.engine, **fs_updated})
        attach_json(
            "Updated LastStandPatch.dll metadata",
            {"bytes": len(updated_patch), "sha256": _sha256_bytes(updated_patch)},
        )

    with allure.step("Inspect updated Final Stand installation"):
        report = adapt_version.inspect_installation(
            game,
            variant="lssfs",
            supported_header=pin_workspace.header,
            fs_profile_path=pin_workspace.profile_path,
            companion_pins_path=pin_workspace.companion_path,
        )
        attach_json("Updated Final Stand inspection report", _compact_report(report))
        with allure.step("Verify soft warning status and changed file list"):
            check_eq("Status = UPDATED_FINAL_STAND", report["status"], "UPDATED_FINAL_STAND")
            check_eq("Exit code = 0", report["exit_code"], 0)
            check_eq("Changed files = [fsmods/LastStandPatch.dll]", report["changed_files"], ["fsmods/LastStandPatch.dll"])

    with allure.step("Build candidate mount profile and verify updated hash and routes"):
        base_profile = json.loads(pin_workspace.profile_path.read_text(encoding="utf-8"))
        candidate = adapt_version.build_candidate_profile(report, base_profile)
        attach_json("Candidate mount profile excerpt", {"last_stand_patch": candidate["last_stand_patch"]})
        check_eq(
            "Candidate last_stand_patch SHA-256 matches updated DLL",
            candidate["last_stand_patch"]["sha256"],
            _sha256_bytes(updated_patch),
        )
        check_in("Colosseum route preserved", "colosseum", candidate["local_scenarios"]["routes"])


@allure.epic("Storage, Launcher & Localization")
@allure.feature("Version Adaptation & Pin Verification")
@allure.story("Fail-Closed Donor Integrity")
@allure.label("layer", "integration")
@allure.label("owner", "lss-packaging")
@allure.severity(allure.severity_level.CRITICAL)
@allure.tag("python", "versioning")
@allure.title("Corrupt LastStandPatch.dll fails closed with FINAL_STAND_MISSING")
@allure.description(
    "If a player's Final Stand folder contains a truncated or invalid DLL, the packager must "
    "refuse to build instead of treating the broken file as an official update.\n\n"
    "This test verifies that:\n\n"
    "1. replacing `fsmods/LastStandPatch.dll` with non-PE bytes returns `FINAL_STAND_MISSING` and exit code `2`.\n\n"
    "**Technical terms:**\n\n"
    "1. `FINAL_STAND_MISSING` — fail-closed adaptation status emitted when required Final Stand inputs are absent or invalid.\n"
    "2. `invalid_files` — report field listing donor files that failed PE32 or archive header checks."
)
def test_corrupt_final_stand_patch_or_missing_file_fails(pin_workspace: _PinWorkspace) -> None:
    with allure.step("Populate synthetic game tree with corrupt LastStandPatch.dll"):
        bad_fs = {**pin_workspace.fs, "fsmods/LastStandPatch.dll": b"not-a-dll"}
        game = pin_workspace.populate_game_tree("game_bad_fs", {**pin_workspace.engine, **bad_fs})
        attach_json("Corrupt Final Stand payload", {"file": "fsmods/LastStandPatch.dll", "payload_ascii": "not-a-dll"})

    with allure.step("Inspect installation and verify fail-closed rejection"):
        report = adapt_version.inspect_installation(
            game,
            variant="lssfs",
            supported_header=pin_workspace.header,
            fs_profile_path=pin_workspace.profile_path,
            companion_pins_path=pin_workspace.companion_path,
        )
        attach_json("Corrupt Final Stand report", _compact_report(report))
        check_eq("Status = FINAL_STAND_MISSING", report["status"], "FINAL_STAND_MISSING")
        check_eq("Exit code = 2", report["exit_code"], 2)
        check_eq("Invalid files = [fsmods/LastStandPatch.dll]", report["invalid_files"], ["fsmods/LastStandPatch.dll"])


@allure.epic("Storage, Launcher & Localization")
@allure.feature("Version Adaptation & Pin Verification")
@allure.story("Engine Binary Pin Enforcement")
@allure.label("layer", "integration")
@allure.label("owner", "lss-packaging")
@allure.severity(allure.severity_level.BLOCKER)
@allure.tag("python", "versioning")
@allure.title("Unsupported DOW2.exe fails strictly with UNSUPPORTED_ENGINE_BINARY")
@allure.description(
    "Because native hooks target exact instructions in `DOW2.exe`, running against a different "
    "game executable version must fail strictly before installation.\n\n"
    "This test verifies that:\n\n"
    "1. an unpinned `DOW2.exe` payload returns `UNSUPPORTED_ENGINE_BINARY`, exit code `2`, and lists `DOW2.exe` in `engine_mismatches`.\n\n"
    "**Technical terms:**\n\n"
    "1. `UNSUPPORTED_ENGINE_BINARY` — strict refusal status when `DOW2.exe`, `SimEngine.dll`, or `Localizer.dll` mismatches pinned SHA-256.\n"
    "2. `engine_mismatches` — list of core Retribution binaries whose hash diverges from `supported_game.h`."
)
def test_unsupported_engine_binary_fails_strictly(pin_workspace: _PinWorkspace) -> None:
    with allure.step("Populate synthetic game tree with unpinned DOW2.exe"):
        changed_engine = {**pin_workspace.engine, "DOW2.exe": _make_pe32(is_dll=False, payload=b"dow2-newer")}
        game = pin_workspace.populate_game_tree("game_bad_exe", {**changed_engine, **pin_workspace.fs})
        attach_json(
            "Mismatched DOW2.exe digest",
            {"actual_sha256": _sha256_bytes(changed_engine["DOW2.exe"]), "expected_sha256": _sha256_bytes(pin_workspace.engine["DOW2.exe"])},
        )

    with allure.step("Inspect installation and verify strict engine refusal"):
        report = adapt_version.inspect_installation(
            game,
            variant="auto",
            supported_header=pin_workspace.header,
            fs_profile_path=pin_workspace.profile_path,
            companion_pins_path=pin_workspace.companion_path,
        )
        attach_json("Unsupported engine inspection report", _compact_report(report))
        check_eq("Status = UNSUPPORTED_ENGINE_BINARY", report["status"], "UNSUPPORTED_ENGINE_BINARY")
        check_eq("Exit code = 2", report["exit_code"], 2)
        check_eq("Engine mismatches = [DOW2.exe]", report["engine_mismatches"], ["DOW2.exe"])


@allure.epic("Storage, Launcher & Localization")
@allure.feature("Version Adaptation & Pin Verification")
@allure.story("Repository Pin Parsing")
@allure.label("layer", "integration")
@allure.label("owner", "lss-packaging")
@allure.severity(allure.severity_level.CRITICAL)
@allure.tag("python", "versioning")
@allure.title("Production supported_game.h exposes valid 64-character SHA-256 engine pins")
@allure.description(
    "The installer and hook verifier read the pinned Retribution executable and engine DLL hashes "
    "from the repository header.\n\n"
    "This test verifies that:\n\n"
    "1. `supported_game.h` parses cleanly and provides 64-character SHA-256 digests for `DOW2.exe`, `SimEngine.dll`, and `Localizer.dll`.\n\n"
    "**Technical terms:**\n\n"
    "1. `read_supported_engine_pins` — parser extracting `LSS_SUPPORTED_*_SHA256` macros from `supported_game.h`."
)
def test_real_supported_game_header_parses() -> None:
    with allure.step("Parse repository supported_game.h engine SHA-256 pins"):
        pins = adapt_version.read_supported_engine_pins()
        attach_json(
            "Parsed repository engine pin lengths",
            {key: len(val) for key, val in sorted(pins.items())},
        )

    with allure.step("Verify all three core engine SHA-256 digests are 64 characters"):
        check_eq("LSS_SUPPORTED_GAME_SHA256 length = 64", len(pins["LSS_SUPPORTED_GAME_SHA256"]), 64)
        check_eq("LSS_SUPPORTED_SIM_ENGINE_SHA256 length = 64", len(pins["LSS_SUPPORTED_SIM_ENGINE_SHA256"]), 64)
        check_eq("LSS_SUPPORTED_LOCALIZER_SHA256 length = 64", len(pins["LSS_SUPPORTED_LOCALIZER_SHA256"]), 64)


@allure.epic("Storage, Launcher & Localization")
@allure.feature("Version Adaptation & Pin Verification")
@allure.story("Cross-File Pin Consistency & Drift Refusal")
@allure.label("layer", "integration")
@allure.label("owner", "lss-packaging")
@allure.severity(allure.severity_level.BLOCKER)
@allure.tag("python", "versioning")
@allure.title("Internal pins pass consistency checks and refuse SHA-256 drift")
@allure.description(
    "Keeping `supported_game.h`, `final_stand_mount_profile.json`, and `companion_table_pins.json` "
    "in sync prevents silent version drift between C++ guards and Python packaging.\n\n"
    "This test verifies that:\n\n"
    "1. repository pins report `PINS_CONSISTENT` both via API and `--check-pins` CLI;\n"
    "2. mutating `game_executable.sha256` in a synthetic profile causes `verify_internal_pins` to fail closed.\n\n"
    "**Technical terms:**\n\n"
    "1. `verify_internal_pins` — cross-file validator reconciling C++ header pins with JSON mount profiles.\n"
    "2. `--check-pins` — CLI flag running `verify_internal_pins` without scanning a game directory."
)
def test_verify_internal_pins_checks_consistency_and_refuses_drift(pin_workspace: _PinWorkspace) -> None:
    with allure.step("Verify repository internal pins and --check-pins CLI exit 0"):
        summary = adapt_version.verify_internal_pins()
        cli_stdout = io.StringIO()
        with redirect_stdout(cli_stdout):
            cli_rc = adapt_version.main(["--check-pins"])
        attach_json(
            "Repository pin consistency summary",
            {"summary": summary, "cli_exit_code": cli_rc, "cli_stdout": cli_stdout.getvalue().strip()},
        )
        check_eq("Repository pin status = PINS_CONSISTENT", summary["status"], "PINS_CONSISTENT")
        check_eq("adapt_version --check-pins exit code = 0", cli_rc, 0)

    with allure.step("Verify synthetic workspace pins are consistent before drift injection"):
        syn_summary = adapt_version.verify_internal_pins(
            supported_header=pin_workspace.header,
            fs_profile_path=pin_workspace.profile_path,
            companion_pins_path=pin_workspace.companion_path,
        )
        attach_json("Synthetic pin consistency summary", syn_summary)
        check_eq("Synthetic pin status = PINS_CONSISTENT", syn_summary["status"], "PINS_CONSISTENT")

    with allure.step("Inject DOW2.exe SHA-256 drift into profile and verify verify_internal_pins raises ValueError"):
        profile = json.loads(pin_workspace.profile_path.read_text(encoding="utf-8"))
        profile["game_executable"]["sha256"] = "F" * 64
        pin_workspace.profile_path.write_text(json.dumps(profile), encoding="utf-8")
        with pytest.raises(ValueError, match="DOW2.exe SHA-256 mismatch") as exc_info:
            adapt_version.verify_internal_pins(
                supported_header=pin_workspace.header,
                fs_profile_path=pin_workspace.profile_path,
                companion_pins_path=pin_workspace.companion_path,
            )
        attach_json("Pin drift refusal error", {"error": str(exc_info.value)})
        check_true("Error mentions 'DOW2.exe SHA-256 mismatch' = True", "DOW2.exe SHA-256 mismatch" in str(exc_info.value))


@allure.epic("Storage, Launcher & Localization")
@allure.feature("Version Adaptation & Pin Verification")
@allure.story("Silent Hotfix SGA Member Inspection")
@allure.label("layer", "integration")
@allure.label("owner", "lss-packaging")
@allure.severity(allure.severity_level.CRITICAL)
@allure.tag("python", "versioning")
@allure.title("Same-version silent Final Stand hotfix distinguishes outer-only vs inner SCAR archive changes")
@allure.description(
    "A silent Final Stand hotfix may keep `ModVersion = 0.8` while modifying `finalstand_data.sga`. "
    "Players and maintainers need to know whether only unrelated art changed or an overlaid SCAR script changed.\n\n"
    "This test verifies that:\n\n"
    "1. an outer-only SGA5 change reports `update_kind = same_version_hotfix` with empty `changed_inner_members` and `outer-only` guidance;\n"
    "2. an inner SCAR payload change reports `finalstand_data.sga::simulation/scar/survive/player.scar` and recommends refreshing mission outputs.\n\n"
    "**Technical terms:**\n\n"
    "1. `SGA5` — Relic archive container format (`_ARCHIVE\\x05`) parsed by `tables.sga_index`.\n"
    "2. `changed_inner_members` — list of tracked `archive::member_path` entries whose size or SHA-256 changed."
)
def test_same_version_silent_hotfix_reports_inner_sga_member_impact(pin_workspace: _PinWorkspace) -> None:
    scar_payload = b"-- original player scar\nfunction Player_Init() end\n"
    extra_v1 = b"art-v1"
    fs_base = {
        **pin_workspace.fs,
        "finalstand.module": b"[global]\r\nModVersion = 0.8\r\n",
        "finalstand/Archives/finalstand_data.sga": _make_sga5(
            "DATA",
            {
                "simulation/scar/survive/player.scar": scar_payload,
                "art/extra.txt": extra_v1,
            },
        ),
    }
    pin_workspace.write_pins(pin_workspace.engine, fs_base)
    members = (
        ArchiveInput(
            "finalstand_data.sga",
            "simulation/scar/survive/player.scar",
            (len(scar_payload), _sha256_bytes(scar_payload)),
        ),
    )

    with allure.step("Inspect outer-only SGA5 hotfix preserving tracked SCAR member"):
        outer_only_sga = _make_sga5(
            "DATA",
            {
                "simulation/scar/survive/player.scar": scar_payload,
                "art/extra.txt": b"art-v2-hotfix",
            },
        )
        game_outer = pin_workspace.populate_game_tree(
            "game_outer_hotfix",
            {**pin_workspace.engine, **fs_base, "finalstand/Archives/finalstand_data.sga": outer_only_sga},
        )
        outer_report = adapt_version.inspect_installation(
            game_outer,
            variant="lssfs",
            supported_header=pin_workspace.header,
            fs_profile_path=pin_workspace.profile_path,
            companion_pins_path=pin_workspace.companion_path,
            fs_archive_members=members,
        )
        attach_json("Outer-only hotfix report", _compact_report(outer_report))
        outer_guidance = "\n".join(outer_report["recommended_actions"])
        with allure.step("Verify outer-only hotfix classification and guidance"):
            check_eq("Status = UPDATED_FINAL_STAND", outer_report["status"], "UPDATED_FINAL_STAND")
            check_eq("Exit code = 0", outer_report["exit_code"], 0)
            check_eq("Final Stand version = 0.8", outer_report["final_stand_version"], "0.8")
            check_eq("Update kind = same_version_hotfix", outer_report["update_kind"], "same_version_hotfix")
            check_eq("Changed inner members = []", outer_report["changed_inner_members"], [])
            check_eq("Skipped SGA archives = []", outer_report["skipped_sga_archives"], [])
            check_in("Guidance mentions outer-only", "outer-only", outer_guidance)
            check_in("Guidance mentions --variant lssfs", "--variant lssfs", outer_guidance)
            check_true("Guidance omits refresh --final-stand", "refresh --final-stand" not in outer_guidance)

    with allure.step("Inspect inner-member SGA5 hotfix modifying tracked SCAR script"):
        inner_changed_sga = _make_sga5(
            "DATA",
            {
                "simulation/scar/survive/player.scar": b"-- patched player scar\nfunction Player_Init() return 1 end\n",
                "art/extra.txt": extra_v1,
            },
        )
        game_inner = pin_workspace.populate_game_tree(
            "game_inner_hotfix",
            {**pin_workspace.engine, **fs_base, "finalstand/Archives/finalstand_data.sga": inner_changed_sga},
        )
        inner_report = adapt_version.inspect_installation(
            game_inner,
            variant="lssfs",
            supported_header=pin_workspace.header,
            fs_profile_path=pin_workspace.profile_path,
            companion_pins_path=pin_workspace.companion_path,
            fs_archive_members=members,
        )
        attach_json("Inner-member hotfix report", _compact_report(inner_report))
        inner_guidance = "\n".join(inner_report["recommended_actions"])
        with allure.step("Verify inner-member diff and mission regeneration guidance"):
            check_eq("Status = UPDATED_FINAL_STAND", inner_report["status"], "UPDATED_FINAL_STAND")
            check_eq(
                "Changed inner member identified",
                inner_report["changed_inner_members"],
                ["finalstand_data.sga::simulation/scar/survive/player.scar"],
            )
            check_in("Guidance mentions final_stand_mission.py", "final_stand_mission.py", inner_guidance)
            check_in("Guidance mentions final_stand_mission_lua.generated.h", "final_stand_mission_lua.generated.h", inner_guidance)


@allure.epic("Storage, Launcher & Localization")
@allure.feature("Version Adaptation & Pin Verification")
@allure.story("Local Scenario Map PAK Cache Validation")
@allure.label("layer", "integration")
@allure.label("owner", "lss-packaging")
@allure.severity(allure.severity_level.CRITICAL)
@allure.tag("python", "versioning")
@allure.title("Map PAK cache reports updated or new valid PAKs and rejects corrupt ZIP PAKs")
@allure.description(
    "Final Stand local scenarios rely on cached map `.pak` ZIP archives; an updated map pack "
    "should refresh the candidate profile while a corrupted `.pak` must fail closed.\n\n"
    "This test verifies that:\n\n"
    "1. updated `02.pak` and new `17.pak` report `UPDATED_FINAL_STAND` and update `build_candidate_profile`;\n"
    "2. a corrupt `02.pak` fails closed with `FINAL_STAND_MISSING`, exit code `2`, and `invalid_map_paks` listing `anvil (02.pak)`.\n\n"
    "**Technical terms:**\n\n"
    "1. `map_cache` — directory containing Final Stand `.pak` scenario ZIP files (`02.pak`, `17.pak`).\n"
    "2. `invalid_map_paks` — report field naming route map PAKs that failed ZIP archive validation."
)
def test_map_pak_cache_hotfix_new_pak_and_candidate_profile(pin_workspace: _PinWorkspace) -> None:
    old_pak = _make_zip_pak({"Data/maps/laststand/survive02.info": b"old-anvil"})
    new_pak = _make_zip_pak({"Data/maps/laststand/survive02.info": b"new-anvil-hotfix"})
    extra_pak = _make_zip_pak({"Data/maps/laststand/survive02.info": b"extra-arena"})

    with allure.step("Register anvil route 02.pak pin and populate game directory"):
        profile = json.loads(pin_workspace.profile_path.read_text(encoding="utf-8"))
        profile["local_scenarios"]["routes"]["anvil"] = {
            "lobby_map": "survive04",
            "scenario": "survive_lssfs_anvil",
            "pak": {"file": "02.pak", "bytes": len(old_pak), "sha256": _sha256_bytes(old_pak)},
        }
        pin_workspace.profile_path.write_text(json.dumps(profile, indent=2), encoding="utf-8")
        game = pin_workspace.populate_game_tree("game_ok", {**pin_workspace.engine, **pin_workspace.fs})

    with allure.step("Inspect updated and newly added map PAK cache entries"):
        cache_updated = pin_workspace.root / "maps_updated"
        cache_updated.mkdir()
        (cache_updated / "02.pak").write_bytes(new_pak)
        (cache_updated / "17.pak").write_bytes(extra_pak)
        report = adapt_version.inspect_installation(
            game,
            variant="lssfs",
            supported_header=pin_workspace.header,
            fs_profile_path=pin_workspace.profile_path,
            companion_pins_path=pin_workspace.companion_path,
            map_cache=cache_updated,
            fs_archive_members=(),
        )
        candidate = adapt_version.build_candidate_profile(report, profile)
        attach_json(
            "Updated map PAK report and candidate pin",
            {
                "report": _compact_report(report),
                "candidate_anvil_pak": candidate["local_scenarios"]["routes"]["anvil"]["pak"],
            },
        )
        with allure.step("Verify updated/new PAK detection and candidate profile digest"):
            check_eq("Status = UPDATED_FINAL_STAND", report["status"], "UPDATED_FINAL_STAND")
            check_eq("Changed map PAKs = [anvil (02.pak)]", report["changed_map_paks"], ["anvil (02.pak)"])
            check_eq("New map PAKs = [17.pak]", report["new_map_paks"], ["17.pak"])
            check_eq(
                "Candidate anvil PAK byte size matches updated PAK",
                candidate["local_scenarios"]["routes"]["anvil"]["pak"]["bytes"],
                len(new_pak),
            )
            check_eq(
                "Candidate anvil PAK SHA-256 matches updated PAK",
                candidate["local_scenarios"]["routes"]["anvil"]["pak"]["sha256"],
                _sha256_bytes(new_pak),
            )

    with allure.step("Inspect corrupt map PAK cache and verify fail-closed refusal"):
        cache_corrupt = pin_workspace.root / "maps_corrupt"
        cache_corrupt.mkdir()
        (cache_corrupt / "02.pak").write_bytes(b"not-a-zip")
        bad_report = adapt_version.inspect_installation(
            game,
            variant="lssfs",
            supported_header=pin_workspace.header,
            fs_profile_path=pin_workspace.profile_path,
            companion_pins_path=pin_workspace.companion_path,
            map_cache=cache_corrupt,
            fs_archive_members=(),
        )
        attach_json("Corrupt map PAK report", _compact_report(bad_report))
        check_eq("Status = FINAL_STAND_MISSING", bad_report["status"], "FINAL_STAND_MISSING")
        check_eq("Exit code = 2", bad_report["exit_code"], 2)
        check_eq("Invalid map PAKs = [anvil (02.pak)]", bad_report["invalid_map_paks"], ["anvil (02.pak)"])


if __name__ == "__main__":
    raise SystemExit(
        pytest.main(
            [
                "-c",
                str(_TESTS_ROOT / "pytest.ini"),
                "-o",
                f"rootdir={_TESTS_ROOT}",
                str(Path(__file__).resolve()),
                *sys.argv[1:],
            ]
        )
    )
