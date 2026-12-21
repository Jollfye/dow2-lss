#!/usr/bin/env python3
"""Build a Last Stand archive from pinned local assets.

The caller supplies the assets and a separately obtained archiver. This
program does not install the archive or read a retained reference archive.
"""
from __future__ import annotations

import argparse
from collections.abc import Iterable
from dataclasses import dataclass, replace
import hashlib
import json
import os
from pathlib import Path, PurePosixPath, PureWindowsPath
import struct
import subprocess
import sys
import zlib

sys.dont_write_bytecode = True
_PACKAGING_ROOT = Path(__file__).resolve().parents[1]
if str(_PACKAGING_ROOT) not in sys.path:
    sys.path.insert(0, str(_PACKAGING_ROOT))
from movies.last_stand_ui_identity import ARCHIVE_BYTES, ARCHIVE_SHA256, MATCHMAKING_MOVIE_PIN  # noqa: E402
from game_input_profile import (  # noqa: E402
    FINAL_STAND_ADDON_ARCHIVE,
    FINAL_STAND_LOCAL_ADDON_ARCHIVE,
    FS_HERO_OUTPUT,
    FS_MATCHMAKING_OUTPUT,
    FS_PARTY_OUTPUT,
)
from movies.inventory_movie import PROFILES as INVENTORY_PROFILES  # noqa: E402
from ui.codec import toolchain  # noqa: E402


PUBLIC = Path(os.path.abspath(__file__)).parents[2]
ARCHIVE_NAME = "LSS.sga"
RAW_ARCHIVE_NAME = "LSS.sga"
ARCHIVER_BYTES = 640384
ARCHIVER_SHA256 = "45408C4D72E344226A40D2308CD432E51886A0178E3CB4906D91389407AA29E7"
DESIGN_SHA256 = "01D6C697C2B3DBFAA18400CCA56B814180A30ADC8B03F7F30B9762541DC2C307"
BUFFER_COMPRESSED_EXTENSIONS = frozenset({"hkanim", "hkx"})
MEMBER_MTIME = 1300000000
CLOCK_OFFSET = 0xC0
CLOCK_BYTES = bytes.fromhex("F791E26A")

MEMBERS = {
    "hero": {"path": "ui/movies/front_end/last_stand_hero_selection_panel.gfx",
             "bytes": 152440, "sha256": "4B96674640A8282BB8F6C119C4D6711BFE409DA979398A3AD24030825007A488"},
    "matchmaking": {"path": "ui/movies/front_end/last_stand_matchmaking.gfx",
                    "bytes": MATCHMAKING_MOVIE_PIN[0], "sha256": MATCHMAKING_MOVIE_PIN[1]},
    "party": {"path": "ui/movies/front_end/last_stand_party_panel.gfx",
              "bytes": 83683, "sha256": "8A772186B6D336700D9996B0162D440F78672C19619F5B9E179B2D11123B2EEB"},
    "inventory": {"path": "ui/movies/bridge/last_stand_inventory.gfx",
                  "bytes": INVENTORY_PROFILES["lss"].movie[0], "sha256": INVENTORY_PROFILES["lss"].movie[1]},
}

@dataclass(frozen=True)
class ArchiveProfile:
    name: str
    raw_name: str
    design_sha256: str
    archive_bytes: int
    archive_sha256: str
    index_bytes: int
    members: dict

    def toc_members(self) -> dict[str, set[str]]:
        volumes = {}
        for spec in self.members.values():
            volumes.setdefault(spec.get("toc", "DATA"), set()).add(spec["path"])
        return volumes

    def design(self) -> bytes:
        paths = [PureWindowsPath(spec["path"]) for spec in self.members.values()]
        extensions = tuple(dict.fromkeys(path.suffix[1:] for path in paths))
        folders = dict.fromkeys(PureWindowsPath(spec.get("toc", "DATA").title(), path.parent)
                                for spec, path in zip(self.members.values(), paths, strict=True))
        name = PureWindowsPath(self.raw_name).stem
        lines = [f'<Archive Name="{name}" DefaultCompression="Buffer" DefaultRoot="root" '
                 f'ArchiveFile="{self.raw_name}">']
        lines.extend(f'\t<IncludeRule Extensions="{ext}" MinSize="-1" MaxSize="-1" />' for ext in extensions)
        lines.extend(
            f'\t<CompressionRule Extensions="{ext}" MinSize="-1" MaxSize="-1" '
            f'CompressionType="{"Buffer" if ext.lower() in BUFFER_COMPRESSED_EXTENSIONS else "Stream"}" />'
            for ext in extensions
        )
        for toc in self.toc_members():
            lines.append(f'\t<TOC Name="{toc}" Alias="{toc}" RelativeRoot="{toc.title()}\\" />')
        lines.extend(f'\t<Directory Name="{folder}" />' for folder in folders)
        return "\n".join([*lines, "</Archive>", ""]).encode("ascii")


STANDALONE = ArchiveProfile(ARCHIVE_NAME, RAW_ARCHIVE_NAME, DESIGN_SHA256,
                            ARCHIVE_BYTES, ARCHIVE_SHA256, 476, MEMBERS)
FS_MEMBER_PINS = {"hero": FS_HERO_OUTPUT, "matchmaking": FS_MATCHMAKING_OUTPUT, "party": FS_PARTY_OUTPUT,
                  "inventory": INVENTORY_PROFILES["lssfs"].movie}
FINAL_STAND_ARCHIVE = ArchiveProfile(
    "LSSFS.sga", "LSSFS.sga", "AAB1EBCBB6BD5668CA111912042AE6354BF603B1A5DACE95CAA65A41730352D7",
    *FINAL_STAND_ADDON_ARCHIVE, 476,
    {label: {"path": MEMBERS[label]["path"], "bytes": pin[0], "sha256": pin[1]}
     for label, pin in FS_MEMBER_PINS.items()},
)
FS_LOCAL_INVENTORY_PIN = INVENTORY_PROFILES["lssfs-local"].movie
FINAL_STAND_LOCAL_ARCHIVE = ArchiveProfile(
    FINAL_STAND_ARCHIVE.name, FINAL_STAND_ARCHIVE.raw_name,
    "71A56E630175414F026F393D0B681ACB50385D5AE4742542A73B1EF59C6C1A45",
    *FINAL_STAND_LOCAL_ADDON_ARCHIVE, 10957,
    {**FINAL_STAND_ARCHIVE.members,
     "inventory": {"path": MEMBERS["inventory"]["path"], "bytes": FS_LOCAL_INVENTORY_PIN[0],
                   "sha256": FS_LOCAL_INVENTORY_PIN[1]}},
)
PROFILES = {"lss": STANDALONE, "lssfs": FINAL_STAND_ARCHIVE, "lssfs-local": FINAL_STAND_LOCAL_ARCHIVE}


def archive_directories(paths: Iterable[str]) -> set[str]:
    return {"" if parent == PurePosixPath(".") else parent.as_posix()
            for path in paths for parent in PurePosixPath(path).parents}


def snapshot_source(path: Path, label: str) -> tuple[dict, tuple]:
    """Pin the actual source used here and reject later identity changes."""
    source = toolchain.checked_existing(path, "file", label)
    try:
        before = source.lstat()
        digest = hashlib.sha256()
        count = 0
        with source.open("rb") as stream:
            opened = os.fstat(stream.fileno())
            while True:
                block = stream.read(1024 * 1024)
                if not block:
                    break
                count += len(block)
                digest.update(block)
            after = os.fstat(stream.fileno())
        toolchain.checked_existing(source, "file", label)
        final = source.lstat()
    except OSError as exc:
        raise toolchain.Refusal(label + "_UNREADABLE", str(exc)) from exc
    identity = toolchain.file_identity(before)
    toolchain.require(identity == toolchain.file_identity(opened) == toolchain.file_identity(after)
                      == toolchain.file_identity(final) and count == before.st_size,
                      label + "_CHANGED_DURING_READ")
    return {"path": str(source), "bytes": count, "sha256": digest.hexdigest().upper()}, identity


def load_inputs(args, profile: ArchiveProfile = STANDALONE) -> tuple[dict, dict, tuple]:
    members = {}
    facts = {}
    identities = set()
    for label, spec in profile.members.items():
        data, fact, identity = toolchain.read_pinned(
            getattr(args, label), spec["bytes"], spec["sha256"], "MEMBER_" + label.upper(), spec["bytes"])
        toolchain.require(identity[:2] not in identities, "MEMBER_INPUTS_ALIAS", label)
        identities.add(identity[:2])
        members[spec["path"]] = data
        facts[label] = (fact, identity)
    tool_data, tool_fact, tool_identity = toolchain.read_pinned(
        args.archiver, ARCHIVER_BYTES, ARCHIVER_SHA256, "ARCHIVER", ARCHIVER_BYTES)
    toolchain.require(tool_identity[:2] not in identities, "ARCHIVER_INPUT_ALIAS")
    return members, facts, (tool_data, tool_fact, tool_identity)


def inputs_unchanged(facts: dict, tool: tuple, profile: ArchiveProfile = STANDALONE) -> None:
    for label, spec in profile.members.items():
        fact, identity = facts[label]
        _, current, current_identity = toolchain.read_pinned(
            fact["path"], spec["bytes"], spec["sha256"], "MEMBER_AFTER_" + label.upper(), spec["bytes"])
        toolchain.require(current == fact and current_identity == identity,
                          "MEMBER_CHANGED_DURING_BUILD", label)
    data, fact, identity = tool
    current_data, current, current_identity = toolchain.read_pinned(
        fact["path"], ARCHIVER_BYTES, ARCHIVER_SHA256, "ARCHIVER_AFTER", ARCHIVER_BYTES)
    toolchain.require(current_data == data and current == fact and current_identity == identity,
                      "ARCHIVER_CHANGED_DURING_BUILD")


def read_raw_archive(path: Path, size: int = ARCHIVE_BYTES) -> bytes:
    """Bound and stabilize the fresh archiver result before parsing it."""
    archive = toolchain.checked_existing(path, "file", "RAW_ARCHIVE")
    try:
        before = archive.lstat()
        toolchain.require(before.st_size == size, "RAW_ARCHIVE_SIZE_MISMATCH")
        with archive.open("rb") as stream:
            opened = os.fstat(stream.fileno())
            data = stream.read(size + 1)
            after = os.fstat(stream.fileno())
        toolchain.checked_existing(archive, "file", "RAW_ARCHIVE")
        final = archive.lstat()
    except OSError as exc:
        raise toolchain.Refusal("RAW_ARCHIVE_UNREADABLE", str(exc)) from exc
    toolchain.require(toolchain.file_identity(before) == toolchain.file_identity(opened)
                      == toolchain.file_identity(after) == toolchain.file_identity(final)
                      and len(data) == size, "RAW_ARCHIVE_CHANGED_DURING_READ")
    return data


def build_raw(output: Path, members: dict, tool_path: Path,
              profile: ArchiveProfile = STANDALONE) -> tuple[bytes, dict]:
    """Stage the inputs and invoke the pinned vendor tool once."""
    design = profile.design()
    toolchain.require(toolchain.sha(design) == profile.design_sha256, "DESIGN_IDENTITY_MISMATCH")
    build = output / "build"
    toolchain.make_directory(build)
    root = build / "root"
    local = build / "local_environment"
    toolchain.make_directory(root)
    toolchain.make_directory(local)
    for toc, paths in profile.toc_members().items():
        for directory in sorted(archive_directories(paths)):
            toolchain.make_directory(root / toc.title() / directory)
    staged = {}
    for spec in profile.members.values():
        target = root / spec.get("toc", "DATA").title() / spec["path"]
        payload = members[spec["path"]]
        toolchain.require(len(payload) == spec["bytes"] and toolchain.sha(payload) == spec["sha256"],
                          "STAGED_INPUT_IDENTITY_MISMATCH", spec["path"])
        toolchain.write_new(target, payload)
        os.utime(target, (MEMBER_MTIME, MEMBER_MTIME))
        toolchain.require(int(target.stat().st_mtime) == MEMBER_MTIME,
                          "STAGED_MEMBER_MTIME_MISMATCH", spec["path"])
        staged[spec["path"]] = target
    design_name = profile.raw_name + "_design"
    toolchain.write_new(build / design_name, design)
    env = os.environ.copy()
    for key in ("TEMP", "TMP", "TMPDIR", "HOME", "USERPROFILE", "APPDATA", "LOCALAPPDATA",
                "XDG_CACHE_HOME", "XDG_CONFIG_HOME", "XDG_DATA_HOME"):
        env[key] = str(local)
    argv = [str(tool_path), "-c", "-r", "root", "-cf", design_name,
            "-a", "..\\" + profile.raw_name, "-log", "build.log"]
    try:
        proc = subprocess.run(argv, cwd=build, env=env, stdin=subprocess.DEVNULL,
                              stdout=subprocess.PIPE, stderr=subprocess.PIPE, timeout=120,
                              creationflags=toolchain.NO_WINDOW, check=False)
    except subprocess.TimeoutExpired as exc:
        toolchain.write_new(build / "archiver.stdout", exc.stdout or b"")
        toolchain.write_new(build / "archiver.stderr", exc.stderr or b"")
        raise toolchain.Refusal("ARCHIVER_TIMEOUT") from exc
    except OSError as exc:
        raise toolchain.Refusal("ARCHIVER_START_FAILED", str(exc)) from exc
    toolchain.write_new(build / "archiver.stdout", proc.stdout)
    toolchain.write_new(build / "archiver.stderr", proc.stderr)
    toolchain.require(proc.returncode == 0, "ARCHIVER_EXIT", str(proc.returncode))
    staged_design, _, _ = toolchain.read_pinned(build / design_name, len(design), profile.design_sha256,
                                                "STAGED_DESIGN", len(design))
    toolchain.require(staged_design == design, "STAGED_DESIGN_CHANGED")
    for spec in profile.members.values():
        target = staged[spec["path"]]
        data, _, _ = toolchain.read_pinned(target, spec["bytes"], spec["sha256"],
                                           "STAGED_MEMBER", spec["bytes"])
        toolchain.require(data == members[spec["path"]] and int(target.stat().st_mtime) == MEMBER_MTIME,
                          "STAGED_MEMBER_CHANGED", spec["path"])
    return read_raw_archive(build / profile.raw_name, profile.archive_bytes), {
        "invocations": 1, "argv": argv, "cwd": str(build), "exit_code": proc.returncode}


def validate_archive(data: bytes, members: dict, profile: ArchiveProfile = STANDALONE) -> dict:
    """Validate the pinned SGA5 index, ownership, member streams, CRCs and EOF."""
    paths = {spec["path"] for spec in profile.members.values()}
    count = len(paths)
    volumes = profile.toc_members()
    directory_count = sum(len(archive_directories(files)) for files in volumes.values())
    directory_table = 24 + 138 * len(volumes)
    file_table = directory_table + 12 * directory_count
    toolchain.require(set(members) == paths, "SGA_EXPECTED_MEMBER_SET")
    toolchain.require(len(data) == profile.archive_bytes and data[:12] == b"_ARCHIVE" + struct.pack("<I", 5),
                      "SGA_HEADER_MISMATCH")
    try:
        size, base, index, legacy_b8, legacy_bc = struct.unpack_from("<5I", data, 0xAC)
        toolchain.require((size, base, index, legacy_b8, legacy_bc) ==
                          (profile.index_bytes, 196, profile.archive_bytes - profile.index_bytes, 1, 0)
                          and index + size == len(data), "SGA_INDEX_BOUNDS")
        idx = data[index:]
        to, tn, do, dn, fo, fn, so, sn = struct.unpack_from("<IHIHIHIH", idx, 0)
        toolchain.require((to, tn, do, dn, fo, fn, so, sn) ==
                          (24, len(volumes), directory_table, directory_count, file_table, count, file_table + 22 * count,
                           directory_count + count),
                          "SGA_INDEX_LAYOUT")
        strings = idx[so:]
        toolchain.require(strings.endswith(b"\0") and strings.count(b"\0") == sn,
                          "SGA_STRING_COUNT")

        def name(offset: int) -> str:
            toolchain.require(offset < len(strings) and (offset == 0 or strings[offset - 1] == 0),
                              "SGA_NAME_OFFSET")
            end = strings.find(b"\0", offset)
            toolchain.require(end >= 0, "SGA_NAME_TERMINATOR")
            return strings[offset:end].decode("ascii")

        directories = list(struct.iter_unpack("<IHHHH", idx[do:fo]))
        directory_names = [name(row[0]).replace("\\", "/") for row in directories]
        owners = {}
        dir_start = file_start = 0
        for i, (volume, volume_paths) in enumerate(volumes.items()):
            expected_dirs = archive_directories(volume_paths)
            dir_end, file_end = dir_start + len(expected_dirs), file_start + len(volume_paths)
            alias, label, *ranges = struct.unpack_from("<64s64s5H", idx, to + 138 * i)
            toolchain.require(alias.rstrip(b"\0") == label.rstrip(b"\0") == volume.encode("ascii")
                              and ranges == [dir_start, dir_end, file_start, file_end, dir_start],
                              "SGA_TOC_MISMATCH", volume)
            toolchain.require(directory_names[dir_start] == ""
                              and set(directory_names[dir_start:dir_end]) == expected_dirs, "SGA_DIRECTORY_MISMATCH")
            for n in range(dir_start, dir_end):
                directory = directory_names[n]
                _, first_dir, end_dir, first_file, end_file = directories[n]
                children = {path for path in expected_dirs if path and path.rpartition("/")[0] == directory}
                toolchain.require(first_dir <= end_dir <= dir_end and first_file <= end_file <= file_end
                                  and (first_dir == end_dir or first_dir >= dir_start)
                                  and (first_file == end_file or first_file >= file_start)
                                  and set(directory_names[first_dir:end_dir]) == children,
                                  "SGA_DIRECTORY_MISMATCH", directory)
                for number in range(first_file, end_file):
                    toolchain.require(number not in owners, "SGA_DUPLICATE_OWNER")
                    owners[number] = (volume, directory)
            dir_start, file_start = dir_end, file_end
        toolchain.require(set(owners) == set(range(fn)), "SGA_MEMBER_OWNERSHIP_MISMATCH")
        result = []
        specs = {item["path"]: item for item in profile.members.values()}
        for number in range(fn):
            no, relative, compressed, uncompressed, mtime, flag = struct.unpack_from("<IIIIIH", idx, fo + number * 22)
            basename = name(no)
            volume, directory = owners[number]
            path = (directory + "/" + basename).lstrip("/")
            toolchain.require(path in volumes[volume] and all(row["path"] != path for row in result),
                              "SGA_MEMBER_PATH_MISMATCH", path)
            spec = specs[path]
            payload, physical = base + relative, base + relative - 260
            expected_flag = 512 if PurePosixPath(path).suffix.lstrip(".").lower() in BUFFER_COMPRESSED_EXTENSIONS else 256
            toolchain.require(base <= physical < payload and payload + compressed <= index
                              and compressed > 0 and uncompressed == spec["bytes"]
                              and mtime == MEMBER_MTIME and flag == expected_flag, "SGA_MEMBER_BOUNDS_MISMATCH", path)
            raw_name = basename.encode("ascii")
            toolchain.require(len(raw_name) < 256
                              and data[physical:physical + 256] == raw_name + bytes(256 - len(raw_name)),
                              "SGA_PHYSICAL_BASENAME_MISMATCH", path)
            crc = struct.unpack_from("<I", data, physical + 256)[0]
            decoder = zlib.decompressobj()
            try:
                inflated = decoder.decompress(data[payload:payload + compressed], spec["bytes"] + 1)
                toolchain.require(decoder.eof and not decoder.unused_data and not decoder.unconsumed_tail
                                  and len(inflated) <= spec["bytes"], "SGA_ZLIB_STREAM_MISMATCH", path)
                inflated += decoder.flush()
            except zlib.error as exc:
                raise toolchain.Refusal("SGA_ZLIB_STREAM_MISMATCH", path) from exc
            toolchain.require(len(inflated) == spec["bytes"] and toolchain.sha(inflated) == spec["sha256"]
                              and inflated == members[path], "SGA_INFLATED_MEMBER_MISMATCH", path)
            toolchain.require(zlib.crc32(inflated) & 0xFFFFFFFF == crc, "SGA_CRC_MISMATCH", path)
            result.append({"toc": volume, "path": path, "bytes": len(inflated), "sha256": toolchain.sha(inflated),
                           "physical_offset": physical, "payload_offset": payload,
                           "compressed_bytes": compressed, "crc32": f"{crc:08X}",
                           "mtime": mtime, "flag": flag})
        toolchain.require({row["path"] for row in result} == paths, "SGA_MEMBER_SET_MISMATCH")
        ordered = sorted(result, key=lambda row: row["physical_offset"])
        toolchain.require(ordered[0]["physical_offset"] == base and base - 4 == CLOCK_OFFSET
                          and all(left["payload_offset"] + left["compressed_bytes"] == right["physical_offset"]
                                  for left, right in zip(ordered, ordered[1:]))
                          and ordered[-1]["payload_offset"] + ordered[-1]["compressed_bytes"] == index,
                          "SGA_PHYSICAL_COVERAGE_MISMATCH")
        return {"archive_bytes": len(data), "index_offset": index, "index_bytes": size,
                "toc": ",".join(volumes), "clock_offset": CLOCK_OFFSET,
                "clock_hex": data[CLOCK_OFFSET:CLOCK_OFFSET + 4].hex().upper(), "members": result}
    except (ValueError, IndexError, struct.error) as exc:
        raise toolchain.Refusal("SGA_PARSE_ERROR", str(exc)) from exc


def normalize_archive(raw: bytes, members: dict, profile: ArchiveProfile = STANDALONE) -> tuple[bytes, dict]:
    before = validate_archive(raw, members, profile)
    normalized = raw[:CLOCK_OFFSET] + CLOCK_BYTES + raw[CLOCK_OFFSET + len(CLOCK_BYTES):]
    toolchain.require(normalized[:CLOCK_OFFSET] == raw[:CLOCK_OFFSET]
                      and normalized[CLOCK_OFFSET + 4:] == raw[CLOCK_OFFSET + 4:],
                      "NORMALIZATION_OUTSIDE_CLOCK")
    after = validate_archive(normalized, members, profile)
    toolchain.require(len(normalized) == profile.archive_bytes and toolchain.sha(normalized) == profile.archive_sha256,
                      "ARCHIVE_IDENTITY_MISMATCH")
    return normalized, {"before": before, "after": after, "normalized_sha256": toolchain.sha(normalized)}


def main(argv=None) -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--variant", choices=PROFILES, default="lss")
    for label in MEMBERS:
        parser.add_argument("--" + label, required=True, type=Path, help="explicit pinned " + label + " movie")
    parser.add_argument("--archive-dir", type=Path, help="owned GameAssets/Archives for lssfs-local HUD textures")
    parser.add_argument("--fs-data-archive", type=Path,
                        help="Final Stand portrait donor if stored outside the standard game directory")
    parser.add_argument("--scenario-paks", type=Path, help="installed Final Stand map cache for lssfs-local")
    parser.add_argument("--archiver", required=True, type=Path, help="separately supplied Archive.exe")
    parser.add_argument("--output-dir", required=True, type=Path, help="new direct child of public/out")
    args = parser.parse_args(argv)
    input_profile = PROFILES[args.variant]
    if args.fs_data_archive is not None and input_profile is not FINAL_STAND_LOCAL_ARCHIVE:
        parser.error("--fs-data-archive applies only to lssfs-local")
    for value, option in ((args.archive_dir, "--archive-dir"), (args.scenario_paks, "--scenario-paks")):
        if (value is not None) != (input_profile is FINAL_STAND_LOCAL_ARCHIVE):
            parser.error(f"{option} is required for lssfs-local and only valid there")
    output = None
    created = False
    try:
        toolchain.require(os.name == "nt", "WINDOWS_REQUIRED")
        output = toolchain.preflight_output(args.output_dir)
        members, member_facts, tool = load_inputs(args, input_profile)
        profile = input_profile
        decorator_archives = []
        scenario_paks = {}
        sources = {"cli": snapshot_source(Path(__file__), "SOURCE_CLI"),
                   "identity": snapshot_source(PUBLIC / "packaging" / "movies" / "last_stand_ui_identity.py",
                                               "SOURCE_IDENTITY"),
                   "toolchain": snapshot_source(Path(toolchain.__file__), "SOURCE_TOOLCHAIN"),
                   "package": snapshot_source(PUBLIC / "packaging" / "ui" / "__init__.py", "SOURCE_PACKAGE"),
                   "python": snapshot_source(Path(sys.executable), "SOURCE_PYTHON")}
        if profile is not STANDALONE:
            for rel in ("final_stand/final_stand_hero.py", "final_stand/final_stand_roster.py", "final_stand/final_stand_lobby.py",
                        "config/final_stand_mount_profile.json", "game_input_profile.py", "movies/hero_movie.py",
                        "movies/inventory_movie.py", "ui/hero/hero_movie_splice.py", "ui/lobby/lobby_mode_and_start_rules.py",
                        "ui/lobby/lobby_copy_link_button.py",
                        "ui/final_stand/final_stand_lobby_layout.py", "ui/lobby/party_panel_transform.py",
                        "ui/final_stand/final_stand_party_wargear.py", "ui/final_stand/final_stand_local_party.py"):
                sources[rel] = snapshot_source(PUBLIC / "packaging" / rel, "SOURCE_LSSFS")
        if profile is FINAL_STAND_LOCAL_ARCHIVE:
            from final_stand.final_stand_ability_icons import read_ability_icons
            from final_stand.final_stand_debrief_portraits import read_custom_portraits
            from final_stand.final_stand_decorators import read_ranged_decorators
            from final_stand.final_stand_nightbringer import read_summon_assets
            from final_stand.final_stand_scenarios import read_local_scenario_paks

            for rel in ("final_stand/final_stand_decorators.py", "tables/sga_index.py"):
                sources[rel] = snapshot_source(PUBLIC / "packaging" / rel, "SOURCE_DECORATORS")
            aliases, decorator_facts, decorator_archives = read_ranged_decorators(args.archive_dir)
            toolchain.require(not members.keys() & aliases.keys(), "DECORATOR_ALIAS_COLLISION")
            members.update(aliases)
            icon_source = "final_stand/final_stand_ability_icons.py"
            sources[icon_source] = snapshot_source(PUBLIC / "packaging" / icon_source, "SOURCE_ABILITY_ICONS")
            icons, icon_facts = read_ability_icons(index for index, _ in decorator_archives)
            toolchain.require(not members.keys() & icons.keys(), "ABILITY_ICON_COLLISION")
            members.update(icons)
            sources["final_stand/final_stand_scenarios.py"] = snapshot_source(
                PUBLIC / "packaging/final_stand/final_stand_scenarios.py", "SOURCE_SCENARIOS"
            )
            arenas, arena_specs, scenario_paks = read_local_scenario_paks(args.scenario_paks)
            toolchain.require(not members.keys() & arenas.keys(), "FINAL_STAND_SCENARIO_ASSET_COLLISION")
            members.update(arenas)
            profile = replace(profile, members={**profile.members, **decorator_facts,
                                                **icon_facts, **arena_specs})
            portrait_source = "final_stand/final_stand_debrief_portraits.py"
            sources[portrait_source] = snapshot_source(PUBLIC / "packaging" / portrait_source, "SOURCE_DEBRIEF_PORTRAITS")
            game_directory = args.archive_dir.resolve().parent.parent
            fs_data = args.fs_data_archive or game_directory / "finalstand/Archives/finalstand_data.sga"
            portraits, portrait_facts, portrait_archive = read_custom_portraits(fs_data)
            toolchain.require(not members.keys() & portraits.keys(), "FS_DEBRIEF_PORTRAIT_COLLISION")
            members.update(portraits)
            profile = replace(profile, members={**profile.members, **portrait_facts})
            nightbringer_source = "final_stand/final_stand_nightbringer.py"
            sources[nightbringer_source] = snapshot_source(PUBLIC / "packaging" / nightbringer_source, "SOURCE_NIGHTBRINGER")
            actor_assets, actor_specs, actor_archives = read_summon_assets(
                (index for index, _ in decorator_archives), portrait_archive)
            toolchain.require(not members.keys() & actor_assets.keys(), "NIGHTBRINGER_MEMBER_COLLISION")
            members.update(actor_assets)
            profile = replace(profile, members={**profile.members, **actor_specs})
        output = toolchain.create_output(output)
        created = True
        try:
            raw, archiver_run = build_raw(output, members, Path(tool[1]["path"]), profile)
            archive, normalization = normalize_archive(raw, members, profile)
        finally:
            inputs_unchanged(member_facts, tool, input_profile)
            for index, _ in decorator_archives:
                index.current()
            if input_profile is FINAL_STAND_LOCAL_ARCHIVE:
                portrait_archive.current()
                for index in actor_archives:
                    index.current()
            for name, (fact, identity) in scenario_paks.items():
                current = toolchain.hash_pinned(fact["path"], fact["sha256"], "FINAL_STAND_MAP_PAK_AFTER")
                current_identity = current.pop("identity")
                toolchain.require(current == fact and current_identity == identity, "FINAL_STAND_MAP_PAK_CHANGED", name)
            for label, (fact, identity) in sources.items():
                current = toolchain.hash_pinned(fact["path"], fact["sha256"], "SOURCE_AFTER_" + label.upper())
                current_identity = current.pop("identity")
                toolchain.require(current == fact and current_identity == identity,
                                  "SOURCE_CHANGED_DURING_BUILD", label)
        archive_path = output / profile.name
        toolchain.write_new(archive_path, archive)
        _, archive_fact, _ = toolchain.read_pinned(archive_path, profile.archive_bytes, profile.archive_sha256,
                                                  "WRITTEN_ARCHIVE", profile.archive_bytes)
        receipt = {"schema": "lss-ui-archive-v1", "status": "PASS_SCOPED",
                   "variant": args.variant,
                   "inputs": {label: fact for label, (fact, _) in member_facts.items()},
                   "archiver": tool[1], "archiver_run": archiver_run, "inputs_unchanged": True,
                   "source_files": {label: fact for label, (fact, _) in sources.items()},
                   "design_sha256": profile.design_sha256, "archive": archive_fact, "normalization": normalization,
                   "scope": {"caller_supplied_members": not decorator_archives, "member_derivation_proved": False,
                             "reference_archive_used": False, "game_launched": False, "installed": False}}
        if decorator_archives:
            receipt["decorator_archives"] = [fact for _, fact in decorator_archives]
            receipt["generated_decorators"] = decorator_facts
            receipt["generated_ability_icons"] = icon_facts
            receipt["generated_debrief_portraits"] = portrait_facts
            receipt["generated_nightbringer_assets"] = actor_specs
        if scenario_paks:
            receipt["scenario_paks"] = {name: fact for name, (fact, _) in scenario_paks.items()}
            receipt["generated_scenarios"] = arena_specs
        toolchain.write_new(output / "ui_archive_receipt.json",
                            (json.dumps(receipt, indent=2) + "\n").encode("utf-8"))
        print(json.dumps({"status": receipt["status"], "archive": archive_fact,
                          "receipt": str(output / "ui_archive_receipt.json")}))
        return 0
    except (toolchain.Refusal, OSError, ValueError, TypeError, KeyError, struct.error, zlib.error) as exc:
        reason = exc.reason if isinstance(exc, toolchain.Refusal) else "UNEXPECTED_ERROR"
        detail = exc.detail if isinstance(exc, toolchain.Refusal) else str(exc)
        failure = {"schema": "lss-ui-archive-v1", "status": "REFUSED", "reason": reason,
                   "detail": detail, "output_created": created}
        if created and output is not None:
            try:
                toolchain.write_new(output / "ui_archive_failure.json",
                                    (json.dumps(failure, indent=2) + "\n").encode("utf-8"))
            except (toolchain.Refusal, OSError):
                pass
        print(json.dumps(failure), file=sys.stderr)
        return 2


if __name__ == "__main__":
    raise SystemExit(main())
