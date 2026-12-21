-- Dual-mode Allure 3 + standalone Lua 5.1 test suite for the Final Stand mission overlay.
-- Supports two inputs via arg[1]:
--   1. public/assets/final_stand/scar/final_stand_companion_loadout.scar (default / offline)
--   2. public/out/.../final_stand_mission_lua.generated.h (compiled overlay bytes)

local function scriptDir()
    local info = debug and debug.getinfo and debug.getinfo(1, "S")
    local src = (info and info.source) or (arg and arg[0]) or ""
    if string.sub(src, 1, 1) == "@" then
        src = string.sub(src, 2)
    end
    return string.match(src, "^(.*)[/\\][^/\\]+$") or "."
end

local publicRoot = scriptDir() .. "/../.."
local harness = assert(dofile(publicRoot .. "/tests/lua/scar_test_harness.lua"))
local allure = harness.load_bridge(publicRoot)

local inputPath = (arg and arg[1]) or "assets/final_stand/scar/final_stand_companion_loadout.scar"

local function ReadFile(path)
    local f = io.open(path, "rb")
    if not f and not string.find(path, "^[A-Za-z]:") then
        f = io.open("public/" .. path, "rb")
    end
    if not f and not string.find(path, "^[A-Za-z]:") then
        f = io.open(publicRoot .. "/" .. path, "rb")
    end
    assert(f, "Could not open input file: " .. tostring(path))
    local text = f:read("*a")
    f:close()
    return text
end

local rawInput = ReadFile(inputPath)
local isHeader = string.sub(inputPath, -2) == ".h"
local overlaySource = rawInput
if isHeader then
    local bytes = {}
    for hex in string.gmatch(rawInput, "0x(%x%x)u") do
        table.insert(bytes, string.char(tonumber(hex, 16)))
    end
    assert(#bytes > 1000, "Failed to extract kFinalStandMissionOverlayLua bytes from header")
    overlaySource = table.concat(bytes)
end

-- World / SCAR runtime mocks reset before each scenario.
local worldPlayers = {}
local localPlayerRef = nil
local teamColourCalls = {}
local stockGrantCalls = 0
local stockColourMap = {}
local teamAssignments = {}

Players = {}
GE_EntityKilled = 1
Player_KillEvent = function() end
function Rule_Exists() return false end
function Rule_AddEvent() end
function Setup_SetPlayerTeam(player, team)
    if player and player.id then teamAssignments[player.id] = team end
end
function Player_GetTeam(player) return player.team or 0 end
function Misc_GetPlayerNameLocalized(player) return player.name or "Player" end

function World_GetPlayerCount() return #worldPlayers end
function World_GetPlayerAt(i) return worldPlayers[i] end
function Player_GetID(player) return player.id end
function Misc_IsHumanPlayer(player) return player.human end
function Misc_GetPlayerName(player) return player.name end
function Game_GetLocalPlayer() return localPlayerRef end
function World_GetRand(minV, maxV) return minV end
function Player_SetTeamColourByChapter(player, chapter)
    table.insert(teamColourCalls, { id = player.id, chapter = chapter })
end
function Player_SetTeamColourByName(player, ...)
    table.insert(teamColourCalls, { id = player.id, palette = { ... } })
end
function Player_GetTeamColourName(player)
    return stockColourMap[player and player.id] or "Stock_Default_Chapter"
end
function LastStand_GrantExperience(amount)
    stockGrantCalls = stockGrantCalls + amount
end
function Clone(value)
    if type(value) ~= "table" then return value end
    local copy = {}
    for k, v in pairs(value) do
        copy[k] = Clone(v)
    end
    return copy
end

function LastStand_GetPlayerHeroData(player)
    return {
        sbp = player.nativeSbp or "sbps\\core\\race_marine\\survive\\tactical_marine_hero",
        name = player.name or "Human",
        wargear = {
            armor = "wargear\\wargear\\core\\race_marine\\armor\\survive\\sm_power_armour_default",
            commander_accessory = "",
            accessory_1 = "",
            accessory_2 = "",
            accessory_3 = "",
            weapon_1 = "wargear\\wargear\\core\\race_marine\\weapon_melee\\survive\\sm_chainsword_default",
            weapon_2 = "",
        },
    }
end

function LastStand_GetRandomHeroData(player)
    return {
        sbp = "sbps\\core\\race_eldar\\survive\\farseer_hero",
        name = "Random",
        wargear = {
            armor = "wargear\\wargear\\core\\race_eldar\\armor\\survive\\farseer_armor_default",
            commander_accessory = "",
            accessory_1 = "",
            accessory_2 = "",
            accessory_3 = "",
            weapon_1 = "",
            weapon_2 = "",
        },
    }
end

Survive = {
    data = {},
    players = {},
    Player = {},
    Unit = {},
}
WaveManager = {}
ActionManager = {
    action = {
        prepareAndSpawnDoppelgangers = function() end,
        prepareDoppelgangers = function() end,
        teleportCloneWave = function() end,
        playNIS = function() end,
    }
}

function Survive.Unit:GetPlayerUnit(player, hero)
    local unit = {
        player = player,
        hero = hero,
        data = hero,
        sgroup = {},
        setTeamColourCalled = nil,
    }
    function unit:SetTeamColour(chapter)
        self.setTeamColourCalled = chapter
    end
    return unit
end

function WaveManager:CreateWaves() end

if isHeader then
    assert(loadstring(overlaySource, "kFinalStandMissionOverlayLua"))()
else
    -- Synthetic wrapper reproducing final_stand_mission.py splices over final_stand_companion_loadout.scar.
    _G.LssFsMaximumLevel = 20
    _G.LssFsRandomWargear = {
        ["sbps\\core\\race_marine\\survive\\tactical_marine_hero"] = {
            starter = {
                "wargear\\wargear\\core\\race_marine\\armor\\survive\\sm_power_armour_default",
                "wargear\\wargear\\core\\race_marine\\weapon_melee\\survive\\sm_chainsword_default",
            },
            unlock = {
                ["wargear\\wargear\\core\\race_marine\\armor\\survive\\sm_power_armour_default"] = 1,
                ["wargear\\wargear\\core\\race_marine\\weapon_melee\\survive\\sm_chainsword_default"] = 1,
                ["wargear\\wargear\\core\\race_marine\\accessories\\survive\\health_boost"] = 12,
            },
        },
        ["sbps\\core\\race_ork\\survive\\finalstand_warboss_hero"] = {
            starter = {
                "wargear\\wargear\\core\\race_finalstand_warboss\\armor\\survive\\default_warboss",
            },
            unlock = {
                ["wargear\\wargear\\core\\race_finalstand_warboss\\armor\\survive\\default_warboss"] = 1,
                ["wargear\\wargear\\core\\race_finalstand_warboss\\weapon_melee\\survive\\klaw_warboss"] = 14,
            },
        },
    }
    _G.LssFsScenarioCinematics = {}
    local harnessScript = table.concat({
        "local Player = Survive.Player",
        "local _stockGrantExperience = LastStand_GrantExperience",
        "local _baseRandom = LastStand_GetRandomHeroData",
        "function LastStand_GetRandomHeroData(player, squad)",
        "\tif squad then",
        "\t\treturn { sbp = squad, name = 'Random', wargear = {",
        "\t\t\t'wargear\\\\wargear\\\\core\\\\race_eldar\\\\armor\\\\survive\\\\farseer_armor_default',",
        "\t\t\t'wargear\\\\wargear\\\\core\\\\race_eldar\\\\accessories\\\\survive\\\\new\\\\runes_of_channel',",
        "\t\t} }",
        "\tend",
        "\treturn _baseRandom(player)",
        "end",
        overlaySource,
        "function Player:New(player, companion, hostLoadout)",
        "\tlocal new = { player = player }",
        "\tsetmetatable(new, { __index = self })",
        "\tnew.hero = new:GetHero(player, companion, hostLoadout)",
        "\treturn new",
        "end",
        "function Player:GetHero(player, companion, hostLoadout)",
        "\tlocal isHuman = Misc_IsHumanPlayer(player)",
        "\tlocal hero",
        "\tif isHuman then",
        "\t\thero = hostLoadout or LastStand_GetPlayerHeroData(player)",
        "\telse",
        "\t\thero = LastStand_GetRandomHeroData(player, companion and companion.sbp)",
        "\tend",
        "\tlocal positionalCompanionGear, paintChapter",
        "\thero, positionalCompanionGear, paintChapter = LocalCompanionHero(player, isHuman, companion, hero)",
        "\tlocal unit = Survive.Unit:GetPlayerUnit(player, hero)",
        "\tif isHuman and hostLoadout then paintChapter = hostLoadout.paintPalette or hostLoadout.paintChapter end",
        "\tif paintChapter then",
        "\t\tunit:SetTeamColour(paintChapter)",
        "\t\tRecordLocalPlayerPaintChapter(player, paintChapter)",
        "\tend",
        "\treturn unit",
        "end",
        "function Survive.SetupPlayers()",
        "\tlocal playerCount = World_GetPlayerCount()",
        "\tlocal partySize = 3",
        "\tlocal localParty = Survive.Player:TakeLocalCompanionParty(partySize, playerCount)",
        "\tSurvive.data.lssFsLocalMatch = localParty ~= nil",
        "\tfor i = 1, playerCount do",
        "\t\tlocal player = localParty and localParty.players[i] or World_GetPlayerAt(i)",
        "\t\tif i <= partySize then",
        "\t\t\tlocal companion = localParty and localParty.companions[i]",
        "\t\t\tif not companion or not companion.empty then",
        "\t\t\t\tlocal hostLoadout = localParty and ((localParty.humanLoadouts and localParty.humanLoadouts[i]) or (i == 1 and localParty.hostLoadout or nil)) or nil",
        "\t\t\t\tlocal playerData = Survive.Player:New(player, (companion and not companion.human) and companion or nil, hostLoadout)",
        "\t\t\t\ttable.insert(Survive.players, playerData)",
        "\t\t\tend",
        "\t\tend",
        "\tend",
        "end",
        "function LastStand_GrantExperience(amount)",
        "\tif not (Survive and Survive.data and Survive.data.lssFsLocalMatch) then",
        "\t\treturn _stockGrantExperience(amount)",
        "\tend",
        "end",
    }, "\n")
    assert(loadstring(harnessScript, "final_stand_companion_loadout_harness"))()
end

local function MakeLoadout(sbp, armor, w1, acc1, paint)
    return {
        sbp = sbp,
        wargear = {
            armor = armor,
            commander_accessory = "",
            accessory_1 = acc1 or "",
            accessory_2 = "",
            accessory_3 = "",
            weapon_1 = w1 or "",
            weapon_2 = "",
        },
        paintChapter = paint,
    }
end

local function ResetWorld(players, localIdx)
    worldPlayers = players
    localPlayerRef = players[localIdx]
    Players = {}
    Survive.players = {}
    Survive.data = {
        allyNPC = { id = 9901 },
        secondAllyNPC = { id = 9902 },
        thirdAllyNPC = { id = 9903 },
        jerkNPC = { id = 9904 },
    }
    teamAssignments = {}
    teamColourCalls = {}
    stockColourMap = {}
    stockGrantCalls = 0
    Game_EndSP = nil
    LssFsTakeLocalCompanionPlan = nil
end

local function SetupDeferredPlan(planBuilder)
    local consumed = false
    LssFsTakeLocalCompanionPlan = function(p1, p2, p3)
        if p1 == nil then return true end
        assert(not consumed, "Deferred plan callback called twice")
        consumed = true
        return planBuilder(p1, p2, p3)
    end
end

local function makeMeta(opts)
    return {
        name = opts.name,
        description = opts.description,
        epic = "Match Execution & SCAR Runtime",
        feature = "Final Stand Mission Overlay & Team Colors",
        story = opts.story,
        layer = opts.layer,
        owner = "lss-mission",
        severity = opts.severity,
        language = "lua",
        tags = { "lua", "scar" },
    }
end

allure.case("solo_host_only_party_and_xp_block", makeMeta({
    name = "Launch SOLO match with empty companion slots, preserved host paint, and blocked XP",
    story = "SOLO & Local Host Party Setup",
    layer = "integration",
    severity = "critical",
    description = [[In a SOLO match with both companion slots left empty, only the host hero spawns, keeps their selected chapter paint, and does not earn stock online experience.

This test verifies that:

1. setting companion slots 2 and 3 to `empty = true` spawns exactly 1 hero in `Survive.players`;
2. the host hero resolves to the configured Sister blueprint and preserves `"SM_Blood_Ravens"` via both `SetTeamColour` and `Player_GetTeamColourName`;
3. `LastStand_GrantExperience` is suppressed in local SOLO mode (`stockGrantCalls == 0`).

**Technical terms:**

1. `LssFsTakeLocalCompanionPlan` — deferred host-injected callback returning the local party plan.
2. `Survive.data.lssFsLocalMatch` — boolean flag enabling local match overlays and suppressing stock XP grants.
3. `Player_GetTeamColourName` — SCAR team colour accessor wrapped to return local match paint overrides.]],
}), function()
    local p1 = { id = 1001, human = true, name = "Host" }
    local p2 = { id = 1002, human = false, name = "AI Companion 1" }
    local p3 = { id = 1003, human = false, name = "AI Companion 2" }

    allure.step("Initialize SOLO world with two empty companion slots", function()
        ResetWorld({ p1, p2, p3 }, 1)
        SetupDeferredPlan(function(id1, id2, id3)
            return {
                hostId = id1,
                humanLoadouts = {
                    [1] = MakeLoadout(
                        "sbps/core/race_marine/survive/finalstand_sister_hero",
                        "wargear/wargear/core/race_marine/armor/survive/sister_default",
                        "", "", "SM_Blood_Ravens"),
                },
                slots = {
                    [2] = { playerId = id2, empty = true },
                    [3] = { playerId = id3, empty = true },
                },
            }
        end)
        Survive.SetupPlayers()
        allure.attach_json("SOLO party spawn summary", harness.to_json({
            lssFsLocalMatch = Survive.data.lssFsLocalMatch,
            playerCount = #Survive.players,
            hostSbp = Survive.players[1] and Survive.players[1].hero.hero.sbp or nil,
            hostPaint = Player_GetTeamColourName(p1),
        }))
    end)

    allure.step("Verify host unit, paint preservation, and XP suppression", function()
        allure.check("lssFsLocalMatch is true", Survive.data.lssFsLocalMatch == true)
        allure.check_eq("Spawned player count = 1", #Survive.players, 1)
        allure.check_eq(
            "Host SBP = finalstand_sister_hero",
            Survive.players[1].hero.hero.sbp,
            "sbps\\core\\race_marine\\survive\\finalstand_sister_hero"
        )
        allure.check_eq("unit:SetTeamColour = SM_Blood_Ravens", Survive.players[1].hero.setTeamColourCalled, "SM_Blood_Ravens")
        allure.check_eq("Player_GetTeamColourName = SM_Blood_Ravens", Player_GetTeamColourName(p1), "SM_Blood_Ravens")
        LastStand_GrantExperience(500)
        allure.check_eq("SOLO blocks LastStand_GrantExperience (stockGrantCalls = 0)", stockGrantCalls, 0)
    end)
end)

allure.case("solo_farseer_ready_and_back_loadouts", makeMeta({
    name = "Apply Farseer Ready and Back editor loadouts cleanly in SOLO Start",
    story = "SOLO & Local Host Party Setup",
    layer = "integration",
    severity = "normal",
    description = [[Whether the player confirms a lowered Farseer loadout with Ready or backs out to keep their existing level-20 loadout, SOLO Start must spawn the exact equipped wargear without misclassifying the host as a bot or spectator.

This test verifies that:

1. the `Ready` dual-wield loadout (shuriken pistol + power sword + keen vision) maps every wargear slot faithfully;
2. the `Back` loadout (executioner melee + empty off-hand) clears `weapon_2` and preserves the remaining slots;
3. the host player never receives `isBot` or `isSpectator` flags.

**Technical terms:**

1. `hostLoadout` — legacy top-level host loadout field accepted alongside `humanLoadouts[1]`.
2. `weapon_1` / `weapon_2` — main-hand and off-hand wargear keys inside `unit.data.wargear`.]],
}), function()
    local hero = "sbps/core/race_eldar/survive/farseer_hero"
    local gear = "wargear/wargear/core/race_eldar/"
    local armour = gear .. "armor/survive/farseer_armor_default"
    local charm = gear .. "accessories/survive/new/keen_vision"
    local cases = {
        {
            action = "Ready",
            main = gear .. "weapon_ranged/survive/shuriken_pistol_default",
            offhand = gear .. "weapon_melee/survive/power_sword_default",
        },
        {
            action = "Back",
            main = gear .. "weapon_melee/survive/executioner_hero",
            offhand = "",
        },
    }

    for _, case in ipairs(cases) do
        allure.step("Verify Farseer SOLO Start for editor action " .. case.action, function()
            local host = { id = 1001, human = true, name = "Host" }
            ResetWorld({ host, { id = 1002, human = false }, { id = 1003, human = false } }, 1)
            local loadout = MakeLoadout(hero, armour, case.main, charm, "Eldar_Alaitoc")
            loadout.wargear.weapon_2 = case.offhand
            SetupDeferredPlan(function(h, first, second)
                return {
                    hostId = h,
                    hostLoadout = loadout,
                    slots = {
                        [2] = { playerId = first, empty = true },
                        [3] = { playerId = second, empty = true },
                    },
                }
            end)
            Survive.SetupPlayers()

            local unit = Survive.players[1].hero
            allure.attach_json("Farseer " .. case.action .. " wargear", harness.to_json(unit.data.wargear))
            allure.check("Exactly 1 player spawned", #Survive.players == 1)
            allure.check("Host is neither bot nor spectator", not host.isBot and not host.isSpectator)
            allure.check("Unit belongs to host player", unit.player == host)
            allure.check_eq("Unit SBP = farseer_hero", unit.data.sbp, hero:gsub("/", "\\"))

            local expectedCells = {
                accessory_1 = charm,
                accessory_2 = "",
                accessory_3 = "",
                armor = armour,
                commander_accessory = "",
                weapon_1 = case.main,
                weapon_2 = case.offhand,
            }
            for key, expected in pairs(expectedCells) do
                allure.check_eq(case.action .. " wargear." .. key, unit.data.wargear[key], expected:gsub("/", "\\"))
            end
        end)
    end
end)

allure.case("custom_and_random_companion_slot_fallback", makeMeta({
    name = "Spawn custom Daemonhost and level-capped random Space Marine companions with individual paints",
    story = "AI Companion Loadout & Paint",
    layer = "integration",
    severity = "critical",
    description = [[In a mixed AI match with one custom companion and one low-level random companion, the custom slot receives its authored blueprint and name `"AI Companion 1"`, while the random slot falls back to starter gear when its stock roll contains locked high-level items.

This test verifies that:

1. host Warboss, custom Daemonhost (slot 2), and random Space Marine (slot 3) all spawn in `Survive.players`;
2. custom slot 2 retains the display name `"AI Companion 1"` and `"Chaos_Black_Legion"` paint;
3. random slot 3 at level 5 keeps starter wargear and applies `"SM_Ultramarines"` paint.

**Technical terms:**

1. `RandomCompanionLoadout` — fallback selector dropping locked random rolls down to `LssFsRandomWargear[sbp].starter`.
2. `LocalCompanionHero` — per-companion clone mutator applying custom or random wargear and paint.]],
}), function()
    local p1 = { id = 1011, human = true, name = "Host" }
    local p2 = { id = 1012, human = false, name = "AI Companion 1" }
    local p3 = { id = 1013, human = false, name = "AI Companion 2" }

    allure.step("Setup host Warboss with custom Daemonhost and level-5 random Space Marine", function()
        ResetWorld({ p1, p2, p3 }, 1)
        SetupDeferredPlan(function(id1, id2, id3)
            return {
                hostId = id1,
                humanLoadouts = {
                    [1] = MakeLoadout(
                        "sbps/core/race_ork/survive/finalstand_warboss_hero",
                        "wargear/wargear/core/race_finalstand_warboss/armor/survive/default_warboss",
                        "", "", "Orks_Evil_Sunz"),
                },
                slots = {
                    [2] = {
                        playerId = id2,
                        loadout = {
                            sbp = "sbps/core/race_chaos/survive/finalstand_daemonhost_hero",
                            wargear = {
                                "wargear/wargear/core/race_finalstand_daemonhost/weapon_melee/survive/sorcerer_power_sword",
                            },
                            paintChapter = "Chaos_Black_Legion",
                        },
                    },
                    [3] = {
                        playerId = id3,
                        level = 5,
                        sbp = "sbps/core/race_marine/survive/tactical_marine_hero",
                        paintChapter = "SM_Ultramarines",
                    },
                },
            }
        end)
        Survive.SetupPlayers()
        allure.attach_json("Mixed AI party summary", harness.to_json({
            count = #Survive.players,
            slot1Sbp = Survive.players[1].hero.hero.sbp,
            slot2Sbp = Survive.players[2].hero.hero.sbp,
            slot2Name = Survive.players[2].hero.hero.name,
            slot3Sbp = Survive.players[3].hero.hero.sbp,
            slot3Wargear = Survive.players[3].hero.hero.wargear,
        }))
    end)

    allure.step("Verify hero blueprints, companion identity, starter fallback, and paints", function()
        allure.check_eq("Spawned player count = 3", #Survive.players, 3)
        allure.check_eq("Host SBP = finalstand_warboss_hero", Survive.players[1].hero.hero.sbp, "sbps\\core\\race_ork\\survive\\finalstand_warboss_hero")
        allure.check_eq("Slot 2 SBP = finalstand_daemonhost_hero", Survive.players[2].hero.hero.sbp, "sbps\\core\\race_chaos\\survive\\finalstand_daemonhost_hero")
        allure.check_eq("Slot 2 hero name = AI Companion 1", Survive.players[2].hero.hero.name, "AI Companion 1")
        allure.check_eq("Slot 3 SBP = tactical_marine_hero", Survive.players[3].hero.hero.sbp, "sbps\\core\\race_marine\\survive\\tactical_marine_hero")
        allure.check("Slot 3 keeps >= 1 starter wargear item", #Survive.players[3].hero.hero.wargear >= 1)
        allure.check_eq("Host paint = Orks_Evil_Sunz", Player_GetTeamColourName(p1), "Orks_Evil_Sunz")
        allure.check_eq("Slot 2 paint = Chaos_Black_Legion", Player_GetTeamColourName(p2), "Chaos_Black_Legion")
        allure.check_eq("Slot 3 paint = SM_Ultramarines", Player_GetTeamColourName(p3), "SM_Ultramarines")
    end)
end)

allure.case("frozen_random_non_stock_companion_kits", makeMeta({
    name = "Preserve frozen random wargear and Final Stand AI behaviors on non-stock companion heroes",
    story = "AI Companion Loadout & Paint",
    layer = "integration",
    severity = "normal",
    description = [[Frozen RANDOM companions outside the stock bot list must keep their pre-frozen equipment and paint while inheriting Final Stand Protector and ReviveUnconscious behaviors.

This test verifies that:

1. frozen RANDOM Farseer and Necron Overlord slots keep both pre-selected wargear paths and their chapter paints;
2. neither companion is flagged as a bot or spectator;
3. when compiled in the full mission header, each unit receives Final Stand's `Protector` (friend) and `ReviveUnconscious` behaviors.

**Technical terms:**

1. `randomLoadout` — frozen wargear kit attached directly to a random companion slot in the deferred plan.
2. `behaviorList` — Final Stand AI behavior table populated by the full mission overlay.]],
}), function()
    local host = { id = 1101, human = true, name = "Host" }
    local first = { id = 1102, human = false, name = "AI Companion 1" }
    local second = { id = 1103, human = false, name = "AI Companion 2" }
    local slots = {
        {
            sbp = [[sbps\core\race_eldar\survive\farseer_hero]],
            level = 1,
            paintChapter = "Eldar_Alaitoc",
            wargear = {
                [[wargear\wargear\core\race_eldar\armor\survive\farseer_armor_default]],
                [[wargear\wargear\core\race_eldar\weapon_ranged\survive\ranged_spear]],
            },
        },
        {
            sbp = [[sbps\core\race_necron\survive\necron_overlord_hero]],
            level = 1,
            paintChapter = "Necron_Default",
            wargear = {
                [[wargear\wargear\core\race_necron\armor\survive\nec_crown_default]],
                [[wargear\wargear\core\race_necron\weapon_melee\survive\nec_warscythe_double_head]],
            },
        },
    }

    allure.step("Spawn frozen random Farseer and Necron Overlord companions", function()
        ResetWorld({ host, first, second }, 1)
        SetupDeferredPlan(function(id1, id2, id3)
            slots[1].playerId, slots[2].playerId = id2, id3
            return {
                hostId = id1,
                hostLoadout = LastStand_GetPlayerHeroData(host),
                slots = { [2] = slots[1], [3] = slots[2] },
            }
        end)
        Survive.SetupPlayers()
        allure.attach_json("Frozen random companion units", harness.to_json({
            slot2 = { sbp = Survive.players[2].hero.hero.sbp, wargear = Survive.players[2].hero.hero.wargear },
            slot3 = { sbp = Survive.players[3].hero.hero.sbp, wargear = Survive.players[3].hero.hero.wargear },
        }))
    end)

    allure.step("Verify frozen wargear, paints, and Final Stand AI behaviors", function()
        for seat, expected in ipairs(slots) do
            local unit = Survive.players[seat + 1].hero
            allure.check_eq("Companion seat " .. tostring(seat + 1) .. " SBP", unit.hero.sbp, expected.sbp)
            allure.check_eq("Companion seat " .. tostring(seat + 1) .. " paint", unit.setTeamColourCalled, expected.paintChapter)
            allure.check_eq("Companion seat " .. tostring(seat + 1) .. " wargear count = 2", #unit.hero.wargear, 2)
            allure.check_eq("Companion seat " .. tostring(seat + 1) .. " wargear[1]", unit.hero.wargear[1], expected.wargear[1])
            allure.check_eq("Companion seat " .. tostring(seat + 1) .. " wargear[2]", unit.hero.wargear[2], expected.wargear[2])
            allure.check("Companion not marked bot or spectator", not unit.player.isBot and not unit.player.isSpectator)
            if isHeader then
                allure.check(
                    "Behavior[1] is friendly Protector",
                    unit.hero.behaviorList[1].name == "Protector" and unit.hero.behaviorList[1].friend
                )
                allure.check_eq("Behavior[4] is ReviveUnconscious", unit.hero.behaviorList[4].name, "ReviveUnconscious")
            end
        end
    end)
end)

allure.case("two_human_ai_open_perspectives_and_end_hook", makeMeta({
    name = "Synchronize two-human AI OPEN party across Host and Guest views and one-shot Game_EndSP capture",
    story = "Multi-Human AI Mode Perspectives",
    layer = "integration",
    severity = "critical",
    description = [[In a two-human AI OPEN match with a Custom, Random, or Empty third slot, both Host and Guest machines must spawn identical heroes, paints, bonded Tau supporter flags, and safely wrap `Game_EndSP` exactly once.

This test verifies that:

1. across `"custom"`, `"random"`, and `"empty"` third-slot configurations and both Host (`localIdx=1`) and Guest (`localIdx=2`) views, human loadouts and paints match on every machine;
2. `"empty"` omits slot 3 (`#Survive.players == 2`), while `"random"` Tau Commander spawns with its 3 frozen items (and `isBonded = true` under the compiled header);
3. `Game_EndSP` invokes `captureResults` protected via `pcall` before calling native `Game_EndSP`, restores the native function, and blocks stock XP grants.

**Technical terms:**

1. `Game_EndSP` — match-end callback wrapped once to invoke `plan.captureResults` before forwarding to native mission end.
2. `captureResults` — optional match-end callback whose errors must be absorbed without breaking `Game_EndSP`.
3. `isBonded` — Tau Commander supporter flag set when `summon_copilot` is equipped in the compiled mission overlay.]],
}), function()
    local tauSquad = [[sbps\core\race_tau\survive\commander_hero]]
    local tauArmor = [[wargear\wargear\core\race_tau\armor\survive\crisis_xv8_default]]
    local tauWeapon = [[wargear\wargear\core\race_tau\weapon_ranged\survive\new\mainhand\airbursting_frag]]
    local tauCopilot = [[wargear\wargear\core\race_tau\accessories\survive\new\command\summon_copilot]]

    for _, thirdKind in ipairs({ "custom", "random", "empty" }) do
        for localIdx = 1, 2 do
            local viewLabel = (localIdx == 1 and "Host" or "Guest") .. " view, slot3=" .. thirdKind
            allure.step("Verify 2-human AI OPEN for " .. viewLabel, function()
                local p1 = { id = 2001, human = true, name = "Host" }
                local p2 = { id = 2002, human = true, name = "Guest1" }
                local p3 = { id = 2003, human = false, name = "AI Companion 2" }
                ResetWorld({ p1, p2, p3 }, localIdx)

                local order = {}
                local nativeEnd = function(won)
                    table.insert(order, won and "victory" or "defeat")
                    return 42
                end
                Game_EndSP = nativeEnd

                SetupDeferredPlan(function(id1, id2, id3)
                    local slot3
                    if thirdKind == "custom" then
                        slot3 = {
                            playerId = id3,
                            loadout = {
                                sbp = "sbps/core/race_eldar/survive/farseer_hero",
                                wargear = { "wargear/wargear/core/race_eldar/armor/survive/farseer_armor_default" },
                                paintChapter = "Eldar_Alaitoc",
                            },
                        }
                    elseif thirdKind == "random" then
                        slot3 = {
                            playerId = id3,
                            level = 20,
                            sbp = tauSquad,
                            wargear = { tauArmor, tauWeapon, tauCopilot },
                            paintChapter = "Tau_Farsight",
                        }
                    else
                        slot3 = { playerId = id3, empty = true }
                    end
                    return {
                        hostId = id1,
                        captureResults = function()
                            table.insert(order, Player_GetID(Game_GetLocalPlayer()))
                            if thirdKind == "empty" then error("unavailable scorekeeper") end
                        end,
                        humanLoadouts = {
                            [1] = MakeLoadout(
                                "sbps/core/race_marine/survive/finalstand_sister_hero",
                                "wargear/wargear/core/race_marine/armor/survive/sm_power_armour_default",
                                "", "", "Paint_Host_2H"),
                            [2] = MakeLoadout(
                                "sbps/core/race_imperial_guard/survive/finalstand_magos_hero",
                                "wargear/wargear/core/race_imperial_guard/armor/survive/default",
                                "", "", "Paint_Guest1_2H"),
                        },
                        slots = {
                            [2] = { playerId = id2, human = true },
                            [3] = slot3,
                        },
                    }
                end)

                Survive.SetupPlayers()
                allure.attach_json("2-human AI OPEN state (" .. viewLabel .. ")", harness.to_json({
                    playerCount = #Survive.players,
                    hostPaint = Player_GetTeamColourName(p1),
                    guestPaint = Player_GetTeamColourName(p2),
                    slot3Paint = thirdKind ~= "empty" and Player_GetTeamColourName(p3) or nil,
                }))

                allure.check("lssFsLocalMatch is true", Survive.data.lssFsLocalMatch == true)
                allure.check_eq("Spawned player count", #Survive.players, thirdKind == "empty" and 2 or 3)
                allure.check_eq("Host SBP = finalstand_sister_hero", Survive.players[1].hero.hero.sbp, "sbps\\core\\race_marine\\survive\\finalstand_sister_hero")
                allure.check_eq("Guest1 SBP = finalstand_magos_hero", Survive.players[2].hero.hero.sbp, "sbps\\core\\race_imperial_guard\\survive\\finalstand_magos_hero")
                allure.check_eq("Host paint = Paint_Host_2H", Player_GetTeamColourName(p1), "Paint_Host_2H")
                allure.check_eq("Guest1 paint = Paint_Guest1_2H", Player_GetTeamColourName(p2), "Paint_Guest1_2H")

                if thirdKind ~= "empty" then
                    local expectedAiPaint = thirdKind == "custom" and "Eldar_Alaitoc" or "Tau_Farsight"
                    allure.check_eq("Slot 3 paint = " .. expectedAiPaint, Player_GetTeamColourName(p3), expectedAiPaint)
                end
                if thirdKind == "random" then
                    local hero = Survive.players[3].hero.hero
                    allure.check_eq("Random Tau SBP matches commander_hero", hero.sbp, tauSquad)
                    allure.check(
                        "Random Tau spawns with 3 frozen FS equipment items",
                        #hero.wargear == 3 and hero.wargear[1] == tauArmor and hero.wargear[2] == tauWeapon and hero.wargear[3] == tauCopilot,
                        "RANDOM Tau must spawn with the frozen FS equipment for either local player"
                    )
                    if isHeader then
                        allure.check("Tau player receives isBonded = true", p3.isBonded == true, "the stock FS supporter action needs the equipped Tau's bonded flag")
                    end
                end

                LastStand_GrantExperience(250)
                allure.check_eq("Stock XP grant suppressed (stockGrantCalls = 0)", stockGrantCalls, 0)

                local won = thirdKind == "random"
                allure.check("First Game_EndSP returns 42 and restores nativeEnd", Game_EndSP(won) == 42 and Game_EndSP == nativeEnd)
                allure.check_eq("captureResults ran for local player first", order[1], localIdx == 1 and p1.id or p2.id)
                allure.check_eq("nativeEnd ran second", order[2], won and "victory" or "defeat")
                allure.check("Second Game_EndSP skips captureResults (#order == 3)", Game_EndSP(won) == 42 and #order == 3)
            end)
        end
    end
end)

allure.case("three_human_ai_open_perspectives", makeMeta({
    name = "Synchronize three-human AI OPEN+OPEN heroes, paints, and XP blocking across all 3 PCs",
    story = "Multi-Human AI Mode Perspectives",
    layer = "integration",
    severity = "critical",
    description = [[In a full three-human AI OPEN+OPEN lobby, Host, Guest 1, and Guest 2 must each see all three configured heroes and paints identically from their own local perspective while keeping online XP grants disabled.

This test verifies that:

1. Host, Guest 1, and Guest 2 spawn Farseer, Warboss, and Daemonhost across all 3 `localIdx` viewpoints;
2. `Player_GetTeamColourName` returns `"Paint_3H_1"`, `"Paint_3H_2"`, and `"Paint_3H_3"` on every machine;
3. `LastStand_GrantExperience` remains blocked (`stockGrantCalls == 0`).

**Technical terms:**

1. `humanLoadouts` — 1-based table mapping human party indices (`1..3`) to normalized hero loadouts.
2. `localIdx` — index (`1..3`) of the local human player returned by `Game_GetLocalPlayer()`.]],
}), function()
    for localIdx = 1, 3 do
        allure.step("Verify 3-human AI OPEN+OPEN from perspective localIdx=" .. tostring(localIdx), function()
            local p1 = { id = 3001, human = true, name = "Host" }
            local p2 = { id = 3002, human = true, name = "Guest1" }
            local p3 = { id = 3003, human = true, name = "Guest2" }
            ResetWorld({ p1, p2, p3 }, localIdx)
            SetupDeferredPlan(function(id1, id2, id3)
                return {
                    hostId = id1,
                    humanLoadouts = {
                        [1] = MakeLoadout(
                            "sbps/core/race_eldar/survive/farseer_hero",
                            "wargear/wargear/core/race_eldar/armor/survive/farseer_armor_default",
                            "", "", "Paint_3H_1"),
                        [2] = MakeLoadout(
                            "sbps/core/race_ork/survive/finalstand_warboss_hero",
                            "wargear/wargear/core/race_finalstand_warboss/armor/survive/default_warboss",
                            "", "", "Paint_3H_2"),
                        [3] = MakeLoadout(
                            "sbps/core/race_chaos/survive/finalstand_daemonhost_hero",
                            "wargear/wargear/core/race_chaos/armor/survive/sorcerer_default",
                            "", "", "Paint_3H_3"),
                    },
                    slots = {
                        [2] = { playerId = id2, human = true },
                        [3] = { playerId = id3, human = true },
                    },
                }
            end)
            Survive.SetupPlayers()
            allure.attach_json("3-human AI view " .. tostring(localIdx), harness.to_json({
                sbps = {
                    Survive.players[1].hero.hero.sbp,
                    Survive.players[2].hero.hero.sbp,
                    Survive.players[3].hero.hero.sbp,
                },
                paints = {
                    Player_GetTeamColourName(p1),
                    Player_GetTeamColourName(p2),
                    Player_GetTeamColourName(p3),
                },
            }))
            allure.check("lssFsLocalMatch is true", Survive.data.lssFsLocalMatch == true)
            allure.check_eq("Player count = 3", #Survive.players, 3)
            allure.check_eq("Seat 1 SBP = farseer_hero", Survive.players[1].hero.hero.sbp, "sbps\\core\\race_eldar\\survive\\farseer_hero")
            allure.check_eq("Seat 2 SBP = finalstand_warboss_hero", Survive.players[2].hero.hero.sbp, "sbps\\core\\race_ork\\survive\\finalstand_warboss_hero")
            allure.check_eq("Seat 3 SBP = finalstand_daemonhost_hero", Survive.players[3].hero.hero.sbp, "sbps\\core\\race_chaos\\survive\\finalstand_daemonhost_hero")
            allure.check_eq("Seat 1 paint = Paint_3H_1", Player_GetTeamColourName(p1), "Paint_3H_1")
            allure.check_eq("Seat 2 paint = Paint_3H_2", Player_GetTeamColourName(p2), "Paint_3H_2")
            allure.check_eq("Seat 3 paint = Paint_3H_3", Player_GetTeamColourName(p3), "Paint_3H_3")
            LastStand_GrantExperience(250)
            allure.check_eq("3-human AI blocks LastStand_GrantExperience", stockGrantCalls, 0)
        end)
    end
end)

allure.case("twin_captains_authored_palette_ownership", makeMeta({
    name = "Preserve distinct Army Painter palettes when two human Captains share the same authored scheme name",
    story = "Multi-Human Authored Team Colors",
    layer = "integration",
    severity = "critical",
    description = [[When two human players pick the same hero and identical custom Army Painter scheme names ("Twin Captains"), every client must render each player's own primary, secondary, tint, extra, badge, and pattern values independently.

This test verifies that:

1. across all 3 viewer perspectives, seat 1 uses `"sm_bloodravens"` while seats 2 and 3 dispatch distinct `Player_SetTeamColourByName` calls;
2. `Player_GetTeamColourName` returns structured Army Painter colour tables with each seat's exact `primaryColourName` and `badgeColourPath`;
3. `unit.setTeamColourCalled` records the matching normalized palette fields on each hero unit.

**Technical terms:**

1. `paintPalette` — structured Army Painter color table (`primary`, `secondary`, `tint`, `extra`, `badge`, `pattern`).
2. `Player_SetTeamColourByName` — native SCAR callback applying explicit Army Painter palette arguments.]],
}), function()
    local palettes = {
        [2] = { primary = "Blood Red", secondary = "Boltgun Metal", tint = "Skull White", extra = "Chaos Black", badge = "badge_a", pattern = 2 },
        [3] = { primary = "Regal Blue", secondary = "Burnished Gold", tint = "Bad Moon Yellow", extra = "Ice Blue", badge = "badge_b", pattern = 7 },
    }

    for viewer = 1, 3 do
        allure.step("Verify twin Captains palettes from viewer perspective " .. tostring(viewer), function()
            local humans = { { id = 3011, human = true }, { id = 3012, human = true }, { id = 3013, human = true } }
            ResetWorld(humans, viewer)
            SetupDeferredPlan(function(id1, id2, id3)
                local loads = {}
                for seat = 1, 3 do
                    loads[seat] = MakeLoadout(
                        "sbps/core/race_marine/survive/tactical_marine_hero",
                        "wargear/armor" .. seat, "", "",
                        seat == 1 and "sm_bloodravens" or "Twin Captains"
                    )
                    loads[seat].paintPalette = palettes[seat]
                end
                return {
                    hostId = id1,
                    humanLoadouts = loads,
                    slots = {
                        [2] = { playerId = id2, human = true },
                        [3] = { playerId = id3, human = true },
                    },
                }
            end)
            Survive.SetupPlayers()
            allure.attach_json("Twin Captains teamColourCalls (viewer " .. tostring(viewer) .. ")", harness.to_json(teamColourCalls))

            allure.check("3 players and 3 team colour calls recorded", #Survive.players == 3 and #teamColourCalls == 3)
            allure.check_eq("Seat 1 uses sm_bloodravens chapter", teamColourCalls[1].chapter, "sm_bloodravens")
            for seat = 2, 3 do
                local unit = Survive.players[seat].hero
                local want = palettes[seat]
                local call = teamColourCalls[seat]
                local caster = Player_GetTeamColourName(humans[seat])
                allure.check_eq("Seat " .. tostring(seat) .. " armor path", unit.hero.wargear.armor, "wargear\\armor" .. seat)
                allure.check_eq("Seat " .. tostring(seat) .. " colour call player ID", call.id, humans[seat].id)
                allure.check_eq("Seat " .. tostring(seat) .. " primaryColourName", caster.primaryColourName, want.primary)
                allure.check_eq("Seat " .. tostring(seat) .. " badgeColourPath", caster.badgeColourPath, want.badge)
                for index, field in ipairs({ "primary", "secondary", "tint", "extra", "badge", "pattern" }) do
                    allure.check_eq(
                        "Seat " .. tostring(seat) .. " palette." .. field,
                        call.palette[index],
                        tostring(want[field])
                    )
                    allure.check_eq(
                        "Seat " .. tostring(seat) .. " unit.setTeamColourCalled." .. field,
                        unit.setTeamColourCalled[field],
                        tostring(want[field])
                    )
                end
            end
        end)
    end
end)

allure.case("malformed_companion_plan_rejections", makeMeta({
    name = "Reject malformed companion plans, undersized parties (< 3 players), and duplicate world player IDs",
    story = "Companion Plan Validation",
    layer = "module",
    severity = "critical",
    description = [[Invalid or inconsistent party plans must fail loudly during mission initialization rather than spawning mismatched heroes, missing world slots, or colliding player IDs.

This test verifies that:

1. human/AI slot mismatches, unexpected `humanLoadouts[3]` entries on AI slots, mismatched `hostId`, companion levels > 20, and invalid blueprint prefixes all raise errors;
2. world player counts below 3 (`playerCount < 3`) fail with `"LSSFS companion plan requires the local party and all world slots"`;
3. duplicate `playerId` entries across world slots fail with `"LSSFS companion plan requires distinct world players"`.

**Technical terms:**

1. `ReadLocalWorldParty` — world-player validator requiring `partySize == 3`, `playerCount >= 3`, and unique integer IDs.
2. `ReadCompanionSlot` — slot validator enforcing consistency between world human flags and slot descriptors.]],
}), function()
    local function ExpectSetupError(players, localIdx, planFn, label, expectedPattern)
        ResetWorld(players, localIdx)
        SetupDeferredPlan(planFn)
        local ok, err = pcall(function() Survive.SetupPlayers() end)
        LssFsTakeLocalCompanionPlan = nil
        allure.step("Verify rejection for " .. label, function()
            allure.check("SetupPlayers raised an error", not ok, "Expected malformed plan failure: " .. label)
            if expectedPattern then
                allure.check(
                    "Error matches: " .. expectedPattern,
                    string.find(tostring(err), expectedPattern, 1, true) ~= nil,
                    "Unexpected error message: " .. tostring(err)
                )
            end
        end)
        return tostring(err)
    end

    local h1 = { id = 4001, human = true, name = "H1" }
    local a2 = { id = 4002, human = false, name = "A2" }
    local a3 = { id = 4003, human = false, name = "A3" }
    local h2 = { id = 4004, human = true, name = "H2" }

    local recorded = {}

    allure.step("Verify slot, hostId, level, and blueprint malformed plan rejections", function()
        recorded.humanOnAi = ExpectSetupError({ h1, a2, a3 }, 1, function(id1, id2, id3)
            return {
                hostId = id1,
                humanLoadouts = {
                    [1] = MakeLoadout("sbps/core/race_eldar/survive/farseer_hero", "wargear/a"),
                },
                slots = { [2] = { playerId = id2, human = true }, [3] = { playerId = id3, empty = true } },
            }
        end, "human=true on non-human world slot")

        recorded.aiOnHuman = ExpectSetupError({ h1, h2, a3 }, 1, function(id1, id2, id3)
            return {
                hostId = id1,
                humanLoadouts = {
                    [1] = MakeLoadout("sbps/core/race_eldar/survive/farseer_hero", "wargear/a"),
                    [2] = MakeLoadout("sbps/core/race_eldar/survive/farseer_hero", "wargear/a"),
                },
                slots = { [2] = { playerId = id2, empty = true }, [3] = { playerId = id3, empty = true } },
            }
        end, "human=false on human world slot")

        recorded.humanLoadoutOnAi = ExpectSetupError({ h1, h2, a3 }, 1, function(id1, id2, id3)
            return {
                hostId = id1,
                humanLoadouts = {
                    [1] = MakeLoadout("sbps/core/race_eldar/survive/farseer_hero", "wargear/a"),
                    [2] = MakeLoadout("sbps/core/race_eldar/survive/farseer_hero", "wargear/a"),
                    [3] = MakeLoadout("sbps/core/race_eldar/survive/farseer_hero", "wargear/a"),
                },
                slots = { [2] = { playerId = id2, human = true }, [3] = { playerId = id3, empty = true } },
            }
        end, "humanLoadouts[3] on non-human AI slot")

        recorded.mismatchedHost = ExpectSetupError({ h1, a2, a3 }, 1, function(id1, id2, id3)
            return {
                hostId = id1 + 1,
                humanLoadouts = {
                    [1] = MakeLoadout("sbps/core/race_eldar/survive/farseer_hero", "wargear/a"),
                },
                slots = { [2] = { playerId = id2, empty = true }, [3] = { playerId = id3, empty = true } },
            }
        end, "mismatched hostId")

        recorded.levelAboveMax = ExpectSetupError({ h1, a2, a3 }, 1, function(id1, id2, id3)
            return {
                hostId = id1,
                humanLoadouts = {
                    [1] = MakeLoadout("sbps/core/race_eldar/survive/farseer_hero", "wargear/a"),
                },
                slots = {
                    [2] = { playerId = id2, level = 21, sbp = "sbps/core/race_eldar/survive/farseer_hero" },
                    [3] = { playerId = id3, empty = true },
                },
            }
        end, "random companion level > 20")

        recorded.invalidPrefix = ExpectSetupError({ h1, a2, a3 }, 1, function(id1, id2, id3)
            return {
                hostId = id1,
                humanLoadouts = {
                    [1] = MakeLoadout("invalid_prefix/farseer", "wargear/a"),
                },
                slots = { [2] = { playerId = id2, empty = true }, [3] = { playerId = id3, empty = true } },
            }
        end, "invalid blueprint prefix")
    end)

    allure.step("Verify undersized world (playerCount < 3) and duplicate playerId rejections", function()
        local function validSoloPlan(id1, id2, id3)
            return {
                hostId = id1,
                humanLoadouts = {
                    [1] = MakeLoadout("sbps/core/race_eldar/survive/farseer_hero", "wargear/a"),
                },
                slots = {
                    [2] = { playerId = id2 or 0, empty = true },
                    [3] = { playerId = id3 or 0, empty = true },
                },
            }
        end

        recorded.twoPlayersOnly = ExpectSetupError(
            { h1, a2 },
            1,
            validSoloPlan,
            "playerCount = 2 (< 3)",
            "LSSFS companion plan requires the local party and all world slots"
        )
        recorded.onePlayerOnly = ExpectSetupError(
            { h1 },
            1,
            validSoloPlan,
            "playerCount = 1 (< 3)",
            "LSSFS companion plan requires the local party and all world slots"
        )

        local dupHost = { id = h1.id, human = false, name = "DupHost" }
        recorded.dupHostId = ExpectSetupError(
            { h1, dupHost, a3 },
            1,
            validSoloPlan,
            "duplicate playerId matching host in slot 2",
            "LSSFS companion plan requires distinct world players"
        )

        local dupAlly = { id = a2.id, human = false, name = "DupAlly" }
        recorded.dupAllyId = ExpectSetupError(
            { h1, a2, dupAlly },
            1,
            validSoloPlan,
            "duplicate playerId matching slot 2 in slot 3",
            "LSSFS companion plan requires distinct world players"
        )
        allure.attach_json("Malformed plan boundary errors", harness.to_json(recorded))
    end)
end)

allure.case("final_stand_native_passthrough", makeMeta({
    name = "Preserve native Final Stand players and XP grants when no local companion plan is active",
    story = "Native Passthrough Compatibility",
    layer = "integration",
    severity = "critical",
    description = [[When launching a standard Final Stand match without a local companion plan (`LssFsTakeLocalCompanionPlan` returns `nil` or is absent), the mission overlay must stay inactive so all three native players spawn untouched and experience grants flow normally.

This test verifies that:

1. `Survive.data.lssFsLocalMatch` remains `false` when `LssFsTakeLocalCompanionPlan` returns `nil`;
2. all three native players spawn in `Survive.players`;
3. `LastStand_GrantExperience(750)` forwards directly to the stock XP handler (`stockGrantCalls == 750`).

**Technical terms:**

1. `lssFsLocalMatch` — local match flag that stays `false` in native passthrough mode.
2. `LastStand_GrantExperience` — native XP grant entrypoint forwarded unmodified when `lssFsLocalMatch` is `false`.]],
}), function()
    local p1 = { id = 5001, human = true, name = "StockHost" }
    local p2 = { id = 5002, human = true, name = "StockGuest1" }
    local p3 = { id = 5003, human = true, name = "StockGuest2" }

    allure.step("Run SetupPlayers with LssFsTakeLocalCompanionPlan returning nil", function()
        ResetWorld({ p1, p2, p3 }, 1)
        LssFsTakeLocalCompanionPlan = function() return nil end
        Survive.SetupPlayers()
        LssFsTakeLocalCompanionPlan = nil
        LastStand_GrantExperience(750)
        allure.attach_json("Native passthrough state", harness.to_json({
            lssFsLocalMatch = Survive.data.lssFsLocalMatch,
            playerCount = #Survive.players,
            stockGrantCalls = stockGrantCalls,
        }))
    end)

    allure.step("Verify native passthrough state and XP forwarding", function()
        allure.check("lssFsLocalMatch stays false", Survive.data.lssFsLocalMatch == false, "FINAL STAND passthrough must keep lssFsLocalMatch=false")
        allure.check_eq("All 3 stock players remain", #Survive.players, 3)
        allure.check_eq("LastStand_GrantExperience forwards 750 XP", stockGrantCalls, 750)
    end)
end)

print("final_stand_mission_overlay_lua_test (" .. (isHeader and "generated_header" or "scar") .. "): ALL PASSED")
