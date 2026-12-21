"""Pinned Retribution and Final Stand build inputs and outputs."""
from __future__ import annotations

import json
from pathlib import Path
from typing import NamedTuple

from tables.companion_tables import TABLE_PINS


class ArchiveInput(NamedTuple):
    archive: str
    member: str
    pin: tuple[int, str]
    alias: str = "DATA"


class GameInputSet(NamedTuple):
    descriptor: str
    descriptor_pin: tuple[int, str]
    archive_directory: str
    members: tuple[ArchiveInput, ...]


_mount_profile = json.loads((Path(__file__).resolve().parent / "config" / "final_stand_mount_profile.json").read_text(encoding="utf-8"))


def _mount_pin(name: str) -> tuple[int, str]:
    artifact = _mount_profile[name]
    return artifact["bytes"], artifact["sha256"]


EXECUTABLE = _mount_pin("game_executable")
DESCRIPTOR = (7584, "3E7A1A06877D35902257E88928A48F1172F945AD8B7AB1DE567459CA9BA6B1B0")
MEGABINARY = ArchiveInput("GameAttrib.sga", "simulation/attrib/attribmegabinary.rb2",
                          (TABLE_PINS["megabinary"]["bytes"], TABLE_PINS["megabinary"]["sha256"]), "Attrib")
FIELDNAMES = ArchiveInput("GameAttrib.sga", "simulation/attrib/fieldnames.flb",
                          (TABLE_PINS["fieldnames"]["bytes"], TABLE_PINS["fieldnames"]["sha256"]), "Attrib")
HEROES = ArchiveInput("005_laststand.sga", "simulation/scar/survive/data/heroes.scar",
                      (27670, "12F9E159BB40304309D63D16D51AAFD33396096E93ECEFEB81C7545D9D6FBF23"))
HERO_MOVIE = ArchiveInput("005_data.sga", "ui/movies/front_end/last_stand_hero_selection_panel.gfx",
                           (95958, "40F5FD270B47C800A999664EB8D6C00BE94779D983107394EF5A0248CEEF09A1"))
LSS_ROSTER = (65296, "FF792CEDFA45E740FC197421F2BCF2B0FE14E76D1AC671F228B3FD654E2D1215")
PARTY_MOVIE = ArchiveInput("000_data.sga", "ui/movies/front_end/last_stand_party_panel.gfx",
                            (63496, "74648B49CCB2F3FE490FEC0B10BAC5F8A05C177F0318FB11D4191FB25103D6C8"))
MATCHMAKING_MOVIE = ArchiveInput("000_data.sga", "ui/movies/front_end/last_stand_matchmaking.gfx",
                                  (74456, "9C15C4FD1F84343888E13298A63FE7FEFA8DFFD254750E298D4DA4057109D244"))
OPTIONS_MOVIE = ArchiveInput("002_data.sga", "ui/movies/front_end/options_form.gfx",
                             (80864, "64DF9D4458FE03ED8C7305CF404CEC733384DA6FA42F91D49D617F836B01129E"))
INVENTORY_MOVIE = ArchiveInput("000_data.sga", "ui/movies/bridge/last_stand_inventory.gfx",
                               (134694, "0360BF2EC381F5901C467DEC68C6E69EC99E8A24A0F9DDCC9E37809B1D33EB51"))
ARCHIVE_INPUTS = (MEGABINARY, FIELDNAMES, HEROES, HERO_MOVIE, PARTY_MOVIE, MATCHMAKING_MOVIE,
                  OPTIONS_MOVIE, INVENTORY_MOVIE)

FINAL_STAND_DESCRIPTOR = _mount_pin("original_descriptor")
FINAL_STAND_DIRECT_DESCRIPTOR = _mount_pin("direct_descriptor")
FINAL_STAND_DIRECT_CONFIG = _mount_pin("direct_config")
FINAL_STAND_ADDON_ARCHIVE = _mount_pin("addon_archive")
FINAL_STAND_LOCAL_ADDON_ARCHIVE = _mount_pin("local_addon_archive")
FS_HERO_OUTPUT = (166397, "0B518C8165775936CF0EA387BB4D00CF059A9FE4CCACB4553A1AF0BAD9A01987")
FS_MATCHMAKING_OUTPUT = (223061, "2CCBD45228024267043726B526049A15F5DB28E7E429F1CE2849618B8887CF68")
FS_PARTY_OUTPUT = (114576, "197E05731BAB33197063F9B56B754C97C2E5DB54F0C57F057A86DC407F204C93")
FINAL_STAND_LOCAL_ROUTES = _mount_profile["local_scenarios"]["routes"]
FINAL_STAND_PROFILER = _mount_pin("profiler")
FINAL_STAND_PATCH = _mount_pin("last_stand_patch")
FINAL_STAND_DATA_FILES = {
    path: (artifact["bytes"], artifact["sha256"]) for path, artifact in _mount_profile["data_files"].items()
}
FINAL_STAND_INSTALL_FILES = {
    "DOW2.exe": EXECUTABLE,
    "DOW2.module": DESCRIPTOR,
    "Profiler.dll": FINAL_STAND_PROFILER,
    "fsmods/LastStandPatch.dll": FINAL_STAND_PATCH,
    **FINAL_STAND_DATA_FILES,
}
FS_TUNING = ArchiveInput("finalstand_attrib.sga", "simulation/attrib/tuning/tuning_info.rbf",
                         (237157, "938ABCE929E138E88048E97C6F30D4B8A9563B710C4203D70465B152BAC4A69F"), "Attrib")
FS_FIELDNAMES = ArchiveInput("finalstand_attrib.sga", FIELDNAMES.member,
                             (52854, "D14C9EB81451D9F91BBD8E973FDBABDD3E8B8C25B29A39B459BC53166B60AAF2"), "Attrib")
FS_HERO_MOVIE = ArchiveInput("finalstand_data.sga", HERO_MOVIE.member,
                              (106395, "4CFE5E22A61AE965BF1AB90CD0993FA8403E4294FF79C0157076376902418B18"))
# Native selector items whose portrait callbacks in this exact movie dismiss
# cannot_access and show Ready. Two further buttons hide Ready, and the last
# two tuning entries have no button. Review these items with any movie update.
FS_READY_SELECTOR_ITEMS = (0, 1, 2, 3, 4, 5, 6, 7)
FS_PARTY_MOVIE = ArchiveInput("finalstand_data.sga", PARTY_MOVIE.member,
                               (65609, "7BE547ADA54C204C88F012EEC484BDAA4497E497492B86F5C161ACF5F5F08630"))
FS_MATCHMAKING_MOVIE = ArchiveInput("finalstand_data.sga", MATCHMAKING_MOVIE.member,
                                     (117792, "F44CAAA013EAFE3CD49C7F11FD9F92F0D2108AF45E0E31E95345DA9FFE19E229"))
FS_INVENTORY_MOVIE = ArchiveInput("finalstand_data.sga", INVENTORY_MOVIE.member,
                                   (134781, "736FE74154426F933D4939DDCF52C36E3017C79C9B2E4E2BDB7FAF6682AD8599"))
FS_MISSION = ArchiveInput("finalstand_data.sga", "simulation/scar/survive/player.scar",
                           (9102, "E7A011C62E8503EF0FEA3BC3741B0829F5FB234EA06F197B995BACEF9F4E9E1B"))
FS_RANDOM_HEROES = ArchiveInput("finalstand_data.sga", HEROES.member,
                              (16904, "C1F875CD6C04C41D77DF8854E36C135E4E2C4ADE1265F54FD1F441DD3AA2A9E0"))
FS_MISSION_SETUP = ArchiveInput("finalstand_data.sga", "simulation/scar/survive/survive.scar",
                               (4311, "11516D813372CBD41B82AECD49C30E8D8CE45B64E9D8B02A4F481B6D0E825BA0"))
FS_MISSION_WAVE_MANAGER = ArchiveInput("finalstand_data.sga", "simulation/scar/survive/wavemanager.scar",
                                      (5106, "000E1C568EE6092857EC2FD2087095E0AC9ED406493CD194144A8C4BB2B3B34B"))
FS_MISSION_ACTIONS = ArchiveInput("finalstand_data.sga", "simulation/scar/survive/actionmanager.scar",
                                 (28771, "6E8376B2C1F4197259EFCB1F334C851A1F8C6E931F5C370BE474AE0105FC37D9"))

PROFILES = {
    "lss": GameInputSet("DOW2.module", DESCRIPTOR, "GameAssets/Archives", ARCHIVE_INPUTS),
    "lssfs": GameInputSet("finalstand.module", FINAL_STAND_DESCRIPTOR, "finalstand/Archives",
                          (FS_TUNING, FS_FIELDNAMES, FS_HERO_MOVIE, FS_PARTY_MOVIE, FS_MATCHMAKING_MOVIE,
                           FS_INVENTORY_MOVIE, FS_MISSION, FS_MISSION_SETUP, FS_RANDOM_HEROES,
                           FS_MISSION_WAVE_MANAGER, FS_MISSION_ACTIONS)),
}
