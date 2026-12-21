-- Dual-mode Allure 3 + standalone Lua 5.1 test suite for configured_receiver.scar.in.
-- Pass configured_receiver.scar.in path as arg[1] (defaults to public/scripts/game_inputs/templates/configured_receiver.scar.in)
-- and optional C++ golden appearance file as arg[2].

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

local templatePath = (arg and arg[1]) or (publicRoot .. "/scripts/game_inputs/templates/configured_receiver.scar.in")
local file = assert(io.open(templatePath, "rb"))
local source = file:read("*a")
file:close()

local heroes = [[
    ["farseer"] = { page = 0, sbp = "farseer_sbp" },
    ["mekboy"] = { page = 1, sbp = "mekboy_sbp" },
    ["tacmarine"] = { page = 2, sbp = "captain_sbp" },
]]
local items = [[
    [1] = { page = 0, hero_token = "farseer", level = 0, blueprint = "rune_path" },
    [2] = { page = 0, hero_token = "farseer", level = 0, blueprint = "gear\\weapon_melee\\sword" },
    [3] = { page = 0, hero_token = "farseer", level = 0, blueprint = "gear\\weapon_ranged\\pistol" },
    [4] = { page = 0, hero_token = "farseer", level = 12, blueprint = "gear\\weapon_melee\\spear" },
    [21] = { page = 1, hero_token = "mekboy", level = 0, blueprint = "mek_armor_path" },
    [63] = { page = 2, hero_token = "tacmarine", level = 0, blueprint = "armor_path" },
    [64] = { page = 2, hero_token = "tacmarine", level = 0, blueprint = "main_path" },
    [76] = { page = 2, hero_token = "tacmarine", level = 2, blueprint = "accessory_path" },
    [248] = { page = 0, hero_token = "farseer", level = 0, host_only = true, blueprint = "elite_token_path" },
]]
source = source:gsub("@TABLE_NAME@", "fixture")
source = source:gsub("@TABLE_SHA256@", "fixture")
source = source:gsub("@HERO_ROWS@", function() return heroes end)
source = source:gsub("@ITEM_ROWS@", function() return items end)
source = source:gsub("@MAX_ORDINAL@", "271")

local remote = { id = 13, human = true, sbp = "captain_sbp" }
local localHost = { id = 42, human = true, sbp = "captain_sbp" }
local companion = { id = 55, human = false, sbp = "captain_sbp" }
local players = { remote, localHost, companion }

function World_GetPlayerCount() return #players end
function World_GetPlayerAt(i) return players[i] end
function Player_GetID(player) return player.id end
function Misc_IsHumanPlayer(player) return player.human end
function Game_HasLocalPlayer() return true end
function Game_GetLocalPlayer() return localHost end
function SGroup_GetSpawnedSquadAt(group) return group end
function Squad_SetTeamColourByChapter(squad, chapter) squad.squadChapter = chapter end
function Squad_GetEquippedWargearCount(squad) return #squad.equipped end
function Squad_GetEquippedWargear(squad, i) return squad.equipped[i] end

Survive = { Player = {}, Unit = {} }
local stockCalls = 0
function Survive.Player:GetHero(player)
    stockCalls = stockCalls + 1
    if (player.noClone) then return false end
    return setmetatable({
        player = player,
        sgroup = { equipped = {} },
        data = { sbp = player.sbp, wargear = player.roll or { armor = "native_armor", weapon_1 = "native_weapon" } }
    }, { __index = Survive.Unit })
end
function Survive.Unit:SetTeamColour(chapter) self.teamColour = chapter end
function Survive.Unit:SpawnSetup()
    self.sgroup.chapter = self.teamColour
    for _, path in pairs(self.data.wargear) do
        if (type(path) == "string" and #path > 0) then table.insert(self.sgroup.equipped, path) end
    end
end

assert(assert(loadstring(source, "@configured_receiver_fixture"))() == true)

local bank = {
    [1] = {
        [0] = "h1|13|13|1|farseer|8|1|1",
        [1] = "h1|13|13|1|mekboy|17|1|21",
        [2] = "h1|13|13|1|tacmarine|20|3|63,64,76",
    },
    [2] = {
        [0] = "h1|14|14|2|farseer|8|1|1",
        [1] = "h1|14|14|2|mekboy|17|1|21",
        [2] = "h1|14|14|2|tacmarine|20|2|63,64",
    },
}

local mode = 1
local ready = { [0] = true, [1] = true, [2] = true }
local current = true
local hostChapter = "captain_chapter"
local frozenPalette = {}

local function publishHostBank()
    LSS_HostLoadoutV1_0 = bank[mode][0]
    LSS_HostLoadoutV1_1 = bank[mode][1]
    LSS_HostLoadoutV1_2 = bank[mode][2]
end

local function installStandardGate()
    function LSSConfiguredLoadoutAllowedV1(target, page, payload)
        if frozenPalette[target] then
            return current and frozenPalette[target].page == page and frozenPalette[target].payload == payload
        end
        if target == "palette" or target == "guest_palette" or target == "guest2_palette" then return false end
        local chapterPalette = { paint = "palette", guest_paint = "guest_palette", guest2_paint = "guest2_palette" }
        if chapterPalette[target] and frozenPalette[chapterPalette[target]] then return false end
        if (target == "paint") then return current and page == "2" and payload == hostChapter end
        if (target == "guest_paint") then return current and page == "0" and payload == _G["LSS_GuestPaintChapterV1"] end
        if (target == "guest2_paint") then return current and page == "1" and payload == _G["LSS_Guest2PaintChapterV1"] end
        if (target == "guest") then
            local hero = tonumber(page)
            return current and hero ~= nil and ready[hero] == true and
                _G["LSS_GuestLoadoutV1_" .. page] == payload and payload ~= ""
        end
        if (target == "guest2") then
            local hero = tonumber(page)
            return current and hero ~= nil and ready[hero] == true and
                _G["LSS_Guest2LoadoutV1_" .. page] == payload and payload ~= ""
        end
        if (target ~= "host") then return target == "3" end
        local hero = tonumber(page)
        return current and hero ~= nil and ready[hero] == true and
            bank[mode][hero] == payload and _G["LSS_HostLoadoutV1_" .. page] == payload
    end
end

local function resetReceiverState()
    remote = { id = 13, human = true, sbp = "captain_sbp" }
    localHost = { id = 42, human = true, sbp = "captain_sbp" }
    companion = { id = 55, human = false, sbp = "captain_sbp" }
    players = { remote, localHost, companion }
    stockCalls = 0
    mode = 1
    ready = { [0] = true, [1] = true, [2] = true }
    current = true
    hostChapter = "captain_chapter"
    frozenPalette = {}

    function Game_GetLocalPlayer() return localHost end
    function Squad_SetTeamColourByChapter(squad, chapter) squad.squadChapter = chapter end
    Player_SetTeamColourByName = nil
    Squad_SetTeamColourByName = nil
    installStandardGate()

    for _, prefix in ipairs({ "LSS_HostLoadoutV1_", "LSS_GuestLoadoutV1_", "LSS_Guest2LoadoutV1_" }) do
        for page = 0, 7 do
            _G[prefix .. tostring(page)] = nil
        end
    end
    for _, slot in ipairs({ 2, 3 }) do
        _G["LSS_RandomGearLevelV1_" .. tostring(slot)] = nil
        _G["LSS_CustomLoadoutV1_" .. tostring(slot)] = nil
        _G["LSS_CustomPaintV1_" .. tostring(slot)] = nil
        _G["LSS_CustomPaintResultV1_" .. tostring(slot)] = nil
    end
    LSS_HostWorldSlotV1 = nil
    LSS_GuestWorldSlotV1 = nil
    LSS_Guest2WorldSlotV1 = nil
    LSS_LocalHostPaintChapter = nil
    LSS_GuestPaintChapterV1 = nil
    LSS_Guest2PaintChapterV1 = nil

    Survive.configuredGearHeroes.duplicate = nil
    Survive.loadoutStock = {}
    Survive.loadoutRequested = {}
    Survive.loadoutEquipped = {}
    Survive.loadoutDeclared = {}
    Survive.loadoutRefusal = {}
    Survive.loadoutMeta = {}
    Survive.paintReportAttempts = {}
    Survive.paintReportResults = {}
    Survive.armyPainterByPlayerID = {}
end

local function verifyStockUnit(label, unit)
    allure.check(label .. " has no LSSHostLoadoutV1 override", unit.LSSHostLoadoutV1 == nil)
    allure.check_eq(label .. " keeps native_armor", unit.data.wargear.armor, "native_armor")
end

local function spawnedChapter(player)
    local unit = Survive.Player:GetHero(player)
    unit.teamColour = "native_chapter"
    unit:SpawnSetup()
    return unit.sgroup.chapter
end

local function hexEncode(text)
    return (text:gsub(".", function(c) return string.format("%02x", c:byte()) end))
end

local function paletteSignature(p)
    return table.concat(p, "|")
end

local function makeMeta(opts)
    return {
        name = opts.name,
        description = opts.description,
        epic = "Match Execution & SCAR Runtime",
        feature = "Configured Host Receiver",
        story = opts.story,
        layer = opts.layer,
        owner = "lss-mission",
        severity = opts.severity,
        language = "lua",
        tags = { "lua", "scar" },
    }
end

allure.case("random_companion_level_gear_filtering", makeMeta({
    name = "Filter random companion wargear by configured level cap",
    story = "Random Companion Level Gear",
    layer = "module",
    severity = "normal",
    description = [[In AI matches, a Random AI companion can be locked to a chosen progression level so low-level companions do not spawn with high-level weapons.

This test verifies that:

1. setting a level-5 cap replaces a level-12 weapon with the hero's default starting hands and drops unlisted gear;
2. raising the cap to level 20 preserves an unlocked stock weapon roll while still stripping unlisted gear;
3. leaving the level cap unset keeps the native stock wargear table untouched.

**Technical terms:**

1. `LSS_RandomGearLevelV1_3` — global string carrying the frozen random companion level cap for world slot 3.
2. `LSSConfiguredLoadoutAllowedV1` — native gate authorizing `"random_gear_level_v1"` adjustments for a slot.
3. `Survive.ConfiguredUseSameWargearMultiset` — order-independent path-normalized wargear set comparator.]],
}), function()
    resetReceiverState()

    allure.step("Configure level-capped random Farseer stock roll", function()
        companion.sbp = "farseer_sbp"
        companion.roll = { "rune_path", [[gear\weapon_melee\spear]], "unlisted_accessory" }
        LSS_RandomGearLevelV1_3 = "5"
        function LSSConfiguredLoadoutAllowedV1(slot, purpose, value)
            return slot == "3" and purpose == "random_gear_level_v1" and value == LSS_RandomGearLevelV1_3
        end
        allure.attach_json("Random companion level-5 fixture", harness.to_json({
            slot = 3,
            levelCap = LSS_RandomGearLevelV1_3,
            sbp = companion.sbp,
            stockRoll = companion.roll,
        }))
    end)

    allure.step("Verify level-5 cap reverts to starter hands and drops unlisted items", function()
        local low = Survive.Player:GetHero(companion).data.wargear
        allure.attach_json("Filtered level-5 wargear", harness.to_json(low))
        allure.check(
            "Level-5 wargear matches starter rune, sword, and pistol multiset",
            Survive.ConfiguredUseSameWargearMultiset(
                low,
                { "rune_path", [[gear\weapon_melee\sword]], [[gear\weapon_ranged\pistol]] }
            ),
            "low-level RANDOM must use its own default hands and omit unlisted gear"
        )
    end)

    allure.step("Verify level-20 cap preserves unlocked level-12 spear", function()
        LSS_RandomGearLevelV1_3 = "20"
        local high = Survive.Player:GetHero(companion).data.wargear
        allure.attach_json("Filtered level-20 wargear", harness.to_json(high))
        allure.check(
            "Level-20 wargear preserves rune and spear without unlisted gear",
            Survive.ConfiguredUseSameWargearMultiset(high, { "rune_path", [[gear\weapon_melee\spear]] }),
            "high-level RANDOM must preserve an unlocked stock roll"
        )
    end)

    allure.step("Verify unset random level leaves native roll table untouched", function()
        LSS_RandomGearLevelV1_3 = nil
        local stockRoll = Survive.Player:GetHero(companion).data.wargear
        allure.check("Unset level returns exact stock roll table reference", stockRoll == companion.roll)
    end)
end)

allure.case("host_only_ordinal_gating", makeMeta({
    name = "Restrict host-only wargear ordinals to the host target",
    story = "Payload Authorization & Decoding",
    layer = "module",
    severity = "critical",
    description = [[Special host-exclusive wargear items are permitted only on the host's own hero profile and must never be decoded for guests or AI companions.

This test verifies that:

1. decoding a host payload containing a `host_only` item succeeds for target `"host"` and yields the expected blueprint;
2. decoding the same ordinal for `"guest"`, `"guest2"`, or an AI `"companion"` is refused with `"payload_ordinal_host_only"`.

**Technical terms:**

1. `host_only` — item catalog flag restricting an ordinal to the local host receiver target.
2. `Survive.ConfiguredUseDecode` — receiver decoder validating payload shape, slot/mode bounds, and item privileges.
3. `payload_ordinal_host_only` — decoder refusal reason returned when a non-host target requests a `host_only` ordinal.]],
}), function()
    resetReceiverState()
    local elitePayload = "h1|1|1|2|farseer|1|1|248"

    allure.step("Decode host-only ordinal 248 for host target", function()
        local decoded, err = Survive.ConfiguredUseDecode(elitePayload, 1, "host")
        allure.attach_json("Host decode result", harness.to_json({
            payload = elitePayload,
            target = "host",
            wargear = decoded and decoded.wargear or nil,
            err = err,
        }))
        allure.check("Host decode succeeds without error", decoded ~= nil and err == nil)
        allure.check_eq("First wargear item = elite_token_path", decoded.wargear[1], "elite_token_path")
    end)

    allure.step("Reject host-only ordinal 248 for guest and companion targets", function()
        local rejections = {}
        for _, guest in ipairs({ "guest", "guest2" }) do
            local gear, why = Survive.ConfiguredUseDecode(elitePayload, 2, guest)
            table.insert(rejections, { target = guest, decoded = gear ~= nil, reason = why })
            allure.check("Target " .. guest .. " decode returns nil", not gear)
            allure.check_eq("Target " .. guest .. " reason = payload_ordinal_host_only", why, "payload_ordinal_host_only")
        end

        local aiPayload = "v1|1|1|2|farseer|20|1|248"
        local aiGear, aiReason = Survive.ConfiguredUseDecode(aiPayload, 2, "companion")
        table.insert(rejections, { target = "companion", decoded = aiGear ~= nil, reason = aiReason })
        allure.attach_json("Non-host ordinal 248 rejections", harness.to_json(rejections))
        allure.check("Companion decode returns nil", not aiGear)
        allure.check_eq("Companion reason = payload_ordinal_host_only", aiReason, "payload_ordinal_host_only")
    end)
end)

allure.case("configured_payload_decoder_boundaries", makeMeta({
    name = "Reject malformed and out-of-bounds configured loadout payloads",
    story = "Payload Authorization & Decoding",
    layer = "module",
    severity = "critical",
    description = [[Corrupted, truncated, or out-of-range loadout payloads must be rejected cleanly before altering any hero equipment in a match.

This test verifies that:

1. non-string, oversized, truncated, and version-mismatched payloads fail with exact structural error codes;
2. invalid generations, modes, world slots, unknown heroes, out-of-range levels (0 or 21), and over-limit counts (> 7) are refused;
3. ordinal count mismatches, duplicate ordinals, unmapped/out-of-range ordinals (> 271), cross-hero ordinals, and above-level ordinals are rejected cleanly.

**Technical terms:**

1. `Survive.ConfiguredUseDecode` — eight-field pipe-delimited loadout decoder for `h1|` (human) and `v1|` (companion) payloads.
2. `configuredGearMaxOrdinal` — compile-time upper bound (`271` in this fixture) for catalog item ordinals.
3. `configuredGearByOrdinal` — sparse catalog lookup table mapping valid ordinals to hero page, level requirement, and blueprint.]],
}), function()
    resetReceiverState()

    local cases = {
        { label = "non-string payload", payload = 123, slot = 1, target = "host", expected = "payload_not_string" },
        { label = "payload exceeding 256 bytes", payload = string.rep("a", 257), slot = 1, target = "host", expected = "payload_too_long" },
        { label = "truncated field count (7 fields)", payload = "h1|1|1|1|farseer|8|1", slot = 1, target = "host", expected = "payload_field_count_mismatch" },
        { label = "extra field count (9 fields)", payload = "h1|1|1|1|farseer|8|1|1|extra", slot = 1, target = "host", expected = "payload_field_count_mismatch" },
        { label = "companion v1 prefix passed to host", payload = "v1|1|1|1|farseer|8|1|1", slot = 1, target = "host", expected = "payload_version" },
        { label = "host h1 prefix passed to companion", payload = "h1|1|1|2|farseer|8|1|1", slot = 2, target = "companion", expected = "payload_version" },
        { label = "non-numeric generation", payload = "h1|bad|1|1|farseer|8|1|1", slot = 1, target = "host", expected = "payload_generation_invalid" },
        { label = "invalid host mode 3", payload = "h1|1|1|3|farseer|8|1|1", slot = 1, target = "host", expected = "payload_mode_invalid" },
        { label = "invalid companion world slot 1", payload = "v1|1|1|1|farseer|8|1|1", slot = 1, target = "companion", expected = "payload_slot_invalid" },
        { label = "mismatched companion world slot 2 for slot 3", payload = "v1|1|1|2|farseer|8|1|1", slot = 3, target = "companion", expected = "payload_slot_mismatch" },
        { label = "unknown hero token", payload = "h1|1|1|1|unknown_hero|8|1|1", slot = 1, target = "host", expected = "payload_hero_unknown" },
        { label = "level 0 below minimum", payload = "h1|1|1|1|farseer|0|1|1", slot = 1, target = "host", expected = "payload_level_invalid" },
        { label = "level 21 above maximum", payload = "h1|1|1|1|farseer|21|1|1", slot = 1, target = "host", expected = "payload_level_invalid" },
        { label = "item count 8 above maximum 7", payload = "h1|1|1|1|farseer|8|8|1,2,3,4,1,2,3,4", slot = 1, target = "host", expected = "payload_count_invalid" },
        { label = "count 2 with only 1 ordinal", payload = "h1|1|1|1|farseer|8|2|1", slot = 1, target = "host", expected = "payload_ordinal_count_mismatch" },
        { label = "count 0 with non-empty ordinal list", payload = "h1|1|1|1|farseer|8|0|1", slot = 1, target = "host", expected = "payload_ordinal_count_mismatch" },
        { label = "ordinal 272 above max ordinal 271", payload = "h1|1|1|1|farseer|8|1|272", slot = 1, target = "host", expected = "payload_ordinal_invalid" },
        { label = "non-numeric ordinal", payload = "h1|1|1|1|farseer|8|1|bad", slot = 1, target = "host", expected = "payload_ordinal_invalid" },
        { label = "duplicate ordinal in list", payload = "h1|1|1|1|tacmarine|20|2|63,63", slot = 1, target = "host", expected = "payload_duplicate_ordinal" },
        { label = "unmapped ordinal 99 within bounds", payload = "h1|1|1|1|farseer|8|1|99", slot = 1, target = "host", expected = "payload_ordinal_unmapped" },
        { label = "farseer ordinal used in tacmarine payload", payload = "h1|1|1|1|tacmarine|20|1|1", slot = 1, target = "host", expected = "payload_ordinal_other_hero" },
        { label = "level-12 spear ordinal used at level 5", payload = "h1|1|1|1|farseer|5|1|4", slot = 1, target = "host", expected = "payload_ordinal_above_level" },
    }

    allure.step("Evaluate decoder rejection for malformed and boundary payloads", function()
        local observed = {}
        for _, tc in ipairs(cases) do
            local decoded, why = Survive.ConfiguredUseDecode(tc.payload, tc.slot, tc.target)
            table.insert(observed, {
                label = tc.label,
                target = tc.target,
                slot = tc.slot,
                decoded = decoded ~= nil,
                reason = why,
                expected = tc.expected,
            })
            allure.step("Verify rejection for " .. tc.label, function()
                allure.check("Decoder returns nil", decoded == nil)
                allure.check_eq("Error reason = " .. tc.expected, why, tc.expected)
            end)
        end
        allure.attach_json("Configured payload decoder boundary matrix", harness.to_json(observed))
    end)
end)

allure.case("host_solo_and_ai_mode_loadout_override", makeMeta({
    name = "Apply local host loadout across SOLO and AI modes and reject invalid states",
    story = "Local Host Loadout Override",
    layer = "integration",
    severity = "critical",
    description = [[When the local human launches a SOLO or AI match, the receiver equips the configured wargear matching their actual hero and mode while leaving remote players and invalid states on native gear.

This test verifies that:

1. in SOLO mode, the local human in world slot 2 equips the 3-piece Captain loadout while keeping the original native wargear table intact;
2. switching to AI mode and moving the local human to world slot 3 equips Farseer and Captain AI profiles according to the hero's SBP;
3. remote humans, failed stock clones, missing player IDs, unknown or duplicate SBPs, wrong-page globals, empty globals, wrong mode payloads, unready pages, and stale gates all leave the stock clone untouched.

**Technical terms:**

1. `LSSHostLoadoutV1` — per-unit metadata capturing the authorized target, page, payload, decoded tuple, and original wargear table.
2. `LSSHostLoadoutResultV1` — spawn outcome string (`"equipped_exact"` on verified replacement).
3. `configuredGearHeroes` — map from hero token to page index and `sbp` string.]],
}), function()
    resetReceiverState()
    publishHostBank()

    allure.step("Equip SOLO Captain loadout for local host in slot 2", function()
        local before = stockCalls
        local selected = Survive.Player:GetHero(localHost)
        allure.check_eq("Stock GetHero called once", stockCalls, before + 1)
        local original = selected.LSSHostLoadoutV1.original
        allure.check_eq("Selected page = 2", selected.LSSHostLoadoutV1.page, 2)
        allure.check_eq("Original armor preserved", original.armor, "native_armor")
        allure.check("Working wargear replaced with 3 items", selected.data.wargear ~= original and #selected.data.wargear == 3)

        Survive.Unit.SpawnSetup(selected)
        allure.attach_json("SOLO Captain spawn diagnostics", harness.to_json({
            result = selected.LSSHostLoadoutResultV1,
            requested = Survive.loadoutRequested[2],
            equipped = selected.sgroup.equipped,
        }))
        allure.check_eq("Spawn result = equipped_exact", selected.LSSHostLoadoutResultV1, "equipped_exact")
        allure.check(
            "Requested log includes outcome=equipped_exact",
            string.find(Survive.loadoutRequested[2], "outcome=equipped_exact", 1, true) ~= nil
        )
        allure.check(
            "Equipped sgroup matches Captain 3-item multiset",
            Survive.ConfiguredUseSameWargearMultiset(selected.sgroup.equipped, { "armor_path", "main_path", "accessory_path" })
        )
        allure.check(
            "Original native wargear table stays unmodified",
            original.armor == "native_armor" and original.weapon_1 == "native_weapon"
        )
    end)

    allure.step("Switch to AI mode and move local host to world slot 3", function()
        mode = 2
        publishHostBank()
        players = { remote, companion, localHost }

        localHost.sbp = "farseer_sbp"
        local farseer = Survive.Player:GetHero(localHost)
        allure.check_eq("Farseer selected page = 0", farseer.LSSHostLoadoutV1.page, 0)
        allure.check_eq("Farseer wargear[1] = rune_path", farseer.data.wargear[1], "rune_path")
        Survive.Unit.SpawnSetup(farseer)
        allure.check_eq("Farseer spawn result = equipped_exact", farseer.LSSHostLoadoutResultV1, "equipped_exact")

        localHost.sbp = "captain_sbp"
        local captainAi = Survive.Player:GetHero(localHost)
        allure.attach_json("AI mode Captain loadout in slot 3", harness.to_json({
            page = captainAi.LSSHostLoadoutV1.page,
            wargear = captainAi.data.wargear,
        }))
        allure.check_eq("AI Captain page = 2", captainAi.LSSHostLoadoutV1.page, 2)
        allure.check_eq("AI Captain wargear count = 2", #captainAi.data.wargear, 2)
        players = { remote, localHost, companion }
    end)

    allure.step("Verify invalid player identities and ambiguous hero entries stay on stock", function()
        verifyStockUnit("Remote human", Survive.Player:GetHero(remote))

        localHost.noClone = true
        allure.check("noClone returns false", Survive.Player:GetHero(localHost) == false)
        localHost.noClone = nil

        localHost.id = nil
        verifyStockUnit("Missing player ID", Survive.Player:GetHero(localHost))
        localHost.id = 42

        localHost.sbp = "unknown_sbp"
        verifyStockUnit("Unknown SBP", Survive.Player:GetHero(localHost))
        localHost.sbp = "captain_sbp"

        Survive.configuredGearHeroes.duplicate = { page = 7, sbp = "captain_sbp" }
        verifyStockUnit("Duplicate SBP entry", Survive.Player:GetHero(localHost))
        Survive.configuredGearHeroes.duplicate = nil
    end)

    allure.step("Verify wrong-page, empty, wrong-mode, unready, and stale gate payloads stay on stock", function()
        LSS_HostLoadoutV1_2 = bank[2][0]
        verifyStockUnit("Wrong-page payload", Survive.Player:GetHero(localHost))

        LSS_HostLoadoutV1_2 = ""
        verifyStockUnit("Empty global payload", Survive.Player:GetHero(localHost))

        LSS_HostLoadoutV1_2 = bank[1][2]
        verifyStockUnit("Wrong-mode payload", Survive.Player:GetHero(localHost))

        publishHostBank()
        ready[2] = false
        verifyStockUnit("Unready hero page", Survive.Player:GetHero(localHost))
        ready[2] = true

        current = false
        verifyStockUnit("Stale native gate", Survive.Player:GetHero(localHost))
        current = true
    end)
end)

allure.case("host_spawn_setup_reauthorization_and_companion_coexistence", makeMeta({
    name = "Reauthorize host loadout at SpawnSetup and coexist with companion custom gear",
    story = "Local Host Loadout Override",
    layer = "integration",
    severity = "critical",
    description = [[Between hero selection and unit spawn, if the native gate becomes stale, the selected payload changes, the hero SBP changes, or stock equipment already exists, the receiver must restore the original native wargear table. Meanwhile, AI companion custom gear must apply independently.

This test verifies that:

1. turning the native gate stale before `SpawnSetup` restores `original` wargear and sets `"initial_equipment_or_identity_unavailable"`;
2. mutating the host global, changing `unit.data.sbp`, or pre-populating `sgroup.equipped` also restores `original` wargear cleanly;
3. a companion `LSS_CustomLoadoutV1_3` payload equips on slot 3 without disturbing the host override.

**Technical terms:**

1. `SpawnSetup` — unit spawn hook that reauthorizes the `LSSHostLoadoutV1` tuple before equipment is finalized.
2. `initial_equipment_or_identity_unavailable` — rollback result code written when pre-spawn reauthorization fails.
3. `LSS_CustomLoadoutV1_3` — custom AI companion payload global for world slot 3.]],
}), function()
    resetReceiverState()
    mode = 2
    publishHostBank()

    allure.step("Rollback host loadout when gate turns stale before SpawnSetup", function()
        local late = Survive.Player:GetHero(localHost)
        current = false
        Survive.Unit.SpawnSetup(late)
        allure.check("LSSHostLoadoutV1 cleared on stale gate", late.LSSHostLoadoutV1 == nil)
        allure.check_eq("Original armor restored", late.data.wargear.armor, "native_armor")
        allure.check_eq("Result = initial_equipment_or_identity_unavailable", late.LSSHostLoadoutResultV1, "initial_equipment_or_identity_unavailable")
        current = true
    end)

    allure.step("Rollback host loadout when global payload, SBP, or initial equipped gear changes", function()
        local altered = Survive.Player:GetHero(localHost)
        LSS_HostLoadoutV1_2 = bank[1][2]
        Survive.Unit.SpawnSetup(altered)
        verifyStockUnit("Altered global payload at SpawnSetup", altered)

        publishHostBank()
        local changedHero = Survive.Player:GetHero(localHost)
        changedHero.data.sbp = "farseer_sbp"
        Survive.Unit.SpawnSetup(changedHero)
        verifyStockUnit("Changed hero SBP at SpawnSetup", changedHero)

        local nonempty = Survive.Player:GetHero(localHost)
        nonempty.sgroup.equipped[1] = "spawn_default"
        Survive.Unit.SpawnSetup(nonempty)
        verifyStockUnit("Non-empty initial equipment at SpawnSetup", nonempty)
        allure.check_eq("Existing spawn_default remains intact", nonempty.sgroup.equipped[1], "spawn_default")
    end)

    allure.step("Verify companion custom loadout coexists with host bank", function()
        LSS_CustomLoadoutV1_3 = "v1|14|14|3|tacmarine|20|2|63,64"
        local ai = Survive.Player:GetHero(companion)
        local host = Survive.Player:GetHero(localHost)
        allure.attach_json("Coexisting companion and host loadouts", harness.to_json({
            companionWargear = ai.data.wargear,
            hostPage = host.LSSHostLoadoutV1 and host.LSSHostLoadoutV1.page or nil,
        }))
        allure.check_eq("Companion wargear[1] = armor_path", ai.data.wargear[1], "armor_path")
        allure.check_eq("Companion wargear[2] = main_path", ai.data.wargear[2], "main_path")
        allure.check_eq("Host loadout still resolves page 2", host.LSSHostLoadoutV1.page, 2)
    end)
end)

allure.case("local_host_chapter_paint_routing", makeMeta({
    name = "Route chapter paint to the local host hero only when authorized",
    story = "Team Colour & Paint Routing",
    layer = "module",
    severity = "normal",
    description = [[Even when no wargear override is active, the local host's chosen chapter paint should apply to their own hero while leaving other players untouched and refusing mismatched or unauthorized snapshots.

This test verifies that:

1. setting `LSS_LocalHostPaintChapter` with an empty equipment payload applies `"captain_chapter"` to the local host only;
2. remote human players and AI companions keep `"native_chapter"`;
3. mismatched hero SBP, stale native gate, altered chapter string, and nil chapter global all revert cleanly to `"native_chapter"`.

**Technical terms:**

1. `LSS_LocalHostPaintChapter` — global holding the local host's chapter name or `hp1|` palette string.
2. `Squad_SetTeamColourByChapter` — SCAR callback applying a named chapter preset to the spawned squad.]],
}), function()
    resetReceiverState()
    LSS_LocalHostPaintChapter = hostChapter

    allure.step("Verify chapter paint applies to local host and not remote or companion", function()
        local hostGot = spawnedChapter(localHost)
        local remoteGot = spawnedChapter(remote)
        local companionGot = spawnedChapter(companion)
        allure.attach_json("Chapter paint routing results", harness.to_json({
            localHost = hostGot,
            remote = remoteGot,
            companion = companionGot,
        }))
        allure.check_eq("Local host receives captain_chapter", hostGot, hostChapter)
        allure.check_eq("Remote human stays native_chapter", remoteGot, "native_chapter")
        allure.check_eq("AI companion stays native_chapter", companionGot, "native_chapter")
    end)

    allure.step("Verify paint is refused when SBP mismatches, gate is stale, or chapter changes", function()
        localHost.sbp = "farseer_sbp"
        allure.check_eq("Mismatched SBP stays native_chapter", spawnedChapter(localHost), "native_chapter")
        localHost.sbp = "captain_sbp"

        current = false
        allure.check_eq("Stale gate stays native_chapter", spawnedChapter(localHost), "native_chapter")
        current = true

        LSS_LocalHostPaintChapter = "other_chapter"
        allure.check_eq("Unauthorized chapter stays native_chapter", spawnedChapter(localHost), "native_chapter")

        LSS_LocalHostPaintChapter = nil
        allure.check_eq("Nil chapter stays native_chapter", spawnedChapter(localHost), "native_chapter")
    end)
end)

allure.case("two_human_lockstep_host_and_guest_routing", makeMeta({
    name = "Route two-human lockstep host and guest loadouts and chapter paints",
    story = "Multi-Human Lockstep Routing",
    layer = "integration",
    severity = "critical",
    description = [[In a two-human match, every participant's machine must apply the same Host (slot 1) and Guest 1 (slot 2) loadouts and paints regardless of which human is the local player on that PC.

This test verifies that:

1. pinning `LSS_HostWorldSlotV1 = "1"` equips the Host profile on slot 1 from both Host and Guest perspectives without leaking onto slot 2;
2. pinning `LSS_GuestWorldSlotV1 = "2"` equips Guest 1's Farseer loadout and chapter paint on slot 2 while preserving Host (slot 1) and AI companion (slot 3);
3. clearing `LSS_GuestWorldSlotV1`, turning the gate stale, or emptying Guest 1's loadout global falls back to native gear and paint.

**Technical terms:**

1. `LSS_HostWorldSlotV1` — lockstep slot pin (`"1"`) identifying the match host across all clients.
2. `LSS_GuestWorldSlotV1` — lockstep slot pin (`"2"`) identifying Guest 1 across all clients.
3. `LSS_GuestLoadoutV1_0` — Farseer (page 0) configured loadout global for Guest 1.]],
}), function()
    resetReceiverState()
    mode = 2
    publishHostBank()
    LSS_LocalHostPaintChapter = hostChapter
    LSS_HostWorldSlotV1 = "1"

    allure.step("Verify Host lockstep routing in slot 1 from Host machine view", function()
        players = { localHost, remote, companion }
        local hostSlot1 = Survive.Player:GetHero(localHost)
        allure.check("Host in slot 1 uses page 2 with 2 items", hostSlot1.LSSHostLoadoutV1.page == 2 and #hostSlot1.data.wargear == 2)
        Survive.Unit.SpawnSetup(hostSlot1)
        allure.check_eq("Host SpawnSetup result = equipped_exact", hostSlot1.LSSHostLoadoutResultV1, "equipped_exact")
        allure.check_eq("Host chapter = captain_chapter", spawnedChapter(localHost), hostChapter)
        verifyStockUnit("Remote in slot 2 without guest pin", Survive.Player:GetHero(remote))
        allure.check_eq("Remote in slot 2 stays native_chapter", spawnedChapter(remote), "native_chapter")
    end)

    allure.step("Verify Host lockstep routing in slot 1 from Guest machine view", function()
        players = { remote, localHost, companion }
        local guestHostSlot1 = Survive.Player:GetHero(remote)
        allure.check("Remote Host in slot 1 uses page 2 with 2 items", guestHostSlot1.LSSHostLoadoutV1.page == 2 and #guestHostSlot1.data.wargear == 2)
        Survive.Unit.SpawnSetup(guestHostSlot1)
        allure.check_eq("Guest-view Host SpawnSetup result = equipped_exact", guestHostSlot1.LSSHostLoadoutResultV1, "equipped_exact")
        allure.check_eq("Guest-view Host chapter = captain_chapter", spawnedChapter(remote), hostChapter)
        verifyStockUnit("Local Guest without guest pin", Survive.Player:GetHero(localHost))
        allure.check_eq("Local Guest without guest pin stays native_chapter", spawnedChapter(localHost), "native_chapter")
    end)

    local guestFarseer = { id = 13, human = true, sbp = "farseer_sbp" }
    local guestChapter = "farseer_chapter"

    allure.step("Verify two-human AI Guest slot 2 loadout and paint alongside companion", function()
        LSS_CustomLoadoutV1_3 = "v1|14|14|3|tacmarine|20|2|63,64"
        LSS_GuestWorldSlotV1 = "2"
        LSS_GuestLoadoutV1_0 = bank[2][0]
        LSS_GuestPaintChapterV1 = guestChapter
        players = { localHost, guestFarseer, companion }

        local hostSlotOnHost = Survive.Player:GetHero(localHost)
        allure.check("Host target=host page=2", hostSlotOnHost.LSSHostLoadoutV1.target == "host" and hostSlotOnHost.LSSHostLoadoutV1.page == 2)
        Survive.Unit.SpawnSetup(hostSlotOnHost)
        allure.check_eq("Host squadChapter = captain_chapter", hostSlotOnHost.sgroup.squadChapter, hostChapter)

        local guestSlotOnHost = Survive.Player:GetHero(guestFarseer)
        allure.check("Guest target=guest page=0", guestSlotOnHost.LSSHostLoadoutV1.target == "guest" and guestSlotOnHost.LSSHostLoadoutV1.page == 0)
        allure.check_eq("Guest wargear[1] = rune_path", guestSlotOnHost.data.wargear[1], "rune_path")
        Survive.Unit.SpawnSetup(guestSlotOnHost)
        allure.check_eq("Guest SpawnSetup result = equipped_exact", guestSlotOnHost.LSSHostLoadoutResultV1, "equipped_exact")
        allure.check_eq("Guest squadChapter = farseer_chapter", guestSlotOnHost.sgroup.squadChapter, guestChapter)

        local compSlot3 = Survive.Player:GetHero(companion)
        allure.attach_json("Two-human AI party summary", harness.to_json({
            hostChapter = hostSlotOnHost.sgroup.squadChapter,
            guestChapter = guestSlotOnHost.sgroup.squadChapter,
            companionWargear = compSlot3.data.wargear,
        }))
        allure.check_eq("Companion wargear[1] = armor_path", compSlot3.data.wargear[1], "armor_path")
        allure.check_eq("Companion wargear[2] = main_path", compSlot3.data.wargear[2], "main_path")
    end)

    allure.step("Verify Guest override is refused when pin is unset, gate is stale, or global is empty", function()
        LSS_GuestWorldSlotV1 = nil
        verifyStockUnit("Unpinned Guest slot", Survive.Player:GetHero(guestFarseer))
        allure.check_eq("Unpinned Guest paint stays native_chapter", spawnedChapter(guestFarseer), "native_chapter")

        LSS_GuestWorldSlotV1 = "2"
        local lateGuest = Survive.Player:GetHero(guestFarseer)
        current = false
        Survive.Unit.SpawnSetup(lateGuest)
        verifyStockUnit("Stale gate Guest SpawnSetup", lateGuest)
        allure.check_eq("Stale gate Guest paint stays native_chapter", spawnedChapter(guestFarseer), "native_chapter")
        current = true

        LSS_GuestLoadoutV1_0 = ""
        verifyStockUnit("Empty Guest global", Survive.Player:GetHero(guestFarseer))
    end)
end)

allure.case("three_human_host_and_guests_routing", makeMeta({
    name = "Route three-human Host, Guest 1, and Guest 2 loadouts and chapter paints",
    story = "Multi-Human Lockstep Routing",
    layer = "integration",
    severity = "critical",
    description = [[In a full three-human lobby, Host (slot 1), Guest 1 (slot 2), and Guest 2 (slot 3) each receive their own configured wargear and chapter paint consistently across Host and Guest machines.

This test verifies that:

1. Host, Guest 1 (Farseer), and Guest 2 (Mekboy) resolve targets `"host"`, `"guest"`, and `"guest2"` with exact wargear and chapter paints from Host's machine;
2. from Guest 2's machine perspective (where local player is slot 3), all three players still resolve their respective targets and chapter paints;
3. unsetting `LSS_Guest2WorldSlotV1`, turning the gate stale, or clearing `LSS_Guest2LoadoutV1_1` restores Guest 2 to native gear and paint.

**Technical terms:**

1. `LSS_Guest2WorldSlotV1` — lockstep slot pin (`"3"`) identifying Guest 2 across all clients.
2. `LSS_Guest2LoadoutV1_1` — Mekboy (page 1) configured loadout global for Guest 2.
3. `LSS_Guest2PaintChapterV1` — Guest 2 chapter paint or `hp1|` palette global.]],
}), function()
    resetReceiverState()
    mode = 2
    publishHostBank()
    local guestFarseer = { id = 13, human = true, sbp = "farseer_sbp" }
    local guestMekboy = { id = 29, human = true, sbp = "mekboy_sbp" }
    local guestChapter = "farseer_chapter"
    local guest2Chapter = "ork_evil_sunz"

    LSS_HostWorldSlotV1 = "1"
    LSS_GuestWorldSlotV1 = "2"
    LSS_Guest2WorldSlotV1 = "3"
    LSS_GuestLoadoutV1_0 = bank[2][0]
    LSS_Guest2LoadoutV1_1 = bank[2][1]
    LSS_LocalHostPaintChapter = hostChapter
    LSS_GuestPaintChapterV1 = guestChapter
    LSS_Guest2PaintChapterV1 = guest2Chapter

    allure.step("Verify three-human loadouts and paints from Host machine perspective", function()
        players = { localHost, guestFarseer, guestMekboy }
        local guest2OnHost = Survive.Player:GetHero(guestMekboy)
        allure.check("Guest 2 target=guest2 page=1", guest2OnHost.LSSHostLoadoutV1.target == "guest2" and guest2OnHost.LSSHostLoadoutV1.page == 1)
        allure.check_eq("Guest 2 wargear[1] = mek_armor_path", guest2OnHost.data.wargear[1], "mek_armor_path")
        Survive.Unit.SpawnSetup(guest2OnHost)
        allure.check_eq("Guest 2 SpawnSetup result = equipped_exact", guest2OnHost.LSSHostLoadoutResultV1, "equipped_exact")
        allure.check_eq("Guest 2 squadChapter = ork_evil_sunz", guest2OnHost.sgroup.squadChapter, guest2Chapter)
        allure.check_eq("Host chapter = captain_chapter", spawnedChapter(localHost), hostChapter)
        allure.check_eq("Guest 1 chapter = farseer_chapter", spawnedChapter(guestFarseer), guestChapter)
        allure.check_eq("Guest 2 chapter = ork_evil_sunz", spawnedChapter(guestMekboy), guest2Chapter)
    end)

    allure.step("Verify three-human loadouts and paints from Guest 2 machine perspective", function()
        local guest1RemoteFarseer = { id = 23, human = true, sbp = "farseer_sbp" }
        local guest2LocalMekboy = { id = 42, human = true, sbp = "mekboy_sbp" }
        players = { remote, guest1RemoteFarseer, guest2LocalMekboy }

        local hostOnG2 = Survive.Player:GetHero(remote)
        local g1OnG2 = Survive.Player:GetHero(guest1RemoteFarseer)
        local g2OnG2 = Survive.Player:GetHero(guest2LocalMekboy)
        allure.check("Host target=host page=2", hostOnG2.LSSHostLoadoutV1.target == "host" and hostOnG2.LSSHostLoadoutV1.page == 2)
        allure.check("Guest 1 target=guest page=0", g1OnG2.LSSHostLoadoutV1.target == "guest" and g1OnG2.LSSHostLoadoutV1.page == 0)
        allure.check("Guest 2 target=guest2 page=1", g2OnG2.LSSHostLoadoutV1.target == "guest2" and g2OnG2.LSSHostLoadoutV1.page == 1)

        Survive.Unit.SpawnSetup(g2OnG2)
        allure.attach_json("Guest 2 perspective spawn state", harness.to_json({
            hostChapter = spawnedChapter(remote),
            guest1Chapter = spawnedChapter(guest1RemoteFarseer),
            guest2Chapter = spawnedChapter(guest2LocalMekboy),
            guest2Result = g2OnG2.LSSHostLoadoutResultV1,
        }))
        allure.check_eq("Guest 2 SpawnSetup result = equipped_exact", g2OnG2.LSSHostLoadoutResultV1, "equipped_exact")
        allure.check_eq("Host chapter from G2 view", spawnedChapter(remote), hostChapter)
        allure.check_eq("Guest 1 chapter from G2 view", spawnedChapter(guest1RemoteFarseer), guestChapter)
        allure.check_eq("Guest 2 chapter from G2 view", spawnedChapter(guest2LocalMekboy), guest2Chapter)
    end)

    allure.step("Verify Guest 2 override refusal when pin is unset, gate is stale, or global is empty", function()
        players = { localHost, guestFarseer, guestMekboy }
        LSS_Guest2WorldSlotV1 = nil
        verifyStockUnit("Unpinned Guest 2 slot", Survive.Player:GetHero(guestMekboy))
        allure.check_eq("Unpinned Guest 2 paint stays native_chapter", spawnedChapter(guestMekboy), "native_chapter")

        LSS_Guest2WorldSlotV1 = "3"
        local lateGuest2 = Survive.Player:GetHero(guestMekboy)
        current = false
        Survive.Unit.SpawnSetup(lateGuest2)
        verifyStockUnit("Stale gate Guest 2 SpawnSetup", lateGuest2)
        allure.check_eq("Stale gate Guest 2 paint stays native_chapter", spawnedChapter(guestMekboy), "native_chapter")
        current = true

        LSS_Guest2LoadoutV1_1 = ""
        verifyStockUnit("Empty Guest 2 global", Survive.Player:GetHero(guestMekboy))
    end)
end)

allure.case("three_human_authored_palette_ownership", makeMeta({
    name = "Apply independent hp1 Army Painter palettes across all three human perspectives",
    story = "Team Colour & Paint Routing",
    layer = "integration",
    severity = "critical",
    description = [[Two or three human players can choose the same hero and identical custom Army Painter scheme names (such as "My Army"). Sending explicit hex-encoded material palettes (`hp1|...`) ensures every client renders each player's exact colours without relying on local chapter-name lookups.

This test verifies that:

1. `hp1|` payloads decode to each player's exact primary, secondary, tint, extra, badge, and pattern across both guest slot orders (`{1,2,3}` and `{1,3,2}`) and all three local perspectives;
2. no authored palette invokes `Squad_SetTeamColourByChapter`, preventing local `"My Army"` label collisions;
3. swapping another guest's palette payload or marking the native gate stale refuses palette application cleanly.

**Technical terms:**

1. `hp1|` — seven-field pipe-delimited Army Painter palette payload (`hp1|pattern|primary_hex|secondary_hex|tint_hex|extra_hex|badge_hex`).
2. `Survive.armyPainterByPlayerID` — per-player cache storing decoded Army Painter material tables.
3. `Squad_SetTeamColourByName` — native SCAR callback applying explicit colour names, badge path, and pattern index.]],
}), function()
    resetReceiverState()

    local members = {
        localHost,
        { id = 101, human = true, sbp = "farseer_sbp" },
        { id = 102, human = true, sbp = "farseer_sbp" },
    }
    local colours = { "Blood Red", "Sunburst Yellow", "Ice Blue", "Skull White" }
    local paletteValues, payloads = {}, {}

    allure.step("Build deterministic hp1 palette payloads for three human members", function()
        for i = 1, 3 do
            local p = {}
            for j = 1, 4 do p[j] = colours[1 + ((i + j - 2) % 4)] end
            p[5] = "data:art\\badges\\units\\sm_bloodravens"
            p[6] = tostring(i)
            paletteValues[i] = p
            payloads[i] = table.concat({
                "hp1", p[6], hexEncode(p[1]), hexEncode(p[2]), hexEncode(p[3]), hexEncode(p[4]), hexEncode(p[5])
            }, "|")
        end
        if arg and arg[2] then
            local encoded = assert(io.open(arg[2], "r"))
            for i = 1, 3 do
                allure.check_eq("C++ human appearance parity line " .. tostring(i), encoded:read("*l"), payloads[i])
            end
            allure.check("No extra lines in C++ appearance file", encoded:read("*l") == nil)
            encoded:close()
        end
        allure.attach_json("Generated hp1 payloads", harness.to_json(payloads))
    end)

    local registry = {}
    function Player_SetTeamColourByName(player, ...) player.applied = paletteSignature({ ... }) end
    function Squad_SetTeamColourByName(squad, ...) squad.applied = paletteSignature({ ... }) end
    function Squad_SetTeamColourByChapter(squad, label)
        squad.squadChapter = label
        squad.applied = registry[label]
    end

    local globals = { "LSS_LocalHostPaintChapter", "LSS_GuestPaintChapterV1", "LSS_Guest2PaintChapterV1" }
    local targets = { "palette", "guest_palette", "guest2_palette" }
    LSS_HostWorldSlotV1, LSS_GuestWorldSlotV1, LSS_Guest2WorldSlotV1 = "1", "2", "3"

    for _, order in ipairs({ { 1, 2, 3 }, { 1, 3, 2 } }) do
        local orderLabel = table.concat(order, "-")
        allure.step("Verify guest seat order {" .. orderLabel .. "} across all three perspectives", function()
            players = {}
            for seat, actor in ipairs(order) do
                players[seat] = members[actor]
                _G[globals[seat]] = payloads[actor]
                frozenPalette[targets[seat]] = { page = seat == 1 and "2" or "0", payload = payloads[actor] }
            end

            for perspective = 1, 3 do
                function Game_GetLocalPlayer() return members[perspective] end
                registry = perspective == 1 and {} or { ["My Army"] = "conflicting local material values" }
                for _, actor in ipairs(order) do
                    local member = members[actor]
                    local unit = Survive.Player:GetHero(member)
                    Survive.Unit.SpawnSetup(unit)
                    local expectedSig = paletteSignature(paletteValues[actor])
                    allure.check_eq("Squad applied palette matches member " .. tostring(actor), unit.sgroup.applied, expectedSig)
                    allure.check_eq("Player applied palette matches squad", member.applied, expectedSig)
                    allure.check("No chapter lookup invoked on authored paint", unit.sgroup.squadChapter == nil, "authored paint invoked a chapter lookup")
                    local p = Survive.armyPainterByPlayerID[member.id]
                    allure.check_eq(
                        "armyPainterByPlayerID entry matches applied signature",
                        paletteSignature({ p.primary, p.secondary, p.tint, p.extra, p.badge, p.pattern }),
                        unit.sgroup.applied
                    )
                end
            end

            _G[globals[2]] = payloads[order[3]]
            local wrong = Survive.Player:GetHero(players[2])
            Survive.Unit.SpawnSetup(wrong)
            allure.check(
                "Swapped guest palette is rejected",
                not wrong.sgroup.applied and not wrong.sgroup.squadChapter,
                "second guest's paint leaked onto first guest"
            )

            _G[globals[2]] = payloads[order[2]]
            current = false
            local stale = Survive.Player:GetHero(players[3])
            Survive.Unit.SpawnSetup(stale)
            allure.check("Stale frozen palette is rejected", not stale.sgroup.applied, "stale frozen paint reached the squad")
            current = true
        end)
    end
end)

allure.case("authored_human_palette_decoder_boundaries", makeMeta({
    name = "Reject malformed hp1 Army Painter palettes without applying paint or falling back to chapter lookup",
    story = "Team Colour & Paint Routing",
    layer = "module",
    severity = "critical",
    description = [[If an `hp1|` human Army Painter payload is truncated, contains invalid hex digits, embeds NUL bytes, exceeds per-field byte limits, or carries an out-of-range pattern index, the receiver must ignore it safely without calling `Squad_SetTeamColourByName` or falling back to `SetTeamColour`.

This test verifies that:

1. truncated (6-field) or over-extended (8-field) `hp1|` payloads are refused cleanly;
2. non-numeric or > 255 pattern indices and invalid colour hex (odd-length, non-hex, empty, NUL byte `00`, > 63-byte colour, > 255-byte badge) are rejected;
3. payloads reaching 1280 bytes fail the length guard and never reach the squad or player colour APIs.

**Technical terms:**

1. `decodeArmyPainterPalette` — internal parser validating pattern (`0..255`) and decoding five hex-encoded paint fields.
2. `decodePaintText` — hex-to-ASCII decoder rejecting empty strings, odd lengths, non-hex characters, NUL bytes, and over-bound byte lengths.]],
}), function()
    resetReceiverState()

    local validPrimary = hexEncode("Blood Red")
    local validSecondary = hexEncode("Boltgun Metal")
    local validTint = hexEncode("Ice Blue")
    local validExtra = hexEncode("Skull White")
    local validBadge = hexEncode("data:art\\badges\\units\\sm_bloodravens")

    function Player_SetTeamColourByName(player, ...) player.applied = paletteSignature({ ... }) end
    function Squad_SetTeamColourByName(squad, ...) squad.applied = paletteSignature({ ... }) end
    LSS_HostWorldSlotV1 = "1"
    players = { localHost, remote, companion }

    local badPayloads = {
        {
            label = "truncated 6 fields",
            payload = table.concat({ "hp1", "1", validPrimary, validSecondary, validTint, validExtra }, "|"),
        },
        {
            label = "extra 8 fields",
            payload = table.concat({ "hp1", "1", validPrimary, validSecondary, validTint, validExtra, validBadge, "extra" }, "|"),
        },
        {
            label = "pattern index 256 above max 255",
            payload = table.concat({ "hp1", "256", validPrimary, validSecondary, validTint, validExtra, validBadge }, "|"),
        },
        {
            label = "non-numeric pattern index",
            payload = table.concat({ "hp1", "abc", validPrimary, validSecondary, validTint, validExtra, validBadge }, "|"),
        },
        {
            label = "odd-length hex in primary colour",
            payload = table.concat({ "hp1", "1", "abc", validSecondary, validTint, validExtra, validBadge }, "|"),
        },
        {
            label = "non-hex characters in secondary colour",
            payload = table.concat({ "hp1", "1", validPrimary, "zzzz", validTint, validExtra, validBadge }, "|"),
        },
        {
            label = "empty hex field for tint colour",
            payload = table.concat({ "hp1", "1", validPrimary, validSecondary, "", validExtra, validBadge }, "|"),
        },
        {
            label = "embedded NUL byte 00 in extra colour",
            payload = table.concat({ "hp1", "1", validPrimary, validSecondary, validTint, "410042", validBadge }, "|"),
        },
        {
            label = "primary colour exceeding 63 bytes (128 hex chars)",
            payload = table.concat({ "hp1", "1", string.rep("41", 64), validSecondary, validTint, validExtra, validBadge }, "|"),
        },
        {
            label = "badge path exceeding 255 bytes (512 hex chars)",
            payload = table.concat({ "hp1", "1", validPrimary, validSecondary, validTint, validExtra, string.rep("42", 256) }, "|"),
        },
        {
            label = "payload reaching 1280-byte outer bound",
            payload = table.concat({ "hp1", "1", validPrimary, validSecondary, validTint, validExtra, string.rep("43", 640) }, "|"),
        },
    }

    allure.step("Verify malformed hp1 payloads produce no palette or chapter application", function()
        local outcomes = {}
        for _, tc in ipairs(badPayloads) do
            localHost.applied = nil
            Survive.armyPainterByPlayerID[localHost.id] = nil
            LSS_LocalHostPaintChapter = tc.payload
            frozenPalette.palette = { page = "2", payload = tc.payload }

            local unit = Survive.Player:GetHero(localHost)
            Survive.Unit.SpawnSetup(unit)
            table.insert(outcomes, {
                label = tc.label,
                payloadLength = #tc.payload,
                squadApplied = unit.sgroup.applied ~= nil,
                squadChapter = unit.sgroup.squadChapter,
                playerApplied = localHost.applied ~= nil,
                cachedPalette = Survive.armyPainterByPlayerID[localHost.id] ~= nil,
            })
            allure.step("Verify rejection for " .. tc.label, function()
                allure.check("No Squad_SetTeamColourByName applied", unit.sgroup.applied == nil)
                allure.check("No Squad_SetTeamColourByChapter fallback", unit.sgroup.squadChapter == nil)
                allure.check("No Player_SetTeamColourByName applied", localHost.applied == nil)
                allure.check("No armyPainterByPlayerID entry cached", Survive.armyPainterByPlayerID[localHost.id] == nil)
            end)
        end
        allure.attach_json("Malformed hp1 palette boundary results", harness.to_json(outcomes))
    end)
end)

print("three-human palette: both guest orders, all three perspectives, independently owned colours, stale and swapped snapshots passed")
print("configured host receiver fixture passed")
