"""Derive Final Stand mission scripts for a frozen local Last Stand party."""
from __future__ import annotations

import argparse
import json
import re
import sys
from pathlib import Path

sys.dont_write_bytecode = True
_PACKAGING_ROOT = Path(__file__).resolve().parents[1]
if str(_PACKAGING_ROOT) not in sys.path:
    sys.path.insert(0, str(_PACKAGING_ROOT))
from final_stand.final_stand_random_wargear import game_path, random_wargear_table_from_bytes  # noqa: E402
from final_stand.final_stand_roster import read_attribute_archive, read_roster, read_squad_record  # noqa: E402
from game_input_profile import (  # noqa: E402
    FINAL_STAND_DATA_FILES, FS_FIELDNAMES, FS_MISSION, FS_MISSION_ACTIONS,
    FS_MISSION_SETUP, FS_MISSION_WAVE_MANAGER, FS_RANDOM_HEROES, FS_READY_SELECTOR_ITEMS, FS_TUNING,
)
from tables import companion_ability_targets, retribution_attributes, sga_index  # noqa: E402
from ui.codec import toolchain  # noqa: E402

PLAYER_SCRIPT = FS_MISSION.member
SETUP_SCRIPT = FS_MISSION_SETUP.member
WAVE_MANAGER_SCRIPT = FS_MISSION_WAVE_MANAGER.member
ACTION_SCRIPT = FS_MISSION_ACTIONS.member
SELECTOR = re.compile(rb"^function Player:GetHero\(player(?:, companion)?\)\r\n.*?^end\r\n",
                      re.MULTILINE | re.DOTALL)
HUMAN_CHECK = b"\tif (Misc_IsHumanPlayer(player)) then\r\n"
HUMAN_VALUE = b"\tlocal isHuman = Misc_IsHumanPlayer(player)\r\n\tif (isHuman) then\r\n"
HUMAN_HERO = b"hero = LastStand_GetPlayerHeroData(player)"
RANDOM_HERO = b"hero = LastStand_GetRandomHeroData(player)"
FALLBACK_HERO = b"player.randomHero = LastStand_GetRandomHeroData(player)"
ARMOR_TEST = b"hero.wargear ~= nil and string.find(hero.wargear.armor,"
SAFE_ARMOR_TEST = (
    b'hero.wargear ~= nil and type(hero.wargear.armor) == "string" and '
    b"string.find(hero.wargear.armor,"
)
GUARDED_ARMOR_TEST = b"not positionalCompanionGear and " + SAFE_ARMOR_TEST
HERO_SIGNATURE = b"function Player:GetHero(player, companion, hostLoadout)\r\n"
HERO_REENTRY_GUARD = (
    b"\tif (self.hero ~= nil and (player == nil or player == self.player) and "
    b"companion == nil and hostLoadout == nil) then return self.hero end\r\n"
)
COPILOT_TEST = (b"hero.wargear ~= nil and hero.wargear.commander_accessory ~= nil and "
                b'string.find(hero.wargear.commander_accessory, "summon_copilot")')
NATIVE_ARMOR_ROLE = re.compile(
    rb"(\tif \()(" + re.escape(GUARDED_ARMOR_TEST) + rb"[^\r\n]+\) then\r\n"
    rb"\t\tplayer\.is(?:Spectator|Bot) = true\r\n)"
)
COMPANION_SOURCE = toolchain.PUBLIC / "assets/final_stand/scar/final_stand_companion_loadout.scar"
ABILITY_RUNTIME_SOURCE = toolchain.PUBLIC / "assets/shared/scar/ability_runtime.scar"
ABILITY_TARGETING_SOURCE = toolchain.PUBLIC / "assets/shared/scar/ability_targeting.scar"
MISSION_RUNTIME_SOURCE = toolchain.PUBLIC / "assets/final_stand/scar/final_stand_mission_runtime.scar"
SUMMONED_VEHICLES_SOURCE = toolchain.PUBLIC / "assets/final_stand/scar/final_stand_summoned_vehicles.scar"
AI_TACTICS_SOURCE = toolchain.PUBLIC / "assets/shared/scar/ai_companion_tactics.scar"
DOPPELGANGER_RUNTIME_SOURCE = toolchain.PUBLIC / "assets/shared/scar/doppelganger_runtime.scar"
PLAYER_NEW = b"function Player:New(player)\r\n"
HERO_CALL = b"\tnew.hero = new:GetHero()\r\n"
PLAYER_UNIT = b"\treturn Survive.Unit:GetPlayerUnit(player, hero)\r\n"
LOCAL_UNIT = (
    b"\tlocal unit = Survive.Unit:GetPlayerUnit(player, hero)\r\n"
    b"\tif isHuman and hostLoadout then paintChapter = hostLoadout.paintPalette or hostLoadout.paintChapter end\r\n"
    b"\tif paintChapter then\r\n"
    b"\t\t-- SpawnSetup applies the chapter to the squad at each native spawn.\r\n"
    b"\t\tunit:SetTeamColour(paintChapter)\r\n"
    b"\t\tRecordLocalPlayerPaintChapter(player, paintChapter)\r\n"
    b"\tend\r\n"
    b"\treturn unit\r\n"
)
COMPANION_GEAR = (
    b"\tlocal positionalCompanionGear, paintChapter\r\n"
    b"\thero, positionalCompanionGear, paintChapter = LocalCompanionHero(player, isHuman, companion, hero)\r\n"
)
SETUP_PARTY = re.compile(
    rb"^function Survive\.SetupPlayers\(\)\r\n    for i = 1, World_GetPlayerCount\(\) do\r\n"
    rb"\t\t\tlocal player = World_GetPlayerAt\(i\)\r\n\t\t\tif\(i <= ([1-9][0-9]*)\)then\r\n",
    re.MULTILINE,
)
CREATE_WAVES = b"\tWaveManager:CreateWaves(SurviveWaves)\r\n"
LOCAL_CINEMATICS = (
    b"\tlocal cinematics = LssFsScenarioCinematics\r\n"
    b"\tif Survive.data.lssFsLocalMatch and cinematics then\r\n"
    b"\t\tlocal playNative = ActionManager.action.playNIS\r\n"
    b"\t\tActionManager.action.playNIS = function(params)\r\n"
    b"\t\t\tlocal alias = cinematics[string.lower(params.nis)]\r\n"
    b"\t\t\tif alias then\r\n"
    b"\t\t\t\tparams = Clone(params)\r\n"
    b"\t\t\t\tparams.nis = alias\r\n"
    b"\t\t\tend\r\n"
    b"\t\t\treturn playNative(params)\r\n"
    b"\t\tend\r\n"
    b"\tend\r\n"
)
JOIN_PLAYER = (
    b"\t\t\t\tlocal playerData = Survive.Player:New(player)\r\n"
    b"\t\t\t\ttable.insert(Survive.players, playerData)\r\n"
)
JOIN_COMPANION = (
    b"\t\t\t\tlocal companion = localParty and localParty.companions[i]\r\n"
    b"\t\t\t\tif not companion or not companion.empty then\r\n"
    b"\t\t\t\t\tlocal hostLoadout = localParty and ((localParty.humanLoadouts and localParty.humanLoadouts[i])"
    b" or (i == 1 and localParty.hostLoadout or nil)) or nil\r\n"
    b"\t\t\t\t\tlocal playerData = Survive.Player:New("
    b"player, (companion and not companion.human) and companion or nil, hostLoadout)\r\n"
    b"\t\t\t\t\ttable.insert(Survive.players, playerData)\r\n"
    b"\t\t\t\tend\r\n"
)
XP_AWARD = re.compile(rb"^(\t+)(LastStand_GrantExperience\([^\r\n]+\))\r\n", re.MULTILINE)
CLONE_APPEARANCE = re.compile(
    rb"(\t{4}local hero = Survive.Unit:GetPlayerUnit\(Survive.data.enemyNPC, playerData.hero.data\)\r\n)"
    rb"(.*?)(?=\t{4}hero.location = 3\r\n)", re.DOTALL,
)
PREPARE_CLONES = b"ActionManager.action.prepareAndSpawnDoppelgangers = function(params)\r\n"
CLONE_IDENTITY = (
    b"local function SetLocalDoppelgangerIdentity(hero, nativeNames)\r\n"
    b"\tlocal blueprint = hero.data.sbp\r\n"
    b"\tif type(blueprint) == \"string\" then\r\n"
    b"\t\thero.data.blueprintString = blueprint\r\n"
    b"\t\thero.data.sbp = Util_GetSquadBlueprintID(blueprint)\r\n"
    b"\tend\r\n"
    b"\tlocal key = hero.data.blueprintString\r\n"
    b"\tlocal native = nativeNames[key]\r\n"
    b"\tlocal name = LssFsDoppelgangerNames[key] or (native and native.loc)\r\n"
    b"\thero.data.locName = name and Loc_FormatText(9120364, name, 9120361) or LOC(9120361)\r\n"
    b"\thero.data.name = (native and native.dev or hero.data.name) .. \" Doppelganger\"\r\n"
    b"end\r\n\r\n"
)
CLONE_TELEPORT = re.compile(
    rb"ActionManager.action.teleportCloneWave = function\(params\)\r\n.*?^end\r\n", re.MULTILINE | re.DOTALL,
)
CLONE_UNIT_LOOP = b"\t\tfor k,v in pairs(wave.units) do\r\n"
LOCAL_CLONE_POSITIONS = (
    b"\t\tlocal cloneIndex = 0\r\n" + CLONE_UNIT_LOOP +
    b"\t\t\tif v.doppelganger then cloneIndex = cloneIndex + 1 end\r\n"
    b"\t\t\tlocal destination = params.clones[Survive.data.lssFsLocalMatch and cloneIndex or k]\r\n"
)


def apply_splices(donor: bytes, changes: tuple[tuple[bytes, bytes], ...], label: str) -> bytes:
    result = donor
    for before, after in changes:
        toolchain.require(result.count(before) == 1, label + "_SHAPE")
        result = result.replace(before, after, 1)
    restored = result
    for before, after in reversed(changes):
        toolchain.require(restored.count(after) == 1, label + "_CANDIDATE")
        restored = restored.replace(after, before, 1)
    toolchain.require(restored == donor, label + "_INVERSE")
    return result


def adapt_player_script(donor: bytes, random_wargear: bytes) -> bytes:
    selectors = list(SELECTOR.finditer(donor))
    toolchain.require(len(selectors) == 1, "FS_PLAYER_SELECTOR_COUNT")
    selector = selectors[0]
    native = selector.group()
    toolchain.require(native.count(HUMAN_CHECK) == native.count(HUMAN_HERO) == native.count(RANDOM_HERO) == 1
                      and native.count(FALLBACK_HERO) == native.count(PLAYER_UNIT) == 1
                      and native.count(ARMOR_TEST) == 3 and native.count(COPILOT_TEST) == 1,
                      "FS_PLAYER_SELECTOR_SHAPE")
    fragment = toolchain.checked_existing(COMPANION_SOURCE, "file", "FS_COMPANION_LOADOUT").read_bytes()
    fragment = fragment.replace(b"\r\n", b"\n").replace(b"\n", b"\r\n")
    candidate = native.replace(b"Player:GetHero(player)", b"Player:GetHero(player, companion, hostLoadout)", 1)
    candidate = candidate.replace(HERO_SIGNATURE, HERO_SIGNATURE + HERO_REENTRY_GUARD, 1)
    candidate = candidate.replace(HUMAN_HERO, b"hero = hostLoadout or LastStand_GetPlayerHeroData(player)", 1)
    candidate = candidate.replace(RANDOM_HERO,
        b"hero = LastStand_GetRandomHeroData(player, companion and companion.sbp, companion and companion.randomLoadout)", 1)
    candidate = candidate.replace(FALLBACK_HERO,
        b"player.randomHero = positionalCompanionGear and hero or LastStand_GetRandomHeroData(player)", 1)
    candidate = candidate.replace(PLAYER_UNIT, LOCAL_UNIT, 1)
    candidate = candidate.replace(COPILOT_TEST, b"HasBondedCopilot(hero.wargear, positionalCompanionGear)", 1)
    candidate = candidate.replace(HUMAN_CHECK, HUMAN_VALUE).replace(ARMOR_TEST, GUARDED_ARMOR_TEST)
    candidate, role_count = NATIVE_ARMOR_ROLE.subn(rb"\g<1>hostLoadout == nil and \g<2>", candidate)
    toolchain.require(role_count == 2, "FS_MISSION_NATIVE_ROLE_ARMOR")
    first_armor = candidate.index(b"\tif (" + GUARDED_ARMOR_TEST)
    body = candidate[:first_armor] + COMPANION_GEAR + candidate[first_armor:]
    changes = (
        (PLAYER_NEW, random_wargear + fragment + b"\r\nfunction Player:New(player, companion, hostLoadout)\r\n"),
        (HERO_CALL, b"\tnew.hero = new:GetHero(player, companion, hostLoadout)\r\n"),
        (native, body),
    )
    return apply_splices(donor, changes, "FS_MISSION_PLAYER")


def adapt_random_hero_script(donor: bytes) -> bytes:
    original = (
        b"function LastStand_GetRandomHeroData(player)\r\n"
        b"\tlocal hero = heroData[World_GetRand(1, #heroData)]\r\n"
    )
    with_frozen_squad = (
        b"function LastStand_GetRandomHeroData(player, squad, frozenLoadout)\r\n"
        b"\tlocal hero\r\n"
        b"\tif squad then\r\n"
        b"\t\tfor _, candidate in ipairs(heroData) do\r\n"
        b"\t\t\tif candidate.sbp == squad then\r\n"
        b"\t\t\t\thero = candidate\r\n"
        b"\t\t\t\tbreak\r\n"
        b"\t\t\tend\r\n"
        b"\t\tend\r\n"
        b"\t\tif frozenLoadout then\r\n"
        b"\t\t\t-- Start supplies the playable hero and equipment. Keep the common FS bot behaviors below.\r\n"
        b"\t\t\thero = {sbp = squad, name = hero and hero.name or Misc_GetPlayerName(player), wargear = {}}\r\n"
        b"\t\telseif not hero then\r\n"
        b"\t\t\terror('Unknown LSSFS random squad without frozen equipment')\r\n"
        b"\t\tend\r\n"
        b"\telse\r\n"
        b"\t\thero = heroData[World_GetRand(1, #heroData)]\r\n"
        b"\tend\r\n"
    )
    return apply_splices(donor, ((original, with_frozen_squad),), "FS_MISSION_RANDOM_HERO")


def adapt_setup_script(donor: bytes) -> bytes:
    methods = list(SETUP_PARTY.finditer(donor))
    toolchain.require(len(methods) == 1, "FS_MISSION_SETUP_COUNT")
    head = methods[0]
    with_companions = (
        b"function Survive.SetupPlayers()\r\n"
        b"    local playerCount = World_GetPlayerCount()\r\n"
        b"    local partySize = " + head[1] + b"\r\n"
        b"    local localParty = Survive.Player:TakeLocalCompanionParty(partySize, playerCount)\r\n"
        b"    Survive.data.lssFsLocalMatch = localParty ~= nil\r\n"
        b"    for i = 1, playerCount do\r\n"
        b"\t\t\tlocal player = localParty and localParty.players[i] or World_GetPlayerAt(i)\r\n"
        b"\t\t\tif(i <= partySize)then\r\n"
    )
    return apply_splices(donor, ((head[0], with_companions), (JOIN_PLAYER, JOIN_COMPANION),
                                 (CREATE_WAVES, LOCAL_CINEMATICS + CREATE_WAVES)), "FS_MISSION_SETUP")


def adapt_wave_manager_script(donor: bytes) -> bytes:
    awards = list(XP_AWARD.finditer(donor))
    toolchain.require(len(awards) == donor.count(b"LastStand_GrantExperience(") == 2,
                      "FS_MISSION_WAVE_AWARDS_COUNT")
    changes = []
    for award in awards:
        indent, call = award.groups()
        guarded = (indent + b"if not Survive.data.lssFsLocalMatch then\r\n" +
                   indent + b"\t" + call + b"\r\n" +
                   indent + b"end\r\n")
        changes.append((award[0], guarded))
    return apply_splices(donor, tuple(changes), "FS_MISSION_WAVE_AWARDS")


def doppelganger_names(attributes: Path) -> bytes:
    archive, members, _ = read_attribute_archive(attributes, "FS_DOPPELGANGER_ATTRIBUTES")
    tuning, fieldnames = (archive.read_member(members[item.member], item.pin) for item in (FS_TUNING, FS_FIELDNAMES))
    heroes = read_roster(tuning, fieldnames)["heroes"]
    entries = "".join(f"\t[{json.dumps(game_path(hero['blueprint']))}] = {hero['name_ucs']},\r\n" for hero in heroes)
    archive.current()
    return ("local LssFsDoppelgangerNames = {\r\n" + entries + "}\r\n\r\n").encode("ascii")


def adapt_action_script(donor: bytes, names: bytes) -> bytes:
    appearances = list(CLONE_APPEARANCE.finditer(donor))
    toolchain.require(len(appearances) == 2, "FS_DOPPELGANGER_APPEARANCE_COUNT")
    changes = [(PREPARE_CLONES, names + CLONE_IDENTITY + PREPARE_CLONES)]
    for match in appearances:
        original = match[2]
        toolchain.require(original.count(b"hero.data.locName = Loc_FormatText(") == 1,
                          "FS_DOPPELGANGER_NAME_SHAPE")
        fallback = b"".join(b"\t" + line for line in original.splitlines(keepends=True))
        local = (b"\t\t\t\tif Survive.data.lssFsLocalMatch then\r\n"
                 b"\t\t\t\t\tSetLocalDoppelgangerIdentity(hero, heroNames)\r\n"
                 b"\t\t\t\telse\r\n" + fallback + b"\t\t\t\tend\r\n")
        changes.append((match[0], match[1] + local))
    teleports = CLONE_TELEPORT.findall(donor)
    toolchain.require(len(teleports) == 1 and teleports[0].count(CLONE_UNIT_LOOP) == 1,
                      "FS_DOPPELGANGER_TELEPORT_SHAPE")
    native = teleports[0]
    local = native.replace(b"params.clones[k]", b"destination").replace(CLONE_UNIT_LOOP, LOCAL_CLONE_POSITIONS)
    changes.append((native, local))
    supporter_bot = (
        b"\t\t\t\t\thero.data.locName = Loc_FormatText(9120364, heroNames[hero.data.blueprintString].loc, 9120361)\r\n"
        b'\t\t\t\t\thero.data.name = (heroNames[hero.data.blueprintString].dev.." Ally Supporter")\r\n'
    )
    supporter_bot_safe = (
        b"\t\t\t\t\tlocal lssSupInfo = heroNames[hero.data.blueprintString]\r\n"
        b"\t\t\t\t\tlocal lssSupLoc = (lssSupInfo and lssSupInfo.loc) or "
        b"(LssFsDoppelgangerNames and LssFsDoppelgangerNames[hero.data.blueprintString])\r\n"
        b'\t\t\t\t\tlocal lssSupDev = (lssSupInfo and lssSupInfo.dev) or '
        b'tostring(hero.data.name or hero.data.blueprintString or "Companion")\r\n'
        b"\t\t\t\t\thero.data.locName = lssSupLoc and Loc_FormatText(9120364, lssSupLoc, 9120361) or LOC(9120361)\r\n"
        b'\t\t\t\t\thero.data.name = (lssSupDev.." Ally Supporter")\r\n'
    )
    changes.append((supporter_bot, supporter_bot_safe))
    bonded = (
        b"\t\t\t\t\thero.data.locName = Loc_FormatText(9120364, heroNames[hero.data.blueprintString].loc, 9120361)\r\n"
        b'\t\t\t\t\thero.data.name = (heroNames[hero.data.blueprintString].dev.." Ally Bonded")\r\n'
    )
    bonded_safe = (
        b"\t\t\t\t\tlocal lssBondInfo = heroNames[hero.data.blueprintString]\r\n"
        b"\t\t\t\t\tlocal lssBondLoc = (lssBondInfo and lssBondInfo.loc) or "
        b"(LssFsDoppelgangerNames and LssFsDoppelgangerNames[hero.data.blueprintString])\r\n"
        b'\t\t\t\t\tlocal lssBondDev = (lssBondInfo and lssBondInfo.dev) or '
        b'tostring(hero.data.name or hero.data.blueprintString or "Companion")\r\n'
        b"\t\t\t\t\thero.data.locName = lssBondLoc and Loc_FormatText(9120364, lssBondLoc, 9120361) or LOC(9120361)\r\n"
        b'\t\t\t\t\thero.data.name = (lssBondDev.." Ally Bonded")\r\n'
        b"\t\t\t\t\tif Survive.data.lssFsLocalMatch then\r\n"
        b"\t\t\t\t\t\tSurvive.Player:PaintBondedSupporter(hero, player)\r\n\t\t\t\t\tend\r\n"
    )
    changes.append((bonded, bonded_safe))
    return apply_splices(donor, tuple(changes), "FS_DOPPELGANGER_ACTIONS")


PLAYER_NEW_BLOCK = re.compile(
    rb"^function Player:New\(player, companion, hostLoadout\)\r\n.*?^end\r\n", re.MULTILINE | re.DOTALL
)
ADAPTED_SELECTOR = re.compile(
    rb"^function Player:GetHero\(player, companion, hostLoadout\)\r\n.*?^end\r\n", re.MULTILINE | re.DOTALL
)
SETUP_PLAYERS_BLOCK = re.compile(rb"^function Survive\.SetupPlayers\(\)\r\n.*?^end\r\n", re.MULTILINE | re.DOTALL)
CLONE_SPAWN_BLOCK = re.compile(
    rb"^local LssFsDoppelgangerNames = \{.*?^ActionManager\.action\.prepareAndSpawnDoppelgangers = "
    rb"function\(params\)\r\n.*?^end\r\n",
    re.MULTILINE | re.DOTALL,
)
CLONE_PREPARE_BLOCK = re.compile(
    rb"^ActionManager\.action\.prepareDoppelgangers = function\(params\)\r\n.*?^end\r\n",
    re.MULTILINE | re.DOTALL,
)
SUPPORTER_BLOCK = re.compile(
    rb"^ActionManager\.action\.createSupporters = function\(params\)\r\n.*?^end\r\n", re.MULTILINE | re.DOTALL
)
OVERLAY_WAVE_HOOK = (
    b"function WaveManager:CreateWaves(waves)\r\n"
    b"\tlocal cinematics = LssFsScenarioCinematics\r\n"
    b"\tif Survive.data.lssFsLocalMatch and cinematics then\r\n"
    b"\t\tlocal playNative = ActionManager.action.playNIS\r\n"
    b"\t\tActionManager.action.playNIS = function(params)\r\n"
    b"\t\t\tlocal alias = cinematics[string.lower(params.nis)]\r\n"
    b"\t\t\tif alias then\r\n"
    b"\t\t\t\tparams = Clone(params)\r\n"
    b"\t\t\t\tparams.nis = alias\r\n"
    b"\t\t\tend\r\n"
    b"\t\t\treturn playNative(params)\r\n"
    b"\t\tend\r\n"
    b"\tend\r\n"
    b"\treturn _stockCreateWaves(self, waves)\r\n"
    b"end\r\n\r\n"
    b"function LastStand_GrantExperience(amount)\r\n"
    b"\tif not (Survive and Survive.data and Survive.data.lssFsLocalMatch) then\r\n"
    b"\t\treturn _stockGrantExperience(amount)\r\n"
    b"\tend\r\n"
    b"end\r\n"
)


def _single_match(pattern: re.Pattern[bytes], source: bytes, label: str) -> bytes:
    matches = pattern.findall(source)
    toolchain.require(len(matches) == 1, label)
    return matches[0]


def read_data_archive_donors(archive_path: Path) -> tuple[dict[str, tuple[bytes, dict]], dict]:
    pin = FINAL_STAND_DATA_FILES["finalstand/Archives/finalstand_data.sga"]
    fact = toolchain.hash_pinned(archive_path, pin[1], "FS_DATA_ARCHIVE")
    fact.pop("identity", None)
    toolchain.require(fact["bytes"] == pin[0], "FS_DATA_ARCHIVE_SIZE_MISMATCH")
    arc = sga_index.read_index(archive_path, "DATA")
    members = {m.path: m for m in arc.members()}
    donors = {}
    for entry in (FS_MISSION, FS_MISSION_SETUP, FS_RANDOM_HEROES, FS_MISSION_WAVE_MANAGER, FS_MISSION_ACTIONS):
        payload = arc.read_member(members[entry.member.lower()], entry.pin)
        donors[entry.member] = (
            payload,
            {"path": f"{archive_path}#{entry.member}", "bytes": len(payload), "sha256": toolchain.sha(payload)},
        )
    arc.current()
    return donors, fact


def companion_cast_rules(attributes: Path) -> bytes:
    archive, members, _ = read_attribute_archive(attributes, "FS_COMPANION_ABILITY_ATTRIBUTES")
    tuning, keys = (archive.read_member(members[item.member], item.pin) for item in (FS_TUNING, FS_FIELDNAMES))
    roster = read_roster(tuning, keys)
    fields = retribution_attributes.read_fieldnames(keys)
    rules = companion_ability_targets.render_rules(
        [roster["heroes"][i] for i in FS_READY_SELECTOR_ITEMS],
        lambda path: read_squad_record(archive, members, fields, path),
        {name.removeprefix("simulation/attrib/").removesuffix(".rbf").replace("/", "\\")
         for name in members if name.startswith("simulation/attrib/ability/") and name.endswith(".rbf")},
    )
    archive.current()
    return rules


def build_overlay_lua(player_source: bytes, setup_source: bytes, random_source: bytes, random_fact: dict,
                      wave_source: bytes, actions_source: bytes, attributes: Path) -> tuple[bytes, dict]:
    random_wargear, random_facts = random_wargear_table_from_bytes(random_source, random_fact, attributes)
    adapted_player = adapt_player_script(player_source, random_wargear)
    adapted_setup = adapt_setup_script(setup_source)
    adapted_random = adapt_random_hero_script(random_source)
    adapt_wave_manager_script(wave_source)
    adapted_actions = adapt_action_script(actions_source, doppelganger_names(attributes))

    fragment = toolchain.checked_existing(COMPANION_SOURCE, "file", "FS_COMPANION_LOADOUT").read_bytes()
    fragment = fragment.replace(b"\r\n", b"\n").replace(b"\n", b"\r\n")
    ability_runtime = toolchain.checked_existing(ABILITY_RUNTIME_SOURCE, "file", "FS_ABILITY_RUNTIME").read_bytes()
    ability_runtime = ability_runtime.replace(b"\r\n", b"\n").replace(b"\n", b"\r\n")
    ability_targeting = toolchain.checked_existing(ABILITY_TARGETING_SOURCE, "file", "FS_ABILITY_TARGETING").read_bytes()
    ability_targeting = ability_targeting.replace(b"\r\n", b"\n").replace(b"\n", b"\r\n")
    mission_runtime = toolchain.checked_existing(MISSION_RUNTIME_SOURCE, "file", "FS_MISSION_RUNTIME").read_bytes()
    mission_runtime = mission_runtime.replace(b"\r\n", b"\n").replace(b"\n", b"\r\n")
    summoned_vehicles = toolchain.checked_existing(SUMMONED_VEHICLES_SOURCE, "file", "FS_SUMMONED_VEHICLES").read_bytes()
    summoned_vehicles = summoned_vehicles.replace(b"\r\n", b"\n").replace(b"\n", b"\r\n")
    ai_tactics = toolchain.checked_existing(AI_TACTICS_SOURCE, "file", "FS_AI_TACTICS").read_bytes()
    ai_tactics = ai_tactics.replace(b"\r\n", b"\n").replace(b"\n", b"\r\n")
    doppelganger_runtime = toolchain.checked_existing(DOPPELGANGER_RUNTIME_SOURCE, "file", "FS_DOPPELGANGER_RUNTIME").read_bytes()
    doppelganger_runtime = doppelganger_runtime.replace(b"\r\n", b"\n").replace(b"\n", b"\r\n")
    player_new = _single_match(PLAYER_NEW_BLOCK, adapted_player, "FS_OVERLAY_PLAYER_NEW")
    player_hero = _single_match(ADAPTED_SELECTOR, adapted_player, "FS_OVERLAY_PLAYER_HERO")
    setup_players = _single_match(SETUP_PLAYERS_BLOCK, adapted_setup, "FS_OVERLAY_SETUP_PLAYERS")
    clone_spawn = _single_match(CLONE_SPAWN_BLOCK, adapted_actions, "FS_OVERLAY_CLONE_SPAWN")
    clone_prepare = _single_match(CLONE_PREPARE_BLOCK, adapted_actions, "FS_OVERLAY_CLONE_PREPARE")
    clone_teleport = _single_match(CLONE_TELEPORT, adapted_actions, "FS_OVERLAY_CLONE_TELEPORT")
    supporters = _single_match(SUPPORTER_BLOCK, adapted_actions, "FS_OVERLAY_SUPPORTERS")
    toolchain.require(b"local heroData =" in adapted_random and b"function LastStand_GetRandomHeroData(" in adapted_random,
                      "FS_OVERLAY_RANDOM_HEROES")

    overlay = b"\r\n".join((
        b"if _G.LssFsMissionOverlayInstalled then return end",
        b"_G.LssFsMissionOverlayInstalled = true",
        b"local Player = Survive.Player",
        b"local _stockCreateWaves = WaveManager.CreateWaves",
        b"local _stockGrantExperience = LastStand_GrantExperience",
        adapted_random,
        random_wargear + fragment,
        player_new,
        player_hero,
        setup_players,
        OVERLAY_WAVE_HOOK,
        clone_spawn,
        clone_prepare,
        clone_teleport,
        supporters,
        ability_runtime,
        ability_targeting,
        mission_runtime,
        summoned_vehicles,
        companion_cast_rules(attributes),
        ai_tactics,
        doppelganger_runtime,
    )).replace(b"\r\n", b"\n")
    return overlay, {"random_wargear": random_facts, "overlay_bytes": len(overlay),
                     "overlay_sha256": toolchain.sha(overlay)}


def emit_overlay_header(header_path: Path, overlay_lua: bytes) -> dict:
    resolved = Path(header_path)
    byte_lines = []
    for offset in range(0, len(overlay_lua), 16):
        chunk = overlay_lua[offset:offset + 16]
        byte_lines.append("    " + ", ".join(f"0x{byte:02X}u" for byte in chunk) + ",")
    header = "\n".join((
        "// Generated from pinned Final Stand attributes and mission scripts. Do not edit by hand.",
        "#ifndef LSS_FINAL_STAND_MISSION_LUA_GENERATED_H",
        "#define LSS_FINAL_STAND_MISSION_LUA_GENERATED_H",
        "",
        "namespace lss::final_stand {",
        "",
        "inline constexpr unsigned char kFinalStandMissionOverlayLua[] = {",
        *byte_lines,
        "};",
        "inline constexpr unsigned kFinalStandMissionOverlayLuaSize =",
        "    static_cast<unsigned>(sizeof(kFinalStandMissionOverlayLua));",
        "",
        "} // namespace lss::final_stand",
        "",
        "#endif // LSS_FINAL_STAND_MISSION_LUA_GENERATED_H",
        "",
    )).encode("ascii")
    resolved.parent.mkdir(parents=True, exist_ok=True)
    resolved.write_bytes(header)
    return {"path": str(resolved), "bytes": len(header), "sha256": toolchain.sha(header),
            "lua_bytes": len(overlay_lua), "lua_sha256": toolchain.sha(overlay_lua)}


def build(donor: Path, setup_donor: Path, random_donor: Path, attributes: Path, output: Path,
          *, wave_donor: Path, actions_donor: Path) -> dict:
    output = toolchain.preflight_output(output)
    random_bytes, random_fact, _ = toolchain.read_pinned(
        random_donor, *FS_RANDOM_HEROES.pin, "FS_MISSION_INPUT", FS_RANDOM_HEROES.pin[0]
    )
    random_wargear, random_facts = random_wargear_table_from_bytes(random_bytes, random_fact, attributes)
    inputs = (
        (FS_MISSION, donor, lambda source: adapt_player_script(source, random_wargear)),
        (FS_MISSION_SETUP, setup_donor, adapt_setup_script),
        (FS_RANDOM_HEROES, random_donor, adapt_random_hero_script),
        (FS_MISSION_WAVE_MANAGER, wave_donor, adapt_wave_manager_script),
        (FS_MISSION_ACTIONS, actions_donor, lambda source: adapt_action_script(source, doppelganger_names(attributes))),
    )
    members = {}
    for entry, path, adapt in inputs:
        source, original, _ = toolchain.read_pinned(path, *entry.pin, "FS_MISSION_INPUT", entry.pin[0])
        members[entry.member] = (original, adapt(source))

    output = toolchain.create_output(output)
    files = {}
    for member, (original, candidate) in members.items():
        target = output / Path(member).name
        toolchain.write_new(target, candidate)
        files[member] = {
            "original": original,
            "candidate": {"path": str(target), "bytes": len(candidate), "sha256": toolchain.sha(candidate)},
        }
    receipt = {
        "status": "PASS_SCOPED",
        "members": files,
        "random_wargear": random_facts,
        "local_companion_plan_callback": "LssFsTakeLocalCompanionPlan",
        "scope": {"mounted": False, "game_launched": False, "native_plan_provider_bound": False},
    }
    toolchain.write_new(output / "mission_player_receipt.json", (json.dumps(receipt, indent=2) + "\n").encode())
    return receipt


def main(argv=None) -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--data-archive", type=Path, help="owned original finalstand_data.sga")
    parser.add_argument("--donor", type=Path, help="owned original " + PLAYER_SCRIPT)
    parser.add_argument("--setup-donor", type=Path, help="owned original " + SETUP_SCRIPT)
    parser.add_argument("--random-donor", type=Path, help="owned original Final Stand heroes.scar")
    parser.add_argument("--wave-donor", type=Path, help="owned original " + WAVE_MANAGER_SCRIPT)
    parser.add_argument("--actions-donor", type=Path, help="owned original " + ACTION_SCRIPT)
    parser.add_argument("--attribute-archive", type=Path, required=True, help="owned Final Stand attribute archive")
    parser.add_argument("--output-dir", type=Path)
    parser.add_argument("--emit-header", type=Path)
    args = parser.parse_args(argv)
    if args.data_archive is None:
        missing = [opt for opt, val in (
            ("--donor", args.donor), ("--setup-donor", args.setup_donor), ("--random-donor", args.random_donor),
            ("--wave-donor", args.wave_donor), ("--actions-donor", args.actions_donor),
        ) if val is None]
        if missing:
            parser.error("requires --data-archive or all of " + ", ".join(missing))
    if args.output_dir is None and args.emit_header is None:
        parser.error("requires --output-dir and/or --emit-header")
    try:
        result = {}
        if args.output_dir is not None:
            if args.data_archive is not None:
                parser.error("--output-dir requires individual donor file arguments")
            result["build"] = build(
                args.donor, args.setup_donor, args.random_donor, args.attribute_archive, args.output_dir,
                wave_donor=args.wave_donor, actions_donor=args.actions_donor,
            )
        if args.emit_header is not None:
            if args.data_archive is not None:
                donors, archive_fact = read_data_archive_donors(args.data_archive)
                player_bytes, _ = donors[FS_MISSION.member]
                setup_bytes, _ = donors[FS_MISSION_SETUP.member]
                random_bytes, random_fact = donors[FS_RANDOM_HEROES.member]
                wave_bytes, _ = donors[FS_MISSION_WAVE_MANAGER.member]
                actions_bytes, _ = donors[FS_MISSION_ACTIONS.member]
            else:
                player_bytes, _, _ = toolchain.read_pinned(args.donor, *FS_MISSION.pin, "FS_MISSION_INPUT", FS_MISSION.pin[0])
                setup_bytes, _, _ = toolchain.read_pinned(args.setup_donor, *FS_MISSION_SETUP.pin, "FS_MISSION_INPUT", FS_MISSION_SETUP.pin[0])
                random_bytes, random_fact, _ = toolchain.read_pinned(
                    args.random_donor, *FS_RANDOM_HEROES.pin, "FS_MISSION_INPUT", FS_RANDOM_HEROES.pin[0]
                )
                wave_bytes, _, _ = toolchain.read_pinned(
                    args.wave_donor, *FS_MISSION_WAVE_MANAGER.pin, "FS_MISSION_INPUT", FS_MISSION_WAVE_MANAGER.pin[0]
                )
                actions_bytes, _, _ = toolchain.read_pinned(
                    args.actions_donor, *FS_MISSION_ACTIONS.pin, "FS_MISSION_INPUT", FS_MISSION_ACTIONS.pin[0]
                )
                archive_fact = None
            overlay_lua, overlay_info = build_overlay_lua(
                player_bytes, setup_bytes, random_bytes, random_fact,
                wave_bytes, actions_bytes, args.attribute_archive,
            )
            header_info = emit_overlay_header(args.emit_header, overlay_lua)
            result["overlay"] = {**overlay_info, "header": header_info, "data_archive": archive_fact}
        print(json.dumps(result))
        return 0
    except (toolchain.Refusal, OSError, ValueError) as exc:
        reason = exc.reason if isinstance(exc, toolchain.Refusal) else "FS_MISSION_PLAYER_FAILED"
        print(json.dumps({"status": "REFUSED", "reason": reason, "detail": str(exc)}), file=sys.stderr)
        return 2


if __name__ == "__main__":
    raise SystemExit(main())
