#!/usr/bin/env python3
"""Inspect DOW2 / Final Stand files and guide version-adaptation updates."""

from __future__ import annotations

from collections import defaultdict
import argparse
import hashlib
import json
import re
import struct
import sys
from pathlib import Path
from typing import Any
import zipfile
import zlib

_PUBLIC_ROOT = Path(__file__).resolve().parent.parent
_PACKAGING_ROOT = _PUBLIC_ROOT / "packaging"
if str(_PACKAGING_ROOT) not in sys.path:
    sys.path.insert(0, str(_PACKAGING_ROOT))

import game_input_profile  # noqa: E402
from tables import sga_index  # noqa: E402
from ui.codec import toolchain  # noqa: E402

_SUPPORTED_GAME_HEADER = _PUBLIC_ROOT / "src" / "bootstrap" / "verification" / "supported_game.h"
_FS_PROFILE_PATH = _PUBLIC_ROOT / "packaging" / "config" / "final_stand_mount_profile.json"
_COMPANION_PINS_PATH = _PUBLIC_ROOT / "packaging" / "config" / "companion_table_pins.json"
_ADAPTATION_DOC = "docs/developer/VERSION_ADAPTATION.md"

_SGA_MAGIC = b"_ARCHIVE"
_MAX_DLL_BYTES = 16 * 1024 * 1024
_MAX_INNER_MEMBER_BYTES = 64 * 1024 * 1024
_MAX_DESCRIPTOR_BYTES = 65536

_HEADER_MACRO_RE = re.compile(
    r'#define\s+(LSS_SUPPORTED_[A-Z0-9_]+)\s+(?:\\\r?\n\s*)?"([0-9A-Fa-f]{64})"'
)

_ENGINE_BINARIES = (
    ("DOW2.exe", "LSS_SUPPORTED_GAME_SHA256"),
    ("SimEngine.dll", "LSS_SUPPORTED_SIM_ENGINE_SHA256"),
    ("Localizer.dll", "LSS_SUPPORTED_LOCALIZER_SHA256"),
)

_STATUS_VERIFIED = "VERIFIED"
_STATUS_UPDATED_FINAL_STAND = "UPDATED_FINAL_STAND"
_STATUS_UNSUPPORTED_ENGINE = "UNSUPPORTED_ENGINE_BINARY"
_STATUS_FINAL_STAND_MISSING = "FINAL_STAND_MISSING"


def read_supported_engine_pins(header_path: Path = _SUPPORTED_GAME_HEADER) -> dict[str, str]:
    """Parse canonical engine binary SHA-256 constants from supported_game.h."""
    text = header_path.read_text(encoding="utf-8")
    pins = {name: digest.upper() for name, digest in _HEADER_MACRO_RE.findall(text)}
    missing = [macro for _, macro in _ENGINE_BINARIES if macro not in pins]
    if missing:
        raise RuntimeError(f"Missing engine SHA-256 definitions in {header_path}: {', '.join(missing)}")
    return pins


def sha256_and_size(path: Path) -> tuple[int, str]:
    """Return byte count and uppercase SHA-256 hex digest for a regular file."""
    hasher = hashlib.sha256()
    total = 0
    with path.open("rb") as handle:
        while True:
            chunk = handle.read(1024 * 1024)
            if not chunk:
                break
            hasher.update(chunk)
            total += len(chunk)
    return total, hasher.hexdigest().upper()


def is_valid_pe32_image(path: Path, *, require_dll: bool) -> bool:
    """Validate basic 32-bit x86 PE header and optional DLL characteristic bit."""
    try:
        size = path.stat().st_size
    except OSError:
        return False
    if size < 96 or (require_dll and size > _MAX_DLL_BYTES):
        return False
    with path.open("rb") as handle:
        dos = handle.read(64)
        if len(dos) < 64 or dos[:2] != b"MZ":
            return False
        lfanew = struct.unpack_from("<i", dos, 60)[0]
        if lfanew < 64 or lfanew + 26 > size:
            return False
        handle.seek(lfanew)
        nt_head = handle.read(26)
    if len(nt_head) < 26 or nt_head[:4] != b"PE\x00\x00":
        return False
    machine, _, _, _, _, opt_size, characteristics = struct.unpack_from("<HHIIIHH", nt_head, 4)
    opt_magic = struct.unpack_from("<H", nt_head, 24)[0]
    if machine != 0x014C or opt_size < 2 or opt_magic != 0x010B:
        return False
    if require_dll and (characteristics & 0x2000) == 0:
        return False
    return True


def is_valid_sga_archive(path: Path) -> bool:
    """Validate Relic SGA container magic bytes."""
    try:
        with path.open("rb") as handle:
            return handle.read(len(_SGA_MAGIC)) == _SGA_MAGIC
    except OSError:
        return False


def _inspect_file(path: Path, expected: dict[str, Any] | None, *, kind: str) -> dict[str, Any]:
    """Inspect existence, structure, byte size, and SHA-256 of one target file."""
    record: dict[str, Any] = {
        "exists": path.is_file(),
        "kind": kind,
        "valid_structure": False,
        "expected_bytes": expected.get("bytes") if expected else None,
        "expected_sha256": expected.get("sha256") if expected else None,
        "actual_bytes": None,
        "actual_sha256": None,
        "matches_pin": False,
    }
    if not path.is_file():
        return record
    size, digest = sha256_and_size(path)
    record["actual_bytes"] = size
    record["actual_sha256"] = digest
    if kind == "pe32_exe":
        valid = is_valid_pe32_image(path, require_dll=False)
    elif kind == "pe32_dll":
        valid = is_valid_pe32_image(path, require_dll=True)
    elif kind == "sga":
        valid = size >= len(_SGA_MAGIC) and is_valid_sga_archive(path)
    else:
        valid = size > 0
    record["valid_structure"] = valid
    if expected is not None:
        size_ok = expected.get("bytes") is None or size == expected["bytes"]
        sha_ok = expected.get("sha256") is None or digest == str(expected["sha256"]).upper()
        record["matches_pin"] = valid and size_ok and sha_ok
    return record


def read_module_mod_version(path: Path) -> str | None:
    """Parse ModVersion from [global] (or pre-section header) of a .module descriptor."""
    try:
        if not path.is_file() or path.stat().st_size > _MAX_DESCRIPTOR_BYTES:
            return None
        raw = path.read_bytes()
    except OSError:
        return None
    if raw.startswith(b"\xef\xbb\xbf"):
        raw = raw[3:]
    seen_section = False
    in_global = False
    for raw_line in raw.decode("utf-8", errors="ignore").splitlines():
        line = raw_line.strip()
        if not line or line.startswith(";"):
            continue
        if line.startswith("[") and line.endswith("]"):
            seen_section = True
            in_global = line[1:-1].strip().lower() == "global"
            continue
        if seen_section and not in_global:
            continue
        if "=" not in line:
            continue
        key, value = line.split("=", 1)
        if key.strip().lower() != "modversion":
            continue
        if ";" in value:
            value = value.split(";", 1)[0]
        value = value.strip()
        if len(value) >= 2 and value[0] == '"' and value[-1] == '"':
            value = value[1:-1].strip()
        if 1 <= len(value) <= 31 and all(0x21 <= ord(ch) <= 0x7E for ch in value):
            return value
    return None


def _classify_member_impact(member_path: str) -> str:
    if member_path.startswith("simulation/attrib/"):
        return "attrib_headers"
    if member_path.startswith("simulation/scar/"):
        return "mission_overlay"
    if member_path.startswith("ui/movies/"):
        return "ui_movies"
    return "other"


def inspect_sga_members(
    game_root: Path,
    members: tuple[Any, ...] | None = None,
) -> tuple[dict[str, dict[str, Any]], list[str], list[str], list[str]]:
    """Inspect pinned inner SGA5 archive members for Final Stand."""
    selected = game_input_profile.PROFILES["lssfs"].members if members is None else members
    by_archive: dict[tuple[str, str], list[Any]] = defaultdict(list)
    for item in selected:
        by_archive[(item.archive, item.alias)].append(item)

    member_results: dict[str, dict[str, Any]] = {}
    changed_members: list[str] = []
    missing_members: list[str] = []
    skipped_archives: list[str] = []

    for (archive_name, alias), items in by_archive.items():
        archive_rel = f"finalstand/Archives/{archive_name}"
        archive_path = game_root / "finalstand" / "Archives" / archive_name
        if not archive_path.is_file():
            continue
        try:
            index = sga_index.read_index(archive_path, alias)
            entry_map = {entry.path: entry for entry in index.members()}
        except (toolchain.Refusal, OSError, ValueError, struct.error, zlib.error):
            skipped_archives.append(archive_rel)
            continue

        for item in items:
            key = f"{archive_name}::{item.member}"
            exp_bytes, exp_sha = int(item.pin[0]), str(item.pin[1]).upper()
            rec: dict[str, Any] = {
                "archive": archive_rel,
                "member": item.member,
                "impact": _classify_member_impact(item.member),
                "exists": False,
                "valid_structure": False,
                "expected_bytes": exp_bytes,
                "expected_sha256": exp_sha,
                "actual_bytes": None,
                "actual_sha256": None,
                "matches_pin": False,
                "state": "MISSING",
            }
            entry = entry_map.get(item.member)
            if entry is None:
                missing_members.append(key)
                member_results[key] = rec
                continue
            rec["exists"] = True
            if not (0 < entry.size <= _MAX_INNER_MEMBER_BYTES):
                missing_members.append(key)
                member_results[key] = rec
                continue
            try:
                payload = index.read_payload(entry, _MAX_INNER_MEMBER_BYTES)
            except (toolchain.Refusal, OSError, ValueError, struct.error, zlib.error):
                missing_members.append(key)
                member_results[key] = rec
                continue

            actual_bytes = len(payload)
            actual_sha = hashlib.sha256(payload).hexdigest().upper()
            matches = actual_bytes == exp_bytes and actual_sha == exp_sha
            rec["valid_structure"] = True
            rec["actual_bytes"] = actual_bytes
            rec["actual_sha256"] = actual_sha
            rec["matches_pin"] = matches
            rec["state"] = "MATCH" if matches else "UPDATED"
            if not matches:
                changed_members.append(key)
            member_results[key] = rec

    return member_results, changed_members, missing_members, skipped_archives


def inspect_map_cache(
    map_cache: Path,
    fs_profile: dict[str, Any],
) -> tuple[dict[str, dict[str, Any]], list[str], list[str], list[str], list[str]]:
    """Inspect downloaded Final Stand map .pak ZIP archives against local_scenarios.routes."""
    pak_results: dict[str, dict[str, Any]] = {}
    changed_paks: list[str] = []
    missing_paks: list[str] = []
    invalid_paks: list[str] = []
    new_paks: list[str] = []
    known_files: set[str] = set()

    routes = fs_profile.get("local_scenarios", {}).get("routes", {})
    for route_name, route in routes.items():
        if not isinstance(route, dict):
            continue
        pak = route.get("pak")
        if not isinstance(pak, dict) or not pak.get("file"):
            continue
        filename = str(pak["file"])
        known_files.add(filename.lower())
        exp_bytes = pak.get("bytes")
        exp_sha = str(pak["sha256"]).upper() if pak.get("sha256") else None
        pak_path = map_cache / filename
        label = f"{route_name} ({filename})"
        rec: dict[str, Any] = {
            "route": route_name,
            "file": filename,
            "exists": pak_path.is_file(),
            "valid_structure": False,
            "expected_bytes": exp_bytes,
            "expected_sha256": exp_sha,
            "actual_bytes": None,
            "actual_sha256": None,
            "matches_pin": False,
        }
        if not rec["exists"]:
            missing_paks.append(label)
            pak_results[route_name] = rec
            continue
        size, digest = sha256_and_size(pak_path)
        rec["actual_bytes"] = size
        rec["actual_sha256"] = digest
        if not zipfile.is_zipfile(pak_path):
            invalid_paks.append(label)
            pak_results[route_name] = rec
            continue
        rec["valid_structure"] = True
        size_ok = exp_bytes is None or size == exp_bytes
        sha_ok = exp_sha is None or digest == exp_sha
        matches = size_ok and sha_ok
        rec["matches_pin"] = matches
        if not matches:
            changed_paks.append(label)
        pak_results[route_name] = rec

    for candidate in sorted(map_cache.glob("*.pak"), key=lambda item: item.name.lower()):
        if not candidate.is_file() or candidate.name.lower() in known_files:
            continue
        if zipfile.is_zipfile(candidate):
            new_paks.append(candidate.name)
        else:
            invalid_paks.append(f"extra ({candidate.name})")

    return pak_results, changed_paks, missing_paks, invalid_paks, new_paks


def _detect_variant(game_root: Path, requested: str) -> str:
    if requested != "auto":
        return requested
    indicators = ("finalstand.module", "Profiler.dll", "fsmods/LastStandPatch.dll")
    if any((game_root / rel).is_file() for rel in indicators):
        return "lssfs"
    return "lss"


def inspect_installation(
    game_root: Path,
    *,
    variant: str = "auto",
    supported_header: Path = _SUPPORTED_GAME_HEADER,
    fs_profile_path: Path = _FS_PROFILE_PATH,
    companion_pins_path: Path = _COMPANION_PINS_PATH,
    map_cache: Path | None = None,
    fs_archive_members: tuple[Any, ...] | None = None,
) -> dict[str, Any]:
    """Inspect a DOW2 / Final Stand folder and return compatibility status + adaptation guidance."""
    resolved_root = game_root.resolve()
    engine_pins = read_supported_engine_pins(supported_header)
    fs_profile = json.loads(fs_profile_path.read_text(encoding="utf-8"))
    companion_pins = json.loads(companion_pins_path.read_text(encoding="utf-8"))

    resolved_variant = _detect_variant(resolved_root, variant)
    engine_results: dict[str, dict[str, Any]] = {}
    engine_mismatches: list[str] = []
    for filename, macro in _ENGINE_BINARIES:
        expected = {"sha256": engine_pins[macro]}
        rec = _inspect_file(resolved_root / filename, expected, kind="pe32_dll" if filename.endswith(".dll") else "pe32_exe")
        engine_results[filename] = rec
        if not rec["matches_pin"]:
            engine_mismatches.append(filename)

    fs_targets: list[tuple[str, str, dict[str, Any], str]] = [
        ("finalstand.module", "file", fs_profile["original_descriptor"], "original_descriptor"),
        ("Profiler.dll", "pe32_dll", fs_profile["profiler"], "profiler"),
        ("fsmods/LastStandPatch.dll", "pe32_dll", fs_profile["last_stand_patch"], "last_stand_patch"),
    ]
    for rel, expected in fs_profile["data_files"].items():
        kind = "sga" if rel.lower().endswith(".sga") else "file"
        fs_targets.append((rel, kind, expected, f"data_files.{rel}"))

    scenario_archive = fs_profile.get("local_scenarios", {}).get("archive", {})
    if scenario_archive.get("path"):
        fs_targets.append((scenario_archive["path"], "sga", scenario_archive, "local_scenarios.archive"))

    fs_results: dict[str, dict[str, Any]] = {}
    missing_fs: list[str] = []
    invalid_fs: list[str] = []
    changed_fs: list[str] = []
    final_stand_version: str | None = None
    sga_member_results: dict[str, dict[str, Any]] = {}
    changed_inner_members: list[str] = []
    missing_inner_members: list[str] = []
    skipped_sga_archives: list[str] = []
    map_pak_results: dict[str, dict[str, Any]] = {}
    changed_map_paks: list[str] = []
    missing_map_paks: list[str] = []
    invalid_map_paks: list[str] = []
    new_map_paks: list[str] = []

    if resolved_variant == "lssfs":
        final_stand_version = read_module_mod_version(resolved_root / "finalstand.module")
        for rel, kind, expected, profile_key in fs_targets:
            rec = _inspect_file(resolved_root / rel, expected, kind=kind)
            rec["profile_key"] = profile_key
            fs_results[rel] = rec
            if not rec["exists"]:
                missing_fs.append(rel)
            elif not rec["valid_structure"]:
                invalid_fs.append(rel)
            elif not rec["matches_pin"]:
                changed_fs.append(rel)
        sga_member_results, changed_inner_members, missing_inner_members, skipped_sga_archives = inspect_sga_members(
            resolved_root,
            members=fs_archive_members,
        )
        if map_cache is not None:
            map_pak_results, changed_map_paks, missing_map_paks, invalid_map_paks, new_map_paks = inspect_map_cache(
                map_cache.resolve(),
                fs_profile,
            )

    has_updated_fs = bool(
        changed_fs
        or changed_inner_members
        or missing_inner_members
        or changed_map_paks
        or missing_map_paks
        or new_map_paks
    )
    if engine_mismatches:
        status = _STATUS_UNSUPPORTED_ENGINE
        exit_code = 2
    elif resolved_variant == "lssfs" and (missing_fs or invalid_fs or invalid_map_paks):
        status = _STATUS_FINAL_STAND_MISSING
        exit_code = 2
    elif resolved_variant == "lssfs" and has_updated_fs:
        status = _STATUS_UPDATED_FINAL_STAND
        exit_code = 0
    else:
        status = _STATUS_VERIFIED
        exit_code = 0

    update_kind: str | None = None
    if status == _STATUS_UPDATED_FINAL_STAND:
        pinned_version = fs_profile.get("mod_version")
        same_observed_version = bool(
            final_stand_version is not None
            and pinned_version
            and final_stand_version == str(pinned_version)
        )
        if "finalstand.module" not in changed_fs or same_observed_version:
            update_kind = "same_version_hotfix"
        else:
            update_kind = "descriptor_or_version_update"

    guidance = _build_guidance(
        status=status,
        variant=resolved_variant,
        game_root=resolved_root,
        engine_mismatches=engine_mismatches,
        changed_fs=changed_fs,
        missing_fs=missing_fs,
        invalid_fs=invalid_fs,
        final_stand_version=final_stand_version,
        update_kind=update_kind,
        sga_member_results=sga_member_results,
        changed_inner_members=changed_inner_members,
        missing_inner_members=missing_inner_members,
        skipped_sga_archives=skipped_sga_archives,
        changed_map_paks=changed_map_paks,
        missing_map_paks=missing_map_paks,
        invalid_map_paks=invalid_map_paks,
        new_map_paks=new_map_paks,
    )

    return {
        "status": status,
        "exit_code": exit_code,
        "variant": resolved_variant,
        "game_root": str(resolved_root),
        "final_stand_version": final_stand_version,
        "update_kind": update_kind,
        "engine_binaries": engine_results,
        "final_stand_files": fs_results,
        "changed_files": changed_fs,
        "missing_files": missing_fs,
        "invalid_files": invalid_fs,
        "engine_mismatches": engine_mismatches,
        "final_stand_sga_members": sga_member_results,
        "changed_inner_members": changed_inner_members,
        "missing_inner_members": missing_inner_members,
        "skipped_sga_archives": skipped_sga_archives,
        "map_paks": map_pak_results,
        "changed_map_paks": changed_map_paks,
        "missing_map_paks": missing_map_paks,
        "invalid_map_paks": invalid_map_paks,
        "new_map_paks": new_map_paks,
        "companion_table_pins_present": bool(companion_pins.get("megabinary")),
        "recommended_actions": guidance,
    }


def _build_guidance(
    *,
    status: str,
    variant: str,
    game_root: Path,
    engine_mismatches: list[str],
    changed_fs: list[str],
    missing_fs: list[str],
    invalid_fs: list[str],
    final_stand_version: str | None = None,
    update_kind: str | None = None,
    sga_member_results: dict[str, dict[str, Any]] | None = None,
    changed_inner_members: list[str] | None = None,
    missing_inner_members: list[str] | None = None,
    skipped_sga_archives: list[str] | None = None,
    changed_map_paks: list[str] | None = None,
    missing_map_paks: list[str] | None = None,
    invalid_map_paks: list[str] | None = None,
    new_map_paks: list[str] | None = None,
) -> list[str]:
    if status == _STATUS_VERIFIED:
        return [
            f"All checked pins match for {variant.upper()}. Build or run LssLauncher / LssFsLauncher directly.",
        ]
    if status == _STATUS_UPDATED_FINAL_STAND:
        member_results = sga_member_results or {}
        inner_changed = changed_inner_members or []
        inner_missing = missing_inner_members or []
        skipped = skipped_sga_archives or []
        pak_changed = changed_map_paks or []
        pak_missing = missing_map_paks or []
        pak_new = new_map_paks or []

        parts: list[str] = []
        if changed_fs:
            parts.append("outer files: " + ", ".join(changed_fs))
        if inner_changed:
            parts.append("inner SGA5 members: " + ", ".join(inner_changed))
        if inner_missing:
            parts.append("missing inner SGA5 members: " + ", ".join(inner_missing))
        if pak_changed:
            parts.append("map .paks: " + ", ".join(pak_changed))
        if pak_missing:
            parts.append("missing map .paks: " + ", ".join(pak_missing))
        if pak_new:
            parts.append("new map .paks: " + ", ".join(pak_new))

        actions: list[str] = [
            f"Detected updated Final Stand files ({'; '.join(parts)})." if parts else "Detected Final Stand changes.",
        ]
        if update_kind == "same_version_hotfix":
            ver_note = f" (ModVersion stayed '{final_stand_version}')" if final_stand_version else " (descriptor ModVersion unchanged)"
            actions.append(f"Classification: silent in-place Final Stand hotfix{ver_note}.")
        actions.append(
            "LssFsLauncher.exe remains runnable with an amber compatibility warning; fsmods/LastStandPatch.dll is bound dynamically if valid PE32/i386."
        )

        outer_sga_changed = any(rel.lower().endswith(".sga") for rel in changed_fs)
        impacts = {member_results[k]["impact"] for k in (inner_changed + inner_missing) if k in member_results}
        if outer_sga_changed and not skipped and not inner_changed and not inner_missing:
            actions.append(
                "Inner SGA5 check: all pinned inner members are unchanged (outer-only archive update); only packaging/config/final_stand_mount_profile.json needs a pin refresh (no .gfx, .scar, or generated C++ header rebuild required)."
            )
        elif skipped:
            actions.append(
                "Inner SGA5 scan skipped non-full/unreadable archive(s): " + ", ".join(skipped) + "."
            )
        if "attrib_headers" in impacts:
            actions.append(
                "Attribute tables changed (tuning_info.rbf / fieldnames.flb): update pins in packaging/game_input_profile.py, regenerate final_stand_roster.generated.h, final_stand_random_pool.generated.h, final_stand_host_equipment.generated.h, final_stand_debrief_portraits.generated.h, and final_stand_mission_lua.generated.h, and update their SHA-256 pins in cmake/FinalStandRuntime.cmake."
            )
        if "mission_overlay" in impacts:
            actions.append(
                "SCAR mission donors changed: update SCAR pins in packaging/game_input_profile.py, re-run packaging/final_stand/final_stand_mission.py --emit-header, and update final_stand_mission_lua.generated.h in cmake/FinalStandRuntime.cmake."
            )
        if "ui_movies" in impacts:
            actions.append(
                "UI movies changed (.gfx): update FS_*_MOVIE pins in packaging/game_input_profile.py, inspect anchors such as NATIVE_MAP_REGISTRATION in packaging/final_stand/final_stand_lobby.py, rebuild patched .gfx movies (packaging/final_stand/final_stand_hero.py, packaging/final_stand/final_stand_lobby.py, and party movie) and LSSFS.sga, then refresh FS_*_OUTPUT and local_addon_archive."
            )
        if pak_changed or pak_missing or pak_new:
            actions.append(
                "Map .pak cache changed or gained new maps: update local_scenarios.routes in packaging/config/final_stand_mount_profile.json, rebuild LSSFS.sga via packaging/movies/ui_archive.py --scenario-paks ..., and update local_addon_archive."
            )

        actions.extend([
            "Emit a candidate mount profile and review diffs against packaging/config/final_stand_mount_profile.json via --emit-profile out/fs_profile_candidate.json (see " + _ADAPTATION_DOC + ").",
            f'python -B packaging/game_inputs.py --game-root "{game_root}" --output-dir out/game_inputs_lssfs --variant lssfs',
            "pwsh -NoProfile -File scripts/run_offline_checks.ps1 -BuildDir out/my-offline-check",
        ])
        return actions
    if status == _STATUS_FINAL_STAND_MISSING:
        problems = ", ".join(missing_fs + invalid_fs + (invalid_map_paks or []))
        return [
            f"Final Stand installation is incomplete or structurally invalid ({problems}).",
            "Install or repair stock Final Stand in this DOW2 folder before running LssFsLauncher.exe.",
        ]
    return [
        f"Base game binaries differ from supported_game.h ({', '.join(engine_mismatches)}).",
        "DOW2.exe / SimEngine.dll / Localizer.dll hook offsets are pinned tightly. Audit RVA offsets and update src/bootstrap/verification/supported_game.h (see " + _ADAPTATION_DOC + ") before re-running runtime checks.",
    ]


def build_candidate_profile(report: dict[str, Any], base_profile: dict[str, Any]) -> dict[str, Any]:
    """Return an updated copy of final_stand_mount_profile.json using observed valid files."""
    candidate = json.loads(json.dumps(base_profile))
    for rel, rec in report.get("final_stand_files", {}).items():
        if not rec.get("valid_structure"):
            continue
        updated_entry = {"bytes": rec["actual_bytes"], "sha256": rec["actual_sha256"]}
        key = rec.get("profile_key", "")
        if key in ("original_descriptor", "profiler", "last_stand_patch"):
            candidate[key] = updated_entry
        elif key.startswith("data_files."):
            rel_key = key[len("data_files.") :]
            if rel_key in candidate.get("data_files", {}):
                candidate["data_files"][rel_key] = updated_entry
        elif key == "local_scenarios.archive":
            candidate.setdefault("local_scenarios", {})["archive"] = {"path": rel, **updated_entry}
    routes = candidate.setdefault("local_scenarios", {}).setdefault("routes", {})
    for route_name, rec in report.get("map_paks", {}).items():
        if not rec.get("valid_structure"):
            continue
        route = routes.get(route_name)
        if isinstance(route, dict):
            route["pak"] = {
                "file": rec["file"],
                "bytes": rec["actual_bytes"],
                "sha256": rec["actual_sha256"],
            }
    return candidate


def verify_internal_pins(
    *,
    supported_header: Path = _SUPPORTED_GAME_HEADER,
    fs_profile_path: Path = _FS_PROFILE_PATH,
    companion_pins_path: Path = _COMPANION_PINS_PATH,
) -> dict[str, Any]:
    """Verify internal consistency between supported_game.h and JSON pin ledgers."""
    engine_pins = read_supported_engine_pins(supported_header)
    fs_profile = json.loads(fs_profile_path.read_text(encoding="utf-8"))
    companion_pins = json.loads(companion_pins_path.read_text(encoding="utf-8"))

    required_fs = ("game_executable", "profiler", "last_stand_patch", "original_descriptor", "data_files")
    missing_fs = [key for key in required_fs if key not in fs_profile]
    if missing_fs:
        raise ValueError("Missing required keys in Final Stand profile: " + ", ".join(missing_fs))
    if not isinstance(companion_pins, dict) or "megabinary" not in companion_pins:
        raise ValueError("Companion pin ledger must define 'megabinary'")

    profile_exe = str(fs_profile["game_executable"].get("sha256", "")).upper()
    header_exe = engine_pins["LSS_SUPPORTED_GAME_SHA256"]
    if profile_exe != header_exe:
        raise ValueError(
            f"DOW2.exe SHA-256 mismatch between supported_game.h ({header_exe}) "
            f"and final_stand_mount_profile.json ({profile_exe})"
        )
    return {
        "status": "PINS_CONSISTENT",
        "engine_binaries": len(engine_pins),
        "final_stand_data_files": len(fs_profile["data_files"]),
        "dow2_sha256": header_exe,
    }


def _format_human(report: dict[str, Any]) -> str:
    lines = [
        f"Status: {report['status']} (variant={report['variant']})",
        f"Game root: {report['game_root']}",
    ]
    if report.get("final_stand_version"):
        lines.append(f"Final Stand ModVersion: {report['final_stand_version']}")
    if report.get("update_kind"):
        lines.append(f"Update kind: {report['update_kind']}")
    lines.extend([
        "",
        "Engine binaries (supported_game.h):",
    ])
    for name, rec in report["engine_binaries"].items():
        state = "MATCH" if rec["matches_pin"] else ("MISSING" if not rec["exists"] else "MISMATCH")
        lines.append(f"  - {name}: {state} (actual={rec['actual_sha256'] or 'missing'})")
    if report["final_stand_files"]:
        lines.append("")
        lines.append("Final Stand files (final_stand_mount_profile.json):")
        for rel, rec in report["final_stand_files"].items():
            if not rec["exists"]:
                state = "MISSING"
            elif not rec["valid_structure"]:
                state = "INVALID_FORMAT"
            elif rec["matches_pin"]:
                state = "MATCH"
            else:
                state = "UPDATED"
            lines.append(f"  - {rel}: {state} (bytes={rec['actual_bytes']}, sha256={rec['actual_sha256']})")
    sga_members = report.get("final_stand_sga_members") or {}
    skipped_archives = report.get("skipped_sga_archives") or []
    if sga_members or skipped_archives:
        matched = sum(1 for rec in sga_members.values() if rec.get("state") == "MATCH")
        updated = sum(1 for rec in sga_members.values() if rec.get("state") == "UPDATED")
        missing = sum(1 for rec in sga_members.values() if rec.get("state") == "MISSING")
        lines.append("")
        lines.append(
            f"Inner SGA5 members (game_input_profile.py): {matched} MATCH, {updated} UPDATED, {missing} MISSING"
        )
        for key, rec in sga_members.items():
            if rec.get("state") != "MATCH":
                lines.append(
                    f"  - {key}: {rec['state']} (impact={rec['impact']}, "
                    f"bytes={rec['actual_bytes']}, sha256={rec['actual_sha256']})"
                )
        if skipped_archives:
            lines.append(f"  - skipped non-full/unreadable archives: {', '.join(skipped_archives)}")
    map_paks = report.get("map_paks") or {}
    new_map_paks = report.get("new_map_paks") or []
    if map_paks or new_map_paks:
        lines.append("")
        lines.append("Map .pak cache (local_scenarios.routes):")
        for route_name, rec in map_paks.items():
            if not rec["exists"]:
                state = "MISSING"
            elif not rec["valid_structure"]:
                state = "INVALID_ZIP"
            elif rec["matches_pin"]:
                state = "MATCH"
            else:
                state = "UPDATED"
            lines.append(
                f"  - {route_name} ({rec['file']}): {state} "
                f"(bytes={rec['actual_bytes']}, sha256={rec['actual_sha256']})"
            )
        if new_map_paks:
            lines.append(f"  - untracked new .pak file(s): {', '.join(new_map_paks)}")
    lines.append("")
    lines.append("Recommended actions:")
    for item in report["recommended_actions"]:
        lines.append(f"  * {item}")
    return "\n".join(lines)


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(description="Inspect DOW2 / Final Stand version compatibility.")
    parser.add_argument("--game-root", type=Path, help="Path to Dawn of War II - Retribution directory")
    parser.add_argument("--map-cache", type=Path,
                        help="Optional directory containing downloaded Final Stand map .pak archives")
    parser.add_argument("--variant", choices=("auto", "lss", "lssfs"), default="auto", help="Variant to verify")
    parser.add_argument("--check-pins", action="store_true",
                        help="Verify internal consistency of supported_game.h and packaging JSON pins")
    parser.add_argument("--json", action="store_true", help="Print machine-readable JSON output")
    parser.add_argument("--strict", action="store_true", help="Exit non-zero even on UPDATED_FINAL_STAND")
    parser.add_argument("--emit-profile", type=Path, help="Optional output path for an updated Final Stand profile JSON")
    args = parser.parse_args(argv)

    if args.check_pins:
        try:
            summary = verify_internal_pins()
        except (OSError, ValueError, RuntimeError) as exc:
            print(f"Pin check failed: {exc}", file=sys.stderr)
            return 2
        if args.json:
            print(json.dumps(summary, indent=2))
        else:
            print(
                f"Pins OK: {summary['engine_binaries']} engine hashes, "
                f"{summary['final_stand_data_files']} Final Stand data pins "
                f"(DOW2.exe={summary['dow2_sha256']})"
            )
        return 0

    if args.game_root is None:
        parser.error("--game-root is required unless --check-pins is specified")

    if not args.game_root.is_dir():
        print(f"Game directory does not exist: {args.game_root}", file=sys.stderr)
        return 2

    if args.map_cache is not None and not args.map_cache.is_dir():
        print(f"Map cache directory does not exist: {args.map_cache}", file=sys.stderr)
        return 2

    report = inspect_installation(args.game_root, variant=args.variant, map_cache=args.map_cache)

    if args.emit_profile:
        base_profile = json.loads(_FS_PROFILE_PATH.read_text(encoding="utf-8"))
        candidate = build_candidate_profile(report, base_profile)
        out_path = args.emit_profile.resolve()
        out_path.parent.mkdir(parents=True, exist_ok=True)
        out_path.write_text(json.dumps(candidate, indent=2) + "\n", encoding="utf-8")

    if args.json:
        print(json.dumps(report, indent=2))
    else:
        print(_format_human(report))

    if args.strict and report["status"] == _STATUS_UPDATED_FINAL_STAND:
        return 1
    return int(report["exit_code"])


if __name__ == "__main__":
    raise SystemExit(main())
